<#
.SYNOPSIS
  Mendiagnosis IDCam Virtual Camera tanpa membuka aplikasi IDCam. Hanya MEMBACA registri; tidak mengubah apa pun.
.DESCRIPTION
  1) Menampilkan pendaftaran CLSID IDCam di HKCU/HKLM pada tampilan registri 64 dan 32 bit.
  2) Menjalankan idcam_vcam_diag.exe (masing-masing menguji tampilan registri dan DLL miliknya) dan menampilkan RANTAI BUKTI berurutan:
     COM activation -> DirectShow enumeration -> filter dibuat dari moniker -> streaming placeholder.

  Pada Windows 64 bit alat x64 WAJIB ada: bila tidak ditemukan hasilnya FAIL dan kode keluar 2 (pemeriksaan utama tidak dijalankan, jadi tidak
  boleh dianggap lulus). Alat x86 opsional: bila tidak ada, dilewati (SKIP).

  Kode keluar: 0 = semua pemeriksaan yang diwajibkan dijalankan dan lulus; 1 = ada pemeriksaan FAIL; 2 = alat wajib tidak ditemukan / tidak dapat dijalankan.
  Kompatibel dengan Windows PowerShell 5.1.
.PARAMETER VcamRoot
  Folder yang berisi x64\ dan x86\ (idcam_vcam_diag.exe). Bawaan: native\vcam\dist di repo, lalu folder staging portable
  di %LOCALAPPDATA%\IDCam\vcam.
.PARAMETER Seconds
  Lama uji streaming per arsitektur (bawaan 3 detik).
.PARAMETER NoStream
  Lewati uji streaming.
.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts\diagnose-vcam.ps1
#>
[CmdletBinding()]
param(
    [string]$VcamRoot,
    [ValidateRange(1, 60)][int]$Seconds = 3,
    [switch]$NoStream
)
$ErrorActionPreference = 'Stop'
$clsid = '{9D2C1F4A-6B7E-4E83-A15C-3B8F5D0A7E21}'
$category = '{860BB310-5D01-11D0-BD3B-00A0C911CE86}'

# Rencana pemeriksaan: alat apa yang wajib dan mana yang opsional. Murni (hanya memeriksa keberadaan berkas) agar dapat dites.
function Get-DiagnosticPlan {
    param([string]$Root, [bool]$Is64BitOS)
    $plan = New-Object System.Collections.ArrayList
    if ($Is64BitOS) {
        $exe = Join-Path $Root 'x64\idcam_vcam_diag.exe'
        [void]$plan.Add([pscustomobject]@{ Arch = 'x64'; Exe = $exe; Required = $true; Exists = (Test-Path -LiteralPath $exe -PathType Leaf) })
    }
    $exe86 = Join-Path $Root 'x86\idcam_vcam_diag.exe'
    # Pada OS 32 bit alat x86 satu-satunya yang ada, jadi wajib. Pada OS 64 bit alat x86 boleh dilewati.
    [void]$plan.Add([pscustomobject]@{ Arch = 'x86'; Exe = $exe86; Required = (-not $Is64BitOS); Exists = (Test-Path -LiteralPath $exe86 -PathType Leaf) })
    return $plan.ToArray()
}

# Vonis rencana: kode keluar 2 bila ada alat wajib yang tidak ada. Alat wajib yang tidak ada TIDAK PERNAH menghasilkan 0.
function Get-PlanVerdict {
    param($Plan)
    $items = @($Plan)
    $missing = @($items | Where-Object { $_.Required -and -not $_.Exists })
    $skipped = @($items | Where-Object { (-not $_.Required) -and (-not $_.Exists) })
    $runnable = @($items | Where-Object { $_.Exists })
    $exit = 0
    if ($missing.Count -gt 0) { $exit = 2 }
    elseif ($runnable.Count -eq 0) { $exit = 2 }
    return [pscustomobject]@{ MissingRequired = $missing; Skipped = $skipped; Runnable = $runnable; ExitCode = $exit }
}

function Find-DiagnosticRoot {
    param([string]$Explicit, [bool]$Is64BitOS)
    $candidates = New-Object System.Collections.ArrayList
    if ($Explicit) { [void]$candidates.Add($Explicit) }
    else {
        $repo = Split-Path -Parent $PSScriptRoot
        [void]$candidates.Add((Join-Path $repo 'native\vcam\dist'))
        $staging = Join-Path $env:LOCALAPPDATA 'IDCam\vcam'
        if (Test-Path -LiteralPath $staging) {
            foreach ($d in (Get-ChildItem -LiteralPath $staging -Directory | Sort-Object LastWriteTime -Descending)) { [void]$candidates.Add($d.FullName) }
        }
    }
    $firstExisting = $null
    foreach ($c in $candidates) {
        if (-not (Test-Path -LiteralPath $c)) { continue }
        if (-not $firstExisting) { $firstExisting = $c }
        $verdict = Get-PlanVerdict (Get-DiagnosticPlan -Root $c -Is64BitOS $Is64BitOS)
        if ($verdict.MissingRequired.Count -eq 0 -and $verdict.Runnable.Count -gt 0) { return $c }
    }
    return $firstExisting   # tidak ada yang lengkap: kembalikan yang pertama ada agar pesan kegagalan menyebut folder yang diperiksa
}

