<#
.SYNOPSIS
  Mengunduh adb (platform-tools) dan FFmpeg LGPL sesuai installer\dependencies.json, memverifikasi SHA-256,
  lalu menempatkannya ke -OutputDirectory dengan struktur tools\... yang dicari IDCam saat runtime.
.DESCRIPTION
  Tidak membuat executable palsu. Bila unduhan gagal atau hash tidak cocok, skrip berhenti dengan error.
  Hanya berkas yang terdaftar di manifest yang diekstrak. Cache zip: artifacts\deps\cache (dipakai ulang bila hash cocok).
#>
[CmdletBinding()]
param(
    [string]$OutputDirectory,
    [string]$CacheDirectory
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

$root = Split-Path -Parent $PSScriptRoot
if (-not $OutputDirectory) { $OutputDirectory = Join-Path $root 'artifacts\deps\files' }
if (-not $CacheDirectory) { $CacheDirectory = Join-Path $root 'artifacts\deps\cache' }
$manifestPath = Join-Path $root 'installer\dependencies.json'
$manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
New-Item -ItemType Directory -Force -Path $OutputDirectory, $CacheDirectory | Out-Null

function Get-Sha256([string]$Path) { (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant() }

Add-Type -AssemblyName System.IO.Compression.FileSystem

foreach ($component in $manifest.components) {
    if (-not $component.url) { continue }   # komponen yang sudah ada di repo (scrcpy-server) diperiksa oleh build-installer.ps1
    $zipName = [IO.Path]::GetFileName(([Uri]$component.url).AbsolutePath)
    $zip = Join-Path $CacheDirectory $zipName
    $expected = $component.archiveSha256.ToLowerInvariant()

    if ((Test-Path -LiteralPath $zip) -and (Get-Sha256 $zip) -eq $expected) {
        Write-Host "[cache] $zipName" -ForegroundColor DarkGray
    }
    else {
        Write-Host "Mengunduh $($component.id): $($component.url)" -ForegroundColor Cyan
        $tmp = $zip + '.download'
        Invoke-WebRequest -Uri $component.url -OutFile $tmp -UseBasicParsing
        $actual = Get-Sha256 $tmp
        if ($actual -ne $expected) {
            Remove-Item -LiteralPath $tmp -Force
            throw "SHA-256 $zipName tidak cocok.`n  diharapkan: $expected`n  aktual    : $actual"
        }
        Move-Item -LiteralPath $tmp -Destination $zip -Force
    }

    $archive = [IO.Compression.ZipFile]::OpenRead($zip)
    try {
        foreach ($item in $component.extract) {
            $entry = $archive.GetEntry($item.from)
            if (-not $entry) { throw "Entri '$($item.from)' tidak ada di $zipName." }
            $dest = Join-Path $OutputDirectory ($item.to -replace '/', '\')
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dest) | Out-Null
            [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $dest, $true)
            if ($item.sha256) {
                $actual = Get-Sha256 $dest
                if ($actual -ne $item.sha256.ToLowerInvariant()) {
                    Remove-Item -LiteralPath $dest -Force
                    throw "SHA-256 $($item.to) tidak cocok.`n  diharapkan: $($item.sha256)`n  aktual    : $actual"
                }
            }
            Write-Host "  [OK] $($item.to)" -ForegroundColor Green
        }
    }
    finally { $archive.Dispose() }
}
Write-Host "Dependensi siap di: $OutputDirectory" -ForegroundColor Green
