[CmdletBinding()]
param(
    [string]$BundleDirectory = (Join-Path $env:ProgramFiles 'IDCam\vcam'),
    [switch]$Apply
)

$ErrorActionPreference = 'Stop'
$clsid = '{9D2C1F4A-6B7E-4E83-A15C-3B8F5D0A7E21}'
$category = '{860BB310-5D01-11D0-BD3B-00A0C911CE86}'
$friendlyName = 'IDCam Virtual Camera'
$dllName = 'idcam_vcam.dll'

function Test-Administrator {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = [Security.Principal.WindowsPrincipal]::new($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Get-Regsvr32Path([string]$Architecture) {
    if (-not [Environment]::Is64BitOperatingSystem) {
        return Join-Path $env:windir 'System32\regsvr32.exe'
    }
    if ($Architecture -eq 'x64') {
        $systemDirectory = if ([Environment]::Is64BitProcess) { 'System32' } else { 'Sysnative' }
        return Join-Path $env:windir (Join-Path $systemDirectory 'regsvr32.exe')
    }
    return Join-Path $env:windir 'SysWOW64\regsvr32.exe'
}

function Test-MachineRegistration([string]$Architecture, [string]$DllPath) {
    $view = if ($Architecture -eq 'x64') { [Microsoft.Win32.RegistryView]::Registry64 } else { [Microsoft.Win32.RegistryView]::Registry32 }
    $base = [Microsoft.Win32.RegistryKey]::OpenBaseKey([Microsoft.Win32.RegistryHive]::LocalMachine, $view)
    $server = $null
    $instance = $null
    try {
        $server = $base.OpenSubKey("Software\Classes\CLSID\$clsid\InprocServer32")
        $instance = $base.OpenSubKey("Software\Classes\CLSID\$category\Instance\$clsid")
        if ($null -eq $server -or $null -eq $instance) { return $false }
        $registeredPath = [string]$server.GetValue('')
        $threadingModel = [string]$server.GetValue('ThreadingModel')
        $registeredClsid = [string]$instance.GetValue('CLSID')
        $registeredName = [string]$instance.GetValue('FriendlyName')
        return ([IO.Path]::GetFullPath($registeredPath) -ieq [IO.Path]::GetFullPath($DllPath) -and
            $threadingModel -eq 'Both' -and $registeredClsid -ieq $clsid -and $registeredName -ceq $friendlyName)
    }
    finally {
        if ($null -ne $server) { $server.Dispose() }
        if ($null -ne $instance) { $instance.Dispose() }
        $base.Dispose()
    }
}

$bundle = [IO.Path]::GetFullPath($BundleDirectory).TrimEnd('\')
$scriptRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
$sourceBundle = Join-Path (Split-Path -Parent $scriptRoot) 'native\vcam\dist'

# DLL yang dimuat proses elevated/layanan tidak boleh berada di profil pengguna (dapat ditulis tanpa admin).
# Lokasi lain (Program Files atau drive/folder pilihan di installer) diterima; installer mengunci ACL foldernya.
$usersRoot = (Join-Path $env:SystemDrive 'Users').TrimEnd('\') + '\'
if (($bundle + '\').StartsWith($usersRoot, [StringComparison]::OrdinalIgnoreCase)) {
    throw "Registrasi HKLM ditolak: DLL tidak boleh berada di profil pengguna. Lokasi: $bundle"
}

if ($Apply -and -not (Test-Administrator)) {
    throw 'Jalankan PowerShell sebagai Administrator untuk menggunakan -Apply.'
}

# Arsip proyek menyimpan binary hasil build di native\vcam\dist, bukan di Program Files.
# Salin dahulu ke direktori instalasi terlindungi sebelum meregistrasikannya ke HKLM.
if (-not $Apply) {
    Write-Host "Mode pemeriksaan saja. Sumber binary: $sourceBundle" -ForegroundColor Cyan
    foreach ($architecture in @('x64', 'x86')) {
        if ($architecture -eq 'x64' -and -not [Environment]::Is64BitOperatingSystem) { continue }
        $sourceDll = Join-Path (Join-Path $sourceBundle $architecture) $dllName
        $targetDll = Join-Path (Join-Path $bundle $architecture) $dllName
        if (Test-Path -LiteralPath $targetDll -PathType Leaf) {
            Write-Host "[ADA DI FOLDER INSTALASI] $targetDll" -ForegroundColor Green
        }
        elseif (Test-Path -LiteralPath $sourceDll -PathType Leaf) {
            Write-Host "[SIAP DISALIN SAAT -Apply] $sourceDll -> $targetDll" -ForegroundColor Yellow
        }
        else {
            Write-Host "[DLL SUMBER TIDAK ADA] $sourceDll" -ForegroundColor Red
        }
    }
    Write-Host 'Untuk menyalin DLL ke folder instalasi dan mendaftarkan HKLM, jalankan ulang dengan -Apply.'
    exit 0
}

$inPlace = (-not (Test-Path -LiteralPath $sourceBundle -PathType Container)) -and
    (Test-Path -LiteralPath (Join-Path $bundle ('x64\' + $dllName)) -PathType Leaf)
if ($Apply -and $inPlace) {
    Write-Host "Mode in-place: memakai DLL yang sudah ada di $bundle" -ForegroundColor Cyan
}
if ($Apply -and -not $inPlace) {
    if (-not (Test-Path -LiteralPath $sourceBundle -PathType Container)) {
        throw "Folder binary bawaan tidak ditemukan: $sourceBundle. Jalankan scripts\build-vcam.ps1 terlebih dahulu."
    }
    New-Item -ItemType Directory -Force -Path $bundle | Out-Null
    foreach ($architecture in @('x64', 'x86')) {
        if ($architecture -eq 'x64' -and -not [Environment]::Is64BitOperatingSystem) { continue }
        $sourceDll = Join-Path (Join-Path $sourceBundle $architecture) $dllName
        if (-not (Test-Path -LiteralPath $sourceDll -PathType Leaf)) {
            if ($architecture -eq 'x64' -and [Environment]::Is64BitOperatingSystem) { throw "DLL sumber wajib tidak ditemukan: $sourceDll" }
            continue
        }
        $targetDirectory = Join-Path $bundle $architecture
        New-Item -ItemType Directory -Force -Path $targetDirectory | Out-Null
        Copy-Item -LiteralPath $sourceDll -Destination (Join-Path $targetDirectory $dllName) -Force
    }
}

$architectures = @('x64', 'x86')
$found = 0
$verifiedViews = [System.Collections.Generic.List[Microsoft.Win32.RegistryView]]::new()
foreach ($architecture in $architectures) {
    if ($architecture -eq 'x64' -and -not [Environment]::Is64BitOperatingSystem) { continue }
    $dll = Join-Path (Join-Path $bundle $architecture) $dllName
    if (-not (Test-Path -LiteralPath $dll -PathType Leaf)) {
        if ($architecture -eq 'x64' -and [Environment]::Is64BitOperatingSystem) { throw "DLL wajib tidak ditemukan: $dll" }
        Write-Warning "DLL $architecture tidak tersedia; tampilan registry tersebut dilewati."
        continue
    }
    $found++
    $view = if ($architecture -eq 'x64') { [Microsoft.Win32.RegistryView]::Registry64 } else { [Microsoft.Win32.RegistryView]::Registry32 }
    if ($Apply) {
        $regsvr = Get-Regsvr32Path $architecture
        if (-not (Test-Path -LiteralPath $regsvr -PathType Leaf)) {
            throw "regsvr32 untuk arsitektur $architecture tidak ditemukan: $regsvr"
        }

        # Jangan mengandalkan $LASTEXITCODE setelah pemanggilan native langsung:
        # pada beberapa host PowerShell nilainya dapat kosong/stale. Start-Process
        # memberikan ExitCode dari proses regsvr32 yang benar-benar ditunggu.
        $quotedDll = '"' + $dll + '"'
        $arguments = "/s /n /i:machine $quotedDll"
        try {
            $process = Start-Process -FilePath $regsvr -ArgumentList $arguments -Wait -PassThru -WindowStyle Hidden -ErrorAction Stop
            $exitCode = [int]$process.ExitCode
        }
        catch {
            throw "Tidak dapat menjalankan regsvr32 $architecture ($regsvr): $($_.Exception.Message)"
        }
        if ($exitCode -ne 0) {
            $hexCode = '0x{0:X8}' -f ([uint32]$exitCode)
            throw "regsvr32 $architecture gagal dengan exit code $exitCode ($hexCode). HKCU lama tidak dihapus."
        }
    }
    if (-not (Test-MachineRegistration $architecture $dll)) {
        if ($Apply) { throw "Verifikasi HKLM $architecture gagal. Periksa ekspor DllInstall dan log native." }
        Write-Host "[BELUM TERDAFTAR] $architecture -> $dll" -ForegroundColor Yellow
    }
    else {
        $verifiedViews.Add($view)
        Write-Host "[OK] HKLM $architecture -> $dll" -ForegroundColor Green
    }
}

if ($found -eq 0) { throw "Tidak ada DLL kamera virtual di $bundle" }
if ($Apply) {
    # HKCU menang atas HKLM pada tampilan HKCR gabungan. Setelah HKLM diverifikasi,
    # hapus hanya key IDCam milik pengguna saat ini agar tidak menutupi registrasi machine-wide.
    foreach ($view in $verifiedViews) {
        $userBase = [Microsoft.Win32.RegistryKey]::OpenBaseKey([Microsoft.Win32.RegistryHive]::CurrentUser, $view)
        try {
            $ownedKeys = @(
                "Software\Classes\CLSID\$clsid\InprocServer32",
                "Software\Classes\CLSID\$clsid",
                "Software\Classes\CLSID\$category\Instance\$clsid",
                "Software\Classes\CLSID\{083863F1-70DE-11D0-BD40-00A0C911CE86}\Instance\$clsid",
                "Software\Classes\Filter\$clsid"
            )
            foreach ($key in $ownedKeys) { $userBase.DeleteSubKeyTree($key, $false) }
        }
        finally { $userBase.Dispose() }
    }
    Write-Host 'Registrasi machine-wide selesai, diverifikasi, dan override HKCU IDCam dibersihkan.' -ForegroundColor Green
}
