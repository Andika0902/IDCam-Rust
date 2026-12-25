<#
.SYNOPSIS
  Uji statis installer IDCam (tanpa memasang apa pun): konsistensi manifest, GUID, path, pesan, dan skrip.
  Jalankan: powershell -File scripts\tests\Test-Installer.ps1   (exit 0 = lulus)
#>
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$failures = [System.Collections.Generic.List[string]]::new()
function Assert-True([bool]$Condition, [string]$Message) {
    if ($Condition) { Write-Host "[PASS] $Message" -ForegroundColor Green } else { Write-Host "[FAIL] $Message" -ForegroundColor Red; $failures.Add($Message) }
}
function Read-Text([string]$Relative) { Get-Content -LiteralPath (Join-Path $root $Relative) -Raw }
function Get-Sha256([string]$Path) {
    $algorithm = [System.Security.Cryptography.SHA256]::Create()
    $stream = [System.IO.File]::OpenRead($Path)
    try { return ([BitConverter]::ToString($algorithm.ComputeHash($stream))).Replace('-', '').ToLowerInvariant() }
    finally { $stream.Dispose(); $algorithm.Dispose() }
}

$iss = Read-Text 'installer\IDCam.iss'
$releaseBuild = Read-Text 'scripts\build-release.ps1'
$nativeCmake = Read-Text 'native\vcam\CMakeLists.txt'
$install = Read-Text 'installer\scripts\Install-IDCamComponents.ps1'
$uninstall = Read-Text 'installer\scripts\Uninstall-IDCamComponents.ps1'
$manifest = Get-Content -LiteralPath (Join-Path $root 'installer\dependencies.json') -Raw | ConvertFrom-Json
$policyTest = Read-Text 'scripts\tests\Test-UninstallPolicy.ps1'
Assert-True ($policyTest -match 'Get-IDCamRegistrationDisposition' -and $policyTest -match 'Test-IDCamFallbackCleanupAllowed') 'Unit test policy uninstall mencakup path ownership dan fallback'
$vcamIds = Read-Text 'native\vcam\src\vcam_ids.h'
$mfIds = Read-Text 'native\vcam\src\mf_ids.h'

# Identitas: GUID di uninstall harus sama dengan source native.
foreach ($pair in @(@('DirectShow', '{9D2C1F4A-6B7E-4E83-A15C-3B8F5D0A7E21}', $vcamIds), @('MediaFoundation', '{5B7E3C21-8A4D-4F6E-9B1A-2D6C0E4F7A53}', $mfIds))) {
    Assert-True ($pair[2].Contains($pair[1])) "CLSID $($pair[0]) $($pair[1]) ada di source native"
    Assert-True ($uninstall.Contains($pair[1])) "CLSID $($pair[0]) dipakai uninstaller"
}
Assert-True (-not ($iss -match '(?i)9D2C1F4A|5B7E3C21')) 'AppId installer tidak bertabrakan dengan CLSID kamera'

# Path: tidak ada Program Files/drive hardcoded pada skrip installer.
Assert-True (-not ($install + $uninstall -match '(?i)[A-Z]:\\(Program Files|Users)\\')) 'Skrip installer tanpa path absolut hardcoded'
Assert-True ($iss -match 'DefaultDirName=\{autopf\}\\IDCam' -and $iss -match 'DisableDirPage=no') 'Default dir {autopf}\IDCam dan halaman pilih folder aktif'
Assert-True ($iss -match 'PrivilegesRequired=admin') 'Hak Administrator wajib'
Assert-True ($iss -match 'ArchitecturesInstallIn64BitMode=x64compatible') 'Mode instalasi 64-bit'
Assert-True (-not ($iss -match 'ChangesEnvironment=yes' -or $iss -match '(?i)Subkey:\s*"[^"]*Environment')) 'Tidak mengubah PATH/environment global'
Assert-True ($iss -match 'RegQueryStringValue\(HKLM64, .SOFTWARE\\IDCam., .InstallDir.' -and $iss -match 'ExistingInstallation := True' -and $iss -match 'FileExists\(AddBackslash\(InstallDir\)') 'Deteksi upgrade memvalidasi lokasi IDCam terdaftar dan executable-nya'
Assert-True ($iss -match 'WizardForm\.DirEdit\.Text := ExistingInstallDir' -and $iss -match 'Result := ExistingInstallation and \(PageID = wpSelectDir\)') 'Upgrade memakai folder terdaftar dan melewati halaman pemilihan folder'
Assert-True ($iss -match 'CurPageID = wpReady.*ExistingInstallation' -and $iss -match "NextButton.Caption := CustomMessage\('UpdateAction'\)") 'Tombol wizard berubah menjadi Update untuk upgrade'
Assert-True ($iss.Contains('indonesian.UpdateAction=Update') -and $iss.Contains('english.UpdateAction=Update')) 'Label Update ada dalam bahasa Indonesia dan Inggris'
Assert-True ($releaseBuild -match '--remap-path-prefix=.*=/idcam/build') 'Build Rust menyamarkan path profil pengguna dalam binary rilis'
Assert-True ($releaseBuild -match 'fetch-dependencies\.ps1' -and $releaseBuild -match 'Copy-Item -Path \(Join-Path \$dependencyFiles') 'Paket ZIP memuat ADB, FFmpeg, dan lisensinya dari dependensi terverifikasi'
Assert-True ($nativeCmake -match 'remap-path-prefix=\$ENV\{USERPROFILE\}=/idcam/build') 'Build DLL native Rust menyamarkan path profil pengguna'

