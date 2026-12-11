# Builds both MCC Co-op 4 components from source and runs every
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
# Output: build\release\wtsapi32.dll, h2_coop4.dll, SHA256SUMS.txt and build-info.json.
param([string]$Zig = '',
      [string]$EngineForTest = '', [string]$Halo2ForTest = '')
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
$saved = @{ ZIG_LOCAL_CACHE_DIR = $env:ZIG_LOCAL_CACHE_DIR; ZIG_GLOBAL_CACHE_DIR = $env:ZIG_GLOBAL_CACHE_DIR; LOCALAPPDATA = $env:LOCALAPPDATA }

function Clear-PeBuildMetadata([string]$Path) {
    # Reproducible output: zero the PE link timestamp and the random .buildid,
    # so the same source and Zig version give a byte-identical DLL.
    $b = [IO.File]::ReadAllBytes($Path)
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
    [IO.File]::WriteAllBytes($Path, $b)
}

function Get-TestEvents([string]$Label, [string]$ProcessId) {
    $logDir = Join-Path $env:LOCALAPPDATA 'MccCoopResearch\H2\Logs'
    $log = @(Get-ChildItem -LiteralPath $logDir -Filter "h2coop4-*-$ProcessId.jsonl")
    if ($log.Count -ne 1) { throw "$Label`: expected one mod log for pid $ProcessId, found $($log.Count)" }
    return @(Get-Content -LiteralPath $log[0].FullName | ForEach-Object { $_ | ConvertFrom-Json })
}

