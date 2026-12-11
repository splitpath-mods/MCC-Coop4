# Offline installer tests for MCC Co-op 4 (CE + H2).
#
# Builds fake MCC roots under a temporary work folder. The fake game files are
# synthesised: a minimal PE image with the documented instruction contexts and
# owned bytes, a careerdb.xml with both MaxPlayers attributes, and halo1.dll
# with the 13 CE bytes. Their SHA-256 values are not the real MCC hashes, so the
# test writes a hash manifest and points the installer at it through the
# documented test-only environment hook MCC_COOP4_TEST_MANIFEST. The shipped
# .cmd files never use that hook. No real MCC folder is passed to the
# installer, nothing is launched, and all writes stay under WorkRoot.
#
#   powershell -ExecutionPolicy Bypass -File .\tests\installer\Test-MccInstaller.ps1
#   ... -WorkRoot 'D:\temp\mcc-coop4-tests' -ShowPass
[CmdletBinding()]
param(
    [string]$WorkRoot = '',
    [string]$InstallerPath = '',
    [switch]$ShowPass,
    [switch]$KeepWork
)
$ErrorActionPreference = 'Stop'
$script:repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$script:repoPackage = Join-Path $script:repoRoot 'package'
if (-not $InstallerPath) { $InstallerPath = Join-Path $script:repoPackage 'Install-MccCoop4.ps1' }
if (-not (Test-Path -LiteralPath $InstallerPath)) { throw "Installer not found: $InstallerPath" }
if (-not $WorkRoot) { $WorkRoot = Join-Path ([IO.Path]::GetTempPath()) 'mcc-coop4-installer-tests' }
if (Test-Path -LiteralPath $WorkRoot) { Remove-Item -LiteralPath $WorkRoot -Recurse -Force }
New-Item -ItemType Directory -Force -Path $WorkRoot | Out-Null

