<#
.SYNOPSIS
  Build/pasang atau hapus IDCam Shared Memory Broker Windows Service.
.DESCRIPTION
  Binary service dibuat dari crate Rust idcam-broker, berjalan sebagai LocalSystem,
  membuat Global\IDCam.VirtualCamera.Frames.v2,
  memberi Interactive Users hak baca/tulis, dan LocalService hak baca. DirectShow
  tetap menggunakan protokol dan mapping yang sama.
#>
[CmdletBinding()]
param(
    [switch]$Install,
    [switch]$Uninstall,
    [string]$InstallDirectory = (Join-Path $env:ProgramFiles 'IDCam\broker'),
    [string]$PublishedDirectory
)
$ErrorActionPreference = 'Stop'
if ($Install -eq $Uninstall) { throw 'Pilih tepat satu: -Install atau -Uninstall.' }
$serviceName = 'IDCamSharedMemoryBroker'
function Test-Administrator {
    $p = [Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
    $p.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}
if (-not (Test-Administrator)) { throw 'Jalankan PowerShell sebagai Administrator.' }

if ($Uninstall) {
    $svc = Get-Service -Name $serviceName -ErrorAction SilentlyContinue
    if ($svc) {
        if ($svc.Status -ne 'Stopped') { Stop-Service -Name $serviceName -Force }
        & sc.exe delete $serviceName | Out-Host
        if ($LASTEXITCODE -ne 0) { throw "sc.exe delete gagal: $LASTEXITCODE" }
    }
    Write-Host 'Broker service dihapus. File program tidak dihapus otomatis.'
    exit 0
}

if ([string]::IsNullOrWhiteSpace($PublishedDirectory)) {
    # Mode development: build broker Windows native dari workspace Rust.
    $root = Split-Path -Parent $PSScriptRoot
    $manifest = Join-Path $root 'Cargo.toml'
    if (-not (Test-Path -LiteralPath $manifest -PathType Leaf)) {
        throw "Cargo workspace tidak ditemukan: $manifest"
    }
    $publish = Join-Path $root 'artifacts\broker-publish'
    & cargo build --manifest-path $manifest --release -p idcam-broker --target x86_64-pc-windows-msvc
    if ($LASTEXITCODE -ne 0) {
        throw "cargo build broker Rust gagal: $LASTEXITCODE"
    }
    New-Item -ItemType Directory -Force -Path $publish | Out-Null
    $rustExe = Join-Path $root 'target\x86_64-pc-windows-msvc\release\idcam-shared-memory-broker.exe'
    if (-not (Test-Path -LiteralPath $rustExe -PathType Leaf)) { throw "Binary Rust tidak ditemukan: $rustExe" }
    Copy-Item -LiteralPath $rustExe -Destination (Join-Path $publish 'IDCam.SharedMemoryBroker.exe') -Force
}
else {
    # Mode installer: gunakan binary yang sudah dikemas.
    $publish = [IO.Path]::GetFullPath($PublishedDirectory)

    $publishedExe = Join-Path $publish 'IDCam.SharedMemoryBroker.exe'

    if (-not (Test-Path -LiteralPath $publishedExe -PathType Leaf)) {
        throw "Publish broker tidak lengkap. Executable tidak ditemukan: $publishedExe"
    }
}
# Hentikan service SEBELUM mengganti executable yang sedang dipakai proses service.
$existing = Get-Service -Name $serviceName -ErrorAction SilentlyContinue
if ($existing -and $existing.Status -ne 'Stopped') {
    Stop-Service -Name $serviceName -Force
    (Get-Service -Name $serviceName).WaitForStatus('Stopped', [TimeSpan]::FromSeconds(20))
}

New-Item -ItemType Directory -Force -Path $InstallDirectory | Out-Null
# Mode in-place: installer (IDCam-Setup.exe) sudah menaruh publish broker di folder tujuan.
$sameDirectory = [IO.Path]::GetFullPath($publish).TrimEnd('\') -ieq [IO.Path]::GetFullPath($InstallDirectory).TrimEnd('\')
if (-not $sameDirectory) {
    Get-ChildItem -LiteralPath $publish -Force |
        Copy-Item -Destination $InstallDirectory -Recurse -Force -ErrorAction Stop
}
$exe = Join-Path $InstallDirectory 'IDCam.SharedMemoryBroker.exe'
if (-not (Test-Path $exe)) { throw "Executable broker tidak ditemukan: $exe" }

if ($existing) {
    & sc.exe config $serviceName binPath= "`"$exe`"" start= auto obj= LocalSystem | Out-Host
} else {
    & sc.exe create $serviceName binPath= "`"$exe`"" start= auto obj= LocalSystem DisplayName= "IDCam Shared Memory Broker" | Out-Host
}
if ($LASTEXITCODE -ne 0) { throw "Konfigurasi service gagal: $LASTEXITCODE" }
& sc.exe description $serviceName "Menyediakan Global shared memory untuk kamera virtual IDCam lintas sesi Windows." | Out-Host
if ($LASTEXITCODE -ne 0) { throw "Set description gagal: $LASTEXITCODE" }
Start-Service -Name $serviceName
(Get-Service -Name $serviceName).WaitForStatus('Running', [TimeSpan]::FromSeconds(15))

# Status RUNNING saja tidak membuktikan mapping lintas sesi telah dibuat.
# Buka mapping dari token Administrator interaktif dan validasi header protokolnya.
$mappingName = 'Global\IDCam.VirtualCamera.Frames.v2'
$expected = [ordered]@{
    Magic = [uint32]0x56434449
    Version = [uint32]2
    Slots = [uint32]3
    Capacity = [uint32](3840 * 2160 * 4)
    HeaderSize = [uint32]4096
}
$ready = $false
$lastError = $null
for ($attempt = 0; $attempt -lt 30; $attempt++) {
    $mapping = $null
    $view = $null
    try {
        $mapping = [System.IO.MemoryMappedFiles.MemoryMappedFile]::OpenExisting(
            $mappingName,
            [System.IO.MemoryMappedFiles.MemoryMappedFileRights]::ReadWrite)
        $view = $mapping.CreateViewAccessor(0, 4096,
            [System.IO.MemoryMappedFiles.MemoryMappedFileAccess]::Read)
        $magic = $view.ReadUInt32(0)
        $version = $view.ReadUInt32(4)
        $slots = $view.ReadUInt32(8)
        $capacity = $view.ReadUInt32(12)
        $headerSize = $view.ReadUInt32(16)
        if ($magic -ne $expected.Magic -or $version -ne $expected.Version -or
            $slots -ne $expected.Slots -or $capacity -ne $expected.Capacity -or
            $headerSize -ne $expected.HeaderSize) {
            throw ('Header mapping tidak cocok: magic=0x{0:X8}, version={1}, slots={2}, capacity={3}, header={4}' -f `
                $magic, $version, $slots, $capacity, $headerSize)
        }
        $ready = $true
        break
    }
    catch {
        $lastError = $_.Exception.Message
        Start-Sleep -Milliseconds 500
    }
    finally {
        if ($null -ne $view) { $view.Dispose() }
        if ($null -ne $mapping) { $mapping.Dispose() }
    }
}
if (-not $ready) {
    $service = Get-CimInstance Win32_Service -Filter "Name='$serviceName'"
    throw "Broker service berstatus $($service.State), tetapi $mappingName tidak dapat dibuka/divalidasi dari sesi interaktif. Error terakhir: $lastError. Pemasangan dihentikan; jangan lanjutkan registrasi MF."
}
Write-Host "Broker READY sebagai LocalSystem; mapping $mappingName dan header v2 tervalidasi." -ForegroundColor Green
Write-Host "Broker executable: $exe"
