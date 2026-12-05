# SPDX-License-Identifier: AGPL-3.0-or-later
# GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
# Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
# Zips out\ (as built by build.cmd) into GPigMAN-<Version>.zip in the repo root, with '/' in every entry name, and
# writes SHA256SUMS next to it. Works in Windows PowerShell 5.1 and PowerShell 7.
param(
    [Parameter(Mandatory = $true)][string]$Version,
    [string]$Root = ''
)
$ErrorActionPreference = 'Stop'
# Windows PowerShell 5.1 leaves $PSScriptRoot empty in parameter defaults, so the default is set here.
if (-not $Root) { $Root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path }
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem

$out = (Resolve-Path (Join-Path $Root 'out')).Path
$name = "GPigMAN-$Version.zip"
$zip = Join-Path $Root $name
if (Test-Path $zip) { Remove-Item $zip }
$files = @(Get-ChildItem $out -Recurse -File | Sort-Object FullName)
if ($files.Count -eq 0) { throw 'out\ is empty: run build.cmd first' }

$stream = [IO.File]::Open($zip, [IO.FileMode]::CreateNew)
$archive = New-Object IO.Compression.ZipArchive($stream, [IO.Compression.ZipArchiveMode]::Create)
try {
    foreach ($f in $files) {
        $entry = $f.FullName.Substring($out.Length).TrimStart('\').Replace('\', '/')
        [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, $f.FullName, $entry, [IO.Compression.CompressionLevel]::Optimal)
    }
}
finally { $archive.Dispose(); $stream.Dispose() }

$check = [IO.Compression.ZipFile]::OpenRead($zip)
try {
    $entries = @($check.Entries | ForEach-Object { $_.FullName })
    if ($entries.Count -ne $files.Count) { throw "zip has $($entries.Count) entries, expected $($files.Count)" }
    if (@($entries | Where-Object { $_.Contains('\') }).Count -gt 0) { throw 'zip entry names contain backslashes' }
}
finally { $check.Dispose() }

$hash = (Get-FileHash $zip -Algorithm SHA256).Hash.ToLowerInvariant()
[IO.File]::WriteAllText((Join-Path $Root 'SHA256SUMS'), "$hash  $name`n", [Text.Encoding]::ASCII)
Write-Host "$name ($($entries.Count) files): $($entries -join ', ')"
Write-Host "sha256 $hash"