$script:pass = 0
$script:fail = 0
function Check([bool]$Condition, [string]$Label) {
    if ($Condition) {
        $script:pass++
        if ($ShowPass) { "  PASS  $Label" }
    } else {
        $script:fail++
        "  FAIL  $Label"
    }
}
function Check-Eq($Actual, $Expected, [string]$Label) {
    Check ($Actual -eq $Expected) "$Label (actual '$Actual', expected '$Expected')"
}
function Section([string]$Name) { "`n=== $Name ===" }
function Get-Sha([byte[]]$Bytes) {
    $s = [Security.Cryptography.SHA256]::Create()
    try { ([BitConverter]::ToString($s.ComputeHash($Bytes))).Replace('-', '').ToLowerInvariant() } finally { $s.Dispose() }
}
function Get-FileSha([string]$Path) { (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant() }

# ---------------------------------------------------------------------------
# Expected production manifest constants (the real MCC 1.3528.0.0 hashes).
# These only describe the shipped manifest; the fake roots use the override.
# ---------------------------------------------------------------------------
$real = [ordered]@{
    stockExe = 'be70d6dcd1a884f10ceb342a7a2dcb35ee0fa43181b66a1d19c3d830e9834691'
    ceExe = 'd1d02adc98e93ec67c6970b7b77b85df927fb0e8a0660aa5dd89d5f885e8c193'
    h2Exe = '0c3e543d04c41704ae8da83d0b27e99418932d6d9382fd7d669cddac8dca3334'
    ceh2Exe = '0ce4209cdc832ebf29e14d17597729b3e40b63fd6cb32d512a1419b63c232ff4'
    stockCareerdb = 'b3735e3af7c6c1117d1e6d1411ade6c77b34485b9ad393135b4b3f622d2a4aca'
    ceCareerdb = 'fed6097fe3f9725d28755df67053277d8c4bada8419a6413dfb1fc2fb8da9ebb'
    h2Careerdb = 'b7bdbcbfd1bbb668362e5576c245dac2752ba49c986d768cc37e69773df67243'
    ceh2Careerdb = 'cedb3f9f0a70543260649bb31f9152d639f8b37b6250b7844468bbbed0cd3421'
    stockHalo1 = '0a12dc561780f449d3f4d0df10bb8d3bc7be7840a5beb2b236f672eb6cd42e6c'
    ceHalo1 = 'f8f41ce272b5fcf1d156aa8b433b68e673689a5630d584fa940b32999d7ac07a'
    stockHalo2 = 'de65b4f4fdbf3f0a5eab7431fe530da17dd815599182dfd6ae9b7e21cf171946'
    legacyCe070 = '46ccf412142b138f162fa47f442bc8f70128d88085bc5a0fa3786c8c533bb2a3'
    h2Dsound = 'e9f9c0bd25485ce90b3efbe8ff68d663ba5bb91d6d7d1beb44e70be69a763efd'
    h2Coop4 = 'bb1220be7af75b0c89e585e8e6b77781a59c0caf3ca1c747bbcd60a307a9baf6'
}

# ---------------------------------------------------------------------------
# Fixture byte layout (the same six exe sites, two XML digits and 13 halo1 bytes
# the installer owns).
# ---------------------------------------------------------------------------
$exeSites = @(
    [pscustomobject]@{ id = 'CE1'; owner = 'CE'; offset = 0x4B1DC2; prefixOffset = 0x4B1DBF; prefix = @(0x83, 0xFD, 0x01); suffix = @(0x1E); stock = 0x76; patched = 0x74 }
    [pscustomobject]@{ id = 'CE2'; owner = 'CE'; offset = 0x4BA417; prefixOffset = 0x4BA413; prefix = @(0x41, 0x83, 0xFF, 0x01); suffix = @(0x1F); stock = 0x76; patched = 0x74 }
    [pscustomobject]@{ id = 'CE3'; owner = 'CE'; offset = 0x512E21; prefixOffset = 0x512E1B; prefix = @(0x89, 0x83, 0x84, 0x25, 0x00, 0x00); suffix = @(0x1A); stock = 0x76; patched = 0x74 }
    [pscustomobject]@{ id = 'B1'; owner = 'H2'; offset = 0x4B1DED; prefixOffset = 0x4B1DE7; prefix = @(0x83, 0x3D, 0x36, 0xEF, 0xB4, 0x03); suffix = @(0x76, 0x23); stock = 0x02; patched = 0x04 }
    [pscustomobject]@{ id = 'B2'; owner = 'H2'; offset = 0x4BA441; prefixOffset = 0x4BA43E; prefix = @(0x41, 0x83, 0xFE); suffix = @(0x76, 0x24); stock = 0x02; patched = 0x04 }
    [pscustomobject]@{ id = 'B3'; owner = 'H2'; offset = 0x512E44; prefixOffset = 0x512E42; prefix = @(0x83, 0xF8); suffix = @(0x76, 0x46); stock = 0x02; patched = 0x04 }
)
$halo1Bytes = @(
    @(0x673D3, 0x02, 0x04), @(0x658C2, 0x02, 0x04),
    @(0x65914, 0x75, 0x90), @(0x65915, 0x7C, 0x90),
    @(0xD13DC6, 0x60, 0xE0), @(0xD13DC7, 0xEA, 0x93), @(0xD13DC8, 0x00, 0x04),
    @(0xD13EB8, 0x30, 0xE0), @(0xD13EB9, 0x75, 0x93), @(0xD13EBA, 0x00, 0x04),
    @(0xD13EF5, 0x30, 0xE0), @(0xD13EF6, 0x75, 0x93), @(0xD13EF7, 0x00, 0x04)
)
$xmlCeDigit = 508
$xmlH2Digit = 15269
$xmlCeAttr = 496
$xmlH2Attr = 15257

function New-FakeExe([string]$Path, [string]$State) {
    $len = 0x520000
    $b = New-Object byte[] $len
    $b[0] = 0x4D; $b[1] = 0x5A
    [Array]::Copy([BitConverter]::GetBytes([int]0x80), 0, $b, 0x3C, 4)
    $pe = 0x80
    [Array]::Copy([BitConverter]::GetBytes([uint32]0x00004550), 0, $b, $pe, 4)
    [Array]::Copy([BitConverter]::GetBytes([uint16]0x8664), 0, $b, $pe + 4, 2)
    [Array]::Copy([BitConverter]::GetBytes([uint16]1), 0, $b, $pe + 6, 2)
    [Array]::Copy([BitConverter]::GetBytes([uint16]0xF0), 0, $b, $pe + 20, 2)
    $table = $pe + 24 + 0xF0
    [Text.Encoding]::ASCII.GetBytes('.text').CopyTo($b, $table)
    [Array]::Copy([BitConverter]::GetBytes([uint32]0x600000), 0, $b, $table + 8, 4)
    [Array]::Copy([BitConverter]::GetBytes([uint32]0x1000), 0, $b, $table + 12, 4)
    [Array]::Copy([BitConverter]::GetBytes([uint32]0x520000), 0, $b, $table + 16, 4)
    [Array]::Copy([BitConverter]::GetBytes([uint32]0x600), 0, $b, $table + 20, 4)
    if ((Get-Sha $b).Length -ne 64) { throw 'internal fake exe error' }
    foreach ($s in $exeSites) {
        for ($i = 0; $i -lt $s.prefix.Count; $i++) { $b[$s.prefixOffset + $i] = [byte]$s.prefix[$i] }
        for ($i = 0; $i -lt $s.suffix.Count; $i++) { $b[$s.offset + 1 + $i] = [byte]$s.suffix[$i] }
        $isCe = ($State -eq 'ce' -or $State -eq 'ceh2')
        $isH2 = ($State -eq 'h2' -or $State -eq 'ceh2')
        if ($s.owner -eq 'CE') { $b[$s.offset] = if ($isCe) { [byte]$s.patched } else { [byte]$s.stock } }
        else { $b[$s.offset] = if ($isH2) { [byte]$s.patched } else { [byte]$s.stock } }
    }
    [IO.File]::WriteAllBytes($Path, $b)
}

function Put-Ascii([byte[]]$Bytes, [int]$Offset, [string]$Text) {
    $t = [Text.Encoding]::ASCII.GetBytes($Text)
    [Array]::Copy($t, 0, $Bytes, $Offset, $t.Length)
}
function New-FakeXml([string]$Path, [string]$State) {
    $len = 16000
    $b = New-Object byte[] $len
    for ($i = 0; $i -lt $len; $i++) { $b[$i] = 0x20 }
    Put-Ascii $b 470 '<Halo1><Campaign '
    Put-Ascii $b $xmlCeAttr 'MaxPlayers="'
    Put-Ascii $b ($xmlCeAttr + 13) '">'
    Put-Ascii $b 15230 '<Halo2><Campaign '
    Put-Ascii $b $xmlH2Attr 'MaxPlayers="'
    Put-Ascii $b ($xmlH2Attr + 13) '">'
    $b[$xmlCeDigit] = if ($State -eq 'ce' -or $State -eq 'ceh2') { 0x34 } else { 0x32 }
    $b[$xmlH2Digit] = if ($State -eq 'h2' -or $State -eq 'ceh2') { 0x34 } else { 0x32 }
    [IO.File]::WriteAllBytes($Path, $b)
}
function New-FakeHalo1([string]$Path, [string]$State) {
    $len = 0xD14000
    $b = New-Object byte[] $len
    foreach ($e in $halo1Bytes) {
        $b[$e[0]] = if ($State -eq 'ce') { [byte]$e[2] } else { [byte]$e[1] }
    }
    [IO.File]::WriteAllBytes($Path, $b)
}
function New-FakeHalo2([string]$Path) {
    $b = New-Object byte[] 8192
    for ($i = 0; $i -lt $b.Length; $i++) { $b[$i] = [byte](($i * 37 + 11) % 256) }
    [IO.File]::WriteAllBytes($Path, $b)
}

# ---------------------------------------------------------------------------
# Sources, fake package, manifest
# ---------------------------------------------------------------------------
$sources = Join-Path $WorkRoot '_sources'
New-Item -ItemType Directory -Force -Path $sources | Out-Null
foreach ($state in 'stock', 'ce', 'h2', 'ceh2') {
    New-FakeExe (Join-Path $sources "exe-$state") $state
    New-FakeXml (Join-Path $sources "xml-$state") $state
}
New-FakeHalo1 (Join-Path $sources 'halo1-stock') 'stock'
New-FakeHalo1 (Join-Path $sources 'halo1-ce') 'ce'
New-FakeHalo2 (Join-Path $sources 'halo2')

$fake = [ordered]@{
    stockExe = Get-FileSha (Join-Path $sources 'exe-stock')
    ceExe = Get-FileSha (Join-Path $sources 'exe-ce')
    h2Exe = Get-FileSha (Join-Path $sources 'exe-h2')
    ceh2Exe = Get-FileSha (Join-Path $sources 'exe-ceh2')
    stockCareerdb = Get-FileSha (Join-Path $sources 'xml-stock')
    ceCareerdb = Get-FileSha (Join-Path $sources 'xml-ce')
    h2Careerdb = Get-FileSha (Join-Path $sources 'xml-h2')
    ceh2Careerdb = Get-FileSha (Join-Path $sources 'xml-ceh2')
    stockHalo1 = Get-FileSha (Join-Path $sources 'halo1-stock')
    ceHalo1 = Get-FileSha (Join-Path $sources 'halo1-ce')
    stockHalo2 = Get-FileSha (Join-Path $sources 'halo2')
}
$manifestPath = Join-Path $WorkRoot 'test-manifest.json'
$fake | ConvertTo-Json | Set-Content -LiteralPath $manifestPath -Encoding UTF8
$env:MCC_COOP4_TEST_MANIFEST = $manifestPath

$pkg = Join-Path $WorkRoot '_package'
New-Item -ItemType Directory -Force -Path $pkg | Out-Null
Copy-Item -LiteralPath $InstallerPath -Destination $pkg
Copy-Item -LiteralPath (Join-Path $script:repoPackage 'Collect-MccCoop4Logs.ps1') -Destination $pkg
[IO.File]::WriteAllText((Join-Path $pkg 'wtsapi32.dll'), 'MCC-COOP4-TEST-FAKE-CURRENT-WTSAPI32-PROXY-DLL')
[IO.File]::WriteAllText((Join-Path $pkg 'h2_coop4.dll'), 'MCC-COOP4-TEST-FAKE-CURRENT-H2-COOP4-DLL')
$wtsSha = Get-FileSha (Join-Path $pkg 'wtsapi32.dll')
$h2Sha = Get-FileSha (Join-Path $pkg 'h2_coop4.dll')
"$wtsSha  wtsapi32.dll`r`n$h2Sha  h2_coop4.dll`r`n" | Set-Content -LiteralPath (Join-Path $pkg 'SHA256SUMS.txt') -Encoding ASCII -NoNewline

$legacy070Text = '{"event":"coop4_start","version":"0.7.0-beta.1","flavor":"test"} MccCoopResearch\CE'
$legacy062Text = '{"event":"coop4_start","version":"0.6.2-kit11","flavor":"test"} MccCoopResearch\CE'
$oldDsoundText = 'H2-COOP4-TEST-FAKE-OLD-DSOUND-LOADER'
$oldH2Text = 'H2-COOP4-TEST-FAKE-OLD-H2-COOP4-DLL'

$savedRunning = $env:MCC_COOP4_TEST_MCC_RUNNING
function Invoke-Installer {
    param(
        [string]$Root,
        [string]$Action,
        [string]$Games = '',
        [int]$Players = 0,
        [string]$Mode = '',
        [string]$StateDir = '',
        [string]$PackageDir = '',
        [switch]$MccRunning
    )
    if (-not $PackageDir) { $PackageDir = $pkg }
    $cliArgs = @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', (Join-Path $PackageDir 'Install-MccCoop4.ps1'), '-Action', $Action)
    if ($Root) { $cliArgs += @('-McCRoot', $Root) }
    if ($Games) { $cliArgs += @('-Games', $Games) }
    if ($Players) { $cliArgs += @('-Players', [string]$Players) }
    if ($Mode) { $cliArgs += @('-Mode', $Mode) }
    if ($StateDir) { $cliArgs += @('-StateDir', $StateDir) }
    if ($MccRunning) { $env:MCC_COOP4_TEST_MCC_RUNNING = '1' }
    else { Remove-Item -Path 'Env:MCC_COOP4_TEST_MCC_RUNNING' -ErrorAction SilentlyContinue }
    $previous = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try { $out = (& powershell @cliArgs 2>&1 | Out-String); $code = $LASTEXITCODE }
    finally { $ErrorActionPreference = $previous }
    if ($null -eq $savedRunning) { Remove-Item -Path 'Env:MCC_COOP4_TEST_MCC_RUNNING' -ErrorAction SilentlyContinue }
    else { $env:MCC_COOP4_TEST_MCC_RUNNING = $savedRunning }
    return [pscustomobject]@{ exit = $code; output = $out }
}
function Get-Status([string]$Root, [string]$StateDir = '') {
    $r = Invoke-Installer -Root $Root -Action 'Status' -StateDir $StateDir
    if ($r.exit -ne 0) { throw "Status failed: $($r.output)" }
    $json = [regex]::Match($r.output, '(?s)\{.*\}').Value
    if (-not $json) { throw "Status printed no JSON: $($r.output)" }
    return ($json | ConvertFrom-Json)
}

function New-Root([string]$Name) {
    $scenario = Join-Path $WorkRoot $Name
    $root = Join-Path $scenario 'steamapps\common\Halo The Master Chief Collection'
    New-Item -ItemType Directory -Force -Path (Join-Path $root 'MCC\Binaries\Win64') | Out-Null
    New-Item -ItemType Directory -Force -Path (Join-Path $root 'Data\careerdb') | Out-Null
    New-Item -ItemType Directory -Force -Path (Join-Path $root 'halo1') | Out-Null
    New-Item -ItemType Directory -Force -Path (Join-Path $root 'halo2') | Out-Null
    $state = Join-Path $scenario '_state'
    return [pscustomobject]@{
        name = $Name; scenario = $scenario; root = $root; state = $state
        exe = Join-Path $root 'MCC\Binaries\Win64\MCC-Win64-Shipping.exe'
        xml = Join-Path $root 'Data\careerdb\careerdb.xml'
        halo1 = Join-Path $root 'halo1\halo1.dll'
        halo2 = Join-Path $root 'halo2\halo2.dll'
        bin = Join-Path $root 'MCC\Binaries\Win64'
        wts = Join-Path $root 'MCC\Binaries\Win64\wtsapi32.dll'
        h2dll = Join-Path $root 'MCC\Binaries\Win64\h2_coop4.dll'
        dsound = Join-Path $root 'MCC\Binaries\Win64\dsound.dll'
        receipt = Join-Path $root 'MCC\Binaries\Win64\coop4-install.json'
        ceReceipt = Join-Path $root 'MCC\Binaries\Win64\ce-coop4-install.json'
        kit11Receipt = Join-Path $root 'MCC\Binaries\Win64\kit11-install.json'
        h2Receipt = Join-Path $root 'MCC\Binaries\Win64\h2-coop4-install.json'
        mode = Join-Path $state 'h2coop4.cfg'
        party = Join-Path $state 'coop4-players.txt'
    }
}
function New-BaseRoot([string]$Name, [string]$ExeState, [string]$XmlState, [string]$Halo1State = 'stock', [switch]$NoHalo2) {
    $r = New-Root $Name
    Copy-Item -LiteralPath (Join-Path $sources "exe-$ExeState") -Destination $r.exe
    Copy-Item -LiteralPath (Join-Path $sources "xml-$XmlState") -Destination $r.xml
    Copy-Item -LiteralPath (Join-Path $sources "halo1-$Halo1State") -Destination $r.halo1
    if (-not $NoHalo2) { Copy-Item -LiteralPath (Join-Path $sources 'halo2') -Destination $r.halo2 }
    return $r
}
function Set-Wts($r, [string]$Kind) {
    switch ($Kind) {
        'current' { Copy-Item -LiteralPath (Join-Path $pkg 'wtsapi32.dll') -Destination $r.wts }
        'legacy070' { [IO.File]::WriteAllText($r.wts, $legacy070Text) }
        'legacy062' { [IO.File]::WriteAllText($r.wts, $legacy062Text) }
        'alpharing' { [IO.File]::WriteAllBytes($r.wts, [Text.Encoding]::Unicode.GetBytes('AlphaRing wtsapi32 proxy for Halo MCC')) }
        'foreign' { [IO.File]::WriteAllText($r.wts, 'some other wtsapi32 proxy') }
        'absent' { if (Test-Path -LiteralPath $r.wts) { Remove-Item -LiteralPath $r.wts -Force } }
    }
}
function Set-H2Dlls($r, [string]$Kind) {
    switch ($Kind) {
        'current' {
            Copy-Item -LiteralPath (Join-Path $pkg 'h2_coop4.dll') -Destination $r.h2dll
            if (Test-Path -LiteralPath $r.dsound) { Remove-Item -LiteralPath $r.dsound -Force }
        }
        'old' {
            [IO.File]::WriteAllText($r.dsound, $oldDsoundText)
            [IO.File]::WriteAllText($r.h2dll, $oldH2Text)
        }
        'oldH2Only' { [IO.File]::WriteAllText($r.h2dll, $oldH2Text) }
        'absent' {
            if (Test-Path -LiteralPath $r.h2dll) { Remove-Item -LiteralPath $r.h2dll -Force }
            if (Test-Path -LiteralPath $r.dsound) { Remove-Item -LiteralPath $r.dsound -Force }
        }
    }
}
function Write-CeReceipt($r) { [ordered]@{ modSha256 = (Get-FileSha $r.wts); installedAtUtc = '2026-12-01T00:00:00Z' } | ConvertTo-Json | Set-Content -LiteralPath $r.ceReceipt -Encoding UTF8 }
function Write-Kit11Receipt($r) { [ordered]@{ modSha256 = (Get-FileSha $r.wts); version = '0.6.2-kit11'; installedAtUtc = '2026-12-01T00:00:00Z' } | ConvertTo-Json | Set-Content -LiteralPath $r.kit11Receipt -Encoding UTF8 }
function Write-H2Receipt($r) {
    $dsSha = if (Test-Path -LiteralPath $r.dsound) { Get-FileSha $r.dsound } else { Get-Sha ([Text.Encoding]::ASCII.GetBytes($oldDsoundText)) }
    $h2ShaOld = if (Test-Path -LiteralPath $r.h2dll) { Get-FileSha $r.h2dll } else { Get-Sha ([Text.Encoding]::ASCII.GetBytes($oldH2Text)) }
    [ordered]@{
        schema = 'h2-coop4-install/1'; installerVersion = '0.1.0-dev'; installedAtUtc = '2026-12-01T00:00:00Z'
        files = [ordered]@{ mods = [ordered]@{
            dsound = [ordered]@{ sha256 = $dsSha }
            h2_coop4 = [ordered]@{ sha256 = $h2ShaOld }
        } }
    } | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $r.h2Receipt -Encoding UTF8
}
function Write-CombinedReceipt($r, [string[]]$Games) {
    $wtsSha = if (Test-Path -LiteralPath $r.wts) { Get-FileSha $r.wts } else { '' }
    $h2dllSha = if (Test-Path -LiteralPath $r.h2dll) { Get-FileSha $r.h2dll } else { '' }
    [ordered]@{
        schema = 'mcc-coop4-install/1'; installerVersion = '0.8.0-beta.1'; installedAtUtc = '2026-12-01T00:00:00Z'
        games = @($Games); version = '0.8.0-beta.1'
        files = [ordered]@{
            mcc = [ordered]@{ beforeSha256 = (Get-FileSha $r.exe); afterSha256 = (Get-FileSha $r.exe) }
            careerdb = [ordered]@{ beforeSha256 = (Get-FileSha $r.xml); afterSha256 = (Get-FileSha $r.xml) }
            halo1 = [ordered]@{ beforeSha256 = (Get-FileSha $r.halo1); afterSha256 = (Get-FileSha $r.halo1) }
            mods = [ordered]@{
                wtsapi32 = [ordered]@{ sha256 = $wtsSha }
                h2_coop4 = [ordered]@{ sha256 = $h2dllSha }
            }
        }
        ce = [ordered]@{ partyPlayers = 4 }; h2 = [ordered]@{ mode = 'observe' }
    } | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $r.receipt -Encoding UTF8
}
function Set-PartyFile($r, [int]$n) {
    New-Item -ItemType Directory -Force -Path $r.state | Out-Null
    [IO.File]::WriteAllText($r.party, [string]$n)
}
function Set-ModeFile($r, [string]$m) {
    New-Item -ItemType Directory -Force -Path $r.state | Out-Null
    [IO.File]::WriteAllText($r.mode, "mode=$m")
}
function Get-TempArtifacts([string]$Path) {
    return @(Get-ChildItem -LiteralPath $Path -Recurse -File -ErrorAction SilentlyContinue |
             Where-Object { $_.Name -like '*.coop4-*' -or $_.Name -like '*.tmp' })
}
function Check-Refusal($Result, [string]$Label) {
    Check ($Result.exit -ne 0) "$Label refused"
    Check ($Result.output -match '(?i)nothing changed') "$Label says nothing changed"
}

# ---------------------------------------------------------------------------
# 0. Manifest and package self-test
# ---------------------------------------------------------------------------
Section 'manifest and package self-test'
Check-Eq (@($exeSites).Count) 6 'six exe byte sites'
Check-Eq (@($exeSites | Where-Object { $_.owner -eq 'CE' }).Count) 3 'three CE exe sites'
Check-Eq (@($exeSites | Where-Object { $_.owner -eq 'H2' }).Count) 3 'three H2 exe sites'
Check-Eq (@($halo1Bytes).Count) 13 'thirteen halo1 bytes'
Check-Eq ((@($exeSites).Count) + (@($halo1Bytes).Count) + 2) 21 'twenty-one owned byte positions'
Check-Eq $fake.stockExe (Get-FileSha (Join-Path $sources 'exe-stock')) 'fake stock exe hash is stable'
Check-Eq $fake.ceh2Exe (Get-FileSha (Join-Path $sources 'exe-ceh2')) 'fake CE+H2 exe hash is stable'
Check ($fake.stockExe -ne $real.stockExe) 'test manifest overrides the real exe hash'
$installerText = [IO.File]::ReadAllText((Join-Path $pkg 'Install-MccCoop4.ps1'))
foreach ($k in $real.Keys) {
    if ($k.StartsWith('legacy') -or $k.StartsWith('h2D') -or $k.StartsWith('h2C')) { continue }
    Check ($installerText -match [regex]::Escape($real[$k])) "installer records literal $k"
}
Check ($installerText -match [regex]::Escape($real.legacyCe070)) 'installer records the public 0.7.0 CE hash'
Check ($installerText -match [regex]::Escape($real.h2Dsound)) 'installer records the H2 dsound hash'
Check ($installerText -match [regex]::Escape($real.h2Coop4)) 'installer records the H2 h2_coop4 hash'
Check ($installerText -notmatch "ReadAllBytes\(.*dsound\.dll") 'installer does not install dsound.dll'
$cmdFiles = @(Get-ChildItem -LiteralPath $script:repoPackage -Recurse -Filter '*.cmd')
Check ($cmdFiles.Count -ge 13) 'expected .cmd set is present'
$badCrlf = @()
foreach ($c in $cmdFiles) {
    $bytes = [IO.File]::ReadAllBytes($c.FullName)
    $lf = 0; $crlf = 0
    for ($i = 0; $i -lt $bytes.Length; $i++) {
        if ($bytes[$i] -eq 10) { $lf++ }
        if ($i + 1 -lt $bytes.Length -and $bytes[$i] -eq 13 -and $bytes[$i + 1] -eq 10) { $crlf++ }
    }
    if ($lf -ne $crlf -or $crlf -eq 0) { $badCrlf += $c.FullName }
    $text = [IO.File]::ReadAllText($c.FullName)
    $pauses = ($text -split "`n" | Where-Object { $_.Trim() -ieq 'pause' }).Count
    if ($pauses -ne 1 -or $text -notmatch 'if errorlevel 1') { $badCrlf += $c.FullName + ' (pause/error check)' }
}
Check-Eq $badCrlf.Count 0 'every .cmd is CRLF with an error check and one pause'
Check (-not (Test-Path -LiteralPath (Join-Path $script:repoPackage 'Install-CeCoop4.ps1'))) 'old CE installer removed'
Check (-not (Test-Path -LiteralPath (Join-Path $script:repoPackage 'Collect-CeCoop4Logs.ps1'))) 'old CE collector removed'
Check ([IO.File]::ReadAllText((Join-Path $script:repoPackage 'Install.cmd')) -match '-Games CE') 'Install.cmd is CE only'
Check ([IO.File]::ReadAllText((Join-Path $script:repoPackage 'Install-Both.cmd')) -match '-Games Both') 'Install-Both.cmd installs both'
Check ([IO.File]::ReadAllText((Join-Path $script:repoPackage 'advanced\Install-H2-Only.cmd')) -match '-Games H2') 'advanced H2-only cmd exists'

# ---------------------------------------------------------------------------
# 1. Stock -> Both -> idempotent -> Uninstall -> stock
# ---------------------------------------------------------------------------
Section 'stock: Status, Install Both, idempotence, Uninstall, second Uninstall'
$r = New-BaseRoot 'detail-stock' 'stock' 'stock'
$s = Get-Status $r.root $r.state
Check-Eq $s.mccFound $true 'status mccFound'
Check-Eq $s.version '0.8.0-beta.1' 'status version'
Check-Eq $s.exeState 'stock' 'status exe stock'
Check-Eq $s.careerdbState 'stock' 'status careerdb stock'
Check-Eq $s.ce.installed $false 'status CE not installed'
Check-Eq $s.ce.ready $false 'status CE not ready'
Check-Eq $s.h2.installed $false 'status H2 not installed'
Check-Eq $s.h2.ready $false 'status H2 not ready'
Check-Eq $s.h2.mode 'off' 'status mode defaults to off'
Check-Eq $s.ready $false 'stock is not ready'
Check ($s.notes.Count -ge 1) 'status has notes'

$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state
Check-Eq $res.exit 0 'install both exit 0'
Check-Eq (Get-FileSha $r.exe) $fake.ceh2Exe 'installed exe is CE+H2'
Check-Eq (Get-FileSha $r.xml) $fake.ceh2Careerdb 'installed careerdb is CE+H2'
Check-Eq (Get-FileSha $r.halo1) $fake.ceHalo1 'installed halo1 is CE'
Check-Eq (Get-FileSha $r.wts) $wtsSha 'wtsapi32.dll installed'
Check-Eq (Get-FileSha $r.h2dll) $h2Sha 'h2_coop4.dll installed'
Check (-not (Test-Path -LiteralPath $r.dsound)) 'no dsound.dll is installed'
Check (Test-Path -LiteralPath $r.receipt) 'combined receipt written'
Check (-not (Test-Path -LiteralPath $r.ceReceipt)) 'no CE receipt written'
Check (-not (Test-Path -LiteralPath $r.h2Receipt)) 'no H2 receipt written'
$receipt = [IO.File]::ReadAllText($r.receipt) | ConvertFrom-Json
Check-Eq ($receipt.games -join ',') 'CE,H2' 'receipt lists CE and H2'
Check-Eq $receipt.files.mcc.afterSha256 $fake.ceh2Exe 'receipt records the combined exe hash'
Check-Eq (([IO.File]::ReadAllText($r.mode)).Trim()) 'mode=observe' 'fresh install writes mode=observe'
Check-Eq (([IO.File]::ReadAllText($r.party)).Trim()) '4' 'fresh install writes party 4'
$s = Get-Status $r.root $r.state
Check-Eq $s.exeState 'ce+h2' 'status exe ce+h2'
Check-Eq $s.careerdbState 'ce+h2' 'status careerdb ce+h2'
Check-Eq $s.ce.installed $true 'status CE installed'
Check-Eq $s.ce.ready $true 'status CE ready'
Check-Eq $s.h2.installed $true 'status H2 installed'
Check-Eq $s.h2.ready $true 'status H2 ready'
Check-Eq $s.ready $true 'both ready'
Check-Eq ($s.installedGames -join ',') 'CE,H2' 'status installedGames'
Check (($s.notes -join ' ') -match 'experimental') 'status says H2 is experimental'
Check (($s.notes -join ' ') -match 'Restart MCC') 'status says restart between games'

$res2 = Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state
Check-Eq $res2.exit 0 'second install exit 0'
Check ($res2.output -match 'No byte or file changes were needed') 'second install reports no changes'
Check-Eq (Get-FileSha $r.exe) $fake.ceh2Exe 'second install leaves exe'
Check-Eq (Get-FileSha $r.xml) $fake.ceh2Careerdb 'second install leaves careerdb'
Check-Eq (Get-FileSha $r.halo1) $fake.ceHalo1 'second install leaves halo1'
Check-Eq (Get-FileSha $r.wts) $wtsSha 'second install leaves wtsapi32.dll'
Check-Eq (Get-FileSha $r.h2dll) $h2Sha 'second install leaves h2_coop4.dll'

$res = Invoke-Installer -Root $r.root -Action 'Uninstall' -Games 'Both' -StateDir $r.state
Check-Eq $res.exit 0 'uninstall both exit 0'
Check-Eq (Get-FileSha $r.exe) $fake.stockExe 'uninstall restores stock exe byte-exact'
Check-Eq (Get-FileSha $r.xml) $fake.stockCareerdb 'uninstall restores stock careerdb byte-exact'
Check-Eq (Get-FileSha $r.halo1) $fake.stockHalo1 'uninstall restores stock halo1 byte-exact'
Check (-not (Test-Path -LiteralPath $r.wts)) 'uninstall removes wtsapi32.dll'
Check (-not (Test-Path -LiteralPath $r.h2dll)) 'uninstall removes h2_coop4.dll'
Check (-not (Test-Path -LiteralPath $r.receipt)) 'uninstall removes the combined receipt'
Check (Test-Path -LiteralPath $r.party) 'uninstall keeps party file'
Check (Test-Path -LiteralPath $r.mode) 'uninstall keeps mode file'
Check-Eq (@(Get-TempArtifacts $r.scenario).Count) 0 'no temp files after install/uninstall'
$res = Invoke-Installer -Root $r.root -Action 'Uninstall' -Games 'Both' -StateDir $r.state
Check-Eq $res.exit 0 'second uninstall exit 0'
Check ($res.output -match '(?i)nothing to uninstall') 'second uninstall reports nothing to do'

# ---------------------------------------------------------------------------
# 2. One-game installs
# ---------------------------------------------------------------------------
Section 'stock -> Install CE -> C -> Uninstall CE -> stock'
$r = New-BaseRoot 'detail-ce' 'stock' 'stock'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'CE' -StateDir $r.state
Check-Eq $res.exit 0 'install CE exit 0'
Check-Eq (Get-FileSha $r.exe) $fake.ceExe 'CE exe exact'
Check-Eq (Get-FileSha $r.xml) $fake.ceCareerdb 'CE careerdb exact'
Check-Eq (Get-FileSha $r.halo1) $fake.ceHalo1 'CE halo1 exact'
Check-Eq (Get-FileSha $r.wts) $wtsSha 'CE wtsapi32 installed'
Check (-not (Test-Path -LiteralPath $r.h2dll)) 'CE install writes no h2_coop4.dll'
Check (-not (Test-Path -LiteralPath $r.mode)) 'CE install writes no H2 mode file'
$rc = [IO.File]::ReadAllText($r.receipt) | ConvertFrom-Json
Check-Eq ($rc.games -join ',') 'CE' 'CE receipt lists CE only'
$res = Invoke-Installer -Root $r.root -Action 'Uninstall' -Games 'CE' -StateDir $r.state
Check-Eq $res.exit 0 'uninstall CE exit 0'
Check-Eq (Get-FileSha $r.exe) $fake.stockExe 'uninstall CE restores exe'
Check-Eq (Get-FileSha $r.xml) $fake.stockCareerdb 'uninstall CE restores careerdb'
Check-Eq (Get-FileSha $r.halo1) $fake.stockHalo1 'uninstall CE restores halo1'
Check (-not (Test-Path -LiteralPath $r.wts)) 'uninstall CE removes wtsapi32.dll'

Section 'stock -> Install H2 -> H -> Uninstall H2 -> stock'
$r = New-BaseRoot 'detail-h2' 'stock' 'stock'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'H2' -StateDir $r.state
Check-Eq $res.exit 0 'install H2 exit 0'
Check-Eq (Get-FileSha $r.exe) $fake.h2Exe 'H2 exe exact'
Check-Eq (Get-FileSha $r.xml) $fake.h2Careerdb 'H2 careerdb exact'
Check-Eq (Get-FileSha $r.halo1) $fake.stockHalo1 'H2 leaves halo1 stock'
Check-Eq (Get-FileSha $r.wts) $wtsSha 'H2 installs wtsapi32 loader'
Check-Eq (Get-FileSha $r.h2dll) $h2Sha 'H2 h2_coop4 installed'
$res = Invoke-Installer -Root $r.root -Action 'Uninstall' -Games 'H2' -StateDir $r.state
Check-Eq $res.exit 0 'uninstall H2 exit 0'
Check-Eq (Get-FileSha $r.exe) $fake.stockExe 'uninstall H2 restores exe'
Check-Eq (Get-FileSha $r.xml) $fake.stockCareerdb 'uninstall H2 restores careerdb'
Check (-not (Test-Path -LiteralPath $r.wts)) 'uninstall H2 removes wtsapi32.dll'
Check (-not (Test-Path -LiteralPath $r.h2dll)) 'uninstall H2 removes h2_coop4.dll'

# ---------------------------------------------------------------------------
# 3. Legacy upgrades
# ---------------------------------------------------------------------------
Section 'CE 0.7.0 receipt -> Install Both -> CE+H2, party preserved'
$r = New-BaseRoot 'detail-c1' 'ce' 'ce' 'ce'
Set-Wts $r 'legacy070'; Write-CeReceipt $r; Set-PartyFile $r 3
$s = Get-Status $r.root $r.state
Check-Eq $s.ce.ready $true 'C1 CE is ready'
Check-Eq $s.h2.installed $false 'C1 H2 absent'
Check ($s.legacy -match '0.7.0') 'status names the 0.7.0 legacy proxy'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state
Check-Eq $res.exit 0 'upgrade 0.7.0 exit 0'
Check-Eq (Get-FileSha $r.exe) $fake.ceh2Exe '0.7.0 upgrade exe CE+H2'
Check-Eq (Get-FileSha $r.wts) $wtsSha '0.7.0 proxy replaced'
Check-Eq (Get-FileSha $r.h2dll) $h2Sha '0.7.0 upgrade adds h2_coop4'
Check (-not (Test-Path -LiteralPath $r.ceReceipt)) 'old CE receipt migrated'
Check (Test-Path -LiteralPath $r.receipt) 'combined receipt written'
Check-Eq (([IO.File]::ReadAllText($r.party)).Trim()) '3' 'party 3 preserved'
Check-Eq (([IO.File]::ReadAllText($r.mode)).Trim()) 'mode=observe' 'upgrade writes observe mode'
Check-Eq (Get-Status $r.root $r.state).ready $true '0.7.0 upgrade is ready'

Section 'CE 0.6.2-kit11 receipt -> Install Both -> CE+H2'
$r = New-BaseRoot 'detail-c0' 'ce' 'ce' 'ce'
Set-Wts $r 'legacy062'; Write-Kit11Receipt $r
$s = Get-Status $r.root $r.state
Check ($s.legacy -match '0.6.2') 'status names the 0.6.2 legacy proxy'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state
Check-Eq $res.exit 0 'upgrade 0.6.2 exit 0'
Check-Eq (Get-FileSha $r.exe) $fake.ceh2Exe '0.6.2 upgrade exe CE+H2'
Check (-not (Test-Path -LiteralPath $r.kit11Receipt)) 'kit11 receipt migrated'
Check-Eq (Get-Status $r.root $r.state).ready $true '0.6.2 upgrade is ready'

Section 'H2 0.1.0-dev (dsound) -> Install Both -> CE+H2, mode preserved'
$r = New-BaseRoot 'detail-h1' 'h2' 'h2' 'stock'
Set-H2Dlls $r 'old'; Write-H2Receipt $r; Set-ModeFile $r 'coop4'
$s = Get-Status $r.root $r.state
Check-Eq $s.h2.ready $true 'H1 H2 is ready through the old dsound loader'
Check-Eq $s.h2.mode 'coop4' 'H1 mode read'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state
Check-Eq $res.exit 0 'H1 -> both exit 0'
Check-Eq (Get-FileSha $r.exe) $fake.ceh2Exe 'H1 upgrade exe CE+H2'
Check-Eq (Get-FileSha $r.wts) $wtsSha 'H1 upgrade installs wtsapi32'
Check-Eq (Get-FileSha $r.h2dll) $h2Sha 'H1 upgrade replaces h2_coop4'
Check (-not (Test-Path -LiteralPath $r.dsound)) 'H1 upgrade removes the old dsound loader'
Check (-not (Test-Path -LiteralPath $r.h2Receipt)) 'old H2 receipt migrated'
Check-Eq (([IO.File]::ReadAllText($r.mode)).Trim()) 'mode=coop4' 'H2 mode coop4 preserved'
Check-Eq (Get-Status $r.root $r.state).ready $true 'H1 upgrade is ready'

# ---------------------------------------------------------------------------
# 4. Per-game uninstall from a combined install
# ---------------------------------------------------------------------------
Section 'B2 -> Uninstall H2 -> CE exact; B2 -> Uninstall CE -> H2 exact'
$r = New-BaseRoot 'detail-b2a' 'stock' 'stock'
[void](Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state)
$res = Invoke-Installer -Root $r.root -Action 'Uninstall' -Games 'H2' -StateDir $r.state
Check-Eq $res.exit 0 'B2 uninstall H2 exit 0'
Check-Eq (Get-FileSha $r.exe) $fake.ceExe 'B2-H2 leaves CE exe exact'
Check-Eq (Get-FileSha $r.xml) $fake.ceCareerdb 'B2-H2 leaves CE careerdb exact'
Check-Eq (Get-FileSha $r.halo1) $fake.ceHalo1 'B2-H2 leaves halo1 CE'
Check-Eq (Get-FileSha $r.wts) $wtsSha 'B2-H2 keeps wtsapi32'
Check (-not (Test-Path -LiteralPath $r.h2dll)) 'B2-H2 removes h2_coop4'
$rr = [IO.File]::ReadAllText($r.receipt) | ConvertFrom-Json
Check-Eq ($rr.games -join ',') 'CE' 'B2-H2 receipt lists CE'
Check-Eq (Get-Status $r.root $r.state).ce.ready $true 'CE still ready after H2 removal'

$r = New-BaseRoot 'detail-b2b' 'stock' 'stock'
[void](Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state)
$beforeH2 = Get-FileSha $r.h2dll
$res = Invoke-Installer -Root $r.root -Action 'Uninstall' -Games 'CE' -StateDir $r.state
Check-Eq $res.exit 0 'B2 uninstall CE exit 0'
Check-Eq (Get-FileSha $r.exe) $fake.h2Exe 'B2-CE leaves H2 exe exact'
Check-Eq (Get-FileSha $r.xml) $fake.h2Careerdb 'B2-CE leaves H2 careerdb exact'
Check-Eq (Get-FileSha $r.halo1) $fake.stockHalo1 'B2-CE restores halo1 stock'
Check-Eq (Get-FileSha $r.h2dll) $beforeH2 'B2-CE leaves h2_coop4 untouched'
Check-Eq (Get-FileSha $r.wts) $wtsSha 'B2-CE keeps wtsapi32 as the H2 loader'
$rr = [IO.File]::ReadAllText($r.receipt) | ConvertFrom-Json
Check-Eq ($rr.games -join ',') 'H2' 'B2-CE receipt lists H2'
Check-Eq (Get-Status $r.root $r.state).h2.ready $true 'H2 still ready after CE removal'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'CE' -StateDir $r.state
Check-Eq $res.exit 0 'reinstall CE over H2 exit 0'
Check-Eq (Get-FileSha $r.exe) $fake.ceh2Exe 'reinstall CE returns CE+H2 exe'
Check-Eq (Get-Status $r.root $r.state).ready $true 'CE+H2 ready again'

# ---------------------------------------------------------------------------
# 5. B1 and partial-state repair
# ---------------------------------------------------------------------------
Section 'B1: CE+H2 bytes with a legacy CE proxy'
$r = New-BaseRoot 'detail-b1' 'ceh2' 'ceh2' 'ce'
Set-Wts $r 'legacy070'; Set-H2Dlls $r 'old'; Write-CeReceipt $r; Write-H2Receipt $r
$s = Get-Status $r.root $r.state
Check-Eq $s.exeState 'ce+h2' 'B1 exe is CE+H2'
Check-Eq $s.ce.ready $false 'B1 CE not ready (legacy proxy)'
Check-Eq $s.h2.ready $true 'B1 H2 ready through dsound'
Check-Eq $s.coexistence 'ce-incompatible' 'B1 reports CE incompatibility'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state
Check-Eq $res.exit 0 'B1 upgrade exit 0'
Check-Eq (Get-FileSha $r.wts) $wtsSha 'B1 proxy upgraded'
Check (-not (Test-Path -LiteralPath $r.dsound)) 'B1 dsound removed'
Check-Eq (Get-Status $r.root $r.state).ce.ready $true 'B1 CE ready after upgrade'
Check-Eq (Get-Status $r.root $r.state).h2.ready $true 'B1 H2 still ready'

Section 'partial CE states: Cp1/Cp2/Cp3 repair'
foreach ($case in @(
    @{ name = 'cp1'; exe = 'ce'; xml = 'ce'; h1 = 'ce'; wts = 'absent'; receipt = 'none' },
    @{ name = 'cp2'; exe = 'stock'; xml = 'stock'; h1 = 'stock'; wts = 'legacy070'; receipt = 'ce' },
    @{ name = 'cp3'; exe = 'ce'; xml = 'ce'; h1 = 'stock'; wts = 'legacy070'; receipt = 'ce' }
)) {
    $r = New-BaseRoot ("detail-" + $case.name) $case.exe $case.xml $case.h1
    Set-Wts $r $case.wts
    if ($case.receipt -eq 'ce') { Write-CeReceipt $r }
    $s = Get-Status $r.root $r.state
    Check-Eq $s.ce.installed $true "$($case.name) CE installed"
    Check-Eq $s.ce.ready $false "$($case.name) CE not ready"
    $res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'CE' -StateDir $r.state
    Check-Eq $res.exit 0 "$($case.name) repair exit 0"
    Check-Eq (Get-FileSha $r.exe) $fake.ceExe "$($case.name) repaired exe"
    Check-Eq (Get-FileSha $r.xml) $fake.ceCareerdb "$($case.name) repaired careerdb"
    Check-Eq (Get-FileSha $r.halo1) $fake.ceHalo1 "$($case.name) repaired halo1"
    Check-Eq (Get-Status $r.root $r.state).ce.ready $true "$($case.name) CE ready after repair"
}

Section 'partial H2 states: Hp1/Hp2/Sp repair with Install Both'
$r = New-BaseRoot 'detail-hp1' 'h2' 'h2' 'stock'
Write-H2Receipt $r
Check-Eq (Get-Status $r.root $r.state).h2.ready $false 'Hp1 H2 not ready (DLLs missing)'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state
Check-Eq $res.exit 0 'Hp1 repair exit 0'
Check-Eq (Get-Status $r.root $r.state).ready $true 'Hp1 ready after repair'

$r = New-BaseRoot 'detail-hp2' 'stock' 'stock'
Set-H2Dlls $r 'old'; Write-H2Receipt $r
Check-Eq (Get-Status $r.root $r.state).h2.ready $false 'Hp2 H2 not ready (bytes stock)'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state
Check-Eq $res.exit 0 'Hp2 repair exit 0'
Check-Eq (Get-FileSha $r.exe) $fake.ceh2Exe 'Hp2 repaired exe'
Check (-not (Test-Path -LiteralPath $r.dsound)) 'Hp2 old dsound removed'
Check-Eq (Get-Status $r.root $r.state).ready $true 'Hp2 ready after repair'

$r = New-BaseRoot 'detail-sp' 'stock' 'stock'
Set-Wts $r 'current'; Set-H2Dlls $r 'current'; Write-CombinedReceipt $r @('CE', 'H2')
Check-Eq (Get-Status $r.root $r.state).ready $false 'Sp not ready (Steam verify state)'
Check (((Get-Status $r.root $r.state).notes -join ' ') -match 'Steam file verification') 'Sp status explains Steam verify'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state
Check-Eq $res.exit 0 'Sp repair exit 0'
Check-Eq (Get-Status $r.root $r.state).ready $true 'Sp ready after repair'
$res = Invoke-Installer -Root $r.root -Action 'Uninstall' -Games 'Both' -StateDir $r.state
Check-Eq $res.exit 0 'Sp uninstall exit 0'
Check-Eq (Get-FileSha $r.exe) $fake.stockExe 'Sp uninstall leaves stock exe'
Check (-not (Test-Path -LiteralPath $r.wts)) 'Sp uninstall removes wtsapi32'
Check (-not (Test-Path -LiteralPath $r.h2dll)) 'Sp uninstall removes h2_coop4'

Section 'Bp1/Bp2 repair with Install Both'
$r = New-BaseRoot 'detail-bp1' 'ceh2' 'ceh2' 'stock'
Set-Wts $r 'current'; Set-H2Dlls $r 'current'; Write-CombinedReceipt $r @('CE', 'H2')
$s = Get-Status $r.root $r.state
Check-Eq $s.ce.ready $false 'Bp1 CE not ready (halo1 stock)'
Check-Eq $s.h2.ready $true 'Bp1 H2 ready'
$res = Invoke-Installer -Root $r.root -Action 'Uninstall' -Games 'H2' -StateDir $r.state
Check ($res.exit -ne 0) 'Bp1 uninstall H2 refuses to expose partial CE'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state
Check-Eq $res.exit 0 'Bp1 repair exit 0'
Check-Eq (Get-Status $r.root $r.state).ready $true 'Bp1 ready after repair'

$r = New-BaseRoot 'detail-bp2' 'ceh2' 'ce' 'ce'
Set-Wts $r 'current'; Set-H2Dlls $r 'current'; Write-CombinedReceipt $r @('CE', 'H2')
$s = Get-Status $r.root $r.state
Check-Eq $s.ce.ready $true 'Bp2 CE ready'
Check-Eq $s.h2.ready $false 'Bp2 H2 not ready (pair mismatch)'
$res = Invoke-Installer -Root $r.root -Action 'Uninstall' -Games 'CE' -StateDir $r.state
Check ($res.exit -ne 0) 'Bp2 uninstall CE refuses pair mismatch'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state
Check-Eq $res.exit 0 'Bp2 repair exit 0'
Check-Eq (Get-FileSha $r.xml) $fake.ceh2Careerdb 'Bp2 careerdb repaired'
Check-Eq (Get-Status $r.root $r.state).ready $true 'Bp2 ready after repair'

# ---------------------------------------------------------------------------
# 6. Refusals: mixed/unknown bytes, unknown XML, bad engines
# ---------------------------------------------------------------------------
Section 'mixed and unknown exe bytes refuse without writing'
$r = New-BaseRoot 'detail-mixed-h2' 'stock' 'stock'
$b = [IO.File]::ReadAllBytes($r.exe); $b[0x4B1DED] = 0x04; [IO.File]::WriteAllBytes($r.exe, $b)
$before = Get-FileSha $r.exe
Check-Eq (Get-Status $r.root $r.state).exeState 'mixed' 'mixed H2 byte reported'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state
Check-Refusal $res 'mixed H2 install'
Check-Eq (Get-FileSha $r.exe) $before 'mixed H2 exe unchanged'
Check (-not (Test-Path -LiteralPath $r.wts)) 'mixed refusal wrote no wtsapi32'

$r = New-BaseRoot 'detail-mixed-ce' 'stock' 'stock'
$b = [IO.File]::ReadAllBytes($r.exe); $b[0x4B1DC2] = 0x74; [IO.File]::WriteAllBytes($r.exe, $b)
Check-Eq (Get-Status $r.root $r.state).exeState 'mixed' 'mixed CE byte reported'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'CE' -StateDir $r.state
Check-Refusal $res 'mixed CE install'

$unknownSites = 0
foreach ($site in $exeSites) {
    $r = New-BaseRoot ("detail-unknown-" + $site.id) 'stock' 'stock'
    $v = [byte]0x7F
    if ($site.stock -eq 0x7F -or $site.patched -eq 0x7F) { $v = [byte]0x00 }
    $b = [IO.File]::ReadAllBytes($r.exe); $b[$site.offset] = $v; [IO.File]::WriteAllBytes($r.exe, $b)
    $before = Get-FileSha $r.exe
    if ((Get-Status $r.root $r.state).exeState -eq 'unknown') { $unknownSites++ }
    $res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state
    if ($res.exit -ne 0 -and $res.output -match '(?i)nothing changed') { $unknownSites++ }
    if ((Get-FileSha $r.exe) -eq $before) { $unknownSites++ }
}
Check-Eq $unknownSites 18 'all six unknown exe sites: status, refusal, unchanged'

$r = New-BaseRoot 'detail-unknown-exe' 'stock' 'stock'
$b = [IO.File]::ReadAllBytes($r.exe); $b[0x1000] = 0xAA; [IO.File]::WriteAllBytes($r.exe, $b)
Check-Eq (Get-Status $r.root $r.state).exeState 'unknown' 'unknown exe byte reported'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state
Check-Refusal $res 'unknown exe install'

$r = New-BaseRoot 'detail-corrupt-pe' 'stock' 'stock'
$b = [IO.File]::ReadAllBytes($r.exe); $b[0] = 0x00; [IO.File]::WriteAllBytes($r.exe, $b)
Check-Eq (Get-Status $r.root $r.state).exeState 'unknown' 'corrupt PE reported unknown'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state
Check-Refusal $res 'corrupt PE install'

Section 'careerdb refusals'
$r = New-BaseRoot 'detail-xml-extra' 'stock' 'stock'
$b = [IO.File]::ReadAllBytes($r.xml); $b[100] = 0x00; [IO.File]::WriteAllBytes($r.xml, $b)
Check-Eq (Get-Status $r.root $r.state).careerdbState 'unknown' 'extra careerdb edit reported unknown'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state
Check-Refusal $res 'extra careerdb edit install'

$r = New-BaseRoot 'detail-xml-duplicate' 'stock' 'stock'
$b = [IO.File]::ReadAllBytes($r.xml); Put-Ascii $b 1000 'MaxPlayers="'; [IO.File]::WriteAllBytes($r.xml, $b)
Check-Eq (Get-Status $r.root $r.state).careerdbState 'unknown' 'duplicate MaxPlayers reported unknown'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state
Check-Refusal $res 'duplicate MaxPlayers install'

$r = New-BaseRoot 'detail-xml-bad-digit' 'stock' 'stock'
$b = [IO.File]::ReadAllBytes($r.xml); $b[508] = 0x33; [IO.File]::WriteAllBytes($r.xml, $b)
Check-Eq (Get-Status $r.root $r.state).careerdbState 'unknown' 'bad MaxPlayers digit reported unknown'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'CE' -StateDir $r.state
Check-Refusal $res 'bad MaxPlayers digit install'

Section 'halo1 / halo2 refusals'
$r = New-BaseRoot 'detail-halo1-bad' 'stock' 'stock'
$b = [IO.File]::ReadAllBytes($r.halo1); $b[1000] = 0xAA; [IO.File]::WriteAllBytes($r.halo1, $b)
Check-Eq (Get-Status $r.root $r.state).halo1State 'unknown' 'unknown halo1 reported'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'CE' -StateDir $r.state
Check-Refusal $res 'unknown halo1 CE install'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'H2' -StateDir $r.state
Check-Eq $res.exit 0 'H2-only install works with unknown halo1'

$r = New-BaseRoot 'detail-halo1-partial' 'stock' 'stock'
$b = [IO.File]::ReadAllBytes($r.halo1); $b[0x673D3] = 0x04; [IO.File]::WriteAllBytes($r.halo1, $b)
Check-Eq (Get-Status $r.root $r.state).halo1State 'unknown' 'partial halo1 reported unknown'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'CE' -StateDir $r.state
Check-Refusal $res 'partial halo1 CE install'

$r = New-BaseRoot 'detail-no-halo1' 'stock' 'stock' -NoHalo2
Remove-Item -LiteralPath $r.halo1 -Force
Check-Eq (Get-Status $r.root $r.state).halo1State 'missing' 'missing halo1 reported'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'CE' -StateDir $r.state
Check-Refusal $res 'missing halo1 CE install'

$r = New-BaseRoot 'detail-no-halo2' 'stock' 'stock' -NoHalo2
Check-Eq (Get-Status $r.root $r.state).halo2State 'missing' 'missing halo2 reported'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state
Check-Refusal $res 'missing halo2 both install'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'H2' -StateDir $r.state
Check-Refusal $res 'missing halo2 H2 install'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'CE' -StateDir $r.state
Check-Eq $res.exit 0 'CE-only install works without Halo 2'

$r = New-BaseRoot 'detail-no-xml' 'stock' 'stock'
Remove-Item -LiteralPath $r.xml -Force
Check-Eq (Get-Status $r.root $r.state).careerdbState 'missing' 'missing careerdb reported'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state
Check-Refusal $res 'missing careerdb install'

# ---------------------------------------------------------------------------
# 7. Foreign modules and unknown builds
# ---------------------------------------------------------------------------
Section 'AlphaRing / foreign wtsapi32 / foreign h2_coop4 / foreign dsound'
$r = New-BaseRoot 'detail-alpharing' 'stock' 'stock'
Set-Wts $r 'alpharing'
$before = Get-FileSha $r.wts
Check-Eq (Get-Status $r.root $r.state).coexistence 'alpharing' 'AlphaRing detected'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'CE' -StateDir $r.state
Check-Refusal $res 'AlphaRing install'
Check-Eq (Get-FileSha $r.wts) $before 'AlphaRing wtsapi32 untouched'
$res = Invoke-Installer -Root $r.root -Action 'Uninstall' -Games 'Both' -StateDir $r.state
Check-Eq $res.exit 0 'AlphaRing uninstall exits 0'
Check-Eq (Get-FileSha $r.wts) $before 'AlphaRing wtsapi32 still untouched'

$r = New-BaseRoot 'detail-foreign-wts' 'stock' 'stock'
Set-Wts $r 'foreign'
$before = Get-FileSha $r.wts
Check-Eq (Get-Status $r.root $r.state).wtsapi32.state 'foreign' 'foreign WTS detected'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state
Check-Refusal $res 'foreign WTS install'
Check-Eq (Get-FileSha $r.wts) $before 'foreign WTS untouched'

$r = New-BaseRoot 'detail-foreign-h2' 'stock' 'stock'
[IO.File]::WriteAllText($r.h2dll, 'some other h2_coop4.dll')
$before = Get-FileSha $r.h2dll
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state
Check-Refusal $res 'foreign h2_coop4 install'
Check-Eq (Get-FileSha $r.h2dll) $before 'foreign h2_coop4 untouched'

$r = New-BaseRoot 'detail-foreign-dsound' 'stock' 'stock'
[IO.File]::WriteAllText($r.dsound, 'DSOAL - some other audio proxy')
$before = Get-FileSha $r.dsound
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'CE' -StateDir $r.state
Check-Eq $res.exit 0 'foreign dsound does not block CE install'
Check-Eq (Get-FileSha $r.dsound) $before 'foreign dsound left untouched'

$r = New-BaseRoot 'detail-xu' 'stock' 'stock'
$b = [IO.File]::ReadAllBytes($r.exe); $b[0x1000] = 0xAA; [IO.File]::WriteAllBytes($r.exe, $b)
$before = Get-FileSha $r.exe
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state
Check-Refusal $res 'unknown MCC build install'
$res = Invoke-Installer -Root $r.root -Action 'Uninstall' -Games 'Both' -StateDir $r.state
Check-Eq $res.exit 0 'unknown MCC build best-effort uninstall exits 0'
Check-Eq (Get-FileSha $r.exe) $before 'unknown MCC build exe untouched'

# ---------------------------------------------------------------------------
# 8. Failure injection and rollback
# ---------------------------------------------------------------------------
Section 'receipt path blocked: full byte-exact rollback'
$r = New-BaseRoot 'detail-rollback' 'stock' 'stock'
New-Item -ItemType Directory -Force -Path $r.receipt | Out-Null
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state
Check ($res.exit -ne 0) 'install fails when the receipt path is a directory'
Check ($res.output -match '(?i)roll(ing|ed) back') 'failure reports the rollback'
Check-Eq (Get-FileSha $r.exe) $fake.stockExe 'rollback restores stock exe'
Check-Eq (Get-FileSha $r.xml) $fake.stockCareerdb 'rollback restores stock careerdb'
Check-Eq (Get-FileSha $r.halo1) $fake.stockHalo1 'rollback restores stock halo1'
Check (-not (Test-Path -LiteralPath $r.wts)) 'rollback removed wtsapi32.dll'
Check (-not (Test-Path -LiteralPath $r.h2dll)) 'rollback removed h2_coop4.dll'
Check ((Get-Item -LiteralPath $r.receipt).PSIsContainer) 'receipt placeholder directory untouched'
Check-Eq (@(Get-TempArtifacts $r.scenario).Count) 0 'rollback leaves no temp files'

Section 'CE-only install rollback also restores halo1 and the proxy'
$r = New-BaseRoot 'detail-rollback-ce' 'stock' 'stock'
New-Item -ItemType Directory -Force -Path $r.receipt | Out-Null
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'CE' -StateDir $r.state
Check ($res.exit -ne 0) 'CE install fails on blocked receipt'
Check-Eq (Get-FileSha $r.exe) $fake.stockExe 'CE rollback exe'
Check-Eq (Get-FileSha $r.xml) $fake.stockCareerdb 'CE rollback careerdb'
Check-Eq (Get-FileSha $r.halo1) $fake.stockHalo1 'CE rollback halo1'
Check (-not (Test-Path -LiteralPath $r.wts)) 'CE rollback wtsapi32 absent'

Section 'MCC running refusal'
$r = New-BaseRoot 'detail-running' 'stock' 'stock'
$res = Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state -MccRunning
Check-Refusal $res 'MCC running install'
Check-Eq (Get-FileSha $r.exe) $fake.stockExe 'MCC running leaves exe'
Check (-not (Test-Path -LiteralPath $r.wts)) 'MCC running writes no proxy'
$res = Invoke-Installer -Root $r.root -Action 'Uninstall' -Games 'Both' -StateDir $r.state -MccRunning
Check ($res.exit -ne 0) 'MCC running uninstall refused'

# ---------------------------------------------------------------------------
# 9. Status with no MCC and non-Steam layout
# ---------------------------------------------------------------------------
Section 'no MCC / non-Steam layout'
$missing = Join-Path $WorkRoot 'not-a-real-mcc'
$res = Invoke-Installer -Root $missing -Action 'Status'
Check-Eq $res.exit 0 'Status with a non-existent root exits 0'
Check ($res.output -match '"mccFound":\s*false') 'Status says mccFound false'
$odd = Join-Path $WorkRoot 'not-steam\game'
New-Item -ItemType Directory -Force -Path (Join-Path $odd 'MCC\Binaries\Win64') | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $odd 'Data\careerdb') | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $odd 'halo1') | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $odd 'halo2') | Out-Null
Copy-Item (Join-Path $sources 'exe-stock') (Join-Path $odd 'MCC\Binaries\Win64\MCC-Win64-Shipping.exe')
Copy-Item (Join-Path $sources 'xml-stock') (Join-Path $odd 'Data\careerdb\careerdb.xml')
Copy-Item (Join-Path $sources 'halo1-stock') (Join-Path $odd 'halo1\halo1.dll')
Copy-Item (Join-Path $sources 'halo2') (Join-Path $odd 'halo2\halo2.dll')
$before = Get-FileSha (Join-Path $odd 'MCC\Binaries\Win64\MCC-Win64-Shipping.exe')
$res = Invoke-Installer -Root $odd -Action 'Install' -Games 'CE'
Check ($res.exit -ne 0) 'non-Steam layout refused'
Check ($res.output -match 'Steam') 'non-Steam refusal mentions Steam'
Check-Eq (Get-FileSha (Join-Path $odd 'MCC\Binaries\Win64\MCC-Win64-Shipping.exe')) $before 'non-Steam files unchanged'

