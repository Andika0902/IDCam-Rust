[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$InputH264,
    [string]$Ffmpeg = (Join-Path $PSScriptRoot '..\tools\ffmpeg\ffmpeg.exe')
)
$ErrorActionPreference = 'Stop'
$Ffmpeg = (Resolve-Path -LiteralPath $Ffmpeg).Path
$InputH264 = (Resolve-Path -LiteralPath $InputH264).Path

function Quote-ProcessArgument([string]$Value) {
    if ($Value -notmatch '[\s"]') { return $Value }
    return '"' + ($Value -replace '(\\*)"', '$1$1\"' -replace '(\\+)$', '$1$1') + '"'
}

foreach ($mode in @('software', 'hardware-auto')) {
    $arguments = @('-hide_banner', '-benchmark', '-stats', '-loglevel', 'info')
    if ($mode -eq 'hardware-auto') { $arguments += @('-hwaccel', 'auto') }
    $arguments += @('-f', 'h264', '-i', $InputH264, '-an', '-sn', '-dn', '-pix_fmt', 'bgra', '-f', 'rawvideo', 'NUL')
    $psi = [System.Diagnostics.ProcessStartInfo]::new()
    $psi.FileName = $Ffmpeg
    $psi.Arguments = (($arguments | ForEach-Object { Quote-ProcessArgument ([string]$_) }) -join ' ')
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true
    $psi.RedirectStandardError = $true
    $psi.RedirectStandardOutput = $true
    $process = [System.Diagnostics.Process]::new()
    $process.StartInfo = $psi
    $watch = [System.Diagnostics.Stopwatch]::StartNew()
    if (-not $process.Start()) { throw "Gagal menjalankan FFmpeg ($mode)." }
    $stderrTask = $process.StandardError.ReadToEndAsync()
    $stdoutTask = $process.StandardOutput.ReadToEndAsync()
    $process.WaitForExit()
    $watch.Stop()
    $stderr = $stderrTask.GetAwaiter().GetResult()
    $null = $stdoutTask.GetAwaiter().GetResult()
    Write-Host "`n=== $mode ==="
    Write-Host ("ExitCode={0}; WallTime={1:N2}s" -f $process.ExitCode, $watch.Elapsed.TotalSeconds)
    $stderr -split "`r?`n" | Where-Object { $_ -match 'frame=|bench:' } | Select-Object -Last 5 | ForEach-Object { Write-Host $_ }
    if ($process.ExitCode -ne 0) { Write-Warning "Mode $mode gagal; periksa build FFmpeg dan dukungan akselerasi perangkat." }
    $process.Dispose()
}
Write-Host "`nBandingkan wall time dan baris benchmark. Ulangi beberapa kali pada kondisi daya/termal sama; hasil hardware-auto bisa lebih lambat karena transfer GPU-ke-CPU."
