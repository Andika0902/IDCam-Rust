<#
.SYNOPSIS
  Melepas komponen sistem IDCam sebelum Inno Setup menghapus file program.
.DESCRIPTION
  Hanya mengelola service IDCamSharedMemoryBroker, registrasi MF IDCam, dan empat key
  DirectShow yang secara eksplisit dibuat DLL IDCam. Registrasi DirectShow machine-wide
  berada di HKLM: Registry64 untuk DLL x64 dan Registry32 untuk DLL x86.
  Tidak menghapus HKCU, kategori induk, CLSID lain, atau key aplikasi pihak ketiga.
  Exit 0 hanya jika seluruh komponen bersih dan terverifikasi; selain itu exit 1.
#>
[CmdletBinding()]
param([Parameter(Mandatory)][string]$InstallDirectory)
$ErrorActionPreference = 'Stop'
$InstallDirectory = [IO.Path]::GetFullPath($InstallDirectory).TrimEnd('\')
$log = Join-Path $env:TEMP ('IDCam-uninstall-{0:yyyyMMdd-HHmmss}.log' -f (Get-Date))
try { Start-Transcript -LiteralPath $log -Force | Out-Null } catch { }
$problems = [System.Collections.Generic.List[string]]::new()
function Add-Problem([string]$Text) { $script:problems.Add($Text); Write-Warning $Text }
. (Join-Path $PSScriptRoot 'UninstallPolicy.ps1')
$script:IDCamDirectShowClsid = '{9D2C1F4A-6B7E-4E83-A15C-3B8F5D0A7E21}'

function Get-Regsvr32([string]$Arch) {
    if ($Arch -eq 'x64') { return Join-Path $env:windir 'System32\regsvr32.exe' }
    return Join-Path $env:windir 'SysWOW64\regsvr32.exe'
}
function Get-DSRegistrationServerPath([Microsoft.Win32.RegistryView]$View) {
    $base = [Microsoft.Win32.RegistryKey]::OpenBaseKey([Microsoft.Win32.RegistryHive]::LocalMachine, $View)
    try {
        $key = $base.OpenSubKey("Software\Classes\CLSID\$script:IDCamDirectShowClsid\InprocServer32", $false)
        if (-not $key) { return $null }
        try { return [string]$key.GetValue('', $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames) }
        finally { $key.Dispose() }
    }
    finally { $base.Dispose() }
}
function Get-MFRegistrationServerPath {
    $base = [Microsoft.Win32.RegistryKey]::OpenBaseKey([Microsoft.Win32.RegistryHive]::LocalMachine, [Microsoft.Win32.RegistryView]::Registry64)
    try {
        $key = $base.OpenSubKey('Software\Classes\CLSID\{5B7E3C21-8A4D-4F6E-9B1A-2D6C0E4F7A53}\InprocServer32', $false)
        if (-not $key) { return $null }
        try { return [string]$key.GetValue('', $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames) }
        finally { $key.Dispose() }
    }
    finally { $base.Dispose() }
}
function Test-MFClassKeyPresent {
    $base = [Microsoft.Win32.RegistryKey]::OpenBaseKey([Microsoft.Win32.RegistryHive]::LocalMachine, [Microsoft.Win32.RegistryView]::Registry64)
    try {
        $key = $base.OpenSubKey('Software\Classes\CLSID\{5B7E3C21-8A4D-4F6E-9B1A-2D6C0E4F7A53}', $false)
        if ($key) { $key.Dispose(); return $true }
        return $false
    }
    finally { $base.Dispose() }
}

function Test-AnyOwnedDSKey([Microsoft.Win32.RegistryView]$View) {
    $base = [Microsoft.Win32.RegistryKey]::OpenBaseKey([Microsoft.Win32.RegistryHive]::LocalMachine, $View)
    try {
        foreach ($path in (Get-IDCamDirectShowOwnedKeys)) {
            $key = $base.OpenSubKey($path, $false)
            if ($key) { $key.Dispose(); return $true }
        }
        return $false
    }
    finally { $base.Dispose() }
}
function Remove-OwnedDSKeys([Microsoft.Win32.RegistryView]$View) {
    $base = [Microsoft.Win32.RegistryKey]::OpenBaseKey([Microsoft.Win32.RegistryHive]::LocalMachine, $View)
    try {
        foreach ($path in (Get-IDCamDirectShowOwnedKeys)) {
            try { $base.DeleteSubKeyTree($path, $false); Write-Host "[fallback] HKLM/$View/$path" }
            catch { Add-Problem "Tidak dapat menghapus key IDCam HKLM/$View/$path : $($_.Exception.Message)" }
        }
    }
    finally { $base.Dispose() }
}
function Test-OwnedDSKeysAbsent([Microsoft.Win32.RegistryView]$View) {
    $base = [Microsoft.Win32.RegistryKey]::OpenBaseKey([Microsoft.Win32.RegistryHive]::LocalMachine, $View)
    try {
        foreach ($path in (Get-IDCamDirectShowOwnedKeys)) {
            $key = $base.OpenSubKey($path, $false)
            if ($key) { $key.Dispose(); Add-Problem "Registrasi masih ada: HKLM/$View/$path" }
        }
    }
    finally { $base.Dispose() }
}

# 1. Broker: jangan menghapus service jika gagal berhenti.
Write-Host '==> Menghentikan dan menghapus service IDCamSharedMemoryBroker' -ForegroundColor Cyan
$serviceName = 'IDCamSharedMemoryBroker'
$svc = Get-Service -Name $serviceName -ErrorAction SilentlyContinue
if ($svc) {
    $stopped = $false
    try {
        if ($svc.Status -ne 'Stopped') { Stop-Service -Name $serviceName -Force -ErrorAction Stop }
        (Get-Service -Name $serviceName -ErrorAction Stop).WaitForStatus('Stopped', [TimeSpan]::FromSeconds(30))
        $stopped = $true
    }
    catch { Add-Problem "Service tidak dapat dihentikan; penghapusan service dibatalkan: $($_.Exception.Message)" }
    if (Test-IDCamServiceDeleteAllowed -ServiceExists $true -ServiceStopped $stopped) {
        & (Join-Path $env:windir 'System32\sc.exe') delete $serviceName | Out-Host
        $deleteCode = $LASTEXITCODE
        if ($deleteCode -ne 0 -and $deleteCode -ne 1060) { Add-Problem "sc.exe delete gagal (exit $deleteCode)." }
        Start-Sleep -Seconds 2
        if (Get-Service -Name $serviceName -ErrorAction SilentlyContinue) {
            Add-Problem 'Service masih terdaftar atau ditandai untuk dihapus; restart mungkin diperlukan.'
        }
        else { Write-Host '[OK] Service tidak lagi terdaftar.' -ForegroundColor Green }
    }
}
else { Write-Host '[OK] Service tidak ada.' -ForegroundColor Green }

# 2. Media Foundation: jangan pernah menjalankan ctl terhadap registrasi yang menunjuk instalasi lain.
Write-Host '==> Melepas kamera virtual Media Foundation' -ForegroundColor Cyan
$mfDll = Join-Path $InstallDirectory 'vcam\x64\idcam_mfcam.dll'
$mfCtl = Join-Path $InstallDirectory 'vcam\x64\idcam_mfcam_ctl.exe'
$mfRegisteredPath = Get-MFRegistrationServerPath
$mfKeyPresent = Test-MFClassKeyPresent
$mfDisposition = Get-IDCamRegistrationDisposition -RegisteredServerPath $mfRegisteredPath -ExpectedDllPath $mfDll -AnyOwnedKeyPresent:$mfKeyPresent
if ($mfDisposition -eq 'Absent') {
    Write-Host '[OK] Registrasi COM Media Foundation tidak ada; tidak perlu memanggil Remove.' -ForegroundColor Green
}
elseif ($mfDisposition -eq 'Conflict') {
    Add-Problem "Registrasi Media Foundation menunjuk ke instalasi/path lain ('$mfRegisteredPath'); tidak disentuh untuk melindungi instalasi tersebut."
}
elseif (Test-Path -LiteralPath $mfCtl -PathType Leaf) {
    & $mfCtl uninstall | Out-Host
    $mfExit = $LASTEXITCODE
    if ($mfExit -ne 0) { Add-Problem "idcam_mfcam_ctl uninstall gagal (exit $mfExit)." }
}
else {
    Add-Problem 'idcam_mfcam_ctl.exe tidak ditemukan; status penghapusan kamera MF tidak dapat diverifikasi.'
}
$mfBase = [Microsoft.Win32.RegistryKey]::OpenBaseKey([Microsoft.Win32.RegistryHive]::LocalMachine, [Microsoft.Win32.RegistryView]::Registry64)
try {
    $mfKey = $mfBase.OpenSubKey('Software\Classes\CLSID\{5B7E3C21-8A4D-4F6E-9B1A-2D6C0E4F7A53}', $false)
    if ($mfKey) { $mfKey.Dispose(); Add-Problem 'Registrasi COM Media Foundation IDCam masih tersisa setelah uninstall.' }
}
finally { $mfBase.Dispose() }

# 3. DirectShow: only HKLM, and only the registry view corresponding to each DLL.
Write-Host '==> Melepas kamera virtual DirectShow' -ForegroundColor Cyan
foreach ($arch in @('x64','x86')) {
    $view = if ($arch -eq 'x64') { [Microsoft.Win32.RegistryView]::Registry64 } else { [Microsoft.Win32.RegistryView]::Registry32 }
    $dll = Join-Path $InstallDirectory "vcam\$arch\idcam_vcam.dll"
    $registeredPath = Get-DSRegistrationServerPath $view
    $anyKey = Test-AnyOwnedDSKey $view
    $disposition = Get-IDCamRegistrationDisposition -RegisteredServerPath $registeredPath -ExpectedDllPath $dll -AnyOwnedKeyPresent:$anyKey
    if ($disposition -eq 'Conflict') {
        Add-Problem "Registrasi DirectShow $view menunjuk ke instalasi/path lain ('$registeredPath'); tidak disentuh untuk melindungi instalasi tersebut."
        continue
    }
    if ($disposition -eq 'Absent') { Write-Host "[OK] DirectShow $view tidak terdaftar."; continue }

    $unregisterCode = 1
    if ($disposition -eq 'Owned' -and (Test-Path -LiteralPath $dll -PathType Leaf)) {
        $regsvr = Get-Regsvr32 $arch
        $p = Start-Process -FilePath $regsvr -ArgumentList @('/u','/s','/n','/i:machine',('"' + $dll + '"')) -Wait -PassThru -WindowStyle Hidden
        $unregisterCode = $p.ExitCode
        Write-Host "regsvr32 /u $arch -> exit $unregisterCode"
    }
    elseif ($disposition -eq 'Owned') {
        Write-Warning "DLL $arch tidak ditemukan; hanya key IDCam pada HKLM/$view yang akan dibersihkan sebagai fallback."
    }

    if (Test-IDCamFallbackCleanupAllowed -Disposition $disposition -UnregisterExitCode $unregisterCode) {
        Remove-OwnedDSKeys $view
    }
    elseif ($disposition -eq 'Owned' -and $unregisterCode -eq 0) {
        # DllInstall(false, machine) must have removed the exact hive's entries. Do not silently hide an API inconsistency.
        if (Test-AnyOwnedDSKey $view) { Add-Problem "regsvr32 $arch melaporkan sukses tetapi key DirectShow IDCam masih tersisa." }
    }
}

# 4. Verify only the machine-wide views owned by this installer.
Write-Host '==> Verifikasi pembersihan' -ForegroundColor Cyan
Test-OwnedDSKeysAbsent ([Microsoft.Win32.RegistryView]::Registry64)
Test-OwnedDSKeysAbsent ([Microsoft.Win32.RegistryView]::Registry32)
$svcLeft = Get-Service -Name $serviceName -ErrorAction SilentlyContinue
if ($svcLeft) { Add-Problem 'Service IDCamSharedMemoryBroker masih terdaftar.' }

try { Stop-Transcript | Out-Null } catch { }
if ($problems.Count -eq 0) {
    Write-Host 'Pembersihan komponen IDCam selesai dan terverifikasi.' -ForegroundColor Green
    exit 0
}
Write-Host ("Pembersihan gagal/parsial: {0} masalah. File instalasi HARUS dipertahankan. Log: {1}" -f $problems.Count, $log) -ForegroundColor Red
exit 1