# ---------------------------------------------------------------------------
# 10. SetPlayers / SetH2Mode
# ---------------------------------------------------------------------------
Section 'SetPlayers and SetH2Mode'
$r = New-BaseRoot 'detail-settings' 'stock' 'stock'
foreach ($n in 2, 3, 4) {
    $res = Invoke-Installer -Root $r.root -Action 'SetPlayers' -Players $n -StateDir $r.state
    Check-Eq $res.exit 0 "SetPlayers $n exit 0"
    Check-Eq ([IO.File]::ReadAllText($r.party)) ([string]$n) "SetPlayers $n wrote exact value"
}
foreach ($m in 'off', 'observe', 'coop4') {
    $res = Invoke-Installer -Root $r.root -Action 'SetH2Mode' -Mode $m -StateDir $r.state
    Check-Eq $res.exit 0 "SetH2Mode $m exit 0"
    Check-Eq ([IO.File]::ReadAllText($r.mode)) ("mode=" + $m) "SetH2Mode $m wrote exact value"
}
Check-Eq (Get-Status $r.root $r.state).h2.mode 'coop4' 'status reports coop4'

# Values preserved across an upgrade.
$r = New-BaseRoot 'detail-settings-upgrade' 'ce' 'ce' 'ce'
Set-Wts $r 'legacy070'; Write-CeReceipt $r; Set-PartyFile $r 3; Set-ModeFile $r 'coop4'
[void](Invoke-Installer -Root $r.root -Action 'Install' -Games 'Both' -StateDir $r.state)
Check-Eq ([IO.File]::ReadAllText($r.party)) '3' 'party preserved across upgrade'
Check-Eq ([IO.File]::ReadAllText($r.mode)) 'mode=coop4' 'mode preserved across upgrade'