# Dipakai oleh scripts\tests\Test-VcamScripts.ps1 (dot-source): hanya definisi fungsi, tidak menjalankan diagnosis.
if ($MyInvocation.InvocationName -eq '.') { return }

$is64 = [Environment]::Is64BitOperatingSystem

Write-Host '=== Pendaftaran CLSID IDCam di registri ===' -ForegroundColor Cyan
$views = @{ 'x64' = [Microsoft.Win32.RegistryView]::Registry64; 'x86' = [Microsoft.Win32.RegistryView]::Registry32 }
foreach ($hive in 'CurrentUser', 'LocalMachine') {
    foreach ($arch in 'x64', 'x86') {
        $hiveLabel = 'HKLM'
        if ($hive -eq 'CurrentUser') { $hiveLabel = 'HKCU' }
        $label = $hiveLabel + '/' + $arch
        try {
            $root = [Microsoft.Win32.RegistryKey]::OpenBaseKey([Microsoft.Win32.RegistryHive]$hive, $views[$arch])
            $server = $root.OpenSubKey("Software\Classes\CLSID\$clsid\InprocServer32")
            $instance = $root.OpenSubKey("Software\Classes\CLSID\$category\Instance\$clsid")
            if (($null -eq $server) -and ($null -eq $instance)) { Write-Host ('  {0,-10} tidak terdaftar' -f $label); continue }
            $path = '(tanpa InprocServer32)'
            $fileState = '-'
            if ($null -ne $server) {
                $path = [string]$server.GetValue('')
                $fileState = 'BERKAS TIDAK ADA'
                if (Test-Path -LiteralPath ([Environment]::ExpandEnvironmentVariables($path.Trim('"')))) { $fileState = 'berkas ada' }
            }
            $instanceState = 'TIDAK ada'
            if ($null -ne $instance) {
                $instanceState = 'ada; CLSID=' + [string]$instance.GetValue('CLSID') + '; FriendlyName=' + [string]$instance.GetValue('FriendlyName')
            }
            Write-Host ('  {0,-10} {1}  [{2}]  entri perangkat: {3}' -f $label, $path, $fileState, $instanceState)
        } catch { Write-Host ('  {0,-10} tidak dapat dibaca: {1}' -f $label, $_.Exception.Message) -ForegroundColor Yellow }
    }
}

$root = Find-DiagnosticRoot -Explicit $VcamRoot -Is64BitOS $is64
if (-not $root) {
    Write-Host ''
    Write-Host '[FAIL] Folder alat diagnosis tidak ditemukan. Jalankan scripts\build-vcam.ps1 dulu, atau beri -VcamRoot.' -ForegroundColor Red
    exit 2
}

$plan = @(Get-DiagnosticPlan -Root $root -Is64BitOS $is64)
$verdict = Get-PlanVerdict $plan
Write-Host ''
Write-Host "Folder alat diagnosis: $root" -ForegroundColor Cyan

if ($verdict.MissingRequired.Count -gt 0) {
    foreach ($m in $verdict.MissingRequired) {
        Write-Host ('[FAIL] alat diagnosis {0} wajib tidak ditemukan: {1}' -f $m.Arch, $m.Exe) -ForegroundColor Red
    }
    Write-Host '       Pemeriksaan utama TIDAK dijalankan, jadi hasilnya bukan lulus. Jalankan scripts\build-vcam.ps1 (membangun x64 dan x86), lalu ulangi.' -ForegroundColor Red
    exit 2
}
foreach ($s in $verdict.Skipped) {
    Write-Host ('[SKIP] alat diagnosis {0} tidak ada ({1}); dilewati karena opsional.' -f $s.Arch, $s.Exe) -ForegroundColor Yellow
}

$exitCode = 0
foreach ($item in $verdict.Runnable) {
    Write-Host ''
    Write-Host ('=== Diagnosis {0} ===' -f $item.Arch) -ForegroundColor Cyan
    $diagArgs = @('--seconds', [string]$Seconds)
    if ($NoStream) { $diagArgs += '--no-stream' }
    $code = 2
    try {
        & $item.Exe @diagArgs
        $code = $LASTEXITCODE
    } catch {
        Write-Host ('[FAIL] {0}: alat tidak dapat dijalankan: {1}' -f $item.Arch, $_.Exception.Message) -ForegroundColor Red
        $code = 2
    }
    if ($null -eq $code) { $code = 2 }
    if ($code -ne 0) {
        Write-Host ('[FAIL] {0}: kode keluar {1}' -f $item.Arch, $code) -ForegroundColor Red
        if ($code -gt $exitCode) { $exitCode = [int]$code }
    }
}

Write-Host ''
if ($exitCode -eq 0) { Write-Host 'Semua pemeriksaan yang diwajibkan dijalankan dan lulus (periksa juga baris WARN di atas).' -ForegroundColor Green }
else { Write-Host 'Ada pemeriksaan yang gagal; lihat RANTAI BUKTI dan baris FAIL di atas.' -ForegroundColor Red }
exit $exitCode
