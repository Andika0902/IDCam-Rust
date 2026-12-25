<#
.SYNOPSIS
  Pure policy tests for IDCam uninstall. Does not access Windows Registry, services, or COM.
  Run: pwsh -NoProfile -File scripts/tests/Test-UninstallPolicy.ps1
#>
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\installer\scripts\UninstallPolicy.ps1')
$script:checks = 0
$script:failures = 0
function Assert-Equal($Expected, $Actual, [string]$Name) {
    $script:checks++
    if ($Expected -ceq $Actual) { Write-Host "[PASS] $Name" }
    else { $script:failures++; Write-Host "[FAIL] $Name expected=[$Expected] actual=[$Actual]" -ForegroundColor Red }
}
function Assert-True([bool]$Condition, [string]$Name) {
    $script:checks++
    if ($Condition) { Write-Host "[PASS] $Name" }
    else { $script:failures++; Write-Host "[FAIL] $Name" -ForegroundColor Red }
}

$expectedKeys = @(
 'Software\Classes\CLSID\{860BB310-5D01-11D0-BD3B-00A0C911CE86}\Instance\{9D2C1F4A-6B7E-4E83-A15C-3B8F5D0A7E21}',
 'Software\Classes\CLSID\{083863F1-70DE-11D0-BD40-00A0C911CE86}\Instance\{9D2C1F4A-6B7E-4E83-A15C-3B8F5D0A7E21}',
 'Software\Classes\Filter\{9D2C1F4A-6B7E-4E83-A15C-3B8F5D0A7E21}',
 'Software\Classes\CLSID\{9D2C1F4A-6B7E-4E83-A15C-3B8F5D0A7E21}'
)
$actualKeys = @(Get-IDCamDirectShowOwnedKeys)
Assert-Equal 4 $actualKeys.Count 'Tepat empat key cleanup yang dimiliki IDCam'
for ($i=0; $i -lt 4; $i++) { Assert-Equal $expectedKeys[$i] $actualKeys[$i] "Key $i cocok dengan DLL DirectShow" }

$expected = Join-Path ([IO.Path]::GetTempPath()) 'IDCam\vcam\x64\idcam_vcam.dll'
Assert-Equal 'Owned' (Get-IDCamRegistrationDisposition -RegisteredServerPath $expected -ExpectedDllPath $expected -AnyOwnedKeyPresent $true) 'Path terdaftar sama dengan DLL instalasi ini'
Assert-Equal 'Conflict' (Get-IDCamRegistrationDisposition -RegisteredServerPath 'C:\OtherIDCam\idcam_vcam.dll' -ExpectedDllPath $expected -AnyOwnedKeyPresent $true) 'Path instalasi lain tidak boleh disentuh'
Assert-Equal 'OrphanedOwnedKeys' (Get-IDCamRegistrationDisposition -RegisteredServerPath $null -ExpectedDllPath $expected -AnyOwnedKeyPresent $true) 'Key yatim dengan CLSID IDCam dikenali'
Assert-Equal 'Absent' (Get-IDCamRegistrationDisposition -RegisteredServerPath $null -ExpectedDllPath $expected -AnyOwnedKeyPresent $false) 'Registrasi yang tidak ada dianggap bersih'
Assert-True (Test-IDCamFallbackCleanupAllowed -Disposition Owned -UnregisterExitCode 5) 'Fallback boleh untuk DLL IDCam ketika unregister gagal'
Assert-True (Test-IDCamFallbackCleanupAllowed -Disposition OrphanedOwnedKeys -UnregisterExitCode 1) 'Fallback boleh untuk key IDCam yatim'
Assert-True (-not (Test-IDCamFallbackCleanupAllowed -Disposition Conflict -UnregisterExitCode 5)) 'Fallback dilarang untuk path instalasi lain'
Assert-True (-not (Test-IDCamFallbackCleanupAllowed -Disposition Absent -UnregisterExitCode 5)) 'Fallback dilarang bila registrasi tidak ada'
Assert-True (-not (Test-IDCamFallbackCleanupAllowed -Disposition Owned -UnregisterExitCode 0)) 'Fallback tidak dilakukan jika unregister berhasil'


Assert-True (Test-IDCamServiceDeleteAllowed -ServiceExists $true -ServiceStopped $true) 'Service boleh dihapus setelah benar-benar berhenti'
Assert-True (-not (Test-IDCamServiceDeleteAllowed -ServiceExists $true -ServiceStopped $false)) 'Service tidak boleh dihapus jika gagal berhenti'
Assert-True (Test-IDCamServiceDeleteAllowed -ServiceExists $false -ServiceStopped $false) 'Service yang sudah tidak ada dianggap bersih'

Write-Host "`n$script:checks checks; $script:failures failed."
if ($script:failures) { exit 1 }
exit 0