# ---------------------------------------------------------------------------
# 11. Single log collector
# ---------------------------------------------------------------------------
Section 'log collector: both games, redaction, one game missing'
$collector = Join-Path $pkg 'Collect-MccCoop4Logs.ps1'
$ceLogs = Join-Path $WorkRoot '_logs-ce'
$h2Logs = Join-Path $WorkRoot '_logs-h2'
$outDir = Join-Path $WorkRoot '_collect-out'
New-Item -ItemType Directory -Force -Path $ceLogs, $h2Logs, $outDir | Out-Null
$user = $env:USERNAME; $computer = $env:COMPUTERNAME
$ceLog = Join-Path $ceLogs 'coop4-20261210-120000Z-100.jsonl'
@(
    '{"log_seq":1,"log_ms":1,"event":"coop4_start","version":"0.7.1-beta.1"}',
    ('{"log_seq":2,"log_ms":2,"event":"system_info","user":"' + $user + '","pc":"' + $computer + '"}'),
    '{"log_seq":3,"log_ms":3,"event":"canary","hash":"abc"}',
    '{"log_seq":4,"log_ms":4,"event":"process_exit"}'
) | Set-Content -LiteralPath $ceLog -Encoding UTF8
$h2Log = Join-Path $h2Logs 'h2coop4-20261210-120000Z-200.jsonl'
@(
    '{"log_seq":1,"log_ms":1,"event":"h2coop4_start","version":"0.1.0-dev"}',
    ('{"log_seq":2,"log_ms":2,"event":"system_info","user":"' + $user + '","pc":"' + $computer + '"}'),
    '{"log_seq":3,"log_ms":3,"event":"halo2_loaded","verified":true}',
    '{"log_seq":4,"log_ms":4,"event":"process_exit"}'
) | Set-Content -LiteralPath $h2Log -Encoding UTF8
$statusRoot = (New-BaseRoot 'detail-collector' 'stock' 'stock').root
$collectArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $collector, '-CeLogDir', $ceLogs, '-H2LogDir', $h2Logs,
          '-OutDir', $outDir, '-McCRoot', $statusRoot)
