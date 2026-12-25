<#
.SYNOPSIS
  Pipeline rilis IDCam: native x64/x86 + MF, workspace Rust, tests, app/broker,
  lalu membuat paket ZIP siap dipasang dari Windows.
.DESCRIPTION
  Jalankan dari Windows x64 dengan Rust MSVC, CMake, Visual Studio C++ workload,
  dan Windows SDK 10.0.22000+. Script tidak memasang apa pun ke Program Files.
#>
[CmdletBinding()]
param(
    [switch]$SkipTests,
    [switch]$SkipX86,
    [ValidateSet('Release')][string]$Configuration = 'Release'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
# Strip the local Cargo registry/user-profile prefix from panic and diagnostic
# strings embedded in Rust PE files. The installer verifies binaries for this.
$userProfilePrefix = [string]$env:USERPROFILE
if ($userProfilePrefix) {
    $remapFlag = "--remap-path-prefix=$userProfilePrefix=/idcam/build"
    if ($env:RUSTFLAGS) {
        if ($env:RUSTFLAGS -notlike "*$remapFlag*") { $env:RUSTFLAGS = "$($env:RUSTFLAGS) $remapFlag" }
    } else {
        $env:RUSTFLAGS = $remapFlag
    }
}
$nativeScript = Join-Path $PSScriptRoot 'build-vcam.ps1'
$releaseRoot = Join-Path $root 'artifacts\release'
$package = Join-Path $releaseRoot 'package'
$appPublish = Join-Path $releaseRoot 'app-publish'
$brokerPublish = Join-Path $releaseRoot 'broker-publish'
$zipPath = Join-Path $releaseRoot 'IDCam-Release-win-x64.zip'
$dependencyFiles = Join-Path $root 'artifacts\deps\files'

function Invoke-Cargo {
    param([string[]]$Arguments, [string]$FailureMessage)
    & cargo @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$FailureMessage (exit code $LASTEXITCODE)." }
}

if (-not [Environment]::Is64BitOperatingSystem) {
    throw 'Pipeline rilis ini membutuhkan Windows 64-bit.'
}
if (-not (Get-Command cargo -ErrorAction SilentlyContinue)) { throw 'Cargo tidak ditemukan.' }
$cargoManifest = Join-Path $root 'Cargo.toml'
if (-not (Test-Path -LiteralPath $cargoManifest)) { throw "Cargo workspace tidak ditemukan: $cargoManifest" }
if (-not (Test-Path -LiteralPath $nativeScript)) { throw "Script native tidak ditemukan: $nativeScript" }

if (Test-Path -LiteralPath $releaseRoot) {
    Remove-Item -LiteralPath $releaseRoot -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $package | Out-Null

Write-Host "`n=== 1/6 BUILD NATIVE ===" -ForegroundColor Cyan
$nativeArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $nativeScript,
    '-Config', $Configuration, '-RequireMediaFoundation')
if ($SkipX86) { $nativeArgs += '-SkipX86' }
& powershell.exe @nativeArgs
if ($LASTEXITCODE -ne 0) { throw "Build native gagal (exit code $LASTEXITCODE)." }

Write-Host "=== 2/6 BUILD RUST ===" -ForegroundColor Cyan
Invoke-Cargo @('build', '--manifest-path', $cargoManifest, '--locked', '--release', '--target',
    'x86_64-pc-windows-msvc', '-p', 'idcam-desktop', '-p', 'idcam-broker') 'Build Rust gagal'

if (-not $SkipTests) {
    Write-Host "=== 3/6 TES RUST ===" -ForegroundColor Cyan
    Invoke-Cargo @('test', '--manifest-path', $cargoManifest, '--locked', '--release',
        '--target', 'x86_64-pc-windows-msvc', '--workspace') 'Tes Rust gagal'
} else {
    Write-Warning 'Tes Rust dilewati atas permintaan -SkipTests.'
}

Write-Host "=== 4/6 SIAPKAN APLIKASI ===" -ForegroundColor Cyan
$rustRelease = Join-Path $root 'target\x86_64-pc-windows-msvc\release'
New-Item -ItemType Directory -Force -Path $appPublish, $brokerPublish | Out-Null
Copy-Item -LiteralPath (Join-Path $rustRelease 'idcam-desktop.exe') -Destination (Join-Path $appPublish 'IDCam.exe') -Force
Copy-Item -LiteralPath (Join-Path $rustRelease 'idcam-shared-memory-broker.exe') -Destination (Join-Path $brokerPublish 'IDCam.SharedMemoryBroker.exe') -Force
New-Item -ItemType Directory -Force -Path (Join-Path $appPublish 'tools') | Out-Null
Copy-Item -LiteralPath (Join-Path $root 'tools\scrcpy') -Destination (Join-Path $appPublish 'tools') -Recurse -Force
& (Join-Path $PSScriptRoot 'fetch-dependencies.ps1') -OutputDirectory $dependencyFiles
if ($LASTEXITCODE -ne 0 -and $null -ne $LASTEXITCODE) { throw 'fetch-dependencies.ps1 gagal saat menyiapkan paket ZIP.' }
Copy-Item -Path (Join-Path $dependencyFiles '*') -Destination $appPublish -Recurse -Force

$appExe = Join-Path $appPublish 'IDCam.exe'
$brokerExe = Join-Path $brokerPublish 'IDCam.SharedMemoryBroker.exe'
if (-not (Test-Path -LiteralPath $appExe -PathType Leaf)) { throw "Hasil publish aplikasi tidak lengkap: $appExe" }
if (-not (Test-Path -LiteralPath $brokerExe -PathType Leaf)) { throw "Hasil publish broker tidak lengkap: $brokerExe" }

New-Item -ItemType Directory -Force -Path (Join-Path $package 'app') | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $package 'broker-publish') | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $package 'native\vcam\dist') | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $package 'scripts') | Out-Null
Copy-Item -Path (Join-Path $appPublish '*') -Destination (Join-Path $package 'app') -Recurse -Force
Copy-Item -Path (Join-Path $brokerPublish '*') -Destination (Join-Path $package 'broker-publish') -Recurse -Force
Copy-Item -Path (Join-Path $root 'native\vcam\dist\*') -Destination (Join-Path $package 'native\vcam\dist') -Recurse -Force
Copy-Item -Path (Join-Path $PSScriptRoot '*') -Destination (Join-Path $package 'scripts') -Recurse -Force
$installText = @'
IDCam Release — Windows x64

