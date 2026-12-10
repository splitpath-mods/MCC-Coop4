# Builds the CE Co-op 4 public beta (wtsapi32.dll) from source and runs every
# offline test. Building never touches an MCC installation.
#
# Needs only Zig 0.15.2 (https://ziglang.org/download/). Either put zig.exe on
# PATH, or pass -Zig C:\path\to\zig.exe.
#
#   powershell -ExecutionPolicy Bypass -File .\Build.ps1
#   powershell -ExecutionPolicy Bypass -File .\Build.ps1 -EngineForTest '<MCC>\halo1\halo1.dll'
#
# -EngineForTest (optional) runs one extra test against a real, already patched
# halo1.dll; it is skipped when the file is not the supported patched engine.
# Output: build\release\wtsapi32.dll, SHA256SUMS.txt and build-info.json.
param([string]$Zig = '',
      [string]$EngineForTest = '')
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
if (-not $Zig) {
    $cmd = Get-Command zig -ErrorAction SilentlyContinue
    if (-not $cmd) { throw 'zig.exe not found. Install Zig 0.15.2 and put it on PATH, or pass -Zig <path>.' }
    $Zig = $cmd.Source
}
$zigVersion = (& $Zig version).Trim()
if ($zigVersion -ne '0.15.2') { Write-Warning "Zig $zigVersion found; the beta is built and tested with 0.15.2." }

$out = Join-Path $root 'build\release'
$obj = Join-Path $out 'obj'
New-Item -ItemType Directory -Force -Path $obj | Out-Null
$saved = @{ ZIG_LOCAL_CACHE_DIR = $env:ZIG_LOCAL_CACHE_DIR; LOCALAPPDATA = $env:LOCALAPPDATA }

function Get-NamedExportCount([string]$Path) {
    # Named exports of a PE32+ file, read from its export directory.
    $d = [IO.File]::ReadAllBytes($Path)
    $pe = [BitConverter]::ToInt32($d, 0x3C)
    $nsec = [BitConverter]::ToUInt16($d, $pe + 6)
    $optSize = [BitConverter]::ToUInt16($d, $pe + 20)
    $opt = $pe + 24
    $sections = $opt + $optSize
    function ToOffset([int64]$rva) {
        for ($i = 0; $i -lt $nsec; $i++) {
            $s = $sections + 40 * $i
            $vsize = [BitConverter]::ToUInt32($d, $s + 8); $vaddr = [BitConverter]::ToUInt32($d, $s + 12)
            $rsize = [BitConverter]::ToUInt32($d, $s + 16); $roff = [BitConverter]::ToUInt32($d, $s + 20)
            if ($rva -ge $vaddr -and $rva -lt $vaddr + [Math]::Max($vsize, $rsize)) { return $roff + ($rva - $vaddr) }
        }
        return $rva
    }
    $expRva = [BitConverter]::ToUInt32($d, $opt + 112)
    if (-not $expRva) { return 0 }
    $exp = ToOffset $expRva
    $nNames = [BitConverter]::ToUInt32($d, $exp + 0x18)
    $names = ToOffset ([BitConverter]::ToUInt32($d, $exp + 0x20))
    $count = 0
    for ($i = 0; $i -lt $nNames; $i++) { if ([BitConverter]::ToUInt32($d, $names + 4 * $i)) { $count++ } }
    return $count
}