$prev = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
try { $outText = (& powershell @collectArgs 2>&1 | Out-String); $code = $LASTEXITCODE } finally { $ErrorActionPreference = $prev }
Check-Eq $code 0 'collector exit 0'
$zip = @(Get-ChildItem -LiteralPath $outDir -Filter 'MCC-Coop4-logs-*.zip' | Sort-Object LastWriteTime -Descending | Select-Object -First 1)
Check ($zip.Count -eq 1) 'collector created one zip'
if ($zip.Count -eq 1) {
    $expand = Join-Path $WorkRoot '_collect-expanded'
    Expand-Archive -LiteralPath $zip[0].FullName -DestinationPath $expand -Force
    $summaryPath = Join-Path $expand 'summary.txt'
    Check (Test-Path -LiteralPath $summaryPath) 'zip contains summary.txt'
    $summaryText = if (Test-Path -LiteralPath $summaryPath) { [IO.File]::ReadAllText($summaryPath) } else { '' }
    Check ($summaryText -match 'MCC Co-op 4 log bundle') 'summary has the bundle title'
    Check ($summaryText -match 'CE:') 'summary includes CE status'
    Check ($summaryText -match 'H2:') 'summary includes H2 status'
    Check ($summaryText -match 'Install status') 'summary includes install status'
    Check ($summaryText -notmatch [regex]::Escape($user)) 'summary redacts user name'
    Check ($summaryText -notmatch [regex]::Escape($computer)) 'summary redacts computer name'
    $packedCe = Join-Path $expand (Split-Path -Leaf $ceLog)
    $packedH2 = Join-Path $expand (Split-Path -Leaf $h2Log)
    Check (Test-Path -LiteralPath $packedCe) 'zip contains the CE log'
    Check (Test-Path -LiteralPath $packedH2) 'zip contains the H2 log'
    if (Test-Path -LiteralPath $packedCe) {
        $t = [IO.File]::ReadAllText($packedCe)
        Check ($t -notmatch [regex]::Escape($user)) 'CE log redacts user name'
        Check ($t -match '<redacted>') 'CE log has the redaction marker'
    }
    if (Test-Path -LiteralPath $packedH2) {
        $t = [IO.File]::ReadAllText($packedH2)
        Check ($t -notmatch [regex]::Escape($computer)) 'H2 log redacts computer name'
    }
}
$outDir2 = Join-Path $WorkRoot '_collect-out-one'
New-Item -ItemType Directory -Force -Path $outDir2 | Out-Null
$collectArgs2 = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $collector, '-CeLogDir', (Join-Path $WorkRoot '_no-ce-logs'),
           '-H2LogDir', $h2Logs, '-OutDir', $outDir2, '-McCRoot', $statusRoot)
