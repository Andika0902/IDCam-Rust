<#
.SYNOPSIS
  Membersihkan sisa pendaftaran IDCam LAMA yang menunjuk ke DLL yang sudah tidak ada. Bawaannya DRY-RUN: hanya menampilkan, tidak menghapus.
.DESCRIPTION
  Sebuah CLSID dianggap milik IDCam dan usang hanya bila SEMUA berikut benar:
    - bukan CLSID IDCam saat ini ({9D2C1F4A-...}; yang itu dikelola aplikasi lewat Pasang/Perbaiki/Lepas),
    - berkas InprocServer32-nya benar-benar TIDAK ada (atau kunci InprocServer32 tidak ada),
    - dan salah satu dari: (a) CLSID-nya termasuk daftar CLSID lama IDCam yang sudah diketahui; (b) nama DLL-nya salah satu nama DLL lama IDCam
      (IDCamVirtualCamera.dll, IDCamVCamMF.dll); (c) DLL-nya idcam_vcam.dll di dalam folder staging IDCam (...\IDCam\vcam\...) milik CLSID lain.
  FriendlyName TIDAK pernah menjadi dasar kepemilikan: perangkat pihak ketiga yang kebetulan bernama mirip tidak disentuh. Jalur yang memuat OBS atau Macaron
  juga tidak pernah disentuh. Kamera lain tidak pernah dibaca untuk dihapus.
  Dengan -Apply, yang dihapus hanya kunci CLSID kandidat dan entri perangkat pada kategori Video Capture Sources yang nilai CLSID-nya sama dengan kandidat.
  HKLM hanya diproses bila skrip dijalankan sebagai administrator. Kompatibel dengan Windows PowerShell 5.1.
.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts\clean-stale-vcam.ps1            # lihat dulu
  powershell -ExecutionPolicy Bypass -File scripts\clean-stale-vcam.ps1 -Apply     # hapus
#>
[CmdletBinding()]
param([switch]$Apply)
$ErrorActionPreference = 'Stop'
$CurrentClsid = '{9D2C1F4A-6B7E-4E83-A15C-3B8F5D0A7E21}'
$Category = '{860BB310-5D01-11D0-BD3B-00A0C911CE86}'
# CLSID lama yang sudah dipastikan milik IDCam (iterasi sebelumnya).
$KnownLegacyClsids = @{
    '{A823F096-A222-480E-8BC7-E4A1C12659DC}' = 'CLSID lama IDCam (IDCamVirtualCamera.dll)'
    '{B4A5F6C1-6C0F-4E26-9E0B-3D8E2C8A1F02}' = 'CLSID lama IDCam (IDCamVCamMF.dll)'
    '{90566561-5180-4456-AEDB-2394A07234E2}' = 'CLSID lama IDCam'
}
$LegacyDllNames = @('IDCamVirtualCamera.dll', 'IDCamVCamMF.dll')
$ThirdPartyPattern = '(?i)obs-|obs studio|obs_|macaron'

# Alasan sebuah CLSID dianggap milik IDCam dan usang; $null bila TIDAK boleh disentuh. Murni (tanpa akses registri) agar dapat dites.
function Get-OwnershipReason {
    param([string]$Clsid, [string]$ServerPath, [bool]$ServerFileExists)
    if ($Clsid -ieq $CurrentClsid) { return $null }        # dikelola aplikasi
    if ($ServerFileExists) { return $null }                # berkas masih ada: bukan sisa yang rusak
    if ($ServerPath -and ($ServerPath -match $ThirdPartyPattern)) { return $null }   # jangan pernah menyentuh OBS/Macaron
    $normalized = $Clsid.ToUpperInvariant()
    if ($KnownLegacyClsids.ContainsKey($normalized)) { return $KnownLegacyClsids[$normalized] }
    if ($ServerPath) {
        $leaf = [IO.Path]::GetFileName($ServerPath.Trim('"'))
        foreach ($name in $LegacyDllNames) { if ($leaf -ieq $name) { return 'nama DLL lama milik IDCam (' + $leaf + ')' } }
        if (($leaf -ieq 'idcam_vcam.dll') -and ($ServerPath -match '(?i)\\IDCam\\vcam\\')) { return 'DLL idcam_vcam.dll di folder staging IDCam milik CLSID lain' }
    }
    return $null
}

# Dipakai oleh scripts\tests\Test-VcamScripts.ps1 (dot-source): hanya definisi fungsi.
if ($MyInvocation.InvocationName -eq '.') { return }

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)

