<#
.SYNOPSIS
  Membangun IDCam-Setup.exe (Inno Setup 6.5+) dari source: publish app + broker, dependensi terverifikasi,
  staging dengan struktur sama seperti folder instalasi, verifikasi isi staging, lalu kompilasi installer.
.DESCRIPTION
  Jalankan dari Windows x64 dengan: .NET 10 SDK, Visual Studio C++ (hanya bila native perlu dibangun ulang),
  dan Inno Setup 6.5+ (ISCC.exe). Tidak memasang apa pun ke sistem build.
  Pipeline berhenti pada error pertama; tidak ada file pengganti/placeholder yang dibuat.
.PARAMETER UseExistingRelease
  Pakai artifacts\release\app-publish dan broker-publish yang sudah ada (lewati build-release.ps1).
.PARAMETER SkipTests
  Diteruskan ke build-release.ps1 (tidak disarankan).
.PARAMETER IsccPath
  Path ISCC.exe bila tidak berada di lokasi standar.
.PARAMETER OutputDirectory
  Default: artifacts\installer\output
#>
[CmdletBinding()]
param(
    [switch]$UseExistingRelease,
    [switch]$SkipTests,
    [switch]$SkipX86,
    [string]$IsccPath,
    [string]$OutputDirectory
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$artifacts = Join-Path $root 'artifacts'
$release = Join-Path $artifacts 'release'
$appPublish = Join-Path $release 'app-publish'
$brokerPublish = Join-Path $release 'broker-publish'
$staging = Join-Path $artifacts 'installer\staging'
if (-not $OutputDirectory) { $OutputDirectory = Join-Path $artifacts 'installer\output' }
$iss = Join-Path $root 'installer\IDCam.iss'

function Find-Iscc {
    if ($IsccPath) { if (Test-Path -LiteralPath $IsccPath) { return $IsccPath } else { throw "ISCC.exe tidak ditemukan: $IsccPath" } }
    if ($env:ISCC -and (Test-Path -LiteralPath $env:ISCC)) { return $env:ISCC }
    $candidates = @(
        (Join-Path ${env:ProgramFiles(x86)} 'Inno Setup 6\ISCC.exe'),
        (Join-Path $env:ProgramFiles 'Inno Setup 6\ISCC.exe'),
        (Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 6\ISCC.exe')
    )
    foreach ($c in $candidates) { if ($c -and (Test-Path -LiteralPath $c)) { return $c } }
    $cmd = Get-Command ISCC.exe -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    throw 'ISCC.exe (Inno Setup 6.5+) tidak ditemukan. Pasang dari https://jrsoftware.org/isdl.php atau berikan -IsccPath.'
}

if (-not [Environment]::Is64BitOperatingSystem) { throw 'Build installer memerlukan Windows 64-bit.' }
$iscc = Find-Iscc

# ProductVersion pada beberapa paket Inno Setup (termasuk instalasi Inno 7 tertentu)
# dapat kosong atau 0.0.0.0. Jangan menganggapnya sebagai versi asli; tanyakan
# langsung ke compiler melalui --version sebagai fallback.
$isccVersion = [string](Get-Item -LiteralPath $iscc).VersionInfo.ProductVersion
$parsedIsccVersion = $null
if ($isccVersion -match '(?<!\d)(\d+\.\d+(?:\.\d+){0,2})(?!\d)') {
    try { $parsedIsccVersion = [Version]$Matches[1] } catch { $parsedIsccVersion = $null }
}
if (-not $parsedIsccVersion -or $parsedIsccVersion -eq [Version]'0.0.0.0') {
    # Current Inno Setup ISCC does not implement --version. Resolve the matching
    # installation from Windows uninstall metadata before using the legacy fallback.
    $isccDirectory = [IO.Path]::GetFullPath((Split-Path -Parent $iscc)).TrimEnd('\')
    $uninstallRoots = @(
        'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall',
        'HKLM:\Software\Microsoft\Windows\CurrentVersion\Uninstall',
        'HKLM:\Software\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall'
    )
    foreach ($uninstallRoot in $uninstallRoots) {
        if (-not (Test-Path -LiteralPath $uninstallRoot)) { continue }
        foreach ($entry in Get-ChildItem -LiteralPath $uninstallRoot -ErrorAction SilentlyContinue) {
            $installed = Get-ItemProperty -LiteralPath $entry.PSPath -ErrorAction SilentlyContinue
            if (-not $installed.DisplayName -or $installed.DisplayName -notmatch '^Inno Setup') { continue }
            if (-not $installed.InstallLocation) { continue }
            try { $installDirectory = [IO.Path]::GetFullPath($installed.InstallLocation).TrimEnd('\') }
            catch { continue }
            if (-not [string]::Equals($installDirectory, $isccDirectory, [StringComparison]::OrdinalIgnoreCase)) { continue }
            try { $parsedIsccVersion = [Version]$installed.DisplayVersion } catch { $parsedIsccVersion = $null }
            if ($parsedIsccVersion) {
                $isccVersion = $parsedIsccVersion.ToString()
                break
            }
        }
        if ($parsedIsccVersion) { break }
    }

    if (-not $parsedIsccVersion) {
        $versionOutput = (& $iscc --version 2>&1 | Out-String).Trim()
        if ($LASTEXITCODE -ne 0) {
            throw "Tidak dapat membaca versi Inno Setup dari metadata, registry, maupun ISCC.exe --version. Output: $versionOutput"
        }
        if ($versionOutput -match '(?<!\d)(\d+\.\d+(?:\.\d+){0,2})(?!\d)') {
            try { $parsedIsccVersion = [Version]$Matches[1] } catch { $parsedIsccVersion = $null }
        }
        if (-not $parsedIsccVersion) {
            throw "Versi Inno Setup tidak dapat dikenali. Metadata: '$isccVersion'; output --version: '$versionOutput'."
        }
        $isccVersion = $parsedIsccVersion.ToString()
    }
} else {
    $isccVersion = $parsedIsccVersion.ToString()
}

if ($parsedIsccVersion -lt [Version]'6.5.0') {
    throw "Inno Setup $isccVersion terlalu lama; diperlukan 6.5.0+ (Indonesian.isl dan x64compatible)."
}
Write-Host "Inno Setup: $iscc ($isccVersion)" -ForegroundColor DarkGray

if (-not $SkipTests) {
    # Tes policy installer/uninstaller tidak menyentuh Registry atau service sungguhan.
    Write-Host "`n=== 0/5 TES POLICY INSTALLER ===" -ForegroundColor Cyan
    foreach ($testName in 'Test-UninstallPolicy.ps1', 'Test-Installer.ps1', 'Test-VcamScripts.ps1') {
        $testPath = Join-Path $root "scripts\tests\$testName"
        $testProcess = Start-Process -FilePath (Join-Path $env:windir 'System32\WindowsPowerShell\v1.0\powershell.exe') `
            -ArgumentList @('-NoProfile','-NonInteractive','-ExecutionPolicy','Bypass','-File',('"' + $testPath + '"')) `
            -Wait -PassThru
        if ($testProcess.ExitCode -ne 0) { throw "Tes $testName gagal (exit $($testProcess.ExitCode)). Build installer dihentikan." }
    }
    Write-Host 'Tes policy installer lulus.' -ForegroundColor Green
} else {
    Write-Warning 'Tes policy installer dilewati atas permintaan -SkipTests.'
}

$metadataJson = & cargo metadata --manifest-path (Join-Path $root 'Cargo.toml') --no-deps --format-version 1
if ($LASTEXITCODE -ne 0) { throw 'Cargo metadata gagal dibaca.' }
$metadata = $metadataJson | ConvertFrom-Json
$version = ($metadata.packages | Where-Object name -eq 'idcam-desktop').version
if (-not $version) { throw 'Versi idcam-desktop tidak ditemukan.' }

# 1) Publish app + broker (+ native dari native\vcam\dist, test)
if (-not $UseExistingRelease) {
    Write-Host "`n=== 1/5 BUILD RELEASE (restore, build, test, publish) ===" -ForegroundColor Cyan
    $args = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', (Join-Path $PSScriptRoot 'build-release.ps1'))
    if ($SkipTests) { $args += '-SkipTests' }
    if ($SkipX86) { $args += '-SkipX86' }
    & powershell.exe @args
    if ($LASTEXITCODE -ne 0) { throw "build-release.ps1 gagal (exit $LASTEXITCODE)." }
}
foreach ($required in @((Join-Path $appPublish 'IDCam.exe'), (Join-Path $brokerPublish 'IDCam.SharedMemoryBroker.exe'))) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) { throw "Hasil publish tidak ditemukan: $required" }
}

# 2) Dependensi (adb, ffmpeg) terverifikasi
Write-Host "`n=== 2/5 DEPENDENSI ===" -ForegroundColor Cyan
$deps = Join-Path $artifacts 'deps\files'
& (Join-Path $PSScriptRoot 'fetch-dependencies.ps1') -OutputDirectory $deps
if ($LASTEXITCODE -ne 0 -and $null -ne $LASTEXITCODE) { throw 'fetch-dependencies.ps1 gagal.' }

# 3) Staging = struktur folder instalasi
Write-Host "`n=== 3/5 STAGING ===" -ForegroundColor Cyan
if (Test-Path -LiteralPath $staging) { Remove-Item -LiteralPath $staging -Recurse -Force }
New-Item -ItemType Directory -Force -Path $staging | Out-Null

# Aplikasi (tanpa broker parsial dan vcam dari publish; keduanya diisi dari sumber resmi di bawah).
$robocopyArgs = @($appPublish, $staging, '/E', '/XD', 'broker', 'vcam', '/NFL', '/NDL', '/NJH', '/NJS', '/NP')
& robocopy.exe @robocopyArgs | Out-Null
if ($LASTEXITCODE -ge 8) { throw "robocopy app gagal ($LASTEXITCODE)." }
$global:LASTEXITCODE = 0

New-Item -ItemType Directory -Force -Path (Join-Path $staging 'broker'), (Join-Path $staging 'vcam'), (Join-Path $staging 'scripts'),
    (Join-Path $staging 'installer'), (Join-Path $staging 'licenses') | Out-Null
Copy-Item -Path (Join-Path $brokerPublish '*') -Destination (Join-Path $staging 'broker') -Recurse -Force
Copy-Item -Path (Join-Path $root 'native\vcam\dist\*') -Destination (Join-Path $staging 'vcam') -Recurse -Force
Copy-Item -Path (Join-Path $deps '*') -Destination $staging -Recurse -Force   # tools\platform-tools, tools\ffmpeg, licenses\FFmpeg-LGPL-3.0.txt

# scrcpy-server dari repo (sudah ikut publish via csproj); pastikan ada dan hash cocok dengan manifest.
$serverTarget = Join-Path $staging 'tools\scrcpy\scrcpy-server-v5.0.1'
if (-not (Test-Path -LiteralPath $serverTarget)) {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $serverTarget) | Out-Null
    Copy-Item -LiteralPath (Join-Path $root 'tools\scrcpy\scrcpy-server-v5.0.1') -Destination $serverTarget -Force
}
Copy-Item -LiteralPath (Join-Path $root 'tools\scrcpy\LICENSE') -Destination (Join-Path $staging 'licenses\scrcpy-Apache-2.0.txt') -Force

# Skrip yang dipakai installer/uninstaller dan diagnosis (bukan seluruh skrip build).
foreach ($name in 'install-shared-memory-broker.ps1', 'register-vcam-machine.ps1', 'register-mfcam.ps1',
                  'clean-stale-vcam.ps1', 'diagnose-vcam.ps1', 'diagnose-mfcam.ps1') {
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot $name) -Destination (Join-Path $staging 'scripts') -Force
}
Copy-Item -Path (Join-Path $root 'installer\scripts\*.ps1') -Destination (Join-Path $staging 'installer') -Force
Copy-Item -Path (Join-Path $root 'installer\licenses\*') -Destination (Join-Path $staging 'licenses') -Force
Copy-Item -LiteralPath (Join-Path $root 'NOTICE.md') -Destination (Join-Path $staging 'licenses\NOTICE.md') -Force

# 4) Verifikasi staging
Write-Host "`n=== 4/5 VERIFIKASI STAGING ===" -ForegroundColor Cyan
$manifest = Get-Content -LiteralPath (Join-Path $root 'installer\dependencies.json') -Raw | ConvertFrom-Json
$must = @(
    'IDCam.exe',
    'broker\IDCam.SharedMemoryBroker.exe',
    'vcam\x64\idcam_vcam.dll', 'vcam\x64\idcam_mfcam.dll', 'vcam\x64\idcam_mfcam_ctl.exe', 'vcam\x86\idcam_vcam.dll',
    'tools\platform-tools\adb.exe', 'tools\platform-tools\AdbWinApi.dll', 'tools\platform-tools\AdbWinUsbApi.dll',
    'tools\scrcpy\scrcpy-server-v5.0.1', 'tools\ffmpeg\ffmpeg.exe', 'tools\ffmpeg\ffprobe.exe',
    'scripts\install-shared-memory-broker.ps1', 'scripts\register-vcam-machine.ps1', 'scripts\register-mfcam.ps1',
    'installer\Install-IDCamComponents.ps1', 'installer\Uninstall-IDCamComponents.ps1', 'installer\UninstallPolicy.ps1',
    'licenses\FFmpeg-LGPL-3.0.txt', 'licenses\scrcpy-Apache-2.0.txt', 'licenses\THIRD-PARTY-NOTICES.txt'
)
$missing = @($must | Where-Object { -not (Test-Path -LiteralPath (Join-Path $staging $_) -PathType Leaf) })
if ($missing.Count -gt 0) { throw ('Staging tidak lengkap: ' + ($missing -join ', ')) }
foreach ($component in $manifest.components) {
    foreach ($item in @($component.extract)) {
        if ($item.sha256) {
            $path = Join-Path $staging ($item.to -replace '/', '\')
            if ((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant() -ne $item.sha256.ToLowerInvariant()) { throw "Hash staging berbeda dari manifest: $($item.to)" }
        }
    }
    if ($component.repoPath) {
        $serverHash = (Get-FileHash -LiteralPath $serverTarget -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($serverHash -ne $component.sha256.ToLowerInvariant()) { throw 'scrcpy-server di staging tidak cocok dengan hash terpin.' }
    }
}
# Pemeriksaan teks untuk skrip/konfigurasi.
$bad = Get-ChildItem -LiteralPath $staging -Recurse -File |
    Where-Object { $_.Extension -in '.ps1', '.json', '.config', '.xml', '.txt' } |
    Select-String -SimpleMatch -Pattern 'C:\Users\' -List
if ($bad) {
    throw ('Path profil pengguna ditemukan pada file teks: ' + (($bad | ForEach-Object Path) -join ', '))
}

# Pemeriksaan binary IDCam. CodeView RSDS menyimpan path PDB di dalam PE;
# scan byte ASCII + UTF-16LE menangkap path absolut yang tertanam di DLL/EXE.
$binaryCandidates = Get-ChildItem -LiteralPath $staging -Recurse -File |
    Where-Object { $_.Name -match '^(IDCam.*\.(dll|exe)|idcam_.*\.(dll|exe)|IDCam.*\.pdb)$' }
$binaryLeaks = @()
$asciiPattern = [System.Text.RegularExpressions.Regex]::new('[A-Za-z]:\\Users\\', [System.Text.RegularExpressions.RegexOptions]::IgnoreCase)
foreach ($binary in $binaryCandidates) {
    $bytes = [System.IO.File]::ReadAllBytes($binary.FullName)
    $asciiText = [System.Text.Encoding]::ASCII.GetString($bytes)
    $utf16Text = [System.Text.Encoding]::Unicode.GetString($bytes)
    if ($asciiPattern.IsMatch($asciiText) -or $asciiPattern.IsMatch($utf16Text)) {
        $binaryLeaks += $binary.FullName
    }
}
if ($binaryLeaks.Count -gt 0) {
    throw ('Path profil pengguna ditemukan di binary IDCam (termasuk metadata debug PE): ' + ($binaryLeaks -join ', '))
}
Write-Host ("Staging lengkap; hash cocok; {0} binary IDCam lolos pemeriksaan path." -f $binaryCandidates.Count) -ForegroundColor Green

# Manifest versi + hash seluruh berkas staging (artefak dokumentasi, ikut ke licenses\ di installer).
$files = Get-ChildItem -LiteralPath $staging -Recurse -File | Sort-Object FullName | ForEach-Object {
    [PSCustomObject]@{ path = $_.FullName.Substring($staging.Length + 1); bytes = $_.Length; sha256 = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant() }
}
[PSCustomObject]@{
    product = 'IDCam'; version = $version; generatedUtc = [DateTime]::UtcNow.ToString('o')
    dependencies = $manifest.components | ForEach-Object { [PSCustomObject]@{ id = $_.id; version = $_.version; license = $_.license; archiveSha256 = $_.archiveSha256 } }
    files = $files
} | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $staging 'licenses\dependency-manifest.json') -Encoding UTF8

# 5) Kompilasi installer
Write-Host "`n=== 5/5 KOMPILASI INSTALLER ===" -ForegroundColor Cyan
New-Item -ItemType Directory -Force -Path $OutputDirectory | Out-Null
& $iscc "/DStagingDir=$staging" "/DMyAppVersion=$version" "/DSourceRoot=$root" "/O$OutputDirectory" $iss
if ($LASTEXITCODE -ne 0) { throw "ISCC gagal (exit $LASTEXITCODE)." }
$setup = Join-Path $OutputDirectory 'IDCam-Setup.exe'
if (-not (Test-Path -LiteralPath $setup -PathType Leaf)) { throw "Output installer tidak ditemukan: $setup" }
$hash = (Get-FileHash -LiteralPath $setup -Algorithm SHA256).Hash
Set-Content -LiteralPath (Join-Path $OutputDirectory 'IDCam-Setup.exe.sha256') -Value "$hash  IDCam-Setup.exe" -Encoding ASCII
Copy-Item -LiteralPath (Join-Path $staging 'licenses\dependency-manifest.json') -Destination (Join-Path $OutputDirectory 'dependency-manifest.json') -Force
Write-Host "`nINSTALLER SIAP: $setup" -ForegroundColor Green
Write-Host ("Ukuran: {0:N1} MB; SHA-256: {1}" -f ((Get-Item -LiteralPath $setup).Length / 1MB), $hash)