$ErrorActionPreference = 'Continue'
try { $outText2 = (& powershell @collectArgs2 2>&1 | Out-String); $code2 = $LASTEXITCODE } finally { $ErrorActionPreference = $prev }
Check-Eq $code2 0 'collector with one game missing exits 0'
$zip2 = @(Get-ChildItem -LiteralPath $outDir2 -Filter 'MCC-Coop4-logs-*.zip')
Check ($zip2.Count -eq 1) 'collector with one game missing still creates a zip'
if ($zip2.Count -eq 1) {
    $expand2 = Join-Path $WorkRoot '_collect-expanded-one'
    Expand-Archive -LiteralPath $zip2[0].FullName -DestinationPath $expand2 -Force
    $summary2 = [IO.File]::ReadAllText((Join-Path $expand2 'summary.txt'))
    Check ($summary2 -match 'CE logs: none') 'summary says CE logs are missing'
}
$collectArgs3 = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $collector, '-CeLogDir', (Join-Path $WorkRoot '_no-ce-logs'),
           '-H2LogDir', (Join-Path $WorkRoot '_no-h2-logs'), '-OutDir', $outDir2)
$ErrorActionPreference = 'Continue'
try { $null = (& powershell @collectArgs3 2>&1 | Out-String); $code3 = $LASTEXITCODE } finally { $ErrorActionPreference = $prev }
Check ($code3 -ne 0) 'collector refuses when there are no logs at all'

