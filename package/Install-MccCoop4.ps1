# MCC Co-op 4 installer: Halo CE and Halo 2 campaign co-op for Steam MCC 1.3528.0.0.
#
#   Status       (default) read-only report: which state every owned file is in
#   Install      patch the bytes of the selected game(s) and add the mod DLLs
#   Uninstall    undo the selected game's bytes and remove its mod files
#   SetPlayers   set the CE party size (2, 3 or 4). Every PC must use the same number.
#   SetH2Mode    write Halo 2's profile (off, observe or coop4)
#
#   powershell -ExecutionPolicy Bypass -File .\Install-MccCoop4.ps1 -Action Install
#   powershell -ExecutionPolicy Bypass -File .\Install-MccCoop4.ps1 -Action Install -Games Both
#   powershell -ExecutionPolicy Bypass -File .\Install-MccCoop4.ps1 -Action Uninstall -Games H2
#   powershell -ExecutionPolicy Bypass -File .\Install-MccCoop4.ps1 -Action Status
#   powershell -ExecutionPolicy Bypass -File .\Install-MccCoop4.ps1 -Action SetPlayers -Players 3
#   powershell -ExecutionPolicy Bypass -File .\Install-MccCoop4.ps1 -Action SetH2Mode -Mode observe
#   ... -McCRoot 'D:\SteamLibrary\steamapps\common\Halo The Master Chief Collection'
#
# Nothing from MCC is shipped with this mod: the installer edits the copies of
# MCC-Win64-Shipping.exe, careerdb.xml, halo1.dll and the mod DLLs already on
# your PC, and checks every file's SHA-256 before and after. Every byte change is
# reversible, Steam's "Verify integrity of game files" also restores the stock
# files, and a failed transaction is rolled back byte-exactly.
#
# A receipt (coop4-install.json) records the installed games and file hashes. It
# is used to recognise upgrades and to remove only this mod's files.
#
# ---------------------------------------------------------------------------
# TEST-ONLY HOOKS (never set by the shipped .cmd files, never documented to users)
#
# The offline test suite builds fake MCC roots whose file hashes are not the
# real MCC hashes. To let it exercise the same code path, the installer reads
# two environment variables:
#
#   MCC_COOP4_TEST_MANIFEST=<path>  JSON that overrides the literal state hashes
#                                   (stock/CE/H2/CE+H2 exe and careerdb, stock/CE
#                                   halo1, stock halo2). A warning is printed
#                                   when this is active.
#   MCC_COOP4_TEST_MCC_RUNNING=1    makes the "is MCC running?" check fail, so
#                                   the refusal path can be tested without
#                                   launching a game.
#
# Neither is a supported user feature. Normal runs never set them.
# ---------------------------------------------------------------------------
[CmdletBinding()]
param(
    [ValidateSet('Status', 'Install', 'Uninstall', 'SetPlayers', 'SetH2Mode')] [string]$Action = 'Status',
    [ValidateSet('', 'CE', 'H2', 'Both')] [string]$Games = '',
    [ValidateSet(0, 2, 3, 4)] [int]$Players = 0,
    [ValidateSet('', 'off', 'observe', 'coop4')] [string]$Mode = '',
    [string]$McCRoot = '',
    # Test/portable override for the per-user CE/H2 state folder.
    [string]$StateDir = ''
)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$packageVersion = '0.8.2-beta.1'
$ceVersion = '0.7.3-beta.1'
$h2Version = '0.1.0-dev'

# ---------------------------------------------------------------------------
# The supported MCC build and the exact bytes this package owns.
#
# MCC-Win64-Shipping.exe, Steam MCC 1.3528.0.0. File offsets inside .text are
# RVA - 0xA00; the installer re-checks that mapping through the PE section
# table before it writes anything.
#
#   CE-owned:  0x4B1DC2, 0x4BA417, 0x512E21  0x76/0x74 (jbe -> je)
#   H2-owned:  0x4B1DED, 0x4BA441, 0x512E44  0x02/0x04 (roster cap 2 -> 4)
#
# Data\careerdb\careerdb.xml:
#   byte 508    Halo1 Campaign MaxPlayers '2'/'4'   (CE-owned)
#   byte 15269  Halo2 Campaign MaxPlayers '2'/'4'   (H2-owned)
#
# halo1\halo1.dll: 13 CE-owned bytes, never touched by H2.
# halo2\halo2.dll: read-only; H2 needs the stock image and never patches it.
# ---------------------------------------------------------------------------
$stockExeSha256 = 'be70d6dcd1a884f10ceb342a7a2dcb35ee0fa43181b66a1d19c3d830e9834691'
$ceExeSha256 = 'd1d02adc98e93ec67c6970b7b77b85df927fb0e8a0660aa5dd89d5f885e8c193'
$h2ExeSha256 = '0c3e543d04c41704ae8da83d0b27e99418932d6d9382fd7d669cddac8dca3334'
$ceh2ExeSha256 = '0ce4209cdc832ebf29e14d17597729b3e40b63fd6cb32d512a1419b63c232ff4'
$stockXmlSha256 = 'b3735e3af7c6c1117d1e6d1411ade6c77b34485b9ad393135b4b3f622d2a4aca'
$ceXmlSha256 = 'fed6097fe3f9725d28755df67053277d8c4bada8419a6413dfb1fc2fb8da9ebb'
$h2XmlSha256 = 'b7bdbcbfd1bbb668362e5576c245dac2752ba49c986d768cc37e69773df67243'
$ceh2XmlSha256 = 'cedb3f9f0a70543260649bb31f9152d639f8b37b6250b7844468bbbed0cd3421'
$stockHalo1Sha256 = '0a12dc561780f449d3f4d0df10bb8d3bc7be7840a5beb2b236f672eb6cd42e6c'
$ceHalo1Sha256 = 'f8f41ce272b5fcf1d156aa8b433b68e673689a5630d584fa940b32999d7ac07a'
$stockHalo2Sha256 = 'de65b4f4fdbf3f0a5eab7431fe530da17dd815599182dfd6ae9b7e21cf171946'

$mccExeRel = 'MCC\Binaries\Win64\MCC-Win64-Shipping.exe'
$careerdbRel = 'Data\careerdb\careerdb.xml'
$halo1Rel = 'halo1\halo1.dll'
$halo2Rel = 'halo2\halo2.dll'
$binRel = 'MCC\Binaries\Win64'

# Editable bytes with their instruction context. prefix/suffix are immutable on
# every supported build and catch a wrong game version before any write.
$exeSites = @(
    [pscustomobject]@{ id = 'CE1'; owner = 'CE'; offset = 0x4B1DC2; rva = 0x4B27C2; stock = 0x76; patched = 0x74
        prefixOffset = 0x4B1DBF; prefix = @(0x83, 0xFD, 0x01); suffix = @(0x1E) }
    [pscustomobject]@{ id = 'CE2'; owner = 'CE'; offset = 0x4BA417; rva = 0x4BAE17; stock = 0x76; patched = 0x74
        prefixOffset = 0x4BA413; prefix = @(0x41, 0x83, 0xFF, 0x01); suffix = @(0x1F) }
    [pscustomobject]@{ id = 'CE3'; owner = 'CE'; offset = 0x512E21; rva = 0x513821; stock = 0x76; patched = 0x74
        prefixOffset = 0x512E1B; prefix = @(0x89, 0x83, 0x84, 0x25, 0x00, 0x00); suffix = @(0x1A) }
    [pscustomobject]@{ id = 'B1'; owner = 'H2'; offset = 0x4B1DED; rva = 0x4B27ED; stock = 0x02; patched = 0x04
        prefixOffset = 0x4B1DE7; prefix = @(0x83, 0x3D, 0x36, 0xEF, 0xB4, 0x03); suffix = @(0x76, 0x23) }
    [pscustomobject]@{ id = 'B2'; owner = 'H2'; offset = 0x4BA441; rva = 0x4BAE41; stock = 0x02; patched = 0x04
        prefixOffset = 0x4BA43E; prefix = @(0x41, 0x83, 0xFE); suffix = @(0x76, 0x24) }
    [pscustomobject]@{ id = 'B3'; owner = 'H2'; offset = 0x512E44; rva = 0x513844; stock = 0x02; patched = 0x04
        prefixOffset = 0x512E42; prefix = @(0x83, 0xF8); suffix = @(0x76, 0x46) }
)
$xmlCeDigit = 508
$xmlH2Digit = 15269
$xmlCeAttr = 496
$xmlH2Attr = 15257

# halo1.dll CE-owned bytes: offset, stock, patched.
$halo1Bytes = @(
    @(0x673D3, 0x02, 0x04),
    @(0x658C2, 0x02, 0x04),
    @(0x65914, 0x75, 0x90),
    @(0x65915, 0x7C, 0x90),
    @(0xD13DC6, 0x60, 0xE0),
    @(0xD13DC7, 0xEA, 0x93),
    @(0xD13DC8, 0x00, 0x04),
    @(0xD13EB8, 0x30, 0xE0),
    @(0xD13EB9, 0x75, 0x93),
    @(0xD13EBA, 0x00, 0x04),
    @(0xD13EF5, 0x30, 0xE0),
    @(0xD13EF6, 0x75, 0x93),
    @(0xD13EF7, 0x00, 0x04)
)

# Earlier CE Co-op 4 proxies: safe to replace on Install, recognise on Status
# and Uninstall. Includes the 0.7.0-beta.1 public build, the 0.6.2-kit11 build
# and the old private builds from the previous installer.
$knownCeProxyHashes = @(
    '95350832daf8441d1c0ac70e482feb7fde05b9863fdf02606ef36db20c24a23b',
    'd53b6876c13c401b1dbe55f69caded58ba1f49d1629185d7450470c77225caa0',
    '46ccf412142b138f162fa47f442bc8f70128d88085bc5a0fa3786c8c533bb2a3',
    '688cc8e1b2414982baee2906f9f57757f1684540abab97d84b050dd1efe17672',
    '614f404a9ae13f3e011cd6d6f08ecd20224938003e8ccc2df664fc503e376cfd',
    'ff5471f3346ab17774dd06d9ccb9e8f40d8918492cd37c572324d0d65bb84582',
    'a3cd8b6a4ed67f6dbdc0303e65be5bdf5adc75175556727cde406f222fa1bcef',
    '6611004fb469191ee9703f7cedb770d1e9cece0aeef6d5f1be9eddc4044850d2',
    '40eb32cdc10f66284d3c6dee56197bdca90c1227744a08478b8b44ff01837156',
    'cd81660640ec4caa74b4a1b507510fe7a31a0391c3cda31fefa682d053d1e92a',
    '8ce594a9c2556f2c2dbe2b6720912fccda755ed08aae725c76db01097023b1d0',
    '4e940ede61b50b9cd0496c0968fc144b4ce5233c1db94cc6b826c8564f783cb9',
    'af02288223f6447fc782d12cbe5e48c5cb1ddc56f5800635b9004695ca5be7bd',
    '649de36171d54f58bdc0993b76f1beed3bf32311d249b9c0590fa9403a936236',
    'bbfe31dd5b0011648feab5cca876c596ccccc445689d0d348091df0600260e55',
    'b2fe3e20986753dde9300277d86938b735854a31969d1d2f390e611d69ad5fd2',
    '642959bf8d0ffe739405bf791e5a4ed31516cd530b97a1b638c5397d954c2441',
    'e68e50b4a496e22bdba719e0fd55906a71fa42c43519e506ec3cc376b95befba'
)
$knownCeProxyVersions = @{
    'd53b6876c13c401b1dbe55f69caded58ba1f49d1629185d7450470c77225caa0' = '0.7.1-beta.1'
    '95350832daf8441d1c0ac70e482feb7fde05b9863fdf02606ef36db20c24a23b' = '0.7.2-beta.1'
    '46ccf412142b138f162fa47f442bc8f70128d88085bc5a0fa3786c8c533bb2a3' = '0.7.0-beta.1'
    '4e940ede61b50b9cd0496c0968fc144b4ce5233c1db94cc6b826c8564f783cb9' = '0.6.2-kit11'
    'bbfe31dd5b0011648feab5cca876c596ccccc445689d0d348091df0600260e55' = '0.6.1-kit11'
    'b2fe3e20986753dde9300277d86938b735854a31969d1d2f390e611d69ad5fd2' = '0.6.1-kit11-dev'
    '642959bf8d0ffe739405bf791e5a4ed31516cd530b97a1b638c5397d954c2441' = '0.6.1-kit11-transport'
    'e68e50b4a496e22bdba719e0fd55906a71fa42c43519e506ec3cc376b95befba' = '0.6.1-incident'
}
# Older H2 Co-op 4 builds: the package no longer ships dsound.dll, but an
# identified 0.1.0-dev dsound/h2_coop4 pair is replaced/removed, never left as
# a second loader.
$knownDsoundHashes = @(
    'e9f9c0bd25485ce90b3efbe8ff68d663ba5bb91d6d7d1beb44e70be69a763efd',
    'cbfac598e502073bcc1970fcd59c4781d917299e94070ced25f25fd7a29cf05b'
)
$knownH2Coop4Hashes = @(
    'bb1220be7af75b0c89e585e8e6b77781a59c0caf3ca1c747bbcd60a307a9baf6',
    '0dab75c81c78fd97c983fdbddc655e0d9b54a9b63631727434885e77964f4bd1'
)

