<#
.SYNOPSIS
  Memasang (atau memeriksa) kamera virtual Media Foundation IDCam untuk semua pengguna. Hanya Windows 11 (build 22000+).
.DESCRIPTION
  Tanpa -Apply: hanya menjalankan 'idcam_mfcam_ctl status' (tidak mengubah apa pun).
  Dengan -Apply (PowerShell sebagai Administrator): menyalin idcam_mfcam.dll dan idcam_mfcam_ctl.exe dari native\vcam\dist\x64 ke
  <BundleDirectory>\x64 (mis. folder instalasi IDCam; Frame Server berjalan sebagai LocalService dan tidak boleh memuat DLL dari profil pengguna),
  lalu menjalankan 'idcam_mfcam_ctl install', yang mendaftarkan COM dan membuat kamera. Default-nya juga memverifikasi
  sampel lewat Frame Server; gunakan -DeferProbe saat deployment awal sebelum aplikasi IDCam mulai streaming, lalu
  jalankan idcam_mfcam_ctl.exe probe setelah frame ponsel aktif.
  Backend DirectShow (register-vcam-machine.ps1) tidak disentuh dan tetap berfungsi untuk OBS/TikTok Live Studio.
  -Uninstall: melepas kamera MF dan registrasi COM-nya.
#>
[CmdletBinding()]
param(
    [string]$BundleDirectory = (Join-Path $env:ProgramFiles 'IDCam\vcam'),
    [switch]$Apply,
    [switch]$Uninstall,
    [switch]$SkipBrokerInstall,
    [switch]$DeferProbe
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$source = Join-Path $root 'native\vcam\dist\x64'
$target = Join-Path $BundleDirectory 'x64'
$ctl = Join-Path $target 'idcam_mfcam_ctl.exe'

function Test-Administrator {
    $principal = [Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Invoke-Ctl([string[]]$Arguments) {
    & $ctl @Arguments | Out-Host
    return $LASTEXITCODE
}

if ($Uninstall) {
    if (-not (Test-Administrator)) { throw 'Jalankan PowerShell sebagai Administrator.' }
    if (-not (Test-Path $ctl)) { $ctl = Join-Path $source 'idcam_mfcam_ctl.exe' }
    exit (Invoke-Ctl @('uninstall'))
}

if (-not $Apply) {
    $probe = if (Test-Path $ctl) { $ctl } else { Join-Path $source 'idcam_mfcam_ctl.exe' }
    if (-not (Test-Path $probe)) { throw "idcam_mfcam_ctl.exe tidak ditemukan. Bangun dahulu dengan scripts\build-vcam.ps1." }
    $ctl = $probe
    exit (Invoke-Ctl @('status'))
}

if (-not (Test-Administrator)) { throw 'Jalankan PowerShell sebagai Administrator.' }
# Broker harus tersedia sebelum MF camera dipasang agar Frame Server (Session 0)
# dapat membuka mapping Global yang sama dengan aplikasi WPF (session interaktif).
if ($SkipBrokerInstall) {
    $brokerService = Get-Service -Name 'IDCamSharedMemoryBroker' -ErrorAction SilentlyContinue
    if (-not $brokerService -or $brokerService.Status -ne 'Running') {
        throw 'SkipBrokerInstall dipakai, tetapi IDCamSharedMemoryBroker tidak berstatus Running.'
    }
} else {
    $brokerScript = Join-Path $PSScriptRoot 'install-shared-memory-broker.ps1'
    if (-not (Test-Path $brokerScript)) { throw "Skrip broker tidak ditemukan: $brokerScript" }
    $brokerArgs = @('-Install')
    $bundledBroker = Join-Path $root 'broker-publish'
    if (Test-Path -LiteralPath (Join-Path $bundledBroker 'IDCam.SharedMemoryBroker.exe') -PathType Leaf) {
        # Paket rilis membawa publish self-contained; jangan membangun ulang saat pemasangan.
        $brokerArgs += @('-PublishedDirectory', $bundledBroker)
    }
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $brokerScript @brokerArgs
    if ($LASTEXITCODE -ne 0) { throw "Pemasangan IDCam Shared Memory Broker gagal: $LASTEXITCODE" }
}
# Mode in-place: berkas sudah berada di folder instalasi (dipasang oleh IDCam-Setup.exe).
$inPlace = (-not (Test-Path -LiteralPath $source -PathType Container)) -and
    (Test-Path -LiteralPath (Join-Path $target 'idcam_mfcam.dll')) -and (Test-Path -LiteralPath (Join-Path $target 'idcam_mfcam_ctl.exe'))
if ($inPlace) { $source = $target }
foreach ($name in 'idcam_mfcam.dll', 'idcam_mfcam_ctl.exe') {
    if (-not (Test-Path (Join-Path $source $name))) { throw "$name tidak ada di $source. Bangun dahulu dengan scripts\build-vcam.ps1 (Windows SDK 10.0.22000+)." }
}
New-Item -ItemType Directory -Force -Path $target | Out-Null
if (-not $inPlace) {
    foreach ($name in 'idcam_mfcam.dll', 'idcam_mfcam_ctl.exe') { Copy-Item (Join-Path $source $name) $target -Force }
    Write-Host "Disalin ke $target"
}
$installArgs = @('install', '--dll', (Join-Path $target 'idcam_mfcam.dll'))
if ($DeferProbe) { $installArgs += '--defer-probe' }
exit (Invoke-Ctl $installArgs)