# ---------------------------------------------------------------------------
# 12. Scenario matrix: every starting state x Status/Install/Uninstall
# ---------------------------------------------------------------------------
Section 'scenario matrix'
$states = @(
    [pscustomobject]@{ name = 'S0'; exe = 'stock'; xml = 'stock'; h1 = 'stock'; ceInstalled = $false; ceReady = $false; h2Installed = $false; h2Ready = $false; ready = $false
        installCe = 'ok'; installH2 = 'ok'; installBoth = 'ok'; unCe = 'noop'; unH2 = 'noop'; unBoth = 'noop' }
    [pscustomobject]@{ name = 'C1'; exe = 'ce'; xml = 'ce'; h1 = 'ce'; ceInstalled = $true; ceReady = $true; h2Installed = $false; h2Ready = $false; ready = $true
        installCe = 'ok'; installH2 = 'ref'; installBoth = 'ok'; unCe = 'ok'; unH2 = 'noop'; unBoth = 'ok' }
    [pscustomobject]@{ name = 'C0'; exe = 'ce'; xml = 'ce'; h1 = 'ce'; ceInstalled = $true; ceReady = $true; h2Installed = $false; h2Ready = $false; ready = $true
        installCe = 'ok'; installH2 = 'ref'; installBoth = 'ok'; unCe = 'ok'; unH2 = 'noop'; unBoth = 'ok' }
    [pscustomobject]@{ name = 'Cp1'; exe = 'ce'; xml = 'ce'; h1 = 'ce'; ceInstalled = $true; ceReady = $false; h2Installed = $false; h2Ready = $false; ready = $false
        installCe = 'ok'; installH2 = 'ref'; installBoth = 'ok'; unCe = 'ok'; unH2 = 'noop'; unBoth = 'ok' }
    [pscustomobject]@{ name = 'Cp2'; exe = 'stock'; xml = 'stock'; h1 = 'stock'; ceInstalled = $true; ceReady = $false; h2Installed = $false; h2Ready = $false; ready = $false
        installCe = 'ok'; installH2 = 'ref'; installBoth = 'ok'; unCe = 'ok'; unH2 = 'noop'; unBoth = 'ok' }
    [pscustomobject]@{ name = 'Cp3'; exe = 'ce'; xml = 'ce'; h1 = 'stock'; ceInstalled = $true; ceReady = $false; h2Installed = $false; h2Ready = $false; ready = $false
        installCe = 'ok'; installH2 = 'ref'; installBoth = 'ok'; unCe = 'ok'; unH2 = 'noop'; unBoth = 'ok' }
    [pscustomobject]@{ name = 'H1'; exe = 'h2'; xml = 'h2'; h1 = 'stock'; ceInstalled = $false; ceReady = $false; h2Installed = $true; h2Ready = $true; ready = $true
        installCe = 'ok'; installH2 = 'noop'; installBoth = 'ok'; unCe = 'noop'; unH2 = 'ok'; unBoth = 'ok' }
    [pscustomobject]@{ name = 'Hp1'; exe = 'h2'; xml = 'h2'; h1 = 'stock'; ceInstalled = $false; ceReady = $false; h2Installed = $true; h2Ready = $false; ready = $false
        installCe = 'ref'; installH2 = 'ok'; installBoth = 'ok'; unCe = 'noop'; unH2 = 'ok'; unBoth = 'ok' }
    [pscustomobject]@{ name = 'Hp2'; exe = 'stock'; xml = 'stock'; h1 = 'stock'; ceInstalled = $false; ceReady = $false; h2Installed = $true; h2Ready = $false; ready = $false
        installCe = 'ref'; installH2 = 'ok'; installBoth = 'ok'; unCe = 'noop'; unH2 = 'ok'; unBoth = 'ok' }
    [pscustomobject]@{ name = 'Sp'; exe = 'stock'; xml = 'stock'; h1 = 'stock'; ceInstalled = $true; ceReady = $false; h2Installed = $true; h2Ready = $false; ready = $false
        installCe = 'ref'; installH2 = 'ref'; installBoth = 'ok'; unCe = 'ref'; unH2 = 'ref'; unBoth = 'ok' }
    [pscustomobject]@{ name = 'B1'; exe = 'ce+h2'; xml = 'ce+h2'; h1 = 'ce'; ceInstalled = $true; ceReady = $false; h2Installed = $true; h2Ready = $true; ready = $false
        installCe = 'ok'; installH2 = 'noop'; installBoth = 'ok'; unCe = 'ok'; unH2 = 'ok'; unBoth = 'ok' }
    [pscustomobject]@{ name = 'B2'; exe = 'ce+h2'; xml = 'ce+h2'; h1 = 'ce'; ceInstalled = $true; ceReady = $true; h2Installed = $true; h2Ready = $true; ready = $true
        installCe = 'noop'; installH2 = 'noop'; installBoth = 'noop'; unCe = 'ok'; unH2 = 'ok'; unBoth = 'ok' }
    [pscustomobject]@{ name = 'Bp1'; exe = 'ce+h2'; xml = 'ce+h2'; h1 = 'stock'; ceInstalled = $true; ceReady = $false; h2Installed = $true; h2Ready = $true; ready = $false
        installCe = 'ok'; installH2 = 'noop'; installBoth = 'ok'; unCe = 'ok'; unH2 = 'ref'; unBoth = 'ok' }
    [pscustomobject]@{ name = 'Bp2'; exe = 'ce+h2'; xml = 'ce'; h1 = 'ce'; ceInstalled = $true; ceReady = $true; h2Installed = $true; h2Ready = $false; ready = $false
        installCe = 'ref'; installH2 = 'ref'; installBoth = 'ok'; unCe = 'ref'; unH2 = 'ref'; unBoth = 'ok' }
    [pscustomobject]@{ name = 'AL'; exe = 'stock'; xml = 'stock'; h1 = 'stock'; ceInstalled = $false; ceReady = $false; h2Installed = $false; h2Ready = $false; ready = $false
        installCe = 'ref'; installH2 = 'ref'; installBoth = 'ref'; unCe = 'ok'; unH2 = 'ok'; unBoth = 'ok' }
    [pscustomobject]@{ name = 'FW'; exe = 'stock'; xml = 'stock'; h1 = 'stock'; ceInstalled = $false; ceReady = $false; h2Installed = $false; h2Ready = $false; ready = $false
        installCe = 'ref'; installH2 = 'ref'; installBoth = 'ref'; unCe = 'ok'; unH2 = 'ok'; unBoth = 'ok' }
    [pscustomobject]@{ name = 'XU'; exe = 'unknown'; xml = 'stock'; h1 = 'stock'; ceInstalled = $false; ceReady = $false; h2Installed = $false; h2Ready = $false; ready = $false
        installCe = 'ref'; installH2 = 'ref'; installBoth = 'ref'; unCe = 'ok'; unH2 = 'ok'; unBoth = 'ok' }
    [pscustomobject]@{ name = 'MI'; exe = 'stock'; xml = 'stock'; h1 = 'stock'; ceInstalled = $false; ceReady = $false; h2Installed = $false; h2Ready = $false; ready = $false
        installCe = 'ref'; installH2 = 'ref'; installBoth = 'ref'; unCe = 'ok'; unH2 = 'ok'; unBoth = 'ok' }
)
function New-MatrixState([string]$Name) {
    switch ($Name) {
        'C1' {
            $r = New-BaseRoot ('matrix-state-' + $Name) 'ce' 'ce' 'ce'; Set-Wts $r 'legacy070'; Write-CeReceipt $r; return $r
        }
        'C0' {
            $r = New-BaseRoot ('matrix-state-' + $Name) 'ce' 'ce' 'ce'; Set-Wts $r 'legacy062'; Write-Kit11Receipt $r; return $r
        }
        'Cp1' { return (New-BaseRoot ('matrix-state-' + $Name) 'ce' 'ce' 'ce') }
        'Cp2' {
            $r = New-BaseRoot ('matrix-state-' + $Name) 'stock' 'stock' 'stock'; Set-Wts $r 'legacy070'; Write-CeReceipt $r; return $r
        }
        'Cp3' {
            $r = New-BaseRoot ('matrix-state-' + $Name) 'ce' 'ce' 'stock'; Set-Wts $r 'legacy070'; Write-CeReceipt $r; return $r
        }
        'H1' {
            $r = New-BaseRoot ('matrix-state-' + $Name) 'h2' 'h2' 'stock'; Set-H2Dlls $r 'old'; Write-H2Receipt $r; Set-ModeFile $r 'coop4'; return $r
        }
        'Hp1' {
            $r = New-BaseRoot ('matrix-state-' + $Name) 'h2' 'h2' 'stock'; Write-H2Receipt $r; return $r
        }
        'Hp2' {
            $r = New-BaseRoot ('matrix-state-' + $Name) 'stock' 'stock' 'stock'; Set-H2Dlls $r 'old'; Write-H2Receipt $r; return $r
        }
        'Sp' {
            $r = New-BaseRoot ('matrix-state-' + $Name) 'stock' 'stock' 'stock'; Set-Wts $r 'current'; Set-H2Dlls $r 'current'; Write-CombinedReceipt $r @('CE', 'H2'); return $r
        }
        'B1' {
            $r = New-BaseRoot ('matrix-state-' + $Name) 'ceh2' 'ceh2' 'ce'; Set-Wts $r 'legacy070'; Set-H2Dlls $r 'old'; Write-CeReceipt $r; Write-H2Receipt $r; return $r
        }
        'B2' {
            $r = New-BaseRoot ('matrix-state-' + $Name) 'ceh2' 'ceh2' 'ce'; Set-Wts $r 'current'; Set-H2Dlls $r 'current'; Write-CombinedReceipt $r @('CE', 'H2'); return $r
        }
        'Bp1' {
            $r = New-BaseRoot ('matrix-state-' + $Name) 'ceh2' 'ceh2' 'stock'; Set-Wts $r 'current'; Set-H2Dlls $r 'current'; Write-CombinedReceipt $r @('CE', 'H2'); return $r
        }
        'Bp2' {
            $r = New-BaseRoot ('matrix-state-' + $Name) 'ceh2' 'ce' 'ce'; Set-Wts $r 'current'; Set-H2Dlls $r 'current'; Write-CombinedReceipt $r @('CE', 'H2'); return $r
        }
        'AL' {
            $r = New-BaseRoot ('matrix-state-' + $Name) 'stock' 'stock' 'stock'; Set-Wts $r 'alpharing'; return $r
        }
        'FW' {
            $r = New-BaseRoot ('matrix-state-' + $Name) 'stock' 'stock' 'stock'; Set-Wts $r 'foreign'; return $r
        }
        'XU' {
            $r = New-BaseRoot ('matrix-state-' + $Name) 'stock' 'stock' 'stock'
            $b = [IO.File]::ReadAllBytes($r.exe); $b[0x1000] = 0xAA; [IO.File]::WriteAllBytes($r.exe, $b); return $r
        }
        'MI' {
            $r = New-BaseRoot ('matrix-state-' + $Name) 'stock' 'stock' 'stock'; Remove-Item -LiteralPath $r.xml -Force; return $r
        }
        default { return (New-BaseRoot ('matrix-state-' + $Name) 'stock' 'stock' 'stock') }
    }
}
$actionList = @(
    [pscustomobject]@{ key = 'installCe'; action = 'Install'; games = 'CE' },
    [pscustomobject]@{ key = 'installH2'; action = 'Install'; games = 'H2' },
    [pscustomobject]@{ key = 'installBoth'; action = 'Install'; games = 'Both' },
    [pscustomobject]@{ key = 'unCe'; action = 'Uninstall'; games = 'CE' },
    [pscustomobject]@{ key = 'unH2'; action = 'Uninstall'; games = 'H2' },
    [pscustomobject]@{ key = 'unBoth'; action = 'Uninstall'; games = 'Both' }
)
foreach ($st in $states) {
    $tpl = New-MatrixState $st.name
    $template = $tpl.root
    $s = Get-Status $template $tpl.state
    Check-Eq $s.exeState $st.exe "$($st.name) status exe"
    Check-Eq $s.ce.installed $st.ceInstalled "$($st.name) status CE installed"
    Check-Eq $s.ce.ready $st.ceReady "$($st.name) status CE ready"
    Check-Eq $s.h2.installed $st.h2Installed "$($st.name) status H2 installed"
    Check-Eq $s.h2.ready $st.h2Ready "$($st.name) status H2 ready"
    Check-Eq $s.ready $st.ready "$($st.name) status ready"
    Check-Eq $s.mccFound $true "$($st.name) status mccFound"
    foreach ($a in $actionList) {
        $runName = "matrix-run-$($st.name)-$($a.key)"
        $runScenario = Join-Path $WorkRoot $runName
        $common = Join-Path $runScenario 'steamapps\common'
        New-Item -ItemType Directory -Force -Path $common | Out-Null
        $runRoot = Join-Path $common 'Halo The Master Chief Collection'
        Copy-Item -LiteralPath $template -Destination $runRoot -Recurse -Force
        $stateDir = Join-Path $runScenario '_state'
        $res = Invoke-Installer -Root $runRoot -Action $a.action -Games $a.games -StateDir $stateDir
        $expected = [string]$st.($a.key)
        if ($expected -eq 'ref') {
            Check ($res.exit -ne 0) "$($st.name) $($a.key) refused"
            Check ($res.output -match '(?i)nothing changed') "$($st.name) $($a.key) nothing changed"
        } else {
            Check-Eq $res.exit 0 "$($st.name) $($a.key) exit 0"
            if ($expected -eq 'noop') {
                Check ($res.output -match '(?i)(no byte|nothing to uninstall)') "$($st.name) $($a.key) reports no-op"
            }
        }
        Check-Eq (@(Get-TempArtifacts $runScenario).Count) 0 "$($st.name) $($a.key) no temp files"
    }
}