$ceStatePath = if ($StateDir) { $StateDir } else { Join-Path $env:LOCALAPPDATA 'MccCoopResearch\CE' }
$h2StatePath = if ($StateDir) { $StateDir } else { Join-Path $env:LOCALAPPDATA 'MccCoopResearch\H2' }
$partyFile = Join-Path $ceStatePath 'coop4-players.txt'
$modeFile = Join-Path $h2StatePath 'h2coop4.cfg'
$script:journal = New-Object System.Collections.ArrayList

# ---------------------------------------------------------------------------
# Test-only hash override. See the header comment.
# ---------------------------------------------------------------------------
$script:testManifestActive = $false
$script:testManifestPath = $env:MCC_COOP4_TEST_MANIFEST
if ($script:testManifestPath) {
    if (-not (Test-Path -LiteralPath $script:testManifestPath)) {
        throw "MCC_COOP4_TEST_MANIFEST points at a missing file: $script:testManifestPath"
    }
    try { $tm = [IO.File]::ReadAllText($script:testManifestPath) | ConvertFrom-Json } catch {
        throw "MCC_COOP4_TEST_MANIFEST is not valid JSON: $($_.Exception.Message)"
    }
    $map = @{
        stockExeSha256 = 'stockExe'; ceExeSha256 = 'ceExe'; h2ExeSha256 = 'h2Exe'; ceh2ExeSha256 = 'ceh2Exe'
        stockXmlSha256 = 'stockCareerdb'; ceXmlSha256 = 'ceCareerdb'; h2XmlSha256 = 'h2Careerdb'; ceh2XmlSha256 = 'ceh2Careerdb'
        stockHalo1Sha256 = 'stockHalo1'; ceHalo1Sha256 = 'ceHalo1'; stockHalo2Sha256 = 'stockHalo2'
    }
    foreach ($name in $map.Keys) {
        $p = $tm.PSObject.Properties[$map[$name]]
        if ($p -and $p.Value) { Set-Variable -Name $name -Value ([string]$p.Value).ToLowerInvariant() -Scope Script }
    }
    $script:testManifestActive = $true
    Write-Warning 'TEST MANIFEST OVERRIDE ACTIVE: literal hashes came from MCC_COOP4_TEST_MANIFEST.'
}