Isi:
- app\                 Aplikasi Rust egui (IDCam.exe)
- broker-publish\      Publish lengkap Shared Memory Broker self-contained
- native\vcam\dist\    DirectShow x64/x86 dan Media Foundation x64
- scripts\             Skrip build, diagnosis, dan registrasi kamera

Pemasangan:
1. Ekstrak seluruh ZIP ke folder tetap.
2. Tutup IDCam dan aplikasi kamera lain.
3. Buka PowerShell sebagai Administrator pada folder hasil ekstrak.
4. Jalankan: .\scripts\apply-release.ps1
5. Setelah selesai, jalankan C:\Program Files\IDCam\IDCam.exe.

Skrip apply-release menyalin aplikasi, memasang broker LocalSystem, memverifikasi mapping Global v2 dari sesi interaktif, mendaftarkan DirectShow, dan (Windows 11 build 22000+) mendaftarkan Media Foundation. Probe frame aktual dijalankan setelah streaming IDCam aktif dengan vcam\x64\idcam_mfcam_ctl.exe probe.

Catatan:
- Paket ini bukan MSI. Pemasangan ke Program Files, service, dan registrasi kamera memerlukan Administrator.
- Jangan menghapus atau mengganti driver kamera pihak ketiga.
- Jika registrasi MF gagal, simpan output dan jalankan scripts\diagnose-mfcam.ps1.
'@
Set-Content -LiteralPath (Join-Path $package 'INSTALL.txt') -Value $installText -Encoding UTF8

Write-Host "`n=== 6/6 HASH DAN ZIP ===" -ForegroundColor Cyan
$manifest = Get-ChildItem -LiteralPath $package -File -Recurse |
    Sort-Object FullName |
    ForEach-Object {
        $relative = $_.FullName.Substring($package.Length).TrimStart('\')
        $hash = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash
        [PSCustomObject]@{ Path = $relative; Length = $_.Length; SHA256 = $hash }
    }
$manifest | Export-Csv -LiteralPath (Join-Path $package 'SHA256-MANIFEST.csv') -NoTypeInformation -Encoding UTF8
Compress-Archive -Path (Join-Path $package '*') -DestinationPath $zipPath -CompressionLevel Optimal -Force

Write-Host "`nRILIS BERHASIL DIBANGUN: $zipPath" -ForegroundColor Green
Write-Host "Aplikasi: $appExe"
Write-Host "Broker:   $brokerExe"
Write-Host "Native:   $(Join-Path $package 'native\vcam\dist')"
