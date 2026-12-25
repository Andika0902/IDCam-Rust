<#
.SYNOPSIS
  Tes mandiri (tanpa Pester) untuk logika keputusan diagnose-vcam.ps1 dan clean-stale-vcam.ps1. Tidak menyentuh registri sungguhan dan tidak menghapus apa pun.
  Kompatibel dengan Windows PowerShell 5.1. Kode keluar 0 bila semua lulus, 1 bila ada yang gagal.
.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts\tests\Test-VcamScripts.ps1
#>
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\diagnose-vcam.ps1')
. (Join-Path $PSScriptRoot '..\clean-stale-vcam.ps1')

$script:failures = 0
$script:checks = 0
function Assert-True {
    param([bool]$Condition, [string]$Name)
    $script:checks++
    if ($Condition) { Write-Host "  ok   $Name" } else { $script:failures++; Write-Host "  GAGAL $Name" -ForegroundColor Red }
}

function New-Root {
    param([string[]]$Archs)
    $root = Join-Path ([IO.Path]::GetTempPath()) ('idcam-ps-tests-' + [Guid]::NewGuid().ToString('N'))
    foreach ($a in $Archs) {
        $dir = Join-Path $root $a
        New-Item -ItemType Directory -Path $dir -Force | Out-Null
        Set-Content -LiteralPath (Join-Path $dir 'idcam_vcam_diag.exe') -Value 'x'
    }
    New-Item -ItemType Directory -Path $root -Force | Out-Null
    return $root
}

