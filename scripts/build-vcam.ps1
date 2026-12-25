<#
.SYNOPSIS
  Membangun backend DirectShow x64/x86 dan Media Foundation x64 secara konsisten.
.DESCRIPTION
  Hasil baru ditaruh ke staging dan baru menggantikan native\vcam\dist setelah
  semua target wajib berhasil. Binary lama tidak akan tercampur dengan hasil build baru.
  Butuh Visual Studio C++ workload, Windows SDK, dan CMake.
#>
[CmdletBinding()]
param(
    [switch]$SkipX86,
    [switch]$RequireMediaFoundation,
    [ValidateSet('Release','Debug')][string]$Config = 'Release'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$src = Join-Path $root 'native\vcam'
$dist = Join-Path $src 'dist'
$stage = Join-Path $src ("dist.staging-" + [Guid]::NewGuid().ToString('N'))
$backup = Join-Path $src ("dist.backup-" + [Guid]::NewGuid().ToString('N'))
$buildRoot = Join-Path ([IO.Path]::GetTempPath()) ("IDCam-vcam-build-" + [Guid]::NewGuid().ToString('N'))

function Find-CMake {
    $cmd = Get-Command cmake -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }

    $programFilesX86 = [Environment]::GetFolderPath('ProgramFilesX86')
    $vswhere = Join-Path $programFilesX86 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere) {
        $vs = & $vswhere -latest -products * -property installationPath
        if ($LASTEXITCODE -ne 0 -or [string]::IsNullOrWhiteSpace($vs)) {
            throw 'vswhere tidak dapat menemukan instalasi Visual Studio.'
        }
        $candidate = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
        if (Test-Path -LiteralPath $candidate) { return $candidate }
    }
    throw 'cmake tidak ditemukan. Pasang Visual Studio dengan beban kerja C++ desktop, atau tambahkan cmake ke PATH.'
}

function Invoke-CMake {
    param([string[]]$Arguments, [string]$FailureMessage)
    & $script:cmake @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$FailureMessage (exit code $LASTEXITCODE)." }
}

function Build-Arch([string]$arch, [string]$folder) {
    $build = Join-Path $buildRoot $folder
    $out = Join-Path $stage $folder
    New-Item -ItemType Directory -Force -Path $out | Out-Null

    Invoke-CMake @('-S', $src, '-B', $build, '-A', $arch) "Konfigurasi CMake $arch gagal"
    Invoke-CMake @('--build', $build, '--config', $Config, '--parallel') "Build $arch gagal"

    $required = @('idcam_vcam.dll', 'idcam_vcam_diag.exe')
    if ($arch -eq 'x64') {
        $required += @('idcam_mfcam.dll', 'idcam_mfcam_ctl.exe')
    }

    foreach ($name in $required) {
        $built = Join-Path $build (Join-Path $Config $name)
        if (-not (Test-Path -LiteralPath $built -PathType Leaf)) {
            if ($arch -eq 'x64' -and -not $RequireMediaFoundation -and
                $name -in @('idcam_mfcam.dll', 'idcam_mfcam_ctl.exe')) {
                Write-Warning "Backend Media Foundation tidak tersedia: $name."
                continue
            }
            throw "Hasil build wajib tidak ditemukan: $built"
        }
        Copy-Item -LiteralPath $built -Destination (Join-Path $out $name) -Force
        Write-Host "OK: $out\$name"
    }

    if ($arch -eq 'x64' -and $RequireMediaFoundation) {
        foreach ($name in 'idcam_mfcam.dll', 'idcam_mfcam_ctl.exe') {
            if (-not (Test-Path -LiteralPath (Join-Path $out $name) -PathType Leaf)) {
                throw "Backend Media Foundation wajib tetapi tidak terbangun: $name. Periksa Windows SDK 10.0.22000+."
            }
        }
    }
}

$cmake = Find-CMake
try {
    New-Item -ItemType Directory -Force -Path $stage | Out-Null
    New-Item -ItemType Directory -Force -Path $buildRoot | Out-Null
    Build-Arch 'x64' 'x64'
    if (-not $SkipX86) {
        # x86 adalah target yang diminta secara eksplisit; kegagalannya harus menggagalkan build,
        # bukan sekadar warning yang membuat pipeline rilis melaporkan sukses palsu.
        Build-Arch 'Win32' 'x86'
    }

    if (Test-Path -LiteralPath $dist) {
        Move-Item -LiteralPath $dist -Destination $backup
    }
    try {
        Move-Item -LiteralPath $stage -Destination $dist
    }
    catch {
        if (Test-Path -LiteralPath $backup -and -not (Test-Path -LiteralPath $dist)) {
            Move-Item -LiteralPath $backup -Destination $dist
        }
        throw
    }

    if (Test-Path -LiteralPath $backup) {
        Remove-Item -LiteralPath $backup -Recurse -Force
    }
    Write-Host "Build native selesai dan dist diperbarui secara atomik: $dist" -ForegroundColor Green
}
catch {
    if (Test-Path -LiteralPath $stage) {
        Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue
    }
    throw
}
finally {
    if (Test-Path -LiteralPath $buildRoot) {
        Remove-Item -LiteralPath $buildRoot -Recurse -Force -ErrorAction SilentlyContinue
    }
}