function Assert-LogBasics([string]$Label, $Events) {
    if ($Events[0].event -ne 'h2coop4_start') { throw "$Label`: log does not start with h2coop4_start" }
    if ($Events[0].version -ne '0.1.0-dev') { throw "$Label`: unexpected version '$($Events[0].version)'" }
    if (-not ($Events | Where-Object { $_.event -eq 'system_info' -and $_.mod_sha256 -match '^[0-9a-f]{64}$' -and $_.mcc_sha256 -match '^[0-9a-f]{64}$' })) {
        throw "$Label`: no system_info header with mod/MCC hashes"
    }
    if ($Events[-1].event -ne 'process_exit') { throw "$Label`: log does not end with process_exit (exit flush)" }
    $seq = @($Events | ForEach-Object { $_.log_seq })
    for ($i = 0; $i -lt $seq.Count; $i++) {
        if ($seq[$i] -ne $i + 1) { throw "$Label`: log lines are not numbered 1..n by the background writer" }
    }
}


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
    # Tests change LOCALAPPDATA; keep Zig from rebuilding its CRT for every fake profile.
    $env:ZIG_GLOBAL_CACHE_DIR = Join-Path $root 'build\zig-global-cache'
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

    # H2 owns a separate MinHook copy and object directory.
    $obj = Join-Path $out 'obj\h2'
    $testmods = Join-Path $out 'test-modules'
    New-Item -ItemType Directory -Force -Path $obj, $testmods | Out-Null
    $common = @('cc', '-target', 'x86_64-windows-gnu', '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
                '-I', 'h2/src', '-I', 'third_party/minhook/include')
    # 1. engine-independent logic/log tests
    & $Zig @common h2/tests/scaffold_tests.c h2/src/common/log.c h2/src/common/probe_data.c -lbcrypt -lshell32 `
        -o "$out\h2-coop4-tests.exe"
    if ($LASTEXITCODE) { throw 'scaffold test compilation failed' }
    & "$out\h2-coop4-tests.exe"
    if ($LASTEXITCODE) { throw 'scaffold tests failed' }

    & $Zig @common -DH2_LOG_TEST h2/tests/runtime_safety_tests.c h2/src/h2/m1.c h2/src/h2/observation.c h2/src/h2/m1_stub.S `
        h2/src/common/log.c h2/src/common/probe_data.c @hooks -lbcrypt -lshell32 -o "$out\runtime-safety-tests.exe"
    if ($LASTEXITCODE) { throw 'runtime safety test compilation failed' }
    if ($Halo2ForTest) { & "$out\runtime-safety-tests.exe" $Halo2ForTest '-no-eac' }
    else { & "$out\runtime-safety-tests.exe" '-no-eac' }
    if ($LASTEXITCODE) { throw 'runtime safety tests failed' }

    # Executable fake-image fixtures and stock-byte manifest verification.
    & $Zig @common -DH2_M1_TEST -DH2_LOG_TEST h2/tests/m1_tests.c h2/tests/m1_fixture.S h2/src/h2/m1.c h2/src/h2/observation.c h2/src/h2/m1_stub.S `
        h2/src/common/log.c h2/src/common/probe_data.c @hooks -lbcrypt -lshell32 -o "$out\h2-m1-tests.exe"
    if ($LASTEXITCODE) { throw 'M1 test compilation failed' }
    if ($Halo2ForTest) { $m1Output = & "$out\h2-m1-tests.exe" $Halo2ForTest '-no-eac' 'transaction' }
    else { $m1Output = & "$out\h2-m1-tests.exe" }
    $m1Output | Write-Output
    if ($LASTEXITCODE) { throw 'M1 tests failed' }
    if ($Halo2ForTest) {
        $m1Pid = [regex]::Match(($m1Output -join "`n"), 'M1 diagnostic process ID: (\d+)').Groups[1].Value
        if (-not $m1Pid) { throw 'M1 diagnostic process did not finish' }
        $m1Log = @(Get-ChildItem -LiteralPath "$out\m1-diagnostics" -Filter "m1-*-$m1Pid.jsonl")
        if ($m1Log.Count -ne 1) { throw 'M1 expected exactly one diagnostic log' }
        $m1Events = @(Get-Content -LiteralPath $m1Log[0].FullName | ForEach-Object { $_ | ConvertFrom-Json })
        if (@($m1Events | Where-Object { $_.event -eq 'rollback' -and $_.reason -eq 'transaction' }).Count -ne 23) { throw 'M1 rollback logging coverage' }
        if (-not ($m1Events | Where-Object { $_.event -eq 'rollback' -and $_.reason -eq 'late_eac' -and $_.complete -eq $true })) { throw 'M1 late-EAC restoration' }
        $n4 = @($m1Events | Where-Object { $_.event -eq 'N4_hit' })
        if ($n4.Count -ne 3 -or ($n4.decision -join ',') -ne 'accept,reject,stock') { throw 'M1 per-hit N4 diagnostics' }
        $n1 = @($m1Events | Where-Object { $_.event -eq 'N1_hit' })
        if ($n1.Count -ne 1 -or $n1[0].scope -ne $false -or $n1[0].effective -ne 2) { throw 'M1 per-hit N1 caller refusal' }
        $chains = @($m1Events | Where-Object { $_.event -eq 'hook_frames' })
        if ($chains.Count -ne 4 -or @($chains | Where-Object { $_.minimum_three -ne $true }).Count) { throw 'M1 fewer than 3 call-chain frames' }
        $obs = @($m1Events | Where-Object { $_.event -eq 'obs_hit' })
        if ($obs.Count -ne 18 -or @($obs.id | Sort-Object -Unique).Count -ne 18) { throw 'observation detour JSONL coverage' }
        if (@($m1Events | Where-Object { $_.event -eq 'tick' }).Count -ne 1) { throw 'observation tick rate limit' }
        if (@($m1Events | Where-Object { $_.event -eq 'obs_total' }).Count -ne 18) { throw 'observation exit totals' }
        if ($m1Events | Where-Object { $_.event -eq 'log_dropped' }) { throw 'M1 diagnostics exceeded the log budget' }
        'PASS M1 JSONL diagnostics: every hit, scope/decision, >=3 module/RVA frames, rollback and totals'
    }
    $h2Objs = @()
    foreach ($s in (@('h2/src/h2/h2_coop4.c', 'h2/src/h2/runtime_state.c', 'h2/src/h2/m1.c', 'h2/src/h2/observation.c', 'h2/src/h2/m1_stub.S', 'h2/src/common/log.c', 'h2/src/common/probe_data.c') + $hooks)) {
        $o = Join-Path $obj (([IO.Path]::GetFileName($s) -replace '\.[^.]+$', '') + '.o')
        & $Zig @common -c $s -o $o
        if ($LASTEXITCODE) { throw "C compilation failed: $s" }
        $h2Objs += $o
    }
    $h2Path = Join-Path $out 'h2_coop4.dll'
    # Export only the runtime identity; keep MinHook/CRT symbols private.
    & $Zig cc -target x86_64-windows-gnu -shared @h2Objs h2/src/h2/h2_coop4.def -lbcrypt -lshell32 -o $h2Path
    if ($LASTEXITCODE) { throw 'mod DLL link failed' }
    Clear-PeBuildMetadata $h2Path
    $modExports = Get-NamedExportCount $h2Path
    if ($modExports -ne 1) { throw "h2_coop4.dll should export only H2Coop4_Version, got $modExports" }
    'PASS one H2 runtime export'

    # 4. load the proxy in a non-MCC process (fake engine, fake EAC, real image)
    & $Zig @common -shared h2/tests/fake_halo2.c -o "$testmods\halo2.dll"
    if ($LASTEXITCODE) { throw 'fake halo2 compilation failed' }
    & $Zig @common -shared h2/tests/fake_eac.c -o "$testmods\EasyAntiCheat_x64.dll"
    if ($LASTEXITCODE) { throw 'fake EAC compilation failed' }
    & $Zig @common h2/tests/h2_coop4_load_test.c -municode -o "$out\h2-coop4-load-test.exe"
    if ($LASTEXITCODE) { throw 'load test compilation failed' }

    $fakeHash = (Get-FileHash -LiteralPath "$testmods\halo2.dll" -Algorithm SHA256).Hash.ToLowerInvariant()
    $expectedHalo2 = 'de65b4f4fdbf3f0a5eab7431fe530da17dd815599182dfd6ae9b7e21cf171946'
    $env:LOCALAPPDATA = Join-Path $out 'h2-test-state'
    if (Test-Path -LiteralPath $env:LOCALAPPDATA) { Remove-Item -LiteralPath $env:LOCALAPPDATA -Recurse -Force }
    New-Item -ItemType Directory -Force -Path $env:LOCALAPPDATA | Out-Null

    $cfgDir = Join-Path $env:LOCALAPPDATA 'MccCoopResearch\H2'
    New-Item -ItemType Directory -Force -Path $cfgDir | Out-Null
    $cfgPath = Join-Path $cfgDir 'h2coop4.cfg'
    [IO.File]::WriteAllText($cfgPath, "mode=observe`r`n", [Text.Encoding]::ASCII)

    $testOutput = & "$out\h2-coop4-load-test.exe" $dllPath '--halo2' "$testmods\halo2.dll" '-no-eac'
    if ($LASTEXITCODE) { $testOutput | Write-Output; throw 'load test (fake halo2) failed' }
    $testOutput | Write-Output
    $testPid = [regex]::Match(($testOutput -join "`n"), 'process ID: (\d+)').Groups[1].Value
    $events = Get-TestEvents 'fake halo2' $testPid
    Assert-LogBasics 'fake halo2' $events
    $loaded = @($events | Where-Object { $_.event -eq 'halo2_loaded' })
    if ($loaded.Count -ne 1 -or $loaded[0].verified -ne $false -or $loaded[0].sha256 -ne $fakeHash) {
        throw 'fake halo2: halo2_loaded is missing or did not record the fake hash'
    }
    $refused = @($events | Where-Object { $_.event -eq 'refused' -and $_.reason -eq 'halo2_engine_not_supported' })
    if ($refused.Count -ne 1 -or $refused[0].required -ne $expectedHalo2 -or $refused[0].actual -ne $fakeHash) {
        throw 'fake halo2: expected one halo2_engine_not_supported refusal with required/actual hashes'
    }
    if (-not ($events | Where-Object { $_.event -eq 'halo2_unloaded' -and $_.was_verified -eq $false })) {
        throw 'fake halo2: no halo2_unloaded line'
    }
    if (-not ($events | Where-Object { $_.event -eq 'loader_notify' -and $_.available -eq $true })) {
        throw 'fake halo2: LdrRegisterDllNotification was not available'
    }
    "PASS refusal on unknown halo2 hash, halo2_loaded/halo2_unloaded, exit flush ($($events.Count) lines)"

    $testOutput = & "$out\h2-coop4-load-test.exe" $dllPath '--eac' "$testmods\EasyAntiCheat_x64.dll" '-no-eac'
    if ($LASTEXITCODE) { $testOutput | Write-Output; throw 'load test (EAC) failed' }
    $testOutput | Write-Output
    'PASS EAC-present loader refuses mod load'
    $testOutput = & "$out\h2-coop4-load-test.exe" $dllPath
    if ($LASTEXITCODE) { throw 'missing -no-eac refusal failed' }
    $testOutput | Write-Output
    'PASS missing -no-eac loader refuses mod load'

    if ($Halo2ForTest -and (Test-Path -LiteralPath $Halo2ForTest)) {
        $engineHash = (Get-FileHash -LiteralPath $Halo2ForTest -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($engineHash -eq $expectedHalo2) {
            $testOutput = & "$out\h2-coop4-load-test.exe" $dllPath '--halo2-image' $Halo2ForTest '-no-eac'
            if ($LASTEXITCODE) { $testOutput | Write-Output; throw 'load test (real halo2) failed' }
            $testOutput | Write-Output
            $testPid = [regex]::Match(($testOutput -join "`n"), 'process ID: (\d+)').Groups[1].Value
            $events = Get-TestEvents 'real halo2' $testPid
            Assert-LogBasics 'real halo2' $events
            $loaded = @($events | Where-Object { $_.event -eq 'halo2_loaded' })
            if ($loaded.Count -ne 1 -or $loaded[0].verified -ne $true -or $loaded[0].sha256 -ne $expectedHalo2) {
                throw 'real halo2: expected a verified halo2_loaded with the stock hash'
            }
            if ($events | Where-Object { $_.event -eq 'refused' -and $_.reason -eq 'halo2_engine_not_supported' }) {
                throw 'real halo2: refused the supported stock image'
            }
            if ($events | Where-Object { $_.event -eq 'm1_ready' }) { throw 'unknown executable installed observe hooks' }
            if (-not ($events | Where-Object { $_.event -eq 'refused' -and $_.reason -eq 'runtime_state_or_log_unavailable' })) { throw 'missing observe runtime-state refusal' }
            'PASS observe refuses unsupported executable/XML with zero hooks'
            $cfgDir = Join-Path $env:LOCALAPPDATA 'MccCoopResearch\H2'
            $cfgPath = Join-Path $cfgDir 'h2coop4.cfg'
            [IO.File]::WriteAllText($cfgPath, "mode=coop4`r`n", [Text.Encoding]::ASCII)
            try {
                $testOutput = & "$out\h2-coop4-load-test.exe" $dllPath '--halo2-image' $Halo2ForTest '-no-eac'
                if ($LASTEXITCODE) { throw 'load test (coop4 offline image) failed' }
                $testOutput | Write-Output
                $testPid = [regex]::Match(($testOutput -join "`n"), 'process ID: (\d+)').Groups[1].Value
                $events = Get-TestEvents 'coop4 offline image' $testPid
                Assert-LogBasics 'coop4 offline image' $events
                if ($events | Where-Object { $_.event -eq 'm1_ready' }) { throw 'unsupported executable installed coop4 hooks' }
                if (-not ($events | Where-Object { $_.event -eq 'refused' -and $_.reason -eq 'runtime_state_or_log_unavailable' })) { throw 'missing runtime-state refusal' }
                'PASS coop4 refuses unsupported executable/XML with zero hooks'
            } finally { Remove-Item -LiteralPath $cfgPath -Force }
        } else {
            "NOTE $Halo2ForTest is not the stock halo2.dll (sha256 $engineHash); engine test skipped"
        }
    } else {
        'SKIP real halo2.dll test (pass -Halo2ForTest <path> to run it)'
    }

    [IO.File]::WriteAllText($cfgPath, "mode=off`n", [Text.Encoding]::ASCII)
    & "$out\h2-coop4-load-test.exe" $dllPath '--off' '-no-eac'
    if ($LASTEXITCODE) { throw 'off mode loader test failed' }
    'PASS off mode does not load optional H2 runtime'

    & $Zig @common tests/combined_runtime_tests.c -o "$out\combined-runtime-tests.exe"
    if ($LASTEXITCODE) { throw 'combined policy compilation failed' }
    & "$out\combined-runtime-tests.exe"
    if ($LASTEXITCODE) { throw 'combined policy tests failed' }
    $hash = (Get-FileHash -LiteralPath $dllPath -Algorithm SHA256).Hash.ToLowerInvariant()
    $h2Hash = (Get-FileHash -LiteralPath $h2Path -Algorithm SHA256).Hash.ToLowerInvariant()
    @("$hash  wtsapi32.dll", "$h2Hash  h2_coop4.dll") | Set-Content -LiteralPath (Join-Path $out 'SHA256SUMS.txt') -Encoding ASCII
    [ordered]@{
        name = 'MCC Co-op 4'; version = '0.8.0-beta.1'
        components = [ordered]@{ CE = '0.7.1-beta.1'; H2 = '0.1.0-dev' }
        h2DefaultMode = 'off'
        files = [ordered]@{ 'wtsapi32.dll' = $hash; 'h2_coop4.dll' = $h2Hash }
        zig = $zigVersion
    } | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $out 'build-info.json') -Encoding UTF8
    "BUILD OK 0.8.0-beta.1 wtsapi32.dll sha256 $hash"
    "BUILD OK 0.8.0-beta.1 h2_coop4.dll sha256 $h2Hash"
} finally {
    foreach ($k in $saved.Keys) { Set-Item -Path "Env:$k" -Value $saved[$k] -ErrorAction SilentlyContinue }
    if (-not $saved.ZIG_LOCAL_CACHE_DIR) { Remove-Item Env:ZIG_LOCAL_CACHE_DIR -ErrorAction SilentlyContinue }
    if (-not $saved.ZIG_GLOBAL_CACHE_DIR) { Remove-Item Env:ZIG_GLOBAL_CACHE_DIR -ErrorAction SilentlyContinue }
    Pop-Location
}