# ---------------------------------------------------------------------------
# 13. Sources untouched
# ---------------------------------------------------------------------------
Section 'source fixtures and package unchanged'
Check-Eq (Get-FileSha (Join-Path $sources 'exe-stock')) $fake.stockExe 'source stock exe untouched'
Check-Eq (Get-FileSha (Join-Path $sources 'exe-ceh2')) $fake.ceh2Exe 'source CE+H2 exe untouched'
Check-Eq (Get-FileSha (Join-Path $sources 'halo1-ce')) $fake.ceHalo1 'source CE halo1 untouched'
Check-Eq (Get-FileSha (Join-Path $pkg 'Install-MccCoop4.ps1')) (Get-FileSha $InstallerPath) 'package installer untouched'

Remove-Item -Path 'Env:MCC_COOP4_TEST_MANIFEST' -ErrorAction SilentlyContinue
if ($null -ne $savedRunning) { $env:MCC_COOP4_TEST_MCC_RUNNING = $savedRunning }

"`nRESULT: PASS $script:pass  FAIL $script:fail"
if (-not $KeepWork -and -not $script:fail) {
    Remove-Item -LiteralPath $WorkRoot -Recurse -Force -ErrorAction SilentlyContinue
} else {
    "Work folder kept: $WorkRoot"
}
if ($script:fail -ne 0) { exit 1 }
