[CmdletBinding()]
param(
    [string]$ControlPath = (Join-Path $PSScriptRoot '..\native\vcam\dist\x64\idcam_mfcam_ctl.exe'),
    [string]$OutputPath = (Join-Path ([Environment]::GetFolderPath('Desktop')) 'IDCam-MF-Diagnostic.txt')
)
$ErrorActionPreference = 'Continue'
$lines = [System.Collections.Generic.List[string]]::new()
function Add-Line([string]$Value) { $lines.Add($Value) }
function Add-Section([string]$Title) { Add-Line ''; Add-Line ('=' * 72); Add-Line $Title; Add-Line ('=' * 72) }

Add-Section 'SYSTEM'
Get-CimInstance Win32_OperatingSystem | ForEach-Object {
    Add-Line "Caption: $($_.Caption)"
    Add-Line "Version: $($_.Version)"
    Add-Line "Build: $($_.BuildNumber)"
}
Add-Line "PowerShell: $($PSVersionTable.PSVersion)"
Add-Line "Administrator: $(([Security.Principal.WindowsPrincipal] [Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator))"

Add-Section 'MEDIA FOUNDATION CONTROL - STATUS'
if (Test-Path $ControlPath) {
    $status = & $ControlPath status 2>&1
    $status | ForEach-Object { Add-Line ([string]$_) }
    Add-Line "ExitCode: $LASTEXITCODE"
    Add-Section 'MEDIA FOUNDATION CONTROL - PROBE'
    $probe = & $ControlPath probe 2>&1
    $probe | ForEach-Object { Add-Line ([string]$_) }
    Add-Line "ExitCode: $LASTEXITCODE"
} else {
    Add-Line "Control executable not found: $ControlPath"
}

Add-Section 'PRESENT PNP DEVICES'
try {
    Get-PnpDevice -PresentOnly | Where-Object { $_.FriendlyName -match 'IDCam|Virtual Camera' } |
        Format-Table -AutoSize Status, Class, FriendlyName, InstanceId | Out-String -Width 240 |
        ForEach-Object { Add-Line $_ }
} catch { Add-Line "Get-PnpDevice error: $_" }

Add-Section 'FRAME SERVER EVENT LOGS'
try {
    $logNames = & wevtutil.exe el 2>$null | Where-Object { $_ -match 'Frame.?Server|Camera' }
    if (-not $logNames) { Add-Line 'No Frame Server / Camera event channels found by wevtutil.' }
    foreach ($log in $logNames) {
        Add-Line "CHANNEL: $log"
        try {
            Get-WinEvent -LogName $log -MaxEvents 25 -ErrorAction Stop |
                Select-Object TimeCreated, Id, LevelDisplayName, ProviderName, Message |
                Format-List | Out-String -Width 240 | ForEach-Object { Add-Line $_ }
        } catch { Add-Line "Cannot read channel: $_" }
    }
} catch { Add-Line "Event log query error: $_" }

$parent = Split-Path -Parent $OutputPath
if ($parent -and -not (Test-Path $parent)) { New-Item -ItemType Directory -Force -Path $parent | Out-Null }
$lines | Set-Content -LiteralPath $OutputPath -Encoding UTF8
Write-Host "Diagnostic saved: $OutputPath"