# Service
Assert-True ($install -match "IDCamSharedMemoryBroker" -and $install -match "StartMode -ne 'Auto'" -and $install -match "LocalSystem") 'Install memverifikasi service Auto/LocalSystem/Running dan path'
Assert-True ($install -match 'Protect-InstallTree' -and $install -match 'icacls.exe') 'Seluruh pohon instalasi dilindungi dari modifikasi pengguna biasa'
Assert-True ($uninstall -match "sc\.exe delete") 'Uninstall menghapus service'

# Kebijakan uninstall dipisahkan sebagai pure functions agar dapat diuji tanpa Registry.
$policy = Read-Text 'installer\scripts\UninstallPolicy.ps1'
Assert-True ($uninstall -match "UninstallPolicy\.ps1") 'Uninstaller memakai kebijakan cleanup yang dapat diuji'
Assert-True ($install -match 'installer\\UninstallPolicy\.ps1') 'Installer memverifikasi helper policy uninstall tersedia'
Assert-True ($policy -match 'Software\\Classes\\CLSID') 'Daftar key cleanup menggunakan jalur Software\Classes yang spesifik'
Assert-True ($policy -match "9D2C1F4A-6B7E-4E83-A15C-3B8F5D0A7E21") 'Kebijakan cleanup menggunakan CLSID DirectShow IDCam'
Assert-True ($policy -match 'Test-IDCamFallbackCleanupAllowed') 'Fallback cleanup diputuskan oleh pure function'
Assert-True ($uninstall -match "RegistryHive]::LocalMachine") 'Cleanup DirectShow hanya menargetkan HKLM'
Assert-True ($uninstall -match 'Get-MFRegistrationServerPath' -and $uninstall -match 'mfDisposition -eq .Conflict') 'Cleanup MF menolak path instalasi yang berbeda'
Assert-True ($uninstall -match 'RegistryView]::Registry64' -and $uninstall -match 'RegistryView]::Registry32') 'Cleanup memeriksa view 64-bit dan 32-bit'
Assert-True ($uninstall -match 'regsvr32.*' -or $uninstall -match 'Start-Process') 'Unregister DLL dieksekusi melalui proses terpisah'
Assert-True ($uninstall -match 'ExitCode' -and $uninstall -match 'Add-Problem') 'Kegagalan unregister dicatat'
Assert-True (-not ($uninstall -match "OpenBaseKey\([^\n]*CurrentUser")) 'Uninstaller tidak menghapus override HKCU'
Assert-True (-not ($uninstall -match '(?i)DeleteSubKeyTree\([^\n]*Software\\Classes\\CLSID\\\$')) 'Tidak menghapus kategori CLSID induk'
Assert-True ($iss -match 'Result := False' -and $iss -match 'Uninstall-IDCamComponents') 'Inno membatalkan uninstall jika cleanup komponen gagal'
Assert-True (-not ($iss -match 'Program files will still be deleted')) 'Pesan uninstall tidak lagi menyatakan file dihapus saat gagal'
# Pesan dua bahasa setara
$id = [regex]::Matches($iss, '(?m)^indonesian\.(\w+)=') | ForEach-Object { $_.Groups[1].Value } | Sort-Object
$en = [regex]::Matches($iss, '(?m)^english\.(\w+)=') | ForEach-Object { $_.Groups[1].Value } | Sort-Object
Assert-True (($id -join ',') -eq ($en -join ',')) 'CustomMessages Indonesia = Inggris'
foreach ($used in [regex]::Matches($iss, "CustomMessage\('(\w+)'\)") | ForEach-Object { $_.Groups[1].Value } | Sort-Object -Unique) {
    Assert-True ($id -contains $used) "CustomMessage '$used' terdefinisi"
}

# Manifest dependensi
foreach ($component in $manifest.components) {
    if ($component.archiveSha256) { Assert-True ($component.archiveSha256 -match '^[0-9a-f]{64}$') "Hash arsip $($component.id) valid" }
    foreach ($item in @($component.extract)) { if ($item.sha256) { Assert-True ($item.sha256 -match '^[0-9a-f]{64}$') "Hash $($item.to) valid" } }
}
$serverEntry = $manifest.components | Where-Object { $_.repoPath }
$serverPath = Join-Path $root $serverEntry.repoPath
Assert-True ((Test-Path $serverPath) -and ((Get-Sha256 $serverPath) -eq $serverEntry.sha256)) 'scrcpy-server di repo cocok hash manifest'
Assert-True ((Read-Text 'rust\idcam-streaming\src\scrcpy.rs') -match $serverEntry.sha256) 'Hash manifest = hash runtime ScrcpyConstants'
Assert-True ((Test-Path (Join-Path $root 'installer\Languages\Indonesian.isl')) -and (Test-Path (Join-Path $root 'assets\IDCam.ico'))) 'Berkas bahasa dan ikon ada'

# Skrip lama tidak lagi memaksa Program Files
foreach ($f in 'scripts\apply-release.ps1', 'scripts\register-vcam-machine.ps1') {
    Assert-True (-not ((Read-Text $f) -match 'harus berada di bawah Program Files')) "$f tidak memaksa Program Files"
}

if ($failures.Count -gt 0) { Write-Host "`n$($failures.Count) pengujian gagal." -ForegroundColor Red; exit 1 }
Write-Host "`nSemua pengujian statis installer lulus." -ForegroundColor Green
