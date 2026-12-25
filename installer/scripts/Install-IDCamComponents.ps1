<#
.SYNOPSIS
  Dipanggil oleh IDCam-Setup.exe setelah file disalin: mengunci ACL, memasang broker service,
  mendaftarkan kamera virtual DirectShow (x64/x86) dan Media Foundation (Windows 11).
.DESCRIPTION
  Semua path diturunkan dari -InstallDirectory (folder pilihan pengguna, drive apa pun).
  Tidak mengubah PATH, tidak menyentuh OBS/Macaron/kamera lain: hanya CLSID dan service milik IDCam.
  Kode keluar: 0 = sukses; 10 = sukses, tetapi Media Foundation gagal (DirectShow + broker tetap aktif);
  1 = gagal fatal (installer membatalkan dan memanggil Uninstall-IDCamComponents.ps1).
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$InstallDirectory
)
$ErrorActionPreference = 'Stop'
$Host.UI.RawUI.WindowTitle = 'IDCam Setup'
$InstallDirectory = [IO.Path]::GetFullPath($InstallDirectory).TrimEnd('\')
$logDir = Join-Path $InstallDirectory 'logs'
New-Item -ItemType Directory -Force -Path $logDir | Out-Null
$log = Join-Path $logDir ('install-{0:yyyyMMdd-HHmmss}.log' -f (Get-Date))
try { Start-Transcript -LiteralPath $log -Force | Out-Null } catch { }

function Test-Administrator {
    $p = [Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
    $p.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Invoke-Step([string]$Name, [scriptblock]$Action) {
    Write-Host "==> $Name" -ForegroundColor Cyan
    & $Action
}

function Invoke-Script([string]$Path, [string[]]$Arguments) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { throw "Skrip komponen tidak ditemukan: $Path" }
    $powershell = Join-Path $env:windir 'System32\WindowsPowerShell\v1.0\powershell.exe'
    & $powershell -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $Path @Arguments
    if ($LASTEXITCODE -ne 0) { throw "Skrip gagal (exit $LASTEXITCODE): $Path" }
}

# Folder yang dimuat service/proses elevated tidak boleh dapat ditulis pengguna biasa (mencegah DLL/EXE hijacking).

# Lindungi SELURUH pohon instalasi karena installer/uninstaller menjalankan skrip dari sini
# sebagai Administrator dan broker/DLL dimuat oleh proses sistem. Hanya SYSTEM/Admin yang menulis.
# Data pengguna dan log runtime aplikasi berada di %LOCALAPPDATA%\IDCam, bukan folder instalasi.
function Protect-InstallTree([string]$Path) {
    & icacls.exe $Path /reset /T /C | Out-Null
    if ($LASTEXITCODE -ne 0) {
        throw "icacls reset gagal ($LASTEXITCODE) untuk $Path"
    }

    & icacls.exe $Path /inheritance:r /grant:r `
        '*S-1-5-18:(OI)(CI)F' `
        '*S-1-5-32-544:(OI)(CI)F' `
        '*S-1-5-19:(OI)(CI)RX' `
        '*S-1-5-32-545:(OI)(CI)RX' `
        '*S-1-15-2-1:(OI)(CI)RX' | Out-Null

    if ($LASTEXITCODE -ne 0) {
        throw "icacls proteksi gagal ($LASTEXITCODE) untuk $Path"
    }

    $acl = Get-Acl -LiteralPath $Path

    $privilegedSids = @('S-1-5-18', 'S-1-5-32-544')

    $writeMask = [int64](
        [Security.AccessControl.FileSystemRights]::WriteData -bor
        [Security.AccessControl.FileSystemRights]::AppendData -bor
        [Security.AccessControl.FileSystemRights]::WriteAttributes -bor
        [Security.AccessControl.FileSystemRights]::WriteExtendedAttributes -bor
        [Security.AccessControl.FileSystemRights]::Delete -bor
        [Security.AccessControl.FileSystemRights]::DeleteSubdirectoriesAndFiles -bor
        [Security.AccessControl.FileSystemRights]::ChangePermissions -bor
        [Security.AccessControl.FileSystemRights]::TakeOwnership
    )

    foreach ($rule in $acl.Access) {
        if ($rule.AccessControlType -ne 'Allow') {
            continue
        }

        $hasWrite = (
            ([int64]$rule.FileSystemRights -band $writeMask) -ne 0
        )

        if (-not $hasWrite) {
            continue
        }

        $identity = $rule.IdentityReference

        try {
            if ($identity -is [Security.Principal.SecurityIdentifier]) {
                $sid = $identity.Value
            }
            else {
                $sid = $identity.Translate(
                    [Security.Principal.SecurityIdentifier]
                ).Value
            }
        }
        catch {
            throw "ACL tidak dapat diverifikasi: identitas '$identity' memiliki hak tulis tetapi SID tidak dapat diterjemahkan."
        }

        if ($sid -notin $privilegedSids) {
            throw "ACL root instalasi masih memberi hak tulis/hapus kepada SID $sid ($identity)."
        }
    }

    Write-Host "[OK] ACL root instalasi berhasil diverifikasi."
}


$exitCode = 0
try {
    Write-Host "IDCam installer - komponen sistem"
    Write-Host "Folder instalasi: $InstallDirectory"
    if (-not (Test-Administrator)) { throw 'Memerlukan hak Administrator.' }
    if (-not [Environment]::Is64BitOperatingSystem) { throw 'IDCam memerlukan Windows 64-bit.' }

    $usersRoot = (Join-Path $env:SystemDrive 'Users').TrimEnd('\') + '\'
    if (($InstallDirectory + '\').StartsWith($usersRoot, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Folder instalasi tidak boleh berada di profil pengguna: $InstallDirectory"
    }

    $broker = Join-Path $InstallDirectory 'broker'
    $vcam = Join-Path $InstallDirectory 'vcam'
    $scripts = Join-Path $InstallDirectory 'scripts'
    $required = @(
        'IDCam.exe',
        'broker\IDCam.SharedMemoryBroker.exe',
        'vcam\x64\idcam_vcam.dll', 'vcam\x64\idcam_mfcam.dll', 'vcam\x64\idcam_mfcam_ctl.exe',
        'vcam\x86\idcam_vcam.dll',
        'tools\platform-tools\adb.exe', 'tools\platform-tools\AdbWinApi.dll', 'tools\platform-tools\AdbWinUsbApi.dll',
        'tools\scrcpy\scrcpy-server-v5.0.1',
        'installer\UninstallPolicy.ps1',
        'tools\ffmpeg\ffmpeg.exe', 'tools\ffmpeg\ffprobe.exe',
        'scripts\install-shared-memory-broker.ps1', 'scripts\register-vcam-machine.ps1', 'scripts\register-mfcam.ps1'
    )
    $missing = @($required | Where-Object { -not (Test-Path -LiteralPath (Join-Path $InstallDirectory $_) -PathType Leaf) })
    if ($missing.Count -gt 0) { throw ('Komponen wajib tidak ditemukan di folder instalasi: ' + ($missing -join ', ')) }

    Invoke-Step 'Mengunci seluruh pohon instalasi (SYSTEM/Admin tulis; pengguna hanya baca/jalankan)' {
        Protect-InstallTree $InstallDirectory
    }

    Invoke-Step 'Memasang IDCam Shared Memory Broker (Windows Service, LocalSystem, Automatic)' {
        # In-place: file broker sudah disalin installer ke $broker.
        Invoke-Script (Join-Path $scripts 'install-shared-memory-broker.ps1') @('-Install', '-InstallDirectory', $broker, '-PublishedDirectory', $broker)
        $svc = Get-CimInstance Win32_Service -Filter "Name='IDCamSharedMemoryBroker'"
        if (-not $svc) { throw 'Service IDCamSharedMemoryBroker tidak ditemukan setelah instalasi.' }
        $expectedExe = Join-Path $broker 'IDCam.SharedMemoryBroker.exe'
        $actualExe = ([string]$svc.PathName).Trim().Trim('"')
        if ($actualExe -ine $expectedExe) { throw "Path service salah. Diharapkan: $expectedExe; aktual: $actualExe" }
        if ($svc.StartMode -ne 'Auto') { throw "Startup type service bukan Automatic ($($svc.StartMode))." }
        if ($svc.StartName -ne 'LocalSystem') { throw "Service tidak berjalan sebagai LocalSystem ($($svc.StartName))." }
        if ($svc.State -ne 'Running') { throw "Service tidak berjalan (state: $($svc.State))." }
        Write-Host "[OK] Service berjalan: $actualExe" -ForegroundColor Green
    }

    Invoke-Step 'Mendaftarkan kamera virtual DirectShow (x64 + x86, semua pengguna)' {
        Invoke-Script (Join-Path $scripts 'register-vcam-machine.ps1') @('-Apply', '-BundleDirectory', $vcam)
    }

    $build = [Environment]::OSVersion.Version.Build
    if ($build -ge 22000) {
        Write-Host '==> Mendaftarkan kamera virtual Media Foundation (Windows 11)' -ForegroundColor Cyan
        try {
            Invoke-Script (Join-Path $scripts 'register-mfcam.ps1') @('-Apply', '-BundleDirectory', $vcam, '-SkipBrokerInstall', '-DeferProbe')
        }
        catch {
            Write-Warning "Registrasi Media Foundation gagal: $($_.Exception.Message)"
            Write-Warning 'DirectShow dan broker tetap terpasang. Jalankan scripts\diagnose-mfcam.ps1 dari folder instalasi untuk diagnosis.'
            $exitCode = 10
        }
    }
    else {
        Write-Host "Windows build $build (< 22000): Media Foundation dilewati; backend DirectShow dipakai." -ForegroundColor Yellow
    }

    if ($exitCode -eq 0) { Write-Host 'Komponen sistem IDCam terpasang.' -ForegroundColor Green }
}
catch {
    Write-Host "GAGAL: $($_.Exception.Message)" -ForegroundColor Red
    Write-Host $_.ScriptStackTrace
    $exitCode = 1
}
finally {
    try { Stop-Transcript | Out-Null } catch { }
}
exit $exitCode

