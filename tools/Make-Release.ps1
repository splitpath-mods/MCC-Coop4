# Build/test both components and create a deterministic player archive.
param([string]$Zig = '', [string]$EngineForTest = '', [string]$Halo2ForTest = '')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$buildArgs = @{}
foreach ($key in @('Zig','EngineForTest','Halo2ForTest')) {
    $value = Get-Variable -Name $key -ValueOnly
    if ($value) { $buildArgs[$key] = $value }
}
& (Join-Path $root 'Build.ps1') @buildArgs
$rel = Join-Path $root 'build\release'
$info = Get-Content -Raw (Join-Path $rel 'build-info.json') | ConvertFrom-Json
$name = "MCC-Coop4-$($info.version)"
$dist = Join-Path $root 'build\dist'
New-Item -ItemType Directory -Force -Path $dist | Out-Null
$zip = Join-Path $dist "$name.zip"
# Map source paths directly to archive entries; package scripts must sit beside DLLs.
$personalRoots = @($root, [Environment]::GetFolderPath('UserProfile')) | Where-Object { $_ }
$entries = @{}
foreach ($file in Get-ChildItem -LiteralPath (Join-Path $root 'package') -File -Recurse) {
    $relative = $file.FullName.Substring((Join-Path $root 'package').Length + 1).Replace('\','/')
    $entries[$relative] = $file.FullName
}
foreach ($file in @('wtsapi32.dll','h2_coop4.dll','SHA256SUMS.txt','build-info.json')) { $entries[$file] = Join-Path $rel $file }
foreach ($file in @('LICENSE','THIRD-PARTY-NOTICES.md')) { $entries[$file] = Join-Path $root $file }
$entries['licenses/MinHook-LICENSE.txt'] = Join-Path $root 'third_party\minhook\LICENSE.txt'
$entries['licenses/DearImGui-LICENSE.txt'] = Join-Path $root 'third_party\imgui\LICENSE.txt'
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$stream = [IO.File]::Open($zip,[IO.FileMode]::Create)
try {
    $archive = [IO.Compression.ZipArchive]::new($stream,[IO.Compression.ZipArchiveMode]::Create,$true)
    try {
        $names = [string[]]@($entries.Keys)
        [Array]::Sort($names,[StringComparer]::Ordinal)
        foreach ($entryName in $names) {
            if ($entryName -match '(?i)(^|/)(obj|research|work)(/|[._-]|$)|\.(pdb|obj|o)$') { throw "Forbidden release entry: $entryName" }
            $bytes = [IO.File]::ReadAllBytes($entries[$entryName])
            # Scan binaries too: embedded build paths are leaks as well.
            foreach ($encoding in @([Text.Encoding]::UTF8,[Text.Encoding]::Unicode)) {
                $text = $encoding.GetString($bytes)
                foreach ($personalRoot in $personalRoots) {
                    if ($text.IndexOf($personalRoot,[StringComparison]::OrdinalIgnoreCase) -ge 0 -or
                        $text.IndexOf($personalRoot.Replace('\','/'),[StringComparison]::OrdinalIgnoreCase) -ge 0) {
                        throw "Local workspace/profile path in release entry: $entryName"
                    }
                }
                if ($text -match '(?i)[a-z]:[\\/]Users[\\/][^\\/\s]+|/Users/[^/\s]+|/home/[^/\s]+|\\\\[^\\\s]+\\Users\\') {
                    throw "Personal path in release entry: $entryName"
                }
            }
            $entry = $archive.CreateEntry($entryName,[IO.Compression.CompressionLevel]::Optimal)
            $entry.LastWriteTime = [DateTimeOffset]::new(2000,1,1,0,0,0,[TimeSpan]::Zero)
            $entryStream = $entry.Open()
            try { $entryStream.Write($bytes,0,$bytes.Length) } finally { $entryStream.Dispose() }
        }
    } finally { $archive.Dispose() }
} catch {
    $stream.Dispose()
    Remove-Item -LiteralPath $zip -Force
    throw
} finally { $stream.Dispose() }
# Re-open and validate actual archive entries before publishing the checksum.
$archive = [IO.Compression.ZipFile]::OpenRead($zip)
try {
    foreach ($entry in $archive.Entries) {
        if ($entry.FullName.Contains('\') -or $entry.FullName -match '(?i)(^|/)(obj|research|work)(/|[._-]|$)|\.(pdb|obj|o)$') { throw "Forbidden archive entry: $($entry.FullName)" }
    }
} finally { $archive.Dispose() }
$zipHash = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
"$zipHash  $name.zip" | Set-Content -LiteralPath "$zip.sha256" -Encoding ASCII
"RELEASE $zip"
"zip sha256 $zipHash"
