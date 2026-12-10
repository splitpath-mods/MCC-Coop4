# CE Co-op 4 (public beta) installer for Steam MCC, Halo: Combat Evolved campaign.
#
#   Status     (default) read-only report: is every file in the expected state?
#   Install    patch 17 bytes in three of your own MCC files and add wtsapi32.dll
#   Uninstall  undo the 17 bytes, remove wtsapi32.dll
#   SetPlayers set the party size (2, 3 or 4). Every PC in the game must use the same number.
#
# Nothing from MCC is shipped with this mod: the installer edits the copies of
# careerdb.xml, MCC-Win64-Shipping.exe and halo1.dll already on your PC, and
# checks each file's SHA-256 before and after. Every patch is reversible, so
# Uninstall works without a backup; Steam's "Verify integrity of game files"
# also restores the stock files.
#
#   powershell -ExecutionPolicy Bypass -File .\Install-CeCoop4.ps1 -Action Install
#   powershell -ExecutionPolicy Bypass -File .\Install-CeCoop4.ps1 -Action SetPlayers -Players 3
#   ... -MccRoot 'D:\SteamLibrary\steamapps\common\Halo The Master Chief Collection'
[CmdletBinding()]
param(
    [ValidateSet('Status', 'Install', 'Uninstall', 'SetPlayers')] [string]$Action = 'Status',
    [string]$MccRoot = '',
    [ValidateSet(0, 2, 3, 4)] [int]$Players = 0
)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot

# ---- the supported MCC build and the exact bytes this mod changes ----
# Each entry: file offset, stock byte, patched byte.
$files = [ordered]@{
    careerdb = @{
        rel = 'Data\careerdb\careerdb.xml'
        stock = 'b3735e3af7c6c1117d1e6d1411ade6c77b34485b9ad393135b4b3f622d2a4aca'
        patched = 'fed6097fe3f9725d28755df67053277d8c4bada8419a6413dfb1fc2fb8da9ebb'
        what = 'CE campaign lobby MaxPlayers 2 -> 4'
        bytes = @(, @(508, 0x32, 0x34))
    }
    mcc = @{
        rel = 'MCC\Binaries\Win64\MCC-Win64-Shipping.exe'
        stock = 'be70d6dcd1a884f10ceb342a7a2dcb35ee0fa43181b66a1d19c3d830e9834691'
        patched = 'd1d02adc98e93ec67c6970b7b77b85df927fb0e8a0660aa5dd89d5f885e8c193'
        what = 'CE online co-op launch path accepts more than 2 players (3 jbe -> je)'
        bytes = @(@(4922818, 0x76, 0x74), @(4957207, 0x76, 0x74), @(5320225, 0x76, 0x74))
    }
    halo1 = @{
        rel = 'halo1\halo1.dll'
        stock = '0a12dc561780f449d3f4d0df10bb8d3bc7be7840a5beb2b236f672eb6cd42e6c'
        patched = 'f8f41ce272b5fcf1d156aa8b433b68e673689a5630d584fa940b32999d7ac07a'
        what = 'co-op player count 4, matchmaking minimum 4, player-record guard, network idle timeouts 300 s'
        bytes = @(@(0x673D3, 0x02, 0x04),
                  @(0x658C2, 0x02, 0x04),
                  @(0x65914, 0x75, 0x90), @(0x65915, 0x7C, 0x90),
                  @(0xD13DC6, 0x60, 0xE0), @(0xD13DC7, 0xEA, 0x93), @(0xD13DC8, 0x00, 0x04),
                  @(0xD13EB8, 0x30, 0xE0), @(0xD13EB9, 0x75, 0x93), @(0xD13EBA, 0x00, 0x04),
                  @(0xD13EF5, 0x30, 0xE0), @(0xD13EF6, 0x75, 0x93), @(0xD13EF7, 0x00, 0x04))
    }
}
# Earlier private test builds of this same mod (replaced on Install, removed on Uninstall).
$knownModHashes = @(
    '688cc8e1b2414982baee2906f9f57757f1684540abab97d84b050dd1efe17672', '614f404a9ae13f3e011cd6d6f08ecd20224938003e8ccc2df664fc503e376cfd',
    'ff5471f3346ab17774dd06d9ccb9e8f40d8918492cd37c572324d0d65bb84582', 'a3cd8b6a4ed67f6dbdc0303e65be5bdf5adc75175556727cde406f222fa1bcef',
    '6611004fb469191ee9703f7cedb770d1e9cece0aeef6d5f1be9eddc4044850d2', '40eb32cdc10f66284d3c6dee56197bdca90c1227744a08478b8b44ff01837156',
    'cd81660640ec4caa74b4a1b507510fe7a31a0391c3cda31fefa682d053d1e92a', '8ce594a9c2556f2c2dbe2b6720912fccda755ed08aae725c76db01097023b1d0',
    '4e940ede61b50b9cd0496c0968fc144b4ce5233c1db94cc6b826c8564f783cb9', 'af02288223f6447fc782d12cbe5e48c5cb1ddc56f5800635b9004695ca5be7bd',
    '649de36171d54f58bdc0993b76f1beed3bf32311d249b9c0590fa9403a936236')
