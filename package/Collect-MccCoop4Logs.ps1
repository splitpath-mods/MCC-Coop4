# Packs your MCC Co-op 4 logs (Halo CE and Halo 2) into one ZIP on your Desktop,
# ready to attach to a GitHub issue. Read-only: nothing in MCC, the logs or the
# config is changed.
#
# What goes in the ZIP:
#   - the newest CE coop4-*.jsonl logs and H2 h2coop4-*.jsonl logs
#     (default: from the last 24 hours, at most 6 of each)
#   - summary.txt: installer and mod versions, install states, CE party size,
#     H2 mode, Windows build, and a short digest of each log (crashes,
#     refusals, canaries, engine loads)
# What never goes in: your PC name, Windows user name, IP address, MCC folder
# path or Steam/Xbox ids. This script checks every file for your user name, PC
# name and the MCC path before packing and removes any it finds.
#
#   powershell -ExecutionPolicy Bypass -File .\Collect-MccCoop4Logs.ps1
#   ... -Hours 72 -MaxFiles 10
[CmdletBinding()]
param(
    [int]$Hours = 24,
    [int]$MaxFiles = 6,
    # Overrides for tests (defaults are the per-user MCC Co-op 4 folders).
    [string]$CeLogDir = '',
    [string]$H2LogDir = '',
    [string]$OutDir = '',
    [string]$McCRoot = '',
    [string]$StateDir = ''
)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
if (-not $CeLogDir) { $CeLogDir = Join-Path $env:LOCALAPPDATA 'MccCoopResearch\CE\Logs' }
if (-not $H2LogDir) { $H2LogDir = Join-Path $env:LOCALAPPDATA 'MccCoopResearch\H2\Logs' }
$since = (Get-Date).AddHours(-$Hours)

function Get-NewestLogs([string]$Dir, [string]$Filter) {
    if (-not $Dir -or -not (Test-Path -LiteralPath $Dir)) { return @() }
    return @(Get-ChildItem -LiteralPath $Dir -Filter $Filter -File -ErrorAction SilentlyContinue |
             Where-Object { $_.LastWriteTime -ge $since } |
             Sort-Object LastWriteTime -Descending | Select-Object -First $MaxFiles)
}
$ceLogs = Get-NewestLogs $CeLogDir 'coop4-*.jsonl'
$h2Logs = Get-NewestLogs $H2LogDir 'h2coop4-*.jsonl'
if (-not $ceLogs.Count -and -not $h2Logs.Count) {
    throw "No MCC Co-op 4 logs from the last $Hours hours (CE: $CeLogDir; H2: $H2LogDir). Use -Hours to look further back. Has MCC been started with the mod installed?"
}