Push-Location $root
try {
    $env:ZIG_LOCAL_CACHE_DIR = Join-Path $root 'build\zig-cache'
    $defines = @('-DC4_KIT11_DEV=0', '-DC4_K11_TRANSPORT=0')
    $common = @('cc', '-target', 'x86_64-windows-gnu', '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-I', 'src', '-I', 'third_party/minhook/include') + $defines
    $commonxx = @('c++', '-target', 'x86_64-windows-gnu', '-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror', '-I', 'src', '-I', 'third_party/minhook/include', '-I', 'third_party/imgui') + $defines
    # vendored Dear ImGui: warnings visible, -Werror only on this project's own sources
    $imguixx = @('c++', '-target', 'x86_64-windows-gnu', '-std=c++17', '-O2', '-Wall', '-Wextra', '-I', 'third_party/imgui')
    $hooks = @('third_party/minhook/src/buffer.c', 'third_party/minhook/src/hook.c', 'third_party/minhook/src/trampoline.c', 'third_party/minhook/src/hde/hde64.c')
    $imguiCore = @('imgui', 'imgui_draw', 'imgui_tables', 'imgui_widgets')
    $imguiBackends = @('imgui_impl_win32', 'imgui_impl_dx11')

    # 1. pure logic tests
    & $Zig @common tests/ce_coop4_tests.c src/ce_coop4_logic.c -o "$out\ce-coop4-tests.exe"
    if ($LASTEXITCODE) { throw 'logic test compilation failed' }
    & "$out\ce-coop4-tests.exe"
    if ($LASTEXITCODE) { throw 'logic tests failed' }

    # 2. simulation tests (the whole runtime against a fake engine image)
    & $Zig @common tests/ce_coop4_sim_tests.c src/ce_coop4_logic.c src/probe_data.c @hooks -municode -lbcrypt -lshell32 -o "$out\ce-coop4-sim-tests.exe"
    if ($LASTEXITCODE) { throw 'simulation test compilation failed' }
    $engineArg = @()
    if ($EngineForTest -and (Test-Path -LiteralPath $EngineForTest)) {
        $h = (Get-FileHash -LiteralPath $EngineForTest -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($h -eq 'f8f41ce272b5fcf1d156aa8b433b68e673689a5630d584fa940b32999d7ac07a') {
            $copy = Join-Path $out 'test-engine\halo1.dll'
            New-Item -ItemType Directory -Force -Path (Split-Path $copy) | Out-Null
            Copy-Item -LiteralPath $EngineForTest -Destination $copy -Force
            $engineArg = @($copy)
        } else { "NOTE $EngineForTest is not the patched four-player engine; engine test skipped" }
    }
    & "$out\ce-coop4-sim-tests.exe" @engineArg
    if ($LASTEXITCODE) { throw 'simulation tests failed' }

    # 3. the DLL: C11 runtime + C++17 overlay + Dear ImGui, linked once
    $objFiles = @()
    foreach ($s in (@('src/ce_coop4.c', 'src/ce_coop4_logic.c', 'src/probe_data.c', 'src/wts_forward.S') + $hooks)) {
        $o = Join-Path $obj (([IO.Path]::GetFileName($s) -replace '\.[^.]+$', '') + '.o')
        & $Zig @common -c $s -o $o
        if ($LASTEXITCODE) { throw "C compilation failed: $s" }
        $objFiles += $o
    }
    $o = Join-Path $obj 'ce_host_menu.o'
    & $Zig @commonxx -c src/ce_host_menu.cpp -o $o
    if ($LASTEXITCODE) { throw 'overlay compilation failed' }
    $objFiles += $o
    foreach ($n in $imguiCore) {
        $o = Join-Path $obj "$n.o"
        & $Zig @imguixx -c "third_party/imgui/$n.cpp" -o $o
        if ($LASTEXITCODE) { throw "imgui compilation failed: $n" }
        $objFiles += $o
    }
    foreach ($n in $imguiBackends) {
        $o = Join-Path $obj "$n.o"
        & $Zig @imguixx -c "third_party/imgui/backends/$n.cpp" -o $o
        if ($LASTEXITCODE) { throw "imgui compilation failed: $n" }
        $objFiles += $o
    }
    $dllPath = Join-Path $out 'wtsapi32.dll'
    & $Zig c++ -target x86_64-windows-gnu -shared @objFiles src/ce_coop4.def -lbcrypt -lshell32 `
        -ld3d11 -ldxgi -ldxguid -ld3dcompiler_47 -lgdi32 -ldwmapi -o $dllPath
    if ($LASTEXITCODE) { throw 'DLL link failed' }

    # Reproducible output: zero the PE link timestamp and the random .buildid,
    # so the same source and Zig version give a byte-identical DLL.
    $b = [IO.File]::ReadAllBytes($dllPath)
    $pe = [BitConverter]::ToInt32($b, 0x3C)
    [Array]::Clear($b, $pe + 8, 4)
    $nsec = [BitConverter]::ToUInt16($b, $pe + 6)
    $secBase = $pe + 24 + [BitConverter]::ToUInt16($b, $pe + 20)
    for ($i = 0; $i -lt $nsec; $i++) {
        $so = $secBase + $i * 40
        if ([Text.Encoding]::ASCII.GetString($b, $so, 8).TrimEnd([char]0) -eq '.buildid') {
            $rawSize = [BitConverter]::ToInt32($b, $so + 16); $rawPtr = [BitConverter]::ToInt32($b, $so + 20)
            if ($rawSize -gt 0 -and $rawPtr -gt 0) { [Array]::Clear($b, $rawPtr, $rawSize) }
        }
    }
    [IO.File]::WriteAllBytes($dllPath, $b)

    # 4. proxy exports: every wtsapi32 function MCC may call is forwarded
    $exports = Get-NamedExportCount $dllPath
    if ($exports -ne 76) { throw "expected 76 forwarded exports, got $exports" }
    'PASS 76 wtsapi32 exports'

    # 5. load the DLL into a non-MCC process: forwarding works, the mod refuses to hook
    & $Zig @common tests/ce_coop4_load_test.c -municode -lwtsapi32 -o "$out\ce-coop4-load-test.exe"
    if ($LASTEXITCODE) { throw 'load test compilation failed' }
    $env:LOCALAPPDATA = Join-Path $out 'test-state'
    if (Test-Path -LiteralPath $env:LOCALAPPDATA) { Remove-Item -LiteralPath $env:LOCALAPPDATA -Recurse -Force }
    New-Item -ItemType Directory -Force -Path $env:LOCALAPPDATA | Out-Null
    $testOutput = & "$out\ce-coop4-load-test.exe" $dllPath
    if ($LASTEXITCODE) { $testOutput | Write-Output; throw 'load test failed' }
    $testOutput | Write-Output
    $testPid = [regex]::Match(($testOutput -join "`n"), 'process ID: (\d+)').Groups[1].Value
    $log = @(Get-ChildItem -LiteralPath (Join-Path $env:LOCALAPPDATA 'MccCoopResearch\CE\Logs') -Filter "coop4-*-$testPid.jsonl")
    if ($log.Count -ne 1) { throw 'expected one mod log from the load test' }
    $events = @(Get-Content -LiteralPath $log[0].FullName | ForEach-Object { $_ | ConvertFrom-Json })
    if ($events[0].event -ne 'coop4_start') { throw 'log does not start with coop4_start' }
    if (-not ($events | Where-Object { $_.event -eq 'system_info' -and $_.mod_sha256 -match '^[0-9a-f]{64}$' })) { throw 'no system_info header with the mod hash' }
    if (-not ($events | Where-Object { $_.event -eq 'refused' -and $_.reason -eq 'unsupported_mcc_executable' })) { throw 'mod did not refuse a non-MCC host' }
    if ($events[-1].event -ne 'process_exit') { throw 'log does not end with process_exit (exit flush)' }
    $seq = @($events | ForEach-Object { $_.log_seq })
    for ($i = 0; $i -lt $seq.Count; $i++) { if ($seq[$i] -ne $i + 1) { throw 'log lines are not numbered 1..n by the background writer' } }
    if ($events[0].version -notmatch 'beta') { throw "unexpected version '$($events[0].version)'" }
    "PASS refusal outside MCC, async log writer, exit flush ($($events.Count) lines)"

    # 6. overlay input regression (hidden window; never touches MCC)
    $inputObjs = @((Join-Path $obj 'ce_coop4_logic.o'))
    foreach ($n in ($imguiCore + $imguiBackends)) { $inputObjs += (Join-Path $obj "$n.o") }
    foreach ($s in $hooks) { $inputObjs += (Join-Path $obj (([IO.Path]::GetFileName($s) -replace '\.[^.]+$', '') + '.o')) }
    & $Zig @commonxx tests/ce_overlay_reentry_test.cpp @inputObjs -ld3d11 -ldxgi -ldxguid -ld3dcompiler_47 -lgdi32 -ldwmapi -o "$out\ce-overlay-reentry-test.exe"
    if ($LASTEXITCODE) { throw 'overlay regression compilation failed' }
    & "$out\ce-overlay-reentry-test.exe"
    if ($LASTEXITCODE) { throw 'overlay regression failed' }

    $hash = (Get-FileHash -LiteralPath $dllPath -Algorithm SHA256).Hash.ToLowerInvariant()
    "$hash  wtsapi32.dll" | Set-Content -LiteralPath (Join-Path $out 'SHA256SUMS.txt') -Encoding ASCII
    $version = [regex]::Match((Get-Content -Raw src/ce_coop4_logic.h), '#define C4_VERSION "([^"]+)"').Groups[1].Value
    [ordered]@{ name = 'CE Co-op 4'; version = $version; file = 'wtsapi32.dll'; sha256 = $hash; zig = $zigVersion } |
        ConvertTo-Json | Set-Content -LiteralPath (Join-Path $out 'build-info.json') -Encoding UTF8
    "BUILD OK $version sha256 $hash"
} finally {
    foreach ($k in $saved.Keys) { Set-Item -Path "Env:$k" -Value $saved[$k] -ErrorAction SilentlyContinue }
    if (-not $saved.ZIG_LOCAL_CACHE_DIR) { Remove-Item Env:ZIG_LOCAL_CACHE_DIR -ErrorAction SilentlyContinue }
    Pop-Location
}