# ---------------------------------------------------------------------------
# Small helpers
# ---------------------------------------------------------------------------
function Get-BytesSha256([byte[]]$Bytes) {
    $s = [Security.Cryptography.SHA256]::Create()
    try { ([BitConverter]::ToString($s.ComputeHash($Bytes))).Replace('-', '').ToLowerInvariant() } finally { $s.Dispose() }
}
function Get-FileSha256([string]$Path) { (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant() }
function Get-Hex([byte[]]$Bytes) { ($Bytes | ForEach-Object { $_.ToString('X2') }) -join ' ' }
function Get-Nested($Object, [string]$Path) {
    $cur = $Object
    foreach ($part in $Path.Split('.')) {
        if ($null -eq $cur) { return $null }
        if ($cur -is [System.Collections.IDictionary]) {
            if (-not $cur.Contains($part)) { return $null }
            $cur = $cur[$part]
        } else {
            $p = $cur.PSObject.Properties[$part]
            if (-not $p) { return $null }
            $cur = $p.Value
        }
    }
    return $cur
}

function Read-PeSections([byte[]]$Bytes) {
    if ($Bytes.Length -lt 0x40 -or $Bytes[0] -ne 0x4D -or $Bytes[1] -ne 0x5A) { throw 'not a PE file' }
    $pe = [BitConverter]::ToInt32($Bytes, 0x3C)
    if ($pe -lt 0 -or $pe + 24 -gt $Bytes.Length) { throw 'bad PE header' }
    if ([BitConverter]::ToUInt32($Bytes, $pe) -ne 0x00004550) { throw 'not a PE file' }
    $count = [BitConverter]::ToUInt16($Bytes, $pe + 6)
    $optSize = [BitConverter]::ToUInt16($Bytes, $pe + 20)
    $table = $pe + 24 + $optSize
    if ($table + 40 * $count -gt $Bytes.Length) { throw 'bad PE section table' }
    $sections = @()
    for ($i = 0; $i -lt $count; $i++) {
        $s = $table + 40 * $i
        $name = [Text.Encoding]::ASCII.GetString($Bytes, $s, 8).TrimEnd([char]0)
        $sections += [pscustomobject]@{
            name = $name
            virtualSize = [BitConverter]::ToUInt32($Bytes, $s + 8)
            virtualAddress = [BitConverter]::ToUInt32($Bytes, $s + 12)
            rawSize = [BitConverter]::ToUInt32($Bytes, $s + 16)
            rawPointer = [BitConverter]::ToUInt32($Bytes, $s + 20)
        }
    }
    return $sections
}
function Get-FileOffsetForRva($Sections, [uint32]$Rva) {
    foreach ($s in $Sections) {
        if ($Rva -ge $s.virtualAddress -and $Rva -lt ($s.virtualAddress + $s.virtualSize)) {
            return [int]($Rva - $s.virtualAddress + $s.rawPointer)
        }
    }
    return -1
}
function Test-ByteSlice([byte[]]$Bytes, [int]$Offset, [int[]]$Expected) {
    if ($Offset -lt 0 -or $Offset + $Expected.Count -gt $Bytes.Length) { return $false }
    for ($i = 0; $i -lt $Expected.Count; $i++) {
        if ($Bytes[$Offset + $i] -ne [byte]$Expected[$i]) { return $false }
    }
    return $true
}
function Get-VectorState([int[]]$Values, [int]$Stock, [int]$Patched) {
    $allStock = $true
    $allPatched = $true
    foreach ($v in $Values) {
        if ($v -ne $Stock) { $allStock = $false }
        if ($v -ne $Patched) { $allPatched = $false }
    }
    if ($allStock) { return 'stock' }
    if ($allPatched) { return 'patched' }
    return 'mixed'
}
function Get-CombinedState([string]$Ce, [string]$H2) {
    if ($Ce -eq 'mixed' -or $H2 -eq 'mixed') { return 'mixed' }
    if ($Ce -eq 'stock' -and $H2 -eq 'stock') { return 'stock' }
    if ($Ce -eq 'patched' -and $H2 -eq 'stock') { return 'ce' }
    if ($Ce -eq 'stock' -and $H2 -eq 'patched') { return 'h2' }
    return 'ce+h2'
}
function Get-CombinedSha([string]$State) {
    switch ($State) {
        'stock' { return $stockExeSha256 }
        'ce' { return $ceExeSha256 }
        'h2' { return $h2ExeSha256 }
        'ce+h2' { return $ceh2ExeSha256 }
    }
    return ''
}
function Get-CombinedXmlSha([string]$State) {
    switch ($State) {
        'stock' { return $stockXmlSha256 }
        'ce' { return $ceXmlSha256 }
        'h2' { return $h2XmlSha256 }
        'ce+h2' { return $ceh2XmlSha256 }
    }
    return ''
}

# ---------------------------------------------------------------------------
# File-state recognition
# ---------------------------------------------------------------------------
function Get-ExeAnalysis([string]$Path) {
    $result = [pscustomobject]@{
        path = $Path; bytes = $null; sha256 = ''; state = 'missing'; detail = ''
        ceVector = @(); h2Vector = @(); computed = $false
    }
    if (-not (Test-Path -LiteralPath $Path)) { $result.detail = 'MCC-Win64-Shipping.exe not found'; return $result }
    try { $bytes = [IO.File]::ReadAllBytes($Path) } catch {
        $result.detail = "could not read the file: $($_.Exception.Message)"; return $result
    }
    $result.bytes = $bytes
    $result.sha256 = Get-BytesSha256 $bytes
    $result.state = 'unknown'
    try { $sections = Read-PeSections $bytes } catch {
        $result.detail = "PE header could not be parsed: $($_.Exception.Message)"; return $result
    }
    foreach ($site in $exeSites) {
        $mapped = Get-FileOffsetForRva $sections ([uint32]$site.rva)
        if ($mapped -ne $site.offset) {
            $result.detail = "PE section mapping for $($site.id) expects file 0x$('{0:X}' -f $mapped), manifest says 0x$('{0:X}' -f $site.offset)."
            return $result
        }
        if (-not (Test-ByteSlice $bytes $site.prefixOffset $site.prefix)) {
            $result.detail = "instruction context before $($site.id) is not the supported build."
            return $result
        }
        if (-not (Test-ByteSlice $bytes ($site.offset + 1) $site.suffix)) {
            $result.detail = "instruction context after $($site.id) is not the supported build."
            return $result
        }
        $v = $bytes[$site.offset]
        if ($v -ne $site.stock -and $v -ne $site.patched) {
            $result.detail = "$($site.id) is 0x$('{0:X2}' -f $v), not 0x$('{0:X2}' -f $site.stock) or 0x$('{0:X2}' -f $site.patched)."
            return $result
        }
        $site | Add-Member -NotePropertyName 'value' -NotePropertyValue $v -Force
    }
    $result.ceVector = @($exeSites | Where-Object { $_.owner -eq 'CE' } | ForEach-Object { [int]$_.value })
    $result.h2Vector = @($exeSites | Where-Object { $_.owner -eq 'H2' } | ForEach-Object { [int]$_.value })
    $ceState = Get-VectorState $result.ceVector 0x76 0x74
    $h2State = Get-VectorState $result.h2Vector 0x02 0x04
    $state = Get-CombinedState $ceState $h2State
    if ($state -eq 'mixed') {
        $result.state = 'mixed'
        $result.detail = "CE bytes [$($result.ceVector -join ',')] and H2 bytes [$($result.h2Vector -join ',')] are partially patched."
        return $result
    }
    $normalized = [byte[]]$bytes.Clone()
    foreach ($site in $exeSites) { $normalized[$site.offset] = [byte]$site.stock }
    $normalizedSha = Get-BytesSha256 $normalized
    if ($normalizedSha -ne $stockExeSha256) {
        $result.state = 'unknown'
        $result.detail = "normalising the six owned bytes gives $normalizedSha, not the stock exe hash. This is not MCC 1.3528.0.0 or was edited by something else."
        return $result
    }
    $expected = Get-CombinedSha $state
    if ($result.sha256 -ne $expected) {
        $result.state = 'unknown'
        $result.detail = "state $state but file hash $($result.sha256), expected $expected."
        return $result
    }
    $result.state = $state
    $result.computed = $true
    return $result
}

function Get-XmlAnalysis([string]$Path) {
    $result = [pscustomobject]@{
        path = $Path; bytes = $null; sha256 = ''; state = 'missing'; detail = ''
        ceDigit = ''; h2Digit = ''; computed = $false
    }
    if (-not (Test-Path -LiteralPath $Path)) { $result.detail = 'careerdb.xml not found'; return $result }
    try { $bytes = [IO.File]::ReadAllBytes($Path) } catch {
        $result.detail = "could not read the file: $($_.Exception.Message)"; return $result
    }
    $result.bytes = $bytes
    $result.sha256 = Get-BytesSha256 $bytes
    $result.state = 'unknown'
    if ($bytes.Length -le $xmlH2Digit) {
        $result.detail = 'careerdb.xml is shorter than the supported file.'
        return $result
    }
    $lat = [Text.Encoding]::GetEncoding(28591).GetString($bytes)
    if ($lat.Substring($xmlCeAttr, 12) -ne 'MaxPlayers="' -or $lat.Substring($xmlH2Attr, 12) -ne 'MaxPlayers="') {
        $result.detail = 'MaxPlayers attributes are not at the supported offsets.'
        return $result
    }
    $attrMatches = [regex]::Matches($lat, 'MaxPlayers="')
    if ($attrMatches.Count -ne 2 -or $attrMatches[0].Index -ne $xmlCeAttr -or $attrMatches[1].Index -ne $xmlH2Attr) {
        $result.detail = "expected exactly two MaxPlayers attributes at $xmlCeAttr and $xmlH2Attr; found $($attrMatches.Count)."
        return $result
    }
    $ceDigit = [char]$bytes[$xmlCeDigit]
    $h2Digit = [char]$bytes[$xmlH2Digit]
    $result.ceDigit = [string]$ceDigit
    $result.h2Digit = [string]$h2Digit
    if ("$ceDigit" -cne '2' -and "$ceDigit" -cne '4') {
        $result.detail = "Halo1 MaxPlayers is '$ceDigit', not 2 or 4."
        return $result
    }
    if ("$h2Digit" -cne '2' -and "$h2Digit" -cne '4') {
        $result.detail = "Halo2 MaxPlayers is '$h2Digit', not 2 or 4."
        return $result
    }
    $h1Start = $lat.LastIndexOf('<Halo1>', $xmlCeAttr)
    $h2BeforeCe = $lat.LastIndexOf('<Halo2>', $xmlCeAttr)
    if ($h1Start -lt 0 -or $h1Start -lt $h2BeforeCe) {
        $result.detail = 'the first MaxPlayers is not inside a Halo1 block.'
        return $result
    }
    $h2Start = $lat.LastIndexOf('<Halo2>', $xmlH2Attr)
    $h1BeforeH2 = $lat.LastIndexOf('<Halo1>', $xmlH2Attr)
    if ($h2Start -lt 0 -or $h2Start -lt $h1BeforeH2) {
        $result.detail = 'the Halo2 MaxPlayers is not inside a Halo2 block.'
        return $result
    }
    $campaign = $lat.LastIndexOf('<Campaign', $xmlH2Attr)
    if ($campaign -lt $h2Start) {
        $result.detail = 'the Halo2 MaxPlayers is not on a Campaign element.'
        return $result
    }
    $tagEnd = $lat.IndexOf('>', $campaign)
    if ($tagEnd -ge 0 -and $tagEnd -lt $xmlH2Attr) {
        $result.detail = 'the Halo2 MaxPlayers is outside the Campaign opening tag.'
        return $result
    }
    $normalized = [byte[]]$bytes.Clone()
    $normalized[$xmlCeDigit] = 0x32
    $normalized[$xmlH2Digit] = 0x32
    $normalizedSha = Get-BytesSha256 $normalized
    if ($normalizedSha -ne $stockXmlSha256) {
        $result.state = 'unknown'
        $result.detail = "normalising the two MaxPlayers digits gives $normalizedSha, not the stock careerdb hash."
        return $result
    }
    $ceState = if ($ceDigit -ceq '4') { 'patched' } else { 'stock' }
    $h2State = if ($h2Digit -ceq '4') { 'patched' } else { 'stock' }
    $state = Get-CombinedState $ceState $h2State
    $expected = Get-CombinedXmlSha $state
    if ($result.sha256 -ne $expected) {
        $result.state = 'unknown'
        $result.detail = "state $state but file hash $($result.sha256), expected $expected."
        return $result
    }
    $result.state = $state
    $result.computed = $true
    return $result
}

function Get-Halo1Analysis([string]$Path) {
    $result = [pscustomobject]@{ path = $Path; bytes = $null; sha256 = ''; state = 'missing'; detail = '' }
    if (-not (Test-Path -LiteralPath $Path)) { $result.detail = 'halo1.dll not found'; return $result }
    try { $bytes = [IO.File]::ReadAllBytes($Path) } catch {
        $result.detail = "could not read the file: $($_.Exception.Message)"; return $result
    }
    $result.bytes = $bytes
    $result.sha256 = Get-BytesSha256 $bytes
    if ($result.sha256 -eq $stockHalo1Sha256) { $result.state = 'stock'; return $result }
    if ($result.sha256 -eq $ceHalo1Sha256) { $result.state = 'ce'; return $result }
    $result.state = 'unknown'
    $result.detail = 'halo1.dll is not the stock or CE-patched MCC 1.3528.0.0 image.'
    return $result
}

function Get-Halo2Analysis([string]$Path) {
    $result = [pscustomobject]@{ path = $Path; sha256 = ''; state = 'missing'; detail = '' }
    if (-not (Test-Path -LiteralPath $Path)) { $result.detail = 'halo2.dll not found'; return $result }
    try { $result.sha256 = Get-FileSha256 $Path } catch {
        $result.detail = "could not read the file: $($_.Exception.Message)"; return $result
    }
    if ($result.sha256 -eq $stockHalo2Sha256) { $result.state = 'stock' }
    else {
        $result.state = 'unknown'
        $result.detail = 'halo2.dll is not the stock MCC 1.3528.0.0 image (H2 Co-op 4 never patches it).'
    }
    return $result
}

# ---------------------------------------------------------------------------
# Receipts and mod DLLs
# ---------------------------------------------------------------------------
function Get-ReceiptSet([string]$BinDir) {
    $set = [pscustomobject]@{
        combined = $null; ce = $null; kit11 = $null; h2 = $null
        combinedPath = (Join-Path $BinDir 'coop4-install.json')
        cePath = (Join-Path $BinDir 'ce-coop4-install.json')
        kit11Path = (Join-Path $BinDir 'kit11-install.json')
        h2Path = (Join-Path $BinDir 'h2-coop4-install.json')
        present = @()
        wtsHashes = @(); h2Hashes = @(); dsoundHashes = @()
        cePresent = $false; h2Present = $false
    }
    foreach ($entry in @(
        @{ key = 'combined'; path = $set.combinedPath; name = 'coop4-install.json' },
        @{ key = 'ce'; path = $set.cePath; name = 'ce-coop4-install.json' },
        @{ key = 'kit11'; path = $set.kit11Path; name = 'kit11-install.json' },
        @{ key = 'h2'; path = $set.h2Path; name = 'h2-coop4-install.json' }
    )) {
        if (-not (Test-Path -LiteralPath $entry.path)) { continue }
        $set.present += $entry.name
        try { $obj = [IO.File]::ReadAllText($entry.path) | ConvertFrom-Json } catch { $obj = $null }
        $set.($entry.key) = $obj
    }
    $hashes = New-Object System.Collections.Generic.List[string]
    if ($set.combined) {
        $games = @(Get-Nested $set.combined 'games')
        if ($games -contains 'CE') { $set.cePresent = $true }
        if ($games -contains 'H2') { $set.h2Present = $true }
        foreach ($k in 'wtsapi32', 'h2_coop4', 'dsound') {
            $h = [string](Get-Nested $set.combined "files.mods.$k.sha256")
            if ($h) { $hashes.Add($h) }
        }
    }
    foreach ($name in 'ce', 'kit11') {
        $r = $set.$name
        if ($r) {
            $h = [string](Get-Nested $r 'modSha256')
            if ($h) { $set.wtsHashes += $h; $set.cePresent = $true }
        }
    }
    if ($set.h2) {
        foreach ($k in 'dsound', 'h2_coop4') {
            $h = [string](Get-Nested $set.h2 "files.mods.$k.sha256")
            if (-not $h) { $h = [string](Get-Nested $set.h2 "mods.$k.sha256") }
            if ($h) {
                if ($k -eq 'dsound') { $set.dsoundHashes += $h } else { $set.h2Hashes += $h }
                $set.h2Present = $true
            }
        }
    }
    if ($set.combined) {
        foreach ($k in 'wtsapi32', 'h2_coop4', 'dsound') {
            $h = [string](Get-Nested $set.combined "files.mods.$k.sha256")
            if (-not $h) { continue }
            if ($k -eq 'wtsapi32') { $set.wtsHashes += $h }
            elseif ($k -eq 'h2_coop4') { $set.h2Hashes += $h }
            else { $set.dsoundHashes += $h }
        }
    }
    $set.wtsHashes = @($set.wtsHashes | Where-Object { $_ } | Select-Object -Unique)
    $set.h2Hashes = @($set.h2Hashes | Where-Object { $_ } | Select-Object -Unique)
    $set.dsoundHashes = @($set.dsoundHashes | Where-Object { $_ } | Select-Object -Unique)
    $set.present = @($set.present)
    return $set
}

function Get-ShaFromSums([string]$Name) {
    $sums = Join-Path $here 'SHA256SUMS.txt'
    if (-not (Test-Path -LiteralPath $sums)) { return '' }
    try { $text = [IO.File]::ReadAllText($sums) } catch { return '' }
    $m = [regex]::Match($text, "(?im)^([0-9a-f]{64})\s+\*?$([regex]::Escape($Name))\s*$")
    if ($m.Success) { return $m.Groups[1].Value.ToLowerInvariant() }
    return ''
}
function Assert-PackagedFile([string]$Name) {
    $sums = Join-Path $here 'SHA256SUMS.txt'
    if (-not (Test-Path -LiteralPath $sums)) { throw "SHA256SUMS.txt is missing next to the installer; re-extract the release ZIP. Nothing changed." }
    $expected = Get-ShaFromSums $Name
    if (-not $expected) { throw "SHA256SUMS.txt has no $Name line; re-extract the release ZIP. Nothing changed." }
    $src = Join-Path $here $Name
    if (-not (Test-Path -LiteralPath $src)) { throw "$Name is missing next to the installer; re-extract the release ZIP. Nothing changed." }
    $sha = Get-FileSha256 $src
    if ($sha -ne $expected) { throw "$Name does not match SHA256SUMS.txt; re-download the release. Nothing changed." }
    return $sha
}
function Get-ForeignHint([string]$Path) {
    try {
        $vi = [Diagnostics.FileVersionInfo]::GetVersionInfo($Path)
        $s = @($vi.ProductName, $vi.FileDescription, $vi.CompanyName) | Where-Object { $_ }
        if ($s) { return ($s -join ' / ') }
    } catch { }
    try {
        $b = [IO.File]::ReadAllBytes($Path)
        $n = [Math]::Min($b.Length, 1048576)
        $a = [Text.Encoding]::GetEncoding(28591).GetString($b, 0, $n)
        if ($a -match 'DSOAL') { return 'looks like DSOAL' }
        if ([regex]::IsMatch($a, 'AlphaRing', 'IgnoreCase')) { return 'looks like AlphaRing' }
    } catch { }
    return 'unrecognised module'
}

function Get-WtsState([string]$BinDir, $Receipts) {
    $p = Join-Path $BinDir 'wtsapi32.dll'
    $result = [pscustomobject]@{ kind = 'absent'; sha256 = ''; version = ''; label = 'absent' }
    if (-not (Test-Path -LiteralPath $p)) { return $result }
    try { $bytes = [IO.File]::ReadAllBytes($p) } catch {
        $result.kind = 'foreign'; $result.label = 'unreadable wtsapi32.dll'; return $result
    }
    $sha = Get-BytesSha256 $bytes
    $result.sha256 = $sha
    $packaged = Get-ShaFromSums 'wtsapi32.dll'
    $n = [Math]::Min($bytes.Length, 8388608)
    $ascii = [Text.Encoding]::GetEncoding(28591).GetString($bytes, 0, $n)
    $version = ''
    $m = [regex]::Match($ascii, '"version":"([^"]+)"')
    if ($m.Success) { $version = $m.Groups[1].Value }
    $isCe = [regex]::IsMatch($ascii, 'coop4_start') -or [regex]::IsMatch($ascii, 'MccCoopResearch\\CE') -or
            [regex]::IsMatch($ascii, 'CE Co-op 4')
    if (($packaged -and $sha -eq $packaged) -or ($isCe -and $version -eq $ceVersion)) {
        $result.kind = 'current'; $result.version = $ceVersion
        $result.label = "CE Co-op 4 $ceVersion (combined)"
        return $result
    }
    $receiptHit = $Receipts.wtsHashes -contains $sha
    if ($isCe -or $receiptHit -or ($knownCeProxyHashes -contains $sha)) {
        if (-not $version -and $knownCeProxyVersions.ContainsKey($sha)) { $version = $knownCeProxyVersions[$sha] }
        if (-not $version) { $version = 'older' }
        $result.kind = 'legacy'; $result.version = $version
        $result.label = "CE Co-op 4 $version (legacy proxy)"
        return $result
    }
    $isAlpha = [regex]::IsMatch($ascii, 'AlphaRing', 'IgnoreCase')
    if (-not $isAlpha) {
        $even = $n - ($n % 2)
        $unicode = [Text.Encoding]::Unicode.GetString($bytes, 0, $even)
        $isAlpha = [regex]::IsMatch($unicode, 'AlphaRing', 'IgnoreCase')
    }
    if (-not $isAlpha) {
        try {
            $vi = [Diagnostics.FileVersionInfo]::GetVersionInfo($p)
            $all = @($vi.ProductName, $vi.FileDescription, $vi.CompanyName, $vi.OriginalFilename) -join ' '
            if ([regex]::IsMatch($all, 'AlphaRing', 'IgnoreCase')) { $isAlpha = $true }
        } catch { }
    }
    if ($isAlpha) {
        $result.kind = 'alpharing'; $result.label = 'AlphaRing'; return $result
    }
    $result.kind = 'foreign'; $result.label = (Get-ForeignHint $p)
    return $result
}

function Get-H2DllState([string]$BinDir, $Receipts) {
    $p = Join-Path $BinDir 'h2_coop4.dll'
    $result = [pscustomobject]@{ state = 'absent'; sha256 = '' }
    if (-not (Test-Path -LiteralPath $p)) { return $result }
    try { $sha = Get-FileSha256 $p } catch {
        $result.state = 'foreign'; return $result
    }
    $result.sha256 = $sha
    $packaged = Get-ShaFromSums 'h2_coop4.dll'
    if ($packaged -and $sha -eq $packaged) { $result.state = 'current'; return $result }
    if (($knownH2Coop4Hashes -contains $sha) -or ($Receipts.h2Hashes -contains $sha)) { $result.state = 'older'; return $result }
    $result.state = 'foreign'
    return $result
}
function Get-DsoundState([string]$BinDir, $Receipts) {
    $p = Join-Path $BinDir 'dsound.dll'
    $result = [pscustomobject]@{ state = 'absent'; sha256 = '' }
    if (-not (Test-Path -LiteralPath $p)) { return $result }
    try { $sha = Get-FileSha256 $p } catch {
        $result.state = 'foreign'; return $result
    }
    $result.sha256 = $sha
    if (($knownDsoundHashes -contains $sha) -or ($Receipts.dsoundHashes -contains $sha)) { $result.state = 'legacy'; return $result }
    $result.state = 'foreign'
    return $result
}

# ---------------------------------------------------------------------------
# Root discovery
# ---------------------------------------------------------------------------
function Find-MccRoot {
    $candidates = New-Object System.Collections.Generic.List[string]
    $steam = $null
    foreach ($k in 'HKCU:\Software\Valve\Steam', 'HKLM:\SOFTWARE\WOW6432Node\Valve\Steam', 'HKLM:\SOFTWARE\Valve\Steam') {
        $v = Get-ItemProperty -Path $k -ErrorAction SilentlyContinue
        if ($v -and $v.SteamPath) { $steam = $v.SteamPath; break }
        if ($v -and $v.InstallPath) { $steam = $v.InstallPath; break }
    }
    if ($steam) {
        $steam = $steam -replace '/', '\'
        $candidates.Add($steam)
        $vdf = Join-Path $steam 'steamapps\libraryfolders.vdf'
        if (Test-Path -LiteralPath $vdf) {
            foreach ($m in [regex]::Matches([IO.File]::ReadAllText($vdf), '"path"\s+"([^"]+)"')) {
                $candidates.Add(($m.Groups[1].Value -replace '\\\\', '\'))
            }
        }
    }
    foreach ($lib in $candidates) {
        $r = Join-Path $lib 'steamapps\common\Halo The Master Chief Collection'
        if (Test-Path -LiteralPath (Join-Path $r $mccExeRel)) { return $r }
    }
    return $null
}
function Resolve-MccRoot([string]$Root) {
    if (-not $Root) { $Root = Find-MccRoot }
    if (-not $Root) {
        throw "Steam MCC was not found. Pass -McCRoot '<...>\steamapps\common\Halo The Master Chief Collection'. (Only the Steam version is supported.) Nothing changed."
    }
    if (-not (Test-Path -LiteralPath $Root)) { throw "MCC folder not found: $Root. Nothing changed." }
    $full = (Resolve-Path -LiteralPath $Root).ProviderPath.TrimEnd('\')
    $leaf = Split-Path -Leaf $full
    $common = Split-Path -Parent $full
    $apps = if ($common) { Split-Path -Parent $common } else { '' }
    $commonLeaf = if ($common) { Split-Path -Leaf $common } else { '' }
    $appsLeaf = if ($apps) { Split-Path -Leaf $apps } else { '' }
    if ($leaf -ine 'Halo The Master Chief Collection' -or $commonLeaf -ine 'common' -or $appsLeaf -ine 'steamapps') {
        throw "This is not the Steam version of MCC (expected '...\steamapps\common\Halo The Master Chief Collection'). Only the Steam version is supported. Nothing changed."
    }
    if (-not (Test-Path -LiteralPath (Join-Path $full $mccExeRel))) {
        throw "MCC-Win64-Shipping.exe was not found under $full. Is this a complete MCC install? Nothing changed."
    }
    return $full
}
function Assert-MccClosed {
    # Test-only hook: MCC_COOP4_TEST_MCC_RUNNING=1 simulates a running MCC.
    if ($env:MCC_COOP4_TEST_MCC_RUNNING -eq '1') {
        throw 'Close MCC completely first (check the tray / Task Manager). Nothing changed.'
    }
    if (@(Get-Process -Name 'MCC-Win64-Shipping', 'MCCLauncher', 'mcclauncher' -ErrorAction SilentlyContinue).Count) {
        throw 'Close MCC completely first (check the tray / Task Manager). Nothing changed.'
    }
}

# ---------------------------------------------------------------------------
# Party and mode files
# ---------------------------------------------------------------------------
function Get-PartySize {
    if (Test-Path -LiteralPath $partyFile) {
        try {
            $t = ([IO.File]::ReadAllText($partyFile)).Trim()
            if ($t -match '^[234]$') { return [int]$t }
        } catch { }
    }
    return 4
}
function Set-PartySize([int]$n) {
    New-Item -ItemType Directory -Force -Path $ceStatePath | Out-Null
    [IO.File]::WriteAllText($partyFile, [string]$n)
    if ((Get-PartySize) -ne $n) { throw 'Party size readback mismatch.' }
}
function Get-H2Mode {
    if (Test-Path -LiteralPath $modeFile) {
        try {
            foreach ($line in [IO.File]::ReadAllLines($modeFile)) {
                $m = [regex]::Match($line, '^\s*mode\s*=\s*(off|observe|coop4)\s*$', 'IgnoreCase')
                if ($m.Success) { return $m.Groups[1].Value.ToLowerInvariant() }
            }
        } catch { }
    }
    return 'off'
}
function Set-H2ModeValue([string]$Value) {
    New-Item -ItemType Directory -Force -Path $h2StatePath | Out-Null
    [IO.File]::WriteAllText($modeFile, "mode=$Value")
    if ((Get-H2Mode) -ne $Value) { throw 'Mode readback mismatch.' }
}

# ---------------------------------------------------------------------------
# Atomic writes and the transaction journal
# ---------------------------------------------------------------------------
function Write-TempFile([string]$Path, [byte[]]$Bytes) {
    $tmp = "$Path.coop4-" + [guid]::NewGuid().ToString('N')
    $s = [IO.File]::Open($tmp, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
    try { $s.Write($Bytes, 0, $Bytes.Length); $s.Flush($true) } finally { $s.Dispose() }
    return $tmp
}
function Update-FileTracked([string]$Path, [byte[]]$Before, [byte[]]$After, [string]$Label) {
    $beforeSha = Get-BytesSha256 $Before
    $afterSha = Get-BytesSha256 $After
    if ((Get-FileSha256 $Path) -ne $beforeSha) { throw "$Label changed while preparing; nothing changed." }
    $tmp = $null
    try {
        $tmp = Write-TempFile $Path $After
        if ((Get-FileSha256 $tmp) -ne $afterSha) { throw "${Label}: temporary copy verification failed; nothing changed." }
        if ((Get-FileSha256 $Path) -ne $beforeSha) { throw "$Label changed while preparing; nothing changed." }
        [IO.File]::Replace($tmp, $Path, [NullString]::Value)
        $tmp = $null
        [void]$script:journal.Add([pscustomobject]@{ path = $Path; bytes = $Before; afterSha = $afterSha; label = $Label })
    } finally {
        if ($tmp -and (Test-Path -LiteralPath $tmp)) { Remove-Item -LiteralPath $tmp -Force }
    }
    if ((Get-FileSha256 $Path) -ne $afterSha) { throw "${Label}: readback mismatch after writing." }
    return $afterSha
}
function New-FileTracked([string]$Path, [byte[]]$Bytes, [string]$Label) {
    $afterSha = Get-BytesSha256 $Bytes
    if (Test-Path -LiteralPath $Path) { throw "$Label already exists; nothing changed." }
    $tmp = $null
    try {
        $tmp = Write-TempFile $Path $Bytes
        if ((Get-FileSha256 $tmp) -ne $afterSha) { throw "${Label}: temporary copy verification failed; nothing changed." }
        [IO.File]::Move($tmp, $Path)
        $tmp = $null
        [void]$script:journal.Add([pscustomobject]@{ path = $Path; bytes = $null; afterSha = $afterSha; label = $Label })
    } finally {
        if ($tmp -and (Test-Path -LiteralPath $tmp)) { Remove-Item -LiteralPath $tmp -Force }
    }
    if ((Get-FileSha256 $Path) -ne $afterSha) { throw "${Label}: readback mismatch after writing." }
    return $afterSha
}
function Remove-FileTracked([string]$Path, [string]$Label) {
    $before = [IO.File]::ReadAllBytes($Path)
    $beforeSha = Get-BytesSha256 $before
    Remove-Item -LiteralPath $Path -Force
    [void]$script:journal.Add([pscustomobject]@{ path = $Path; bytes = $before; afterSha = $null; label = $Label })
    if (Test-Path -LiteralPath $Path) { throw "${Label}: could not be removed." }
    return $beforeSha
}
function Write-FileTracked([string]$Path, [byte[]]$Bytes, [string]$Label) {
    if (Test-Path -LiteralPath $Path) {
        $before = [IO.File]::ReadAllBytes($Path)
        if ((Get-BytesSha256 $before) -eq (Get-BytesSha256 $Bytes)) { return }
        [void](Update-FileTracked $Path $before $Bytes $Label)
    } else {
        [void](New-FileTracked $Path $Bytes $Label)
    }
}
function Undo-Journal {
    if ($script:journal.Count -eq 0) { return }
    Write-Warning 'Rolling back the failed transaction...'
    for ($i = $script:journal.Count - 1; $i -ge 0; $i--) {
        $r = $script:journal[$i]
        try {
            if ($null -eq $r.bytes) {
                if (Test-Path -LiteralPath $r.path) { Remove-Item -LiteralPath $r.path -Force }
                Write-Warning "  rolled back: removed $($r.label)"
            } else {
                if (Test-Path -LiteralPath $r.path) {
                    $current = Get-FileSha256 $r.path
                    if ($r.afterSha -and $current -ne $r.afterSha) {
                        Write-Warning "  not restoring $($r.label): it changed after this installer wrote it"
                        continue
                    }
                }
                $tmp = Write-TempFile $r.path $r.bytes
                try {
                    if ((Get-FileSha256 $tmp) -ne (Get-BytesSha256 $r.bytes)) { throw 'rollback copy verification failed' }
                    if (Test-Path -LiteralPath $r.path) { [IO.File]::Replace($tmp, $r.path, [NullString]::Value) }
                    else { [IO.File]::Move($tmp, $r.path) }
                    $tmp = $null
                } finally {
                    if ($tmp -and (Test-Path -LiteralPath $tmp)) { Remove-Item -LiteralPath $tmp -Force }
                }
                Write-Warning "  rolled back: $($r.label)"
            }
        } catch {
            Write-Warning "  rollback of $($r.label) failed: $($_.Exception.Message)"
        }
    }
    $script:journal.Clear()
}

# ---------------------------------------------------------------------------
# Receipt helpers
# ---------------------------------------------------------------------------
function New-ReceiptObject([string]$GamesText, [string[]]$GameList, [string]$ExeBefore, [string]$ExeAfter,
    [string]$XmlBefore, [string]$XmlAfter, [string]$Halo1Before, [string]$Halo1After,
    [string]$WtsSha, [string]$H2DllSha, [string]$PreviousVersion) {
    $r = [ordered]@{
        schema = 'mcc-coop4-install/1'
        installerVersion = $packageVersion
        installedAtUtc = (Get-Date).ToUniversalTime().ToString('o')
        games = @($GameList)
        version = $packageVersion
        files = [ordered]@{
            mcc = [ordered]@{ rel = $mccExeRel; beforeSha256 = $ExeBefore; afterSha256 = $ExeAfter }
            careerdb = [ordered]@{ rel = $careerdbRel; beforeSha256 = $XmlBefore; afterSha256 = $XmlAfter }
            halo1 = [ordered]@{ rel = $halo1Rel; beforeSha256 = $Halo1Before; afterSha256 = $Halo1After }
            mods = [ordered]@{
                wtsapi32 = [ordered]@{ sha256 = $WtsSha }
                h2_coop4 = [ordered]@{ sha256 = $H2DllSha }
            }
        }
        ce = [ordered]@{ partyPlayers = (Get-PartySize) }
        h2 = [ordered]@{ mode = (Get-H2Mode) }
    }
    if ($PreviousVersion) { $r.previousVersion = $PreviousVersion }
    return $r
}
function Test-ReceiptUpToDate([string]$Path, $Object) {
    if (-not (Test-Path -LiteralPath $Path)) { return $false }
    try { $old = [IO.File]::ReadAllText($Path) | ConvertFrom-Json } catch { return $false }
    $oldGames = @(Get-Nested $old 'games')
    $newGames = @(Get-Nested $Object 'games')
    if (($oldGames -join ',') -ne ($newGames -join ',')) { return $false }
    foreach ($path in 'files.mcc.afterSha256', 'files.careerdb.afterSha256', 'files.halo1.afterSha256',
                     'files.mods.wtsapi32.sha256', 'files.mods.h2_coop4.sha256') {
        if ([string](Get-Nested $old $path) -ne [string](Get-Nested $Object $path)) { return $false }
    }
    return $true
}
function Update-Receipt([string]$BinDir, $Receipts, $Object) {
    $combinedPath = Join-Path $BinDir 'coop4-install.json'
    $legacyPaths = @(
        (Join-Path $BinDir 'ce-coop4-install.json'),
        (Join-Path $BinDir 'kit11-install.json'),
        (Join-Path $BinDir 'h2-coop4-install.json')
    )
    $legacyPresent = @($legacyPaths | Where-Object { Test-Path -LiteralPath $_ })
    if ((Test-ReceiptUpToDate $combinedPath $Object) -and $legacyPresent.Count -eq 0) { return $false }
    foreach ($p in $legacyPaths) {
        if (Test-Path -LiteralPath $p) { [void](Remove-FileTracked $p (Split-Path -Leaf $p)) }
    }
    $bytes = [Text.Encoding]::UTF8.GetBytes(($Object | ConvertTo-Json -Depth 8))
    Write-FileTracked $combinedPath $bytes 'coop4-install.json'
    return $true
}
function Get-LegacyLabel($Wts, $H2Dll) {
    $parts = @()
    if ($Wts.kind -eq 'legacy') { $parts += $Wts.label }
    if ($H2Dll.state -eq 'older') { $parts += "H2 Co-op 4 $h2Version (older build)" }
    if ($parts.Count) { return ($parts -join '; ') }
    return ''
}

# ---------------------------------------------------------------------------
# Status analysis
# ---------------------------------------------------------------------------
function Get-StatusObject([string]$Root) {
    $bin = Join-Path $Root $binRel
    $exePath = Join-Path $Root $mccExeRel
    $xmlPath = Join-Path $Root $careerdbRel
    $receipts = Get-ReceiptSet $bin
    $exe = Get-ExeAnalysis $exePath
    $xml = Get-XmlAnalysis $xmlPath
    $halo1 = Get-Halo1Analysis (Join-Path $Root $halo1Rel)
    $halo2 = Get-Halo2Analysis (Join-Path $Root $halo2Rel)
    $wts = Get-WtsState $bin $receipts
    $h2dll = Get-H2DllState $bin $receipts
    $dsound = Get-DsoundState $bin $receipts
    $party = Get-PartySize
    $mode = Get-H2Mode

    $exeCe = ($exe.state -eq 'ce' -or $exe.state -eq 'ce+h2')
    $exeH2 = ($exe.state -eq 'h2' -or $exe.state -eq 'ce+h2')
    $xmlCe = ($xml.ceDigit -ceq '4')
    $xmlH2 = ($xml.h2Digit -ceq '4')

    $receiptCe = $receipts.cePresent -and ($wts.kind -in @('current', 'legacy'))
    $receiptH2 = $receipts.h2Present -and (($h2dll.state -in @('current', 'older')) -or ($dsound.state -eq 'legacy') -or $wts.kind -eq 'current')
    $ceInstalled = $exeCe -or $xmlCe -or ($halo1.state -eq 'ce') -or ($wts.kind -eq 'legacy') -or $receiptCe
    $h2Installed = $exeH2 -or $xmlH2 -or ($h2dll.state -in @('current', 'older')) -or ($dsound.state -eq 'legacy') -or $receiptH2

    $ceReady = $exeCe -and $xmlCe -and ($halo1.state -eq 'ce') -and
               ($wts.kind -eq 'current' -or ($wts.kind -eq 'legacy' -and -not $exeH2))
    $h2Loader = ($wts.kind -eq 'current') -or ($dsound.state -eq 'legacy')
    $h2Ready = $exeH2 -and $xmlH2 -and ($halo2.state -eq 'stock') -and
               ($h2dll.state -in @('current', 'older')) -and $h2Loader
    $ready = ($ceInstalled -or $h2Installed) -and
             (-not $ceInstalled -or $ceReady) -and
             (-not $h2Installed -or $h2Ready)

    $coexistence = 'ok'
    if ($wts.kind -eq 'alpharing') { $coexistence = 'alpharing' }
    elseif ($wts.kind -eq 'foreign') { $coexistence = 'foreign-wts' }
    elseif ($wts.kind -eq 'legacy' -and $exeH2) { $coexistence = 'ce-incompatible' }

    $installedGames = @()
    if ($ceInstalled) { $installedGames += 'CE' }
    if ($h2Installed) { $installedGames += 'H2' }

    # Recommendation
    $recommended = 'already-ready'
    if ($exe.state -eq 'unknown') { $recommended = 'steam-verify' }
    elseif ($wts.kind -eq 'alpharing' -or $wts.kind -eq 'foreign') { $recommended = 'uninstall-foreign' }
    elseif ($wts.kind -eq 'legacy') { $recommended = 'upgrade-ce' }
    elseif (($exe.state -eq 'stock' -and $xml.state -eq 'stock') -and
            ($wts.kind -in @('current', 'legacy') -or $h2dll.state -in @('current', 'older') -or $dsound.state -eq 'legacy' -or $receipts.present.Count)) {
        $recommended = 'steam-verify'
    }
    elseif ($ceInstalled -and -not $ceReady) { $recommended = 'repair-ce' }
    elseif ($h2Installed -and -not $h2Ready) { $recommended = 'repair-h2' }
    elseif (-not $ceInstalled -and -not $h2Installed) { $recommended = 'install-both' }
    elseif ($ceInstalled -and -not $h2Installed) { $recommended = 'install-both' }
    elseif ($h2Installed -and -not $ceInstalled) { $recommended = 'install-both' }
    elseif ($ceReady -and $h2Ready) { $recommended = 'already-ready' }

    $notes = New-Object System.Collections.Generic.List[string]
    if ($exe.state -eq 'unknown') {
        $notes.Add("MCC-Win64-Shipping.exe is not the MCC build this beta supports (probably an MCC update). Nothing can be installed until a new release. $($exe.detail)")
    } elseif ($exe.state -eq 'mixed') {
        $notes.Add("MCC-Win64-Shipping.exe has a partial patch (mixed state). Run Steam 'Verify integrity of game files', then reinstall.")
    }
    if ($xml.state -eq 'missing') { $notes.Add('careerdb.xml is missing; is this a complete MCC install?') }
    elseif ($xml.state -eq 'unknown') { $notes.Add("careerdb.xml is not the MCC build this beta supports. $($xml.detail)") }
    elseif ($xml.state -eq 'mixed') { $notes.Add('careerdb.xml has a partial patch (mixed state).') }
    if ($halo1.state -eq 'unknown') { $notes.Add("halo1\halo1.dll is not a known stock or CE-patched image (sha256 $($halo1.sha256)). CE cannot be installed until Steam restores it.") }
    if ($halo2.state -eq 'missing') { $notes.Add('Halo 2 is not installed in MCC (halo2\halo2.dll is missing); H2 support is unavailable.') }
    elseif ($halo2.state -eq 'unknown') { $notes.Add("halo2\halo2.dll is not the stock MCC image (sha256 $($halo2.sha256)); H2 Co-op 4 needs the untouched engine file.") }
    if ($wts.kind -eq 'legacy') {
        $notes.Add("$($wts.label) is installed. Run Install.cmd to upgrade the CE runtime, or Install-Both.cmd for CE+H2.")
    } elseif ($wts.kind -eq 'alpharing') {
        $notes.Add("AlphaRing's wtsapi32.dll is installed (sha256 $($wts.sha256)). It conflicts with MCC Co-op 4; uninstall AlphaRing first. The installer will not overwrite it.")
    } elseif ($wts.kind -eq 'foreign') {
        $notes.Add("A wtsapi32.dll that is not MCC Co-op 4 is installed (sha256 $($wts.sha256), $($wts.label)). The installer will not overwrite it.")
    }
    if ($dsound.state -eq 'foreign') {
        $notes.Add("A different dsound.dll is present and is left alone (sha256 $($dsound.sha256)).")
    }
    if ($h2dll.state -eq 'foreign') {
        $notes.Add("A different h2_coop4.dll is present (sha256 $($h2dll.sha256)). H2 cannot be installed until it is moved away.")
    }
    if ($exe.state -eq 'stock' -and $xml.state -eq 'stock' -and
        ($wts.kind -in @('current', 'legacy') -or $h2dll.state -in @('current', 'older') -or $dsound.state -eq 'legacy' -or $receipts.present.Count)) {
        $notes.Add('Steam file verification undid the game patches; run Install.cmd (CE) or Install-Both.cmd (CE+H2) to repair.')
    }
    if ($h2Installed) {
        $notes.Add('Halo 2 support is experimental.')
        if ($mode -eq 'off') { $notes.Add('H2 mode is off: wtsapi32.dll will not load h2_coop4.dll. Use advanced\Set-H2-Mode-Observe.cmd to test it.') }
    }
    if ($ceInstalled -and $h2Installed) {
        $notes.Add('Restart MCC when switching between Halo CE and Halo 2.')
    }
    if (-not $ceInstalled -and -not $h2Installed) {
        $notes.Add('MCC Co-op 4 is not installed. Run Install.cmd for Halo CE, or Install-Both.cmd for CE plus experimental Halo 2.')
    }

    $r = [ordered]@{
        schema = 'mcc-coop4-status/1'
        version = $packageVersion
        mccFound = $true
        mccRoot = $Root
        exeState = $exe.state
        exeSha256 = $exe.sha256
        careerdbState = $xml.state
        careerdbSha256 = $xml.sha256
        careerdbDigits = "Halo1=$($xml.ceDigit) Halo2=$($xml.h2Digit)"
        halo1State = $halo1.state
        halo1Sha256 = $halo1.sha256
        halo2State = $halo2.state
        halo2Sha256 = $halo2.sha256
        wtsapi32 = [ordered]@{ state = $wts.kind; version = $wts.version; label = $wts.label; sha256 = $wts.sha256 }
        h2Coop4 = [ordered]@{ state = $h2dll.state; sha256 = $h2dll.sha256 }
        dsound = [ordered]@{ state = $dsound.state; sha256 = $dsound.sha256 }
        ce = [ordered]@{
            installed = [bool]$ceInstalled
            ready = [bool]$ceReady
            partyPlayers = $party
            version = $(if ($wts.kind -eq 'current') { $ceVersion } elseif ($wts.kind -eq 'legacy') { $wts.version } else { '' })
        }
        h2 = [ordered]@{
            installed = [bool]$h2Installed
            ready = [bool]$h2Ready
            mode = $mode
            version = $(if ($h2Installed) { $h2Version } else { '' })
        }
        # Compatibility aliases used by the earlier single-game status output and collectors.
        exe = $exe.state
        careerdb = $xml.state
        halo1 = $halo1.state
        halo2 = $halo2.state
        mods = [ordered]@{ wtsapi32 = $wts.kind; h2_coop4 = $h2dll.state; dsound = $dsound.state }
        ceProxy = [ordered]@{ state = $wts.kind; version = $wts.version; label = $wts.label; sha256 = $wts.sha256 }
        mode = $mode
        mcc = $exe.state
        mod = $wts.kind
        partyPlayers = $party
        readyCE = [bool]$ceReady
        readyH2 = [bool]$h2Ready
        installedGames = @($installedGames)
        ready = [bool]$ready
        coexistence = $coexistence
        legacy = (Get-LegacyLabel $wts $h2dll)
        receipts = @($receipts.present)
        recommended = $recommended
        notes = @($notes)
        logs = [ordered]@{
            CE = '%LOCALAPPDATA%\MccCoopResearch\CE\Logs'
            H2 = '%LOCALAPPDATA%\MccCoopResearch\H2\Logs'
        }
    }
    if ($exe.detail -and $exe.state -in @('unknown', 'mixed')) { $r.exeDetail = $exe.detail }
    if ($xml.detail -and $xml.state -in @('unknown', 'mixed')) { $r.careerdbDetail = $xml.detail }
    return $r
}

function Write-StatusHuman($s) {
    if (-not $s.mccFound) { return }
    "MCC 1.3528.0.0 found at $($s.mccRoot)"
    "  exe:        $($s.exeState)"
    "  careerdb:   $($s.careerdbState)   ($($s.careerdbDigits))"
    "  halo1.dll:  $($s.halo1State)"
    "  halo2.dll:  $($s.halo2State)"
    "  wtsapi32:   $($s.wtsapi32.label)"
    "  h2_coop4:   $($s.h2Coop4.state)"
    "  dsound:     $($s.dsound.state)"
    $ceLine = if ($s.ce.installed) { if ($s.ce.ready) { 'ready' } else { 'NOT ready' } } else { 'not installed' }
    $h2Line = if ($s.h2.installed) { if ($s.h2.ready) { 'ready' } else { 'NOT ready' } } else { 'not installed' }
    "  CE:         $ceLine   (party $($s.ce.partyPlayers))"
    "  H2:         $h2Line   (mode $($s.h2.mode))"
    if ($s.receipts.Count) { "  receipts:   $($s.receipts -join ', ')" }
    "  ready:      $($s.ready.ToString().ToLowerInvariant())"
}
function Write-HashRecord {
    ''
    'Literal file hashes for this build (for the record):'
    "  stock      exe  $stockExeSha256"
    "  CE         exe  $ceExeSha256"
    "  H2         exe  $h2ExeSha256"
    "  CE+H2      exe  $ceh2ExeSha256"
    "  stock      xml  $stockXmlSha256"
    "  CE         xml  $ceXmlSha256"
    "  H2         xml  $h2XmlSha256"
    "  CE+H2      xml  $ceh2XmlSha256"
}

# ---------------------------------------------------------------------------
# Install / Uninstall engine
# ---------------------------------------------------------------------------
function Get-FileBytesOrNull([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) { return $null }
    return [IO.File]::ReadAllBytes($Path)
}
function Get-Presence($Exe, $Xml, $Halo1, $H2Dll, $Dsound, $Wts, $Receipts) {
    $exeCe = ($Exe.state -eq 'ce' -or $Exe.state -eq 'ce+h2')
    $exeH2 = ($Exe.state -eq 'h2' -or $Exe.state -eq 'ce+h2')
    $xmlCe = ($Xml.ceDigit -ceq '4')
    $xmlH2 = ($Xml.h2Digit -ceq '4')
    $proxyPresent = ($Wts.kind -in @('current', 'legacy'))
    $h2Files = ($H2Dll.state -in @('current', 'older')) -or ($Dsound.state -eq 'legacy')
    # Receipts are clues, not authority: they only count when the matching mod
    # files are still present (e.g. a Steam verify removed the bytes but left
    # wtsapi32.dll and coop4-install.json).
    $receiptCe = $Receipts.cePresent -and $proxyPresent
    $receiptH2 = $Receipts.h2Present -and ($h2Files -or $Wts.kind -eq 'current')
    return [pscustomobject]@{
        ce = [bool]($exeCe -or $xmlCe -or ($Halo1.state -eq 'ce') -or ($Wts.kind -eq 'legacy') -or $receiptCe)
        h2 = [bool]($exeH2 -or $xmlH2 -or $h2Files -or $receiptH2)
        exeCe = $exeCe; exeH2 = $exeH2; xmlCe = $xmlCe; xmlH2 = $xmlH2
    }
}
function Get-CeComplete($Exe, $Xml, $Halo1, $Wts) {
    $exeCe = ($Exe.state -eq 'ce' -or $Exe.state -eq 'ce+h2')
    $exeH2 = ($Exe.state -eq 'h2' -or $Exe.state -eq 'ce+h2')
    $xmlCe = ($Xml.ceDigit -ceq '4')
    $wtsOk = ($Wts.kind -eq 'current') -or ($Wts.kind -eq 'legacy' -and -not $exeH2)
    return [bool]($exeCe -and $xmlCe -and ($Halo1.state -eq 'ce') -and $wtsOk)
}
function Get-H2Complete($Exe, $Xml, $Halo2, $H2Dll, $Wts, $Dsound) {
    $exeH2 = ($Exe.state -eq 'h2' -or $Exe.state -eq 'ce+h2')
    $xmlH2 = ($Xml.h2Digit -ceq '4')
    $loader = ($Wts.kind -eq 'current') -or ($Dsound.state -eq 'legacy')
    return [bool]($exeH2 -and $xmlH2 -and ($Halo2.state -eq 'stock') -and ($H2Dll.state -in @('current', 'older')) -and $loader)
}
function Get-DesiredExeImage($Exe, [bool]$WantCe, [bool]$WantH2) {
    $target = [byte[]]$Exe.bytes.Clone()
    foreach ($site in $exeSites) {
        if ($site.owner -eq 'CE') { $target[$site.offset] = if ($WantCe) { [byte]$site.patched } else { [byte]$site.stock } }
        else { $target[$site.offset] = if ($WantH2) { [byte]$site.patched } else { [byte]$site.stock } }
    }
    return $target
}
function Get-DesiredXmlImage($Xml, [bool]$WantCe, [bool]$WantH2) {
    $target = [byte[]]$Xml.bytes.Clone()
    $target[$xmlCeDigit] = if ($WantCe) { 0x34 } else { 0x32 }
    $target[$xmlH2Digit] = if ($WantH2) { 0x34 } else { 0x32 }
    return $target
}
function Get-Halo1Target($Halo1, [bool]$WantCe) {
    if ($null -eq $Halo1.bytes) { return $null }
    $b = [byte[]]$Halo1.bytes.Clone()
    foreach ($e in $halo1Bytes) {
        $old = if ($WantCe) { $e[1] } else { $e[2] }
        $new = if ($WantCe) { $e[2] } else { $e[1] }
        if ($b[$e[0]] -ne $old) { throw "halo1.dll: unexpected byte at 0x$('{0:X}' -f $e[0]); nothing changed." }
        $b[$e[0]] = [byte]$new
    }
    return $b
}
function Get-DesiredState([bool]$Ce, [bool]$H2) {
    if ($Ce -and $H2) { return 'ce+h2' }
    if ($Ce) { return 'ce' }
    if ($H2) { return 'h2' }
    return 'stock'
}
function Write-InstallResult([string]$GamesText, [string]$ExeState, [string]$XmlState, [bool]$Changed) {
    if (-not $Changed) { 'No byte or file changes were needed; the install was already up to date.' }
    ''
    "INSTALLED. Games: $GamesText. Exe state: $ExeState. careerdb: $XmlState. CE party: $(Get-PartySize). H2 mode: $(Get-H2Mode)."
    'Start MCC from Steam and choose "Play Halo: MCC without anti-cheat" (EAC must be off for any mod).'
    if ($GamesText -match 'H2') {
        'Halo 2 support is experimental. It starts in observe mode; run advanced\Set-H2-Mode-Coop4.cmd only when the group is ready to test it.'
        if ($GamesText -match 'CE') { 'Restart MCC when switching between Halo CE and Halo 2.' }
    }
    Write-HashRecord
}

if ($Action -eq 'SetPlayers') {
    if (-not $Players) { throw 'Give -Players 2, 3 or 4.' }
    Set-PartySize $Players
    "Party size set to $Players. Every PC in the game must use the same number. It applies the next time MCC starts."
    return
}
if ($Action -eq 'SetH2Mode') {
    if (-not $Mode) { throw 'Give -Mode off, observe or coop4.' }
    Set-H2ModeValue $Mode
    "Halo 2 mode set to $Mode. It applies the next time MCC starts (the mode is read when halo2.dll loads)."
    return
}

if ($Action -eq 'Status') {
    $root = $null
    $statusError = ''
    if ($McCRoot) {
        try { $root = Resolve-MccRoot $McCRoot } catch { $statusError = $_.Exception.Message }
    } else {
        $root = Find-MccRoot
    }
    if (-not $root) {
        $why = if ($statusError) { $statusError } else { 'MCC was not found in the usual Steam library locations.' }
        $r = [ordered]@{
            schema = 'mcc-coop4-status/1'; version = $packageVersion; mccFound = $false
            exeState = 'missing'; careerdbState = 'missing'
            ce = [ordered]@{ installed = $false; ready = $false; partyPlayers = (Get-PartySize); version = '' }
            h2 = [ordered]@{ installed = $false; ready = $false; mode = (Get-H2Mode); version = '' }
            installedGames = @(); ready = $false; recommended = 'install-both'; notes = @($why)
        }
        $r | ConvertTo-Json -Depth 8
        return
    }
    $s = Get-StatusObject $root
    Write-StatusHuman $s
    $s | ConvertTo-Json -Depth 8
    foreach ($n in $s.notes) { "NOTE $n" }
    return
}

$root = Resolve-MccRoot $McCRoot
$bin = Join-Path $root $binRel
$exePath = Join-Path $root $mccExeRel
$xmlPath = Join-Path $root $careerdbRel
$halo1Path = Join-Path $root $halo1Rel
$halo2Path = Join-Path $root $halo2Rel
$receipts = Get-ReceiptSet $bin
$exe = Get-ExeAnalysis $exePath
$xml = Get-XmlAnalysis $xmlPath
$halo1 = Get-Halo1Analysis $halo1Path
$halo2 = Get-Halo2Analysis $halo2Path
$wts = Get-WtsState $bin $receipts
$h2dll = Get-H2DllState $bin $receipts
$dsound = Get-DsoundState $bin $receipts
$presence = Get-Presence $exe $xml $halo1 $h2dll $dsound $wts $receipts

Assert-MccClosed

if ($Action -eq 'Install') {
    if (-not $Games) { $Games = 'CE' }

    if ($wts.kind -eq 'alpharing') {
        throw "AlphaRing's wtsapi32.dll is installed (sha256 $($wts.sha256)). It conflicts with MCC Co-op 4; uninstall AlphaRing first. Nothing changed."
    }
    if ($wts.kind -eq 'foreign') {
        throw "A wtsapi32.dll that is not MCC Co-op 4 is already in $bin (sha256 $($wts.sha256), $($wts.label)). MCC Co-op 4 will not install next to an unidentified WTS module. Move it away first; nothing changed."
    }
    if ($exe.state -eq 'missing') { throw 'MCC-Win64-Shipping.exe was not found. Is this a complete MCC install? Nothing changed.' }
    if ($exe.state -eq 'unknown') { throw "MCC-Win64-Shipping.exe is not the MCC build this beta supports (sha256 $($exe.sha256)). $($exe.detail) Nothing changed." }
    if ($exe.state -eq 'mixed') { throw "MCC-Win64-Shipping.exe has a partial patch (mixed state). $($exe.detail) Run Steam 'Verify integrity of game files', then retry. Nothing changed." }
    if ($xml.state -eq 'missing') { throw 'careerdb.xml was not found under Data\careerdb. Is this a complete MCC install? Nothing changed.' }
    if ($xml.state -eq 'unknown') { throw "careerdb.xml is not the MCC build this beta supports (sha256 $($xml.sha256)). $($xml.detail) Nothing changed." }
    if ($xml.state -eq 'mixed') { throw "careerdb.xml has a partial patch (mixed state). $($xml.detail) Run Steam 'Verify integrity of game files', then retry. Nothing changed." }

    $ceComplete = Get-CeComplete $exe $xml $halo1 $wts
    $h2Complete = Get-H2Complete $exe $xml $halo2 $h2dll $wts $dsound
    $wantCe = $false
    $wantH2 = $false

    $exeHasCe = ($exe.state -eq 'ce' -or $exe.state -eq 'ce+h2')
    $exeHasH2 = ($exe.state -eq 'h2' -or $exe.state -eq 'ce+h2')
    $xmlHasCe = ($xml.ceDigit -ceq '4')
    $xmlHasH2 = ($xml.h2Digit -ceq '4')
    if ($Games -ne 'Both' -and (($exeHasCe -ne $xmlHasCe) -or ($exeHasH2 -ne $xmlHasH2))) {
        throw 'MCC-Win64-Shipping.exe and careerdb.xml disagree about the installed bytes (pair mismatch). Run Install-Both.cmd to repair both games. Nothing changed.'
    }

    if ($Games -eq 'CE') {
        if ($presence.h2) {
            if (-not $h2Complete) {
                throw 'Halo 2 Co-op 4 is partially installed. Run Install-Both.cmd to repair both games, or advanced\Uninstall-H2.cmd first. Nothing changed.'
            }
            $wantH2 = $true
        }
        $wantCe = $true
    } elseif ($Games -eq 'H2') {
        if ($h2Complete) {
            # H2 is already runnable; do not touch the CE side as a side effect.
            try {
                if (-not (Test-Path -LiteralPath $modeFile)) { Set-H2ModeValue 'observe' }
            } catch { Write-Warning "Could not write the Halo 2 mode file: $($_.Exception.Message)" }
            'No byte or file changes were needed; the install was already up to date.'
            if ($presence.ce -and -not $ceComplete) {
                "NOTE Halo CE Co-op 4 is partially installed. Run Install-Both.cmd to repair both games."
            }
            return
        } else {
            if ($presence.ce) {
                if ($wts.kind -eq 'legacy') {
                    throw "$($wts.label) is installed and does not load Halo 2 Co-op 4. Run Install-Both.cmd to upgrade the CE runtime first, or advanced\Uninstall-CE.cmd. Nothing changed."
                }
                if (-not $ceComplete) {
                    throw 'Halo CE Co-op 4 is partially installed. Run Install-Both.cmd to repair both games, or advanced\Uninstall-CE.cmd. Nothing changed.'
                }
                $wantCe = $true
            }
            $wantH2 = $true
        }
    } else {
        # Both: strict, repair or install everything.
        $wantCe = $true
        $wantH2 = $true
    }

    if ($wantCe) {
        if ($halo1.state -eq 'missing') { throw 'halo1\halo1.dll is missing; install Halo CE in MCC first. Nothing changed.' }
        if ($halo1.state -eq 'unknown') { throw "halo1.dll is not a known stock or CE-patched image (sha256 $($halo1.sha256)). Steam 'Verify integrity of game files' restores it. Nothing changed." }
    }
    if ($wantH2) {
        if ($halo2.state -eq 'missing') { throw 'halo2\halo2.dll is missing; install Halo 2 in MCC first. Nothing changed.' }
        if ($halo2.state -eq 'unknown') { throw "halo2.dll is not the stock MCC 1.3528.0.0 image (sha256 $($halo2.sha256)). H2 Co-op 4 does not patch the engine; Steam 'Verify integrity of game files' restores it. Nothing changed." }
        if ($h2dll.state -eq 'foreign') {
            throw "A different h2_coop4.dll is already in $bin (sha256 $($h2dll.sha256), $(Get-ForeignHint (Join-Path $bin 'h2_coop4.dll'))). MCC Co-op 4 will not replace it. Move it away first; nothing changed."
        }
    }

    $wtsPackaged = Assert-PackagedFile 'wtsapi32.dll'
    $h2Packaged = ''
    if ($wantH2) { $h2Packaged = Assert-PackagedFile 'h2_coop4.dll' }

    $targetExeState = Get-DesiredState $wantCe $wantH2
    $exeTarget = Get-DesiredExeImage $exe $wantCe $wantH2
    $exeTargetSha = Get-BytesSha256 $exeTarget
    $expectedExeSha = Get-CombinedSha $targetExeState
    if ($exeTargetSha -ne $expectedExeSha) {
        throw "internal error: exe target hash $exeTargetSha, expected $expectedExeSha. Nothing changed."
    }
    $targetXmlState = Get-DesiredState $wantCe $wantH2
    $xmlTarget = Get-DesiredXmlImage $xml $wantCe $wantH2
    $xmlTargetSha = Get-BytesSha256 $xmlTarget
    $expectedXmlSha = Get-CombinedXmlSha $targetXmlState
    if ($xmlTargetSha -ne $expectedXmlSha) {
        throw "internal error: careerdb target hash $xmlTargetSha, expected $expectedXmlSha. Nothing changed."
    }

    $halo1Target = $null
    $halo1TargetSha = $halo1.sha256
    if ($wantCe) {
        $halo1TargetSha = $ceHalo1Sha256
        if ($halo1.state -eq 'stock') { $halo1Target = Get-Halo1Target $halo1 $true }
    } else {
        $halo1TargetSha = $stockHalo1Sha256
        if ($halo1.state -eq 'ce') { $halo1Target = Get-Halo1Target $halo1 $false }
        elseif ($halo1.state -eq 'unknown') {
            Write-Warning 'halo1.dll is in an unknown state; leaving it unchanged.'
            $halo1TargetSha = $halo1.sha256
        }
    }

    $wtsSource = Join-Path $here 'wtsapi32.dll'
    $h2Source = Join-Path $here 'h2_coop4.dll'
    $wtsBytes = if ($wts.kind -ne 'current') { [IO.File]::ReadAllBytes($wtsSource) } else { $null }
    $h2Bytes = if ($wantH2 -and $h2dll.state -ne 'current') { [IO.File]::ReadAllBytes($h2Source) } else { $null }
    $legacyLabel = Get-LegacyLabel $wts $h2dll

    $changed = 0
    $receiptChanged = $false
    $exeBeforeSha = $exe.sha256
    $xmlBeforeSha = $xml.sha256
    $halo1BeforeSha = $halo1.sha256
    $gameList = @()
    if ($wantCe) { $gameList += 'CE' }
    if ($wantH2) { $gameList += 'H2' }
    $gamesText = $gameList -join '+'

    # Preferences are best effort: a preference-file problem must not undo a
    # valid install, so write them outside the byte transaction.
    $plannedParty = Get-PartySize
    $plannedMode = Get-H2Mode
    try {
        if ($Players) { Set-PartySize $Players; $plannedParty = $Players }
        elseif (-not (Test-Path -LiteralPath $partyFile)) { Set-PartySize 4; $plannedParty = 4 }
        if ($wantH2 -and -not (Test-Path -LiteralPath $modeFile)) { Set-H2ModeValue 'observe'; $plannedMode = 'observe' }
    } catch { Write-Warning "Could not write the per-user settings: $($_.Exception.Message)" }

    $script:journal.Clear()
    try {
        if ($exeBeforeSha -ne $exeTargetSha) {
            [void](Update-FileTracked $exePath $exe.bytes $exeTarget $mccExeRel)
            $changed++
            "patched $mccExeRel`: CE=$($wantCe) H2=$($wantH2) - exe state $($exe.state) -> $targetExeState"
        }
        if ($xmlBeforeSha -ne $xmlTargetSha) {
            [void](Update-FileTracked $xmlPath $xml.bytes $xmlTarget $careerdbRel)
            $changed++
            "patched $careerdbRel`: Halo1 MaxPlayers=$([int]$wantCe * 2 + 2) Halo2 MaxPlayers=$([int]$wantH2 * 2 + 2)"
        }
        if ($null -ne $halo1Target) {
            [void](Update-FileTracked $halo1Path $halo1.bytes $halo1Target $halo1Rel)
            $changed++
            if ($wantCe) { "patched $halo1Rel`: 13 byte(s) - CE co-op player count, matchmaking and network timeouts" }
            else { "restored $halo1Rel`: 13 byte(s)" }
        }
        if ($wts.kind -ne 'current') {
            Write-FileTracked (Join-Path $bin 'wtsapi32.dll') $wtsBytes 'wtsapi32.dll'
            $changed++
            "installed wtsapi32.dll (sha256 $wtsPackaged)"
        }
        if ($wantH2) {
            if ($h2dll.state -ne 'current') {
                Write-FileTracked (Join-Path $bin 'h2_coop4.dll') $h2Bytes 'h2_coop4.dll'
                $changed++
                "installed h2_coop4.dll (sha256 $h2Packaged)"
            }
        } elseif ($h2dll.state -in @('current', 'older')) {
            [void](Remove-FileTracked (Join-Path $bin 'h2_coop4.dll') 'h2_coop4.dll')
            $changed++
            'removed h2_coop4.dll (H2 is not installed)'
        }
        if ($dsound.state -eq 'legacy') {
            [void](Remove-FileTracked (Join-Path $bin 'dsound.dll') 'dsound.dll')
            $changed++
            'removed the old H2 Co-op 4 dsound.dll loader (wtsapi32.dll now hosts it)'
        }
        $receipt = New-ReceiptObject $gamesText $gameList $exeBeforeSha $exeTargetSha $xmlBeforeSha $xmlTargetSha `
            $halo1BeforeSha $halo1TargetSha $wtsPackaged $(if ($wantH2) { $h2Packaged } else { '' }) $legacyLabel
        $receipt.ce.partyPlayers = $plannedParty
        $receipt.h2.mode = $plannedMode
        if (Update-Receipt $bin $receipts $receipt) { $receiptChanged = $true }
    } catch {
        Undo-Journal
        throw
    }

    Write-InstallResult $gamesText $targetExeState $targetXmlState ($changed -gt 0 -or $receiptChanged)
    return
}

# ---------------------------------------------------------------------------
# Uninstall
# ---------------------------------------------------------------------------
function Remove-OurProxies([string]$BinDir, [bool]$RemoveWts, [bool]$RemoveH2Dll, [bool]$RemoveDsound) {
    $removed = 0
    if ($RemoveWts -and $wts.kind -in @('current', 'legacy')) {
        [void](Remove-FileTracked (Join-Path $BinDir 'wtsapi32.dll') 'wtsapi32.dll')
        $removed++
        Write-Host 'removed wtsapi32.dll'
    } elseif ($wts.kind -eq 'foreign' -or $wts.kind -eq 'alpharing') {
        Write-Warning "Leaving a wtsapi32.dll that is not MCC Co-op 4 in place (sha256 $($wts.sha256))."
    }
    if ($RemoveH2Dll -and $h2dll.state -in @('current', 'older')) {
        [void](Remove-FileTracked (Join-Path $BinDir 'h2_coop4.dll') 'h2_coop4.dll')
        $removed++
        Write-Host 'removed h2_coop4.dll'
    } elseif ($h2dll.state -eq 'foreign') {
        Write-Warning "Leaving a h2_coop4.dll that is not MCC Co-op 4 in place (sha256 $($h2dll.sha256))."
    }
    if ($RemoveDsound -and $dsound.state -eq 'legacy') {
        [void](Remove-FileTracked (Join-Path $BinDir 'dsound.dll') 'dsound.dll')
        $removed++
        Write-Host 'removed the old H2 Co-op 4 dsound.dll loader'
    } elseif ($dsound.state -eq 'foreign') {
        Write-Warning "Leaving a dsound.dll that is not MCC Co-op 4 in place (sha256 $($dsound.sha256))."
    }
    return $removed
}

if ($Action -eq 'Uninstall') {
    if (-not $Games) { $Games = 'Both' }
    $selCe = ($Games -eq 'CE' -or $Games -eq 'Both')
    $selH2 = ($Games -eq 'H2' -or $Games -eq 'Both')

    $wtsOurs = $wts.kind -in @('current', 'legacy')
    $h2Ours = $h2dll.state -in @('current', 'older')
    $dsoundOurs = $dsound.state -eq 'legacy'

    $foreignWts = $wts.kind -eq 'alpharing' -or $wts.kind -eq 'foreign'
    $unknownShared = $exe.state -in @('unknown', 'mixed', 'missing') -or $xml.state -in @('unknown', 'mixed', 'missing')

    # Best-effort cleanup when a foreign proxy or an unknown MCC build is present.
    if ($foreignWts -or $unknownShared) {
        $changed = 0
        $script:journal.Clear()
        try {
            if (-not $unknownShared) {
                $curCe = ($exe.state -eq 'ce' -or $exe.state -eq 'ce+h2')
                $curH2 = ($exe.state -eq 'h2' -or $exe.state -eq 'ce+h2')
                $tCe = $curCe -and -not $selCe
                $tH2 = $curH2 -and -not $selH2
                $tExe = Get-DesiredExeImage $exe $tCe $tH2
                if ((Get-BytesSha256 $tExe) -ne $exe.sha256) {
                    [void](Update-FileTracked $exePath $exe.bytes $tExe $mccExeRel)
                    $changed++
                }
                $tXml = Get-DesiredXmlImage $xml $tCe $tH2
                if ((Get-BytesSha256 $tXml) -ne $xml.sha256) {
                    [void](Update-FileTracked $xmlPath $xml.bytes $tXml $careerdbRel)
                    $changed++
                }
                if (-not $tCe -and $halo1.state -eq 'ce') {
                    $t = Get-Halo1Target $halo1 $false
                    [void](Update-FileTracked $halo1Path $halo1.bytes $t $halo1Rel)
                    $changed++
                }
            }
            $changed += Remove-OurProxies $bin ($selCe -and $wtsOurs) ($selH2 -and $h2Ours) $dsoundOurs
            foreach ($r in $receipts.present) {
                $p = Join-Path $bin $r
                if (Test-Path -LiteralPath $p) { [void](Remove-FileTracked $p $r); $changed++ }
            }
        } catch {
            Undo-Journal
            throw
        }
        if ($foreignWts) {
            Write-Warning "A foreign wtsapi32.dll was left in place. MCC Co-op 4's other files were removed best-effort."
        }
        if ($unknownShared) {
            Write-Warning 'MCC game files are in an unknown or mixed state and were left unchanged. Steam "Verify integrity of game files" restores them.'
        }
        if ($changed -eq 0) { 'No MCC Co-op 4 files or bytes were present; nothing to uninstall.' }
        else { "UNINSTALLED (best effort). Games left: $(if (-not $selCe) { 'CE ' })$(if (-not $selH2) { 'H2' })." }
        return
    }

    $cePresent = $presence.ce
    $h2Present = $presence.h2
    if (($selCe -and -not $selH2 -and -not $cePresent) -or
        ($selH2 -and -not $selCe -and -not $h2Present) -or
        ($Games -eq 'Both' -and -not $cePresent -and -not $h2Present)) {
        'No MCC Co-op 4 files or bytes were needed for that game; nothing to uninstall.'
        return
    }

    $exeHasCe = ($exe.state -eq 'ce' -or $exe.state -eq 'ce+h2')
    $exeHasH2 = ($exe.state -eq 'h2' -or $exe.state -eq 'ce+h2')
    $xmlHasCe = ($xml.ceDigit -ceq '4')
    $xmlHasH2 = ($xml.h2Digit -ceq '4')
    $pairMismatch = ($exeHasCe -ne $xmlHasCe) -or ($exeHasH2 -ne $xmlHasH2)
    if ($pairMismatch -and $Games -ne 'Both') {
        throw 'MCC-Win64-Shipping.exe and careerdb.xml disagree about the installed bytes (pair mismatch). Run Install-Both.cmd to repair both games, or Uninstall.cmd to remove everything. Nothing changed.'
    }

    $targetCe = $presence.ce -and -not $selCe
    $targetH2 = $presence.h2 -and -not $selH2

    if ($targetCe) {
        $afterCe = $exeHasCe -and -not $selCe
        $afterXmlCe = $xmlHasCe -and -not $selCe
        $wtsOk = $wts.kind -in @('current', 'legacy')
        if (-not ($afterCe -and $afterXmlCe -and ($halo1.state -eq 'ce') -and $wtsOk)) {
            throw 'Removing that game would leave Halo CE Co-op 4 partially installed. Run Install-Both.cmd to repair both, or Uninstall.cmd to remove everything. Nothing changed.'
        }
    }
    if ($targetH2) {
        $afterH2 = $exeHasH2 -and -not $selH2
        $afterXmlH2 = $xmlHasH2 -and -not $selH2
        $loader = ($wts.kind -eq 'current') -or ($dsound.state -eq 'legacy')
        if (-not ($afterH2 -and $afterXmlH2 -and ($halo2.state -eq 'stock') -and ($h2dll.state -in @('current', 'older')) -and $loader)) {
            throw 'Removing that game would leave Halo 2 Co-op 4 partially installed. Run Install-Both.cmd to repair both, or Uninstall.cmd to remove everything. Nothing changed.'
        }
    }

    $exeTargetState = Get-DesiredState $targetCe $targetH2
    $xmlTargetState = $exeTargetState
    $exeTarget = Get-DesiredExeImage $exe $targetCe $targetH2
    $xmlTarget = Get-DesiredXmlImage $xml $targetCe $targetH2
    $exeTargetSha = Get-BytesSha256 $exeTarget
    $xmlTargetSha = Get-BytesSha256 $xmlTarget
    if ($exeTargetSha -ne (Get-CombinedSha $exeTargetState)) { throw "internal error: exe restore hash $exeTargetSha. Nothing changed." }
    if ($xmlTargetSha -ne (Get-CombinedXmlSha $xmlTargetState)) { throw "internal error: careerdb restore hash $xmlTargetSha. Nothing changed." }

    $halo1Target = $null
    $halo1TargetSha = $halo1.sha256
    if (-not $targetCe -and $halo1.state -eq 'ce') { $halo1Target = Get-Halo1Target $halo1 $false; $halo1TargetSha = $stockHalo1Sha256 }

    $changed = 0
    $receiptChanged = $false
    $legacyLabel = Get-LegacyLabel $wts $h2dll
    $script:journal.Clear()
    try {
        if ($exeTargetSha -ne $exe.sha256) {
            [void](Update-FileTracked $exePath $exe.bytes $exeTarget $mccExeRel)
            $changed++
            "restored $mccExeRel`: exe state $($exe.state) -> $exeTargetState"
        }
        if ($xmlTargetSha -ne $xml.sha256) {
            [void](Update-FileTracked $xmlPath $xml.bytes $xmlTarget $careerdbRel)
            $changed++
            "restored $careerdbRel`: careerdb state $($xml.state) -> $xmlTargetState"
        }
        if ($null -ne $halo1Target) {
            [void](Update-FileTracked $halo1Path $halo1.bytes $halo1Target $halo1Rel)
            $changed++
            "restored $halo1Rel`: 13 byte(s)"
        }
        $keepWts = $targetCe -or ($targetH2 -and $wts.kind -eq 'current')
        $removeWts = ($wts.kind -in @('current', 'legacy')) -and -not $keepWts
        $removeH2Dll = -not $targetH2
        $removeDsound = $dsound.state -eq 'legacy' -and ($targetH2 -eq $false -or $wts.kind -eq 'current')
        $changed += Remove-OurProxies $bin $removeWts $removeH2Dll $removeDsound
        if ($targetCe -or $targetH2) {
            $gameList = @()
            if ($targetCe) { $gameList += 'CE' }
            if ($targetH2) { $gameList += 'H2' }
            $wtsShaAfter = if ($wts.kind -in @('current', 'legacy')) { $wts.sha256 } else { '' }
            if ($targetH2 -and -not $targetCe -and -not ($wts.kind -eq 'current')) { $wtsShaAfter = '' }
            $h2ShaAfter = if ($targetH2 -and $h2dll.state -in @('current', 'older')) { $h2dll.sha256 } else { '' }
            $receipt = New-ReceiptObject ($gameList -join '+') $gameList $exe.sha256 $exeTargetSha $xml.sha256 $xmlTargetSha `
                $halo1.sha256 $halo1TargetSha $wtsShaAfter $h2ShaAfter $legacyLabel
            if (Update-Receipt $bin $receipts $receipt) { $receiptChanged = $true }
        } else {
            foreach ($r in $receipts.present) {
                $p = Join-Path $bin $r
                if (Test-Path -LiteralPath $p) { [void](Remove-FileTracked $p $r); $receiptChanged = $true }
            }
        }
    } catch {
        Undo-Journal
        throw
    }

    $left = @()
    if ($targetCe) { $left += 'CE' }
    if ($targetH2) { $left += 'H2' }
    if ($changed -eq 0 -and -not $receiptChanged) { 'No byte or file changes were needed; nothing to uninstall.' }
    ''
    if ($left.Count) { "UNINSTALLED. Games left: $($left -join '+'). Exe state: $exeTargetState. careerdb: $xmlTargetState." }
    else { "UNINSTALLED. Exe state: $exeTargetState. careerdb: $xmlTargetState. Logs and settings are kept." }
    return
}
