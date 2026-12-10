# Builds the DLL (all tests) and packs the release ZIP that players download:
#   build\dist\CE-Coop4-<version>.zip
# Pass the same arguments as Build.ps1 (-Zig, -EngineForTest).
param([string]$Zig = '', [string]$EngineForTest = '')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$buildArgs = @{}
if ($Zig) { $buildArgs.Zig = $Zig }
if ($EngineForTest) { $buildArgs.EngineForTest = $EngineForTest }
& (Join-Path $root 'Build.ps1') @buildArgs
$rel = Join-Path $root 'build\release'
$info = Get-Content -Raw (Join-Path $rel 'build-info.json') | ConvertFrom-Json
$name = "CE-Coop4-$($info.version)"
$stage = Join-Path $root "build\dist\$name"
if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
New-Item -ItemType Directory -Force -Path (Join-Path $stage 'licenses') | Out-Null
Copy-Item (Join-Path $rel 'wtsapi32.dll'), (Join-Path $rel 'SHA256SUMS.txt') $stage
Copy-Item (Join-Path $root 'package\*') $stage
Copy-Item (Join-Path $root 'LICENSE') (Join-Path $stage 'licenses\LICENSE-GPL-3.0.txt')
Copy-Item (Join-Path $root 'third_party\minhook\LICENSE.txt') (Join-Path $stage 'licenses\MinHook-LICENSE.txt')
Copy-Item (Join-Path $root 'third_party\imgui\LICENSE.txt') (Join-Path $stage 'licenses\DearImGui-LICENSE.txt')
@"
CE Co-op 4 $($info.version) - public beta
Four-player online co-op for the Halo: CE campaign in Steam MCC 1.3528.0.0.

1. Close MCC. Double-click Install.cmd.
2. Every player: Set-Players-2/3/4.cmd with the number of players in the game (all the same).
3. Start MCC from Steam with "Play without anti-cheat".
4. Something went wrong? Close MCC, run Collect-Logs.cmd, attach the ZIP to a GitHub issue.
Uninstall.cmd undoes everything. Status.cmd shows what is installed.

Source code, documentation and bug reports: see the project's GitHub page.
wtsapi32.dll SHA-256: $($info.sha256)
License: GPL-3.0 (licenses\). Not affiliated with Microsoft or Halo Studios.
"@ | Set-Content -LiteralPath (Join-Path $stage 'README.txt') -Encoding UTF8
$zip = Join-Path $root "build\dist\$name.zip"
if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip -Force }
Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $zip -CompressionLevel Optimal
$zipHash = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
"$zipHash  $name.zip" | Set-Content -LiteralPath "$zip.sha256" -Encoding ASCII
"RELEASE $zip"
"zip sha256 $zipHash"
"dll sha256 $($info.sha256)"