$stateDir = Join-Path $env:LOCALAPPDATA 'MccCoopResearch\CE'
$partyFile = Join-Path $stateDir 'coop4-players.txt'

function Get-BytesSha([byte[]]$b) {
    $s = [Security.Cryptography.SHA256]::Create()
    try { ([BitConverter]::ToString($s.ComputeHash($b))).Replace('-', '').ToLowerInvariant() } finally { $s.Dispose() }
}
function Get-FileSha([string]$p) { (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLowerInvariant() }

function Find-MccRoot {
    $candidates = New-Object System.Collections.Generic.List[string]
    $steam = $null
    foreach ($k in 'HKCU:\Software\Valve\Steam', 'HKLM:\SOFTWARE\WOW6432Node\Valve\Steam') {
        $v = Get-ItemProperty -Path $k -ErrorAction SilentlyContinue
        if ($v -and $v.SteamPath) { $steam = $v.SteamPath; break }
        if ($v -and $v.InstallPath) { $steam = $v.InstallPath; break }
    }
    if ($steam) {
        $steam = $steam -replace '/', '\'
        $candidates.Add($steam)
        $vdf = Join-Path $steam 'steamapps\libraryfolders.vdf'
        if (Test-Path -LiteralPath $vdf) {
            foreach ($m in [regex]::Matches([IO.File]::ReadAllText($vdf), '"path"\s+"([^"]+)"')) { $candidates.Add(($m.Groups[1].Value -replace '\\\\', '\')) }
        }
    }
    foreach ($lib in $candidates) {
        $r = Join-Path $lib 'steamapps\common\Halo The Master Chief Collection'
        if (Test-Path -LiteralPath (Join-Path $r 'MCC\Binaries\Win64\MCC-Win64-Shipping.exe')) { return $r }
    }
    return $null
}

if (-not $MccRoot) { $MccRoot = Find-MccRoot }
if ($Action -ne 'SetPlayers') {
    if (-not $MccRoot -or -not (Test-Path -LiteralPath (Join-Path $MccRoot 'MCC\Binaries\Win64\MCC-Win64-Shipping.exe'))) {
        throw "Steam MCC was not found. Pass -MccRoot '<...>\steamapps\common\Halo The Master Chief Collection'. (Only the Steam version is supported.)"
    }
    $MccRoot = (Resolve-Path -LiteralPath $MccRoot).ProviderPath.TrimEnd('\')
}
$bin = if ($MccRoot) { Join-Path $MccRoot 'MCC\Binaries\Win64' } else { $null }
$modTarget = if ($bin) { Join-Path $bin 'wtsapi32.dll' } else { $null }
$modSource = Join-Path $here 'wtsapi32.dll'
$sums = Join-Path $here 'SHA256SUMS.txt'

function Get-PackagedModSha {
    if (-not (Test-Path -LiteralPath $sums)) { throw 'SHA256SUMS.txt is missing next to the installer; re-extract the release ZIP.' }
    $m = [regex]::Match([IO.File]::ReadAllText($sums), '([0-9a-fA-F]{64})\s+\*?wtsapi32\.dll')
    if (-not $m.Success) { throw 'SHA256SUMS.txt has no wtsapi32.dll line.' }
    $m.Groups[1].Value.ToLowerInvariant()
}
function Get-PartySize {
    if (Test-Path -LiteralPath $partyFile) { $t = ([IO.File]::ReadAllText($partyFile)).Trim(); if ($t -match '^[234]$') { return [int]$t } }
    return 4
}
function Set-PartySize([int]$n) {
    New-Item -ItemType Directory -Force -Path $stateDir | Out-Null
    [IO.File]::WriteAllText($partyFile, [string]$n)
    if ((Get-PartySize) -ne $n) { throw 'Party size readback mismatch.' }
}
function Assert-MccClosed {
    if (@(Get-Process -Name 'MCC-Win64-Shipping', 'MCCLauncher', 'mcclauncher' -ErrorAction SilentlyContinue).Count) { throw 'Close MCC completely first (check the tray / Task Manager).' }
}
# State of one patched file: stock | patched | unknown (with the hash)
function Get-PatchState($f) {
    $p = Join-Path $MccRoot $f.rel
    if (-not (Test-Path -LiteralPath $p)) { return @{ state = 'missing'; sha = '' } }
    $h = Get-FileSha $p
    if ($h -eq $f.stock) { return @{ state = 'stock'; sha = $h } }
    if ($h -eq $f.patched) { return @{ state = 'patched'; sha = $h } }
    return @{ state = 'unknown'; sha = $h }
}
function Set-Patch($f, [bool]$apply) {
    $p = Join-Path $MccRoot $f.rel
    [byte[]]$b = [IO.File]::ReadAllBytes($p)
    $from = Get-BytesSha $b
    $want = if ($apply) { $f.patched } else { $f.stock }
    if ($from -eq $want) { return 0 }
    if ($from -ne $(if ($apply) { $f.stock } else { $f.patched })) { throw "$($f.rel) is not in a known state ($from); nothing changed." }
    $changed = 0
    foreach ($e in $f.bytes) {
        $old = if ($apply) { $e[1] } else { $e[2] }; $new = if ($apply) { $e[2] } else { $e[1] }
        if ($b[$e[0]] -ne $old) { throw "$($f.rel): unexpected byte at 0x$('{0:X}' -f $e[0]); nothing changed." }
        $b[$e[0]] = [byte]$new; $changed++
    }
    if ((Get-BytesSha $b) -ne $want) { throw "$($f.rel): patched result has the wrong hash; nothing changed." }
    $tmp = $p + '.coop4-' + [guid]::NewGuid().ToString('N')
    try {
        $s = [IO.File]::Open($tmp, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
        try { $s.Write($b, 0, $b.Length); $s.Flush($true) } finally { $s.Dispose() }
        if ((Get-FileSha $tmp) -ne $want) { throw "$($f.rel): temporary copy verification failed; nothing changed." }
        Assert-MccClosed
        if ((Get-FileSha $p) -ne $from) { throw "$($f.rel) changed while preparing; nothing changed." }
        [IO.File]::Replace($tmp, $p, [NullString]::Value)
        $tmp = $null
    } finally { if ($tmp -and (Test-Path -LiteralPath $tmp)) { Remove-Item -LiteralPath $tmp -Force } }
    if ((Get-FileSha $p) -ne $want) { throw "$($f.rel): readback mismatch after writing." }
    return $changed
}
function Get-ModState {
    if (-not (Test-Path -LiteralPath $modTarget)) { return 'absent' }
    $h = Get-FileSha $modTarget
    if ((Test-Path -LiteralPath $modSource) -and $h -eq (Get-PackagedModSha)) { return 'installed' }
    if ($knownModHashes -contains $h) { return 'older_coop4' }
    $receipt = Join-Path $bin 'kit11-install.json'
    if (Test-Path -LiteralPath $receipt) { try { if (([IO.File]::ReadAllText($receipt) | ConvertFrom-Json).modSha256 -eq $h) { return 'older_coop4' } } catch {} }
    $receipt = Join-Path $bin 'ce-coop4-install.json'
    if (Test-Path -LiteralPath $receipt) { try { if (([IO.File]::ReadAllText($receipt) | ConvertFrom-Json).modSha256 -eq $h) { return 'older_coop4' } } catch {} }
    return 'foreign'
}
function Get-Status {
    $r = [ordered]@{ mccFound = [bool]$MccRoot }
    $ok = $true
    foreach ($k in $files.Keys) { $s = Get-PatchState $files[$k]; $r[$k] = $s.state; if ($s.state -eq 'unknown' -or $s.state -eq 'missing') { $r["${k}Sha256"] = $s.sha }; if ($s.state -ne 'patched') { $ok = $false } }
    $r.mod = Get-ModState
    if ($r.mod -ne 'installed') { $ok = $false }
    $r.partyPlayers = Get-PartySize
    $r.ready = $ok
    $r.logs = '%LOCALAPPDATA%\MccCoopResearch\CE\Logs'
    $r
}

if ($Action -eq 'SetPlayers') {
    if (-not $Players) { throw 'Give -Players 2, 3 or 4.' }
    Set-PartySize $Players
    "Party size set to $Players. Every PC in the game must use the same number. It applies the next time MCC starts."
    return
}
if ($Action -eq 'Status') {
    $s = Get-Status
    $s | ConvertTo-Json
    if (-not $s.ready) {
        foreach ($k in $files.Keys) {
            if ($s[$k] -eq 'unknown') { "NOTE $($files[$k].rel) is a different MCC build than this beta supports (probably an MCC update). The mod cannot be installed until it is updated for that build." }
        }
    }
    return
}

Assert-MccClosed
if ($Action -eq 'Install') {
    if (-not (Test-Path -LiteralPath $modSource)) { throw 'wtsapi32.dll is missing next to the installer; re-extract the release ZIP.' }
    $modSha = Get-PackagedModSha
    if ((Get-FileSha $modSource) -ne $modSha) { throw 'wtsapi32.dll does not match SHA256SUMS.txt; re-download the release.' }
    # check everything before changing anything
    foreach ($k in $files.Keys) {
        $s = Get-PatchState $files[$k]
        if ($s.state -eq 'missing') { throw "$($files[$k].rel) not found; is this a complete MCC install with Halo CE?" }
        if ($s.state -eq 'unknown') { throw "$($files[$k].rel) is not the MCC build this beta supports (sha256 $($s.sha)). Nothing changed. If MCC just updated, wait for a new release." }
    }
    $ms = Get-ModState
    if ($ms -eq 'foreign') { throw "A different wtsapi32.dll is already in $bin (another mod?). Move it away first; nothing changed." }
    $total = 0
    foreach ($k in $files.Keys) { $n = Set-Patch $files[$k] $true; $total += $n; "patched $($files[$k].rel): $n byte(s) - $($files[$k].what)" }
    if ($ms -ne 'installed') {
        $tmp = $modTarget + '.coop4-' + [guid]::NewGuid().ToString('N')
        Copy-Item -LiteralPath $modSource -Destination $tmp
        if ((Get-FileSha $tmp) -ne $modSha) { Remove-Item -LiteralPath $tmp -Force; throw 'Copy verification failed.' }
        if (Test-Path -LiteralPath $modTarget) { Remove-Item -LiteralPath $modTarget -Force }
        Move-Item -LiteralPath $tmp -Destination $modTarget
    }
    if ((Get-ModState) -ne 'installed') { throw 'wtsapi32.dll readback mismatch.' }
    [ordered]@{ modSha256 = $modSha; installedAtUtc = (Get-Date).ToUniversalTime().ToString('o') } | ConvertTo-Json |
        Set-Content -LiteralPath (Join-Path $bin 'ce-coop4-install.json') -Encoding UTF8
    if ($Players) { Set-PartySize $Players } elseif (-not (Test-Path -LiteralPath $partyFile)) { Set-PartySize 4 }
    ''
    "INSTALLED. Party size: $(Get-PartySize) (every PC must match; change with Set-Players-N.cmd)."
    'Start MCC from Steam and choose "Play Halo: MCC without anti-cheat" (EAC must be off for any mod).'
    return
}
# Uninstall
$ms = Get-ModState
if ($ms -in @('installed', 'older_coop4')) { Remove-Item -LiteralPath $modTarget -Force; 'removed wtsapi32.dll' }
elseif ($ms -eq 'foreign') { Write-Warning 'Leaving a wtsapi32.dll that is not this mod in place.' }
foreach ($r in 'ce-coop4-install.json', 'kit11-install.json') { $p = Join-Path $bin $r; if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Force } }
foreach ($k in $files.Keys) {
    $s = Get-PatchState $files[$k]
    if ($s.state -eq 'patched') { $n = Set-Patch $files[$k] $false; "restored $($files[$k].rel): $n byte(s)" }
    elseif ($s.state -eq 'unknown') { Write-Warning "$($files[$k].rel) is in an unknown state; left unchanged (Steam 'Verify integrity of game files' restores it)." }
}
'UNINSTALLED. Logs are kept in %LOCALAPPDATA%\MccCoopResearch\CE\Logs.'
