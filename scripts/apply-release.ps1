<#
.SYNOPSIS
  Terapkan paket rilis IDCam ke folder instalasi (default Program Files; drive/folder lain diperbolehkan, kecuali profil pengguna), pasang broker, lalu registrasikan kamera.
.DESCRIPTION
  Jalankan dari folder scripts paket rilis dengan PowerShell Administrator.
  Windows 10 memakai backend DirectShow; Windows 11 (build 22000+) juga memasang Media Foundation.
  Tidak menghapus atau mengubah registrasi kamera pihak ketiga.
#>
[CmdletBinding()]
param(
    [string]$InstallDirectory = (Join-Path $env:ProgramFiles 'IDCam'),
    [switch]$Launch
)
$ErrorActionPreference = 'Stop'

function Test-Administrator {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = [Security.Principal.WindowsPrincipal]::new($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}
function Invoke-PackageScript([string]$Path, [string[]]$Arguments) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { throw "Skrip paket tidak ditemukan: $Path" }
    $powershell = Join-Path $env:windir 'System32\WindowsPowerShell\v1.0\powershell.exe'
    & $powershell -NoProfile -ExecutionPolicy Bypass -File $Path @Arguments
    if ($LASTEXITCODE -ne 0) { throw "Skrip gagal ($LASTEXITCODE): $Path" }
}

if (-not (Test-Administrator)) { throw 'Jalankan PowerShell sebagai Administrator.' }
if (-not [Environment]::Is64BitOperatingSystem) { throw 'Paket IDCam ini memerlukan Windows 64-bit.' }
$packageRoot = Split-Path -Parent $PSScriptRoot
$appSource = Join-Path $packageRoot 'app'
$brokerSource = Join-Path $packageRoot 'broker-publish'
$nativeSource = Join-Path $packageRoot 'native\vcam\dist'
foreach ($required in @(
    (Join-Path $appSource 'IDCam.exe'),
    (Join-Path $brokerSource 'IDCam.SharedMemoryBroker.exe'),
    (Join-Path $nativeSource 'x64\idcam_vcam.dll'),
    (Join-Path $nativeSource 'x64\idcam_mfcam.dll'),
    (Join-Path $nativeSource 'x64\idcam_mfcam_ctl.exe')
)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) { throw "Komponen paket wajib tidak ditemukan: $required" }
}

$running = Get-Process -Name 'IDCam' -ErrorAction SilentlyContinue
if ($running) { throw 'Tutup IDCam terlebih dahulu, lalu jalankan ulang apply-release.ps1.' }

$target = [IO.Path]::GetFullPath($InstallDirectory).TrimEnd('\')
$usersRoot = (Join-Path $env:SystemDrive 'Users').TrimEnd('\') + '\'
if (($target + '\').StartsWith($usersRoot, [StringComparison]::OrdinalIgnoreCase)) {
    throw "Lokasi instalasi tidak boleh berada di profil pengguna: $target"
}
New-Item -ItemType Directory -Force -Path $target | Out-Null
Copy-Item -Path (Join-Path $appSource '*') -Destination $target -Recurse -Force
Write-Host "Aplikasi disalin ke $target" -ForegroundColor Green

$brokerScript = Join-Path $PSScriptRoot 'install-shared-memory-broker.ps1'
Invoke-PackageScript $brokerScript @('-Install','-InstallDirectory',(Join-Path $target 'broker'),'-PublishedDirectory',$brokerSource)

$bundle = Join-Path $target 'vcam'
$directShowScript = Join-Path $PSScriptRoot 'register-vcam-machine.ps1'
Invoke-PackageScript $directShowScript @('-Apply','-BundleDirectory',$bundle)

$build = [Environment]::OSVersion.Version.Build
if ($build -ge 22000) {
    $mfScript = Join-Path $PSScriptRoot 'register-mfcam.ps1'
    Invoke-PackageScript $mfScript @('-Apply','-BundleDirectory',$bundle,'-SkipBrokerInstall','-DeferProbe')
} else {
    Write-Warning 'Windows 10 terdeteksi. Media Foundation IDCam dilewati; backend DirectShow tetap dipasang.'
}

if ($Launch) { Start-Process -FilePath (Join-Path $target 'IDCam.exe') }
Write-Host 'Penerapan IDCam selesai. Broker mapping Global v2 telah diverifikasi oleh skrip instalasi.' -ForegroundColor Green
