# Pure uninstall policy helpers. These functions do not access the Windows Registry or services.
# Kept separate so policy can be tested with in-memory values on Windows/Linux PowerShell.


function Get-IDCamDirectShowOwnedKeys {
    [CmdletBinding()]
    param()
    $clsid = '{9D2C1F4A-6B7E-4E83-A15C-3B8F5D0A7E21}'
    $videoInputCategory = '{860BB310-5D01-11D0-BD3B-00A0C911CE86}'
    $legacyFilterCategory = '{083863F1-70DE-11D0-BD40-00A0C911CE86}'
    return @(
        "Software\Classes\CLSID\$videoInputCategory\Instance\$clsid",
        "Software\Classes\CLSID\$legacyFilterCategory\Instance\$clsid",
        "Software\Classes\Filter\$clsid",
        "Software\Classes\CLSID\$clsid"
    )
}

function Get-IDCamRegistrationDisposition {
    [CmdletBinding()]
    param(
        [AllowNull()][string]$RegisteredServerPath,
        [Parameter(Mandatory)][string]$ExpectedDllPath,
        [bool]$AnyOwnedKeyPresent
    )
    $registered = [string]$RegisteredServerPath
    if (-not [string]::IsNullOrWhiteSpace($registered)) {
        try {
            $actual = [IO.Path]::GetFullPath($registered.Trim().Trim('"'))
            $expected = [IO.Path]::GetFullPath($ExpectedDllPath)
            if (-not [string]::Equals($actual, $expected, [StringComparison]::OrdinalIgnoreCase)) {
                return 'Conflict'
            }
            return 'Owned'
        }
        catch { return 'Conflict' }
    }
    if ($AnyOwnedKeyPresent) { return 'OrphanedOwnedKeys' }
    return 'Absent'
}

function Test-IDCamFallbackCleanupAllowed {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][ValidateSet('Owned','OrphanedOwnedKeys','Absent','Conflict')][string]$Disposition,
        [Parameter(Mandatory)][int]$UnregisterExitCode
    )
    return ($Disposition -in @('Owned','OrphanedOwnedKeys') -and $UnregisterExitCode -ne 0)
}

function Test-IDCamServiceDeleteAllowed {
    [CmdletBinding()]
    param([bool]$ServiceExists, [bool]$ServiceStopped)
    return (-not $ServiceExists -or $ServiceStopped)
}
