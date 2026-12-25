param(
    [Parameter(Mandatory = $true)]
    [string] $InstallDirectory
)

$ErrorActionPreference = 'Stop'
try {
    $adbPath = [System.IO.Path]::GetFullPath((Join-Path $InstallDirectory 'tools\platform-tools\adb.exe'))
    foreach ($process in @(Get-Process -Name adb -ErrorAction SilentlyContinue)) {
        try {
            $path = $process.Path
            if ($path -and [string]::Equals($path, $adbPath, [StringComparison]::OrdinalIgnoreCase)) {
                $process.Kill()
                if (-not $process.WaitForExit(5000)) { exit 1 }
            }
        }
        catch [System.InvalidOperationException] {
            # The process already exited.
        }
    }
    exit 0
}
catch {
    Write-Error $_ -ErrorAction Continue
    exit 1
}