function Get-ServerInfo {
    param($Root, [string]$Clsid)
    $server = $Root.OpenSubKey("Software\Classes\CLSID\$Clsid\InprocServer32")
    if ($null -eq $server) { return [pscustomobject]@{ Path = $null; Exists = $false; HasClassKey = ($null -ne $Root.OpenSubKey("Software\Classes\CLSID\$Clsid")) } }
    $path = [string]$server.GetValue('')
    $exists = $false
    if ($path) { $exists = Test-Path -LiteralPath ([Environment]::ExpandEnvironmentVariables($path.Trim('"'))) -PathType Leaf }
    return [pscustomobject]@{ Path = $path; Exists = $exists; HasClassKey = $true }
}

function Get-Candidates {
    param($Hive, $View)
    $root = [Microsoft.Win32.RegistryKey]::OpenBaseKey($Hive, $View)
    try {
        $ids = @{}
        foreach ($known in $KnownLegacyClsids.Keys) { $ids[$known] = $true }
        $classes = $root.OpenSubKey('Software\Classes\CLSID')
        if ($null -ne $classes) {
            foreach ($name in $classes.GetSubKeyNames()) {
                if ($name -notlike '{*}') { continue }
                $server = $classes.OpenSubKey($name + '\InprocServer32')
                if ($null -eq $server) { continue }
                $leaf = [IO.Path]::GetFileName(([string]$server.GetValue('')).Trim('"'))
                if (($LegacyDllNames -contains $leaf) -or ($leaf -ieq 'idcam_vcam.dll')) { $ids[$name.ToUpperInvariant()] = $true }
            }
        }
        $result = New-Object System.Collections.ArrayList
        foreach ($id in $ids.Keys) {
            $info = Get-ServerInfo -Root $root -Clsid $id
            $hasInstance = ($null -ne $root.OpenSubKey("Software\Classes\CLSID\$Category\Instance\$id"))
            if ((-not $info.HasClassKey) -and (-not $hasInstance)) { continue }   # nada ada di hive ini
            $reason = Get-OwnershipReason -Clsid $id -ServerPath $info.Path -ServerFileExists $info.Exists
            [void]$result.Add([pscustomobject]@{ Clsid = $id; Reason = $reason; Path = $info.Path; Exists = $info.Exists })
        }
        return $result.ToArray()
    } finally { $root.Dispose() }
}

function Remove-Candidate {
    param($Hive, $View, [string]$Clsid)
    $root = [Microsoft.Win32.RegistryKey]::OpenBaseKey($Hive, $View)
    try {
        # Entri perangkat dihapus hanya bila nilai CLSID-nya sama dengan kandidat (bukan berdasarkan nama atau FriendlyName).
        $instances = $root.OpenSubKey("Software\Classes\CLSID\$Category\Instance")
        if ($null -ne $instances) {
            foreach ($name in $instances.GetSubKeyNames()) {
                $k = $instances.OpenSubKey($name)
                if (([string]$k.GetValue('CLSID')) -ieq $Clsid) { $root.DeleteSubKeyTree("Software\Classes\CLSID\$Category\Instance\$name", $false) }
            }
        }
        $root.DeleteSubKeyTree("Software\Classes\CLSID\$Clsid", $false)
    } finally { $root.Dispose() }
}

$total = 0
foreach ($hiveName in 'CurrentUser', 'LocalMachine') {
    foreach ($viewName in 'Registry64', 'Registry32') {
        $hiveLabel = 'HKLM'
        if ($hiveName -eq 'CurrentUser') { $hiveLabel = 'HKCU' }
        $label = $hiveLabel + '/' + $viewName
        if (($hiveName -eq 'LocalMachine') -and (-not $isAdmin)) { Write-Host "[LEWATI] $label : butuh administrator" -ForegroundColor Yellow; continue }
        $hive = [Microsoft.Win32.RegistryHive]$hiveName
        $view = [Microsoft.Win32.RegistryView]$viewName
        foreach ($c in @(Get-Candidates -Hive $hive -View $view)) {
            if ($null -eq $c.Reason) {
                if ($c.Exists) { Write-Host ("[DIPERTAHANKAN] $label $($c.Clsid): berkas masih ada -> $($c.Path)") }
                continue
            }
            $total++
            $where = 'tanpa InprocServer32'
            if ($c.Path) { $where = $c.Path + ' [TIDAK ADA]' }
            $action = 'AKAN DIHAPUS'
            if ($Apply) { $action = 'HAPUS' }
            Write-Host ("[$action] $label $($c.Clsid) ($($c.Reason)) -> $where")
            if ($Apply) { Remove-Candidate -Hive $hive -View $view -Clsid $c.Clsid }
        }
    }
}
if ($total -eq 0) { Write-Host 'Tidak ada sisa pendaftaran IDCam lama yang ditemukan.' -ForegroundColor Green }
elseif (-not $Apply) { Write-Host ''; Write-Host "$total entri akan dihapus. Jalankan ulang dengan -Apply untuk menghapus." -ForegroundColor Cyan }
else { Write-Host ''; Write-Host "$total entri dihapus." -ForegroundColor Green }