$roots = New-Object System.Collections.ArrayList
try {
    Write-Host 'diagnose-vcam.ps1: rencana dan vonis'

    $r = New-Root @('x86'); [void]$roots.Add($r)
    $v = Get-PlanVerdict (Get-DiagnosticPlan -Root $r -Is64BitOS $true)
    Assert-True ($v.ExitCode -eq 2) 'Windows 64 bit tanpa alat x64 (hanya x86 ada): kode keluar 2, bukan 0'
    Assert-True (@($v.MissingRequired | Where-Object { $_.Arch -eq 'x64' }).Count -eq 1) '  x64 dilaporkan sebagai alat wajib yang hilang'

    $r = New-Root @(); [void]$roots.Add($r)
    $v = Get-PlanVerdict (Get-DiagnosticPlan -Root $r -Is64BitOS $true)
    Assert-True ($v.ExitCode -eq 2) 'Windows 64 bit tanpa alat apa pun: kode keluar 2'

    $r = New-Root @('x64'); [void]$roots.Add($r)
    $v = Get-PlanVerdict (Get-DiagnosticPlan -Root $r -Is64BitOS $true)
    Assert-True ($v.ExitCode -eq 0) 'Windows 64 bit dengan x64 saja: boleh jalan'
    Assert-True (@($v.Skipped | Where-Object { $_.Arch -eq 'x86' }).Count -eq 1) '  x86 dilewati karena opsional'
    Assert-True (@($v.Runnable).Count -eq 1) '  hanya x64 yang dijalankan'

    $r = New-Root @('x64', 'x86'); [void]$roots.Add($r)
    $v = Get-PlanVerdict (Get-DiagnosticPlan -Root $r -Is64BitOS $true)
    Assert-True (($v.ExitCode -eq 0) -and (@($v.Runnable).Count -eq 2)) 'Windows 64 bit dengan x64 dan x86: keduanya dijalankan'

    $r = New-Root @('x86'); [void]$roots.Add($r)
    $v = Get-PlanVerdict (Get-DiagnosticPlan -Root $r -Is64BitOS $false)
    Assert-True ($v.ExitCode -eq 0) 'Windows 32 bit dengan x86: boleh jalan'

    $r = New-Root @(); [void]$roots.Add($r)
    $v = Get-PlanVerdict (Get-DiagnosticPlan -Root $r -Is64BitOS $false)
    Assert-True ($v.ExitCode -eq 2) 'Windows 32 bit tanpa x86: kode keluar 2'

    $r = New-Root @('x86'); [void]$roots.Add($r)
    $found = Find-DiagnosticRoot -Explicit $r -Is64BitOS $true
    Assert-True ($found -eq $r) 'Find-DiagnosticRoot: folder eksplisit tanpa x64 tetap dikembalikan (agar pesan FAIL menyebut folder itu)'

    Write-Host 'clean-stale-vcam.ps1: kepemilikan'
    $old = 'D:\Projects\IDCam\tools\vcam\x64\IDCamVirtualCamera.dll'
    Assert-True ($null -ne (Get-OwnershipReason -Clsid '{A823F096-A222-480E-8BC7-E4A1C12659DC}' -ServerPath $old -ServerFileExists $false)) 'CLSID lama yang dikenal + berkas hilang: milik IDCam'
    Assert-True ($null -ne (Get-OwnershipReason -Clsid '{a823f096-a222-480e-8bc7-e4a1c12659dc}' -ServerPath $old -ServerFileExists $false)) '  huruf kecil tetap dikenali'
    Assert-True ($null -ne (Get-OwnershipReason -Clsid '{B4A5F6C1-6C0F-4E26-9E0B-3D8E2C8A1F02}' -ServerPath $null -ServerFileExists $false)) 'CLSID lama yang dikenal tanpa InprocServer32: milik IDCam'
    Assert-True ($null -eq (Get-OwnershipReason -Clsid '{A823F096-A222-480E-8BC7-E4A1C12659DC}' -ServerPath $old -ServerFileExists $true)) 'CLSID lama tetapi berkas MASIH ADA: tidak disentuh'
    Assert-True ($null -eq (Get-OwnershipReason -Clsid '{9D2C1F4A-6B7E-4E83-A15C-3B8F5D0A7E21}' -ServerPath $old -ServerFileExists $false)) 'CLSID IDCam saat ini: tidak disentuh (dikelola aplikasi)'
    Assert-True ($null -ne (Get-OwnershipReason -Clsid '{11111111-2222-3333-4444-555555555555}' -ServerPath 'C:\x\IDCamVCamMF.dll' -ServerFileExists $false)) 'CLSID tak dikenal tetapi nama DLL lama IDCam + hilang: milik IDCam'
    Assert-True ($null -ne (Get-OwnershipReason -Clsid '{11111111-2222-3333-4444-555555555555}' -ServerPath 'C:\Users\u\AppData\Local\IDCam\vcam\old000\x64\idcam_vcam.dll' -ServerFileExists $false)) 'idcam_vcam.dll di folder staging IDCam milik CLSID lain + hilang: milik IDCam'
    Assert-True ($null -eq (Get-OwnershipReason -Clsid '{11111111-2222-3333-4444-555555555555}' -ServerPath 'C:\Other\idcam_vcam.dll' -ServerFileExists $false)) 'idcam_vcam.dll di luar folder IDCam: tidak disentuh'
    Assert-True ($null -eq (Get-OwnershipReason -Clsid '{11111111-2222-3333-4444-555555555555}' -ServerPath 'C:\Program Files\Vendor\IDCamPro.dll' -ServerFileExists $false)) 'perangkat pihak ketiga yang namanya memuat IDCam (DLL lain): tidak disentuh'
    Assert-True ($null -eq (Get-OwnershipReason -Clsid '{11111111-2222-3333-4444-555555555555}' -ServerPath 'C:\Program Files\obs-studio\data\obs-plugins\win-dshow\obs-virtualcam-module64.dll' -ServerFileExists $false)) 'OBS Virtual Camera: tidak pernah disentuh'
    Assert-True ($null -eq (Get-OwnershipReason -Clsid '{22222222-3333-4444-5555-666666666666}' -ServerPath 'C:\Program Files\Macaron\MacaronCam.dll' -ServerFileExists $false)) 'Macaron Camera: tidak pernah disentuh'
    Assert-True ($null -eq (Get-OwnershipReason -Clsid '{22222222-3333-4444-5555-666666666666}' -ServerPath 'C:\obs-studio\IDCamVirtualCamera.dll' -ServerFileExists $false)) 'nama DLL lama IDCam tetapi di jalur OBS: tidak disentuh (pengaman tambahan)'
    Assert-True ($null -eq (Get-OwnershipReason -Clsid '{33333333-4444-5555-6666-777777777777}' -ServerPath $null -ServerFileExists $false)) 'CLSID tak dikenal tanpa InprocServer32: tidak disentuh'
}
finally {
    foreach ($r in $roots) { if (Test-Path -LiteralPath $r) { Remove-Item -LiteralPath $r -Recurse -Force -ErrorAction SilentlyContinue } }
}

Write-Host ''
Write-Host ("{0} pemeriksaan, {1} gagal" -f $script:checks, $script:failures)
if ($script:failures -gt 0) { exit 1 }
exit 0
