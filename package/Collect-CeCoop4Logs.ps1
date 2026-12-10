# Packs your CE Co-op 4 logs into one ZIP on your Desktop, ready to attach to a
# GitHub issue. Read-only: nothing in MCC or the logs folder is changed.
#
# What goes in the ZIP:
#   - the newest coop4-*.jsonl logs (default: from the last 24 hours, at most 6)
#   - summary.txt: mod version, which files are patched, party size, Windows
#     build, and a short digest of each log (crashes, refusals, desync checks)
# What never goes in: your PC name, Windows user name, IP address, MCC folder
# path or Steam/Xbox ids. The mod does not log them; this script checks the
# logs for your user name and PC name before packing and removes any it finds.
#
#   powershell -ExecutionPolicy Bypass -File .\Collect-CeCoop4Logs.ps1
#   ... -Hours 72 -MaxFiles 10
param([int]$Hours = 24, [int]$MaxFiles = 6)
$ErrorActionPreference = 'Stop'
$logDir = Join-Path $env:LOCALAPPDATA 'MccCoopResearch\CE\Logs'
if (-not (Test-Path -LiteralPath $logDir)) { throw "No logs folder ($logDir). Has MCC been started with the mod installed?" }
$since = (Get-Date).AddHours(-$Hours)
$logs = @(Get-ChildItem -LiteralPath $logDir -Filter 'coop4-*.jsonl' | Where-Object { $_.LastWriteTime -ge $since } |
          Sort-Object LastWriteTime -Descending | Select-Object -First $MaxFiles)
if (-not $logs.Count) { throw "No logs from the last $Hours hours. Use -Hours to look further back." }

$stamp = (Get-Date).ToUniversalTime().ToString('yyyyMMdd-HHmmss') + 'Z'
$work = Join-Path ([IO.Path]::GetTempPath()) "ce-coop4-logs-$stamp"
New-Item -ItemType Directory -Force -Path $work | Out-Null
try {
    # Words that must not leave this PC (checked case-insensitively).
    $secrets = @($env:USERNAME, $env:COMPUTERNAME) | Where-Object { $_ -and $_.Length -ge 3 } | Select-Object -Unique
    $summary = New-Object System.Collections.Generic.List[string]
    $summary.Add("CE Co-op 4 log bundle, created $stamp (UTC)")
    $summary.Add("Windows: $([Environment]::OSVersion.Version)")
    $installer = Join-Path $PSScriptRoot 'Install-CeCoop4.ps1'
    if (Test-Path -LiteralPath $installer) {
        try {
            $st = (& powershell -NoProfile -ExecutionPolicy Bypass -File $installer -Action Status 2>$null | Out-String)
            $json = [regex]::Match($st, '(?s)\{.*\}').Value
            if ($json) {
                $o = $json | ConvertFrom-Json
                $summary.Add("Install status: ready=$($o.ready) mod=$($o.mod) careerdb=$($o.careerdb) mcc=$($o.mcc) halo1=$($o.halo1) party=$($o.partyPlayers)")
                foreach ($k in 'careerdbSha256', 'mccSha256', 'halo1Sha256') { if ($o.$k) { $summary.Add("  $k = $($o.$k)") } }
            }
        } catch { $summary.Add("Install status: could not be read ($($_.Exception.Message))") }
    }
    $summary.Add('')
    $redactions = 0
    foreach ($f in $logs) {
        $text = [IO.File]::ReadAllText($f.FullName)
        foreach ($s in $secrets) {
            $pattern = [regex]::Escape($s)
            $n = [regex]::Matches($text, $pattern, 'IgnoreCase').Count
            if ($n) { $text = [regex]::Replace($text, $pattern, '<redacted>', 'IgnoreCase'); $redactions += $n }
        }
        [IO.File]::WriteAllText((Join-Path $work $f.Name), $text)
        # digest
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
        $summary.Add("$($f.Name)  ($([math]::Round($f.Length / 1KB)) KB, last written $($f.LastWriteTime.ToUniversalTime().ToString('yyyy-MM-dd HH:mm'))Z)")
        $summary.Add("  version $version, player slot (0 = host) $role, $($lines.Count) lines, canaries $([int]$ev['canary']), exceptions $exceptions")
        if ($refused.Count) { $summary.Add("  MOD DISABLED: $($refused -join ', ')") }
        if ($last -ne 'process_exit') { $summary.Add("  log ends with '$last' (no clean exit: crash, forced close, or MCC still running)") }
        foreach ($e in 'client_dropped', 'session_callback', 'sim_stalled', 'log_dropped', 'log_cap_reached') { if ($ev[$e]) { $summary.Add("  $e x$($ev[$e])") } }
    }
    if ($redactions) { $summary.Add(''); $summary.Add("$redactions occurrence(s) of this PC's user or computer name were replaced with <redacted>.") }
    $summary | Set-Content -LiteralPath (Join-Path $work 'summary.txt') -Encoding UTF8

    $desktop = [Environment]::GetFolderPath('Desktop')
    if (-not $desktop -or -not (Test-Path -LiteralPath $desktop)) { $desktop = $PSScriptRoot }
    $zip = Join-Path $desktop "CE-Coop4-logs-$stamp.zip"
    Compress-Archive -Path (Join-Path $work '*') -DestinationPath $zip -CompressionLevel Optimal
    ''
    $summary | ForEach-Object { $_ }
    ''
    $mb = [math]::Round((Get-Item -LiteralPath $zip).Length / 1MB, 1)
    "Created $zip ($mb MB)"
    if ($mb -gt 25) { 'GitHub attachments are limited to 25 MB: run again with -MaxFiles 2, or share the ZIP through a file host and link it.' }
    'Attach it to your GitHub issue. If other players were in the same game, ask them to run this too.'
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
}