$stamp = (Get-Date).ToUniversalTime().ToString('yyyyMMdd-HHmmss') + 'Z'
$work = Join-Path ([IO.Path]::GetTempPath()) "mcc-coop4-logs-$stamp"
New-Item -ItemType Directory -Force -Path $work | Out-Null
try {
    # Words that must not leave this PC (checked case-insensitively).
    $secrets = New-Object System.Collections.Generic.List[string]
    foreach ($s in @($env:USERNAME, $env:COMPUTERNAME, $env:USERPROFILE, $McCRoot, $StateDir, $CeLogDir, $H2LogDir)) {
        if ($s -and $s.Length -ge 2) { $secrets.Add($s) }
    }
    $secrets = @($secrets | Select-Object -Unique)
    $redactions = 0
    function Hide-Secrets([string]$Text) {
        foreach ($s in $secrets) {
            $pattern = [regex]::Escape($s)
            $n = [regex]::Matches($Text, $pattern, 'IgnoreCase').Count
            if ($n) {
                $Text = [regex]::Replace($Text, $pattern, '<redacted>', 'IgnoreCase')
                $script:redactions += $n
            }
        }
        return $Text
    }

    $summary = New-Object System.Collections.Generic.List[string]
    $summary.Add("MCC Co-op 4 log bundle, created $stamp (UTC)")
    $summary.Add("Windows: $([Environment]::OSVersion.Version)")

    $installer = Join-Path $here 'Install-MccCoop4.ps1'
    if (Test-Path -LiteralPath $installer) {
        try {
            $arguments = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $installer, '-Action', 'Status')
            if ($McCRoot) { $arguments += @('-McCRoot', $McCRoot) }
            if ($StateDir) { $arguments += @('-StateDir', $StateDir) }
            $st = (& powershell @arguments 2>$null | Out-String)
            $json = [regex]::Match($st, '(?s)\{.*\}').Value
            if ($json) {
                $o = $json | ConvertFrom-Json
                $summary.Add("Installer: $($o.version)")
                $summary.Add("Install status: found=$($o.mccFound) exe=$($o.exeState) careerdb=$($o.careerdbState) halo1=$($o.halo1State) halo2=$($o.halo2State)")
                $ceLine = "  CE: installed=$($o.ce.installed) ready=$($o.ce.ready) version=$($o.ce.version) party=$($o.ce.partyPlayers)"
                $h2Line = "  H2: installed=$($o.h2.installed) ready=$($o.h2.ready) version=$($o.h2.version) mode=$($o.h2.mode)"
                $summary.Add($ceLine)
                $summary.Add($h2Line)
                $summary.Add("  wtsapi32=$($o.wtsapi32.state) $($o.wtsapi32.label); h2_coop4=$($o.h2Coop4.state); dsound=$($o.dsound.state); coexistence=$($o.coexistence)")
                if ($o.exeSha256) { $summary.Add("  exeSha256 = $($o.exeSha256)") }
                if ($o.careerdbSha256) { $summary.Add("  careerdbSha256 = $($o.careerdbSha256)") }
                if ($o.halo1Sha256) { $summary.Add("  halo1Sha256 = $($o.halo1Sha256)") }
                if ($o.exeDetail) { $summary.Add("  exe: $($o.exeDetail)") }
                if ($o.careerdbDetail) { $summary.Add("  careerdb: $($o.careerdbDetail)") }
                foreach ($n in @($o.notes)) { if ($n) { $summary.Add("  NOTE $n") } }
            }
        } catch { $summary.Add("Install status: could not be read ($($_.Exception.Message))") }
    } else {
        $summary.Add('Install status: Install-MccCoop4.ps1 was not found next to this collector.')
    }

    if (-not $ceLogs.Count) { $summary.Add("CE logs: none from the last $Hours hours.") }
    if (-not $h2Logs.Count) { $summary.Add("H2 logs: none from the last $Hours hours.") }
    $summary.Add('')

    foreach ($f in $ceLogs) {
        $text = [IO.File]::ReadAllText($f.FullName)
        $text = Hide-Secrets $text
        [IO.File]::WriteAllText((Join-Path $work $f.Name), $text)
        $lines = $text -split "`n" | Where-Object { $_.Trim() }
        $ev = @{}; $refused = @(); $exceptions = 0; $last = ''; $version = '?'; $role = '?'
        foreach ($l in $lines) {
            $m = [regex]::Match($l, '"event":"([^"]+)"'); if (-not $m.Success) { continue }
            $e = $m.Groups[1].Value; $ev[$e] = 1 + [int]$ev[$e]; $last = $e
            if ($e -eq 'coop4_start') { $version = [regex]::Match($l, '"version":"([^"]+)"').Groups[1].Value }
            if ($e -eq 'refused') { $refused += [regex]::Match($l, '"reason":"([^"]+)"').Groups[1].Value }
            if ($e -eq 'exception') { $exceptions++ }
            if ($e -eq 'engine_state') { $r = [regex]::Match($l, '"role":(-?\d+)'); if ($r.Success) { $role = $r.Groups[1].Value } }
        }
        $summary.Add("CE $($f.Name)  ($([math]::Round($f.Length / 1KB)) KB, last written $($f.LastWriteTime.ToUniversalTime().ToString('yyyy-MM-dd HH:mm'))Z)")
        $summary.Add("  version $version, player slot (0 = host) $role, $($lines.Count) lines, canaries $([int]$ev['canary']), exceptions $exceptions")
        if ($refused.Count) { $summary.Add("  MOD DISABLED: $($refused -join ', ')") }
        if ($last -ne 'process_exit') { $summary.Add("  log ends with '$last' (no clean exit: crash, forced close, or MCC still running)") }
        foreach ($e in 'client_dropped', 'session_callback', 'sim_stalled', 'log_dropped', 'log_cap_reached') { if ($ev[$e]) { $summary.Add("  $e x$($ev[$e])") } }
    }

    $watch = @('h2coop4_start', 'system_info', 'loader_notify', 'halo2_loaded', 'halo2_unloaded', 'engine_scaffold',
               'patch_applied', 'patch_check', 'hook_state', 'h2_coop4_ready', 'refused', 'rollback',
               'exception', 'log_dropped', 'log_cap_reached', 'process_exit')
    foreach ($f in $h2Logs) {
        $text = [IO.File]::ReadAllText($f.FullName)
        $text = Hide-Secrets $text
        [IO.File]::WriteAllText((Join-Path $work $f.Name), $text)
        $lines = $text -split "`n" | Where-Object { $_.Trim() }
        $ev = @{}; $refused = @(); $exceptions = 0; $last = ''; $version = '?'; $verified = ''
        foreach ($l in $lines) {
            $m = [regex]::Match($l, '"event":"([^"]+)"'); if (-not $m.Success) { continue }
            $e = $m.Groups[1].Value; $ev[$e] = 1 + [int]$ev[$e]; $last = $e
            if ($e -eq 'h2coop4_start') { $version = [regex]::Match($l, '"version":"([^"]+)"').Groups[1].Value }
            if ($e -eq 'refused') { $refused += [regex]::Match($l, '"reason":"([^"]+)"').Groups[1].Value }
            if ($e -eq 'exception') { $exceptions++ }
            if ($e -eq 'halo2_loaded') { $verified = [regex]::Match($l, '"verified":(true|false)').Groups[1].Value }
        }
        $summary.Add("H2 $($f.Name)  ($([math]::Round($f.Length / 1KB)) KB, last written $($f.LastWriteTime.ToUniversalTime().ToString('yyyy-MM-dd HH:mm'))Z)")
        $summary.Add("  version $version, $($lines.Count) lines, halo2 verified='$verified', exceptions $exceptions")
        foreach ($e in $watch) { if ($ev[$e]) { $summary.Add("  $e x$([int]$ev[$e])") } }
        if ($refused.Count) { $summary.Add("  MOD DISABLED: $($refused -join ', ')") }
        if ($last -ne 'process_exit') { $summary.Add("  log ends with '$last' (no clean exit: crash, forced close, or MCC still running)") }
    }

    if ($redactions) {
        $summary.Add('')
        $summary.Add("$redactions occurrence(s) of this PC's user name, computer name, MCC path or state path were replaced with <redacted>.")
    }
    $summaryText = Hide-Secrets ($summary -join "`r`n")
    [IO.File]::WriteAllText((Join-Path $work 'summary.txt'), $summaryText, (New-Object -TypeName System.Text.UTF8Encoding -ArgumentList $false))

    if (-not $OutDir) { $OutDir = [Environment]::GetFolderPath('Desktop') }
    if (-not $OutDir -or -not (Test-Path -LiteralPath $OutDir)) { $OutDir = $PSScriptRoot }
    $zip = Join-Path $OutDir "MCC-Coop4-logs-$stamp.zip"
    Compress-Archive -Path (Join-Path $work '*') -DestinationPath $zip -CompressionLevel Optimal
    ''
    $summaryText
    ''
    $mb = [math]::Round((Get-Item -LiteralPath $zip).Length / 1MB, 1)
    "Created $zip ($mb MB)"
    if ($mb -gt 25) { 'GitHub attachments are limited to 25 MB: run again with -MaxFiles 2, or share the ZIP through a file host and link it.' }
    'Attach it to your GitHub issue. If other players were in the same game, ask them to run this too.'
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
}
