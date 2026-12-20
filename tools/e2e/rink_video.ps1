# Loaded only by rink_observer.ps1 with -VideoEncoder.
$relayApi = "http://127.0.0.1:9997/v3/config/paths"

function Stop-Encoder($copy) {
    if (!$copy.Encoder) { return }
    try {
        if (!$copy.Encoder.HasExited) { $copy.Encoder.Kill() }
    } catch { Write-Warning "Encoder exited during cleanup" }
    $copy.Encoder.Dispose()
    $copy.Encoder = $null
}

function Disable-GameVideo($copy, [string]$gameId) {
    Stop-Encoder $copy
    if (!$copy.Signal) { return }
    $copy.Signal.Dispose()
    $copy.Signal = $null
    try {
        Invoke-RestMethod -Method Delete -Uri "$relayApi/delete/game-$gameId" -TimeoutSec 2 | Out-Null
    } catch { Write-Warning "Could not unregister video for $gameId" }
}

function Register-GameVideo($copy, [string]$gameId) {
    if ($copy.Signal) { return }
    # Only registered paths can start a hook. The relay gets no credentials,
    # window handles or process IDs. It can only signal demand for this match.
    $name = "RinkSide-" + [guid]::NewGuid().ToString("N")
    $eventHandle = [Threading.EventWaitHandle]::new($false, [Threading.EventResetMode]::AutoReset, $name)
    $body = @{
        runOnDemand = "powershell.exe -NoProfile -NonInteractive -File rink_demand.ps1 $name"
        runOnDemandCloseAfter = "2s"
        runOnDemandStartTimeout = "10s"
        maxReaders = 4
    } | ConvertTo-Json -Compress
    try {
        Invoke-RestMethod -Method Post -Uri "$relayApi/add/game-$gameId" -Body $body -ContentType "application/json" -TimeoutSec 2 | Out-Null
        $copy.Signal = $eventHandle
        $copy.LastRequest = [datetime]::MinValue
    } catch {
        $eventHandle.Dispose()
        Write-Warning "Cannot register game $gameId with local MediaMTX. Keeping 3D."
    }
}

function Update-GameVideo($copy, [string]$gameId) {
    if (!$copy.Signal) { return }
    if ($copy.Signal.WaitOne(0)) { $copy.LastRequest = [datetime]::UtcNow }
    if ($copy.Process.HasExited) { Disable-GameVideo $copy $gameId; return }
    if ($copy.Encoder -and $copy.Encoder.HasExited) {
        Write-Warning "Game $gameId encoder exited ($($copy.Encoder.ExitCode)). Check FFmpeg gfxcapture and hardware encoder support."
        Disable-GameVideo $copy $gameId
        return
    }
    if (([datetime]::UtcNow - $copy.LastRequest).TotalSeconds -gt 2) {
        Stop-Encoder $copy
        return
    }
    if ($copy.Encoder) { return }
    # Only the process object created by Start-Copy. Never title-match, capture
    # a monitor, or open an audio device.
    $copy.Process.Refresh()
    $window = $copy.Process.MainWindowHandle.ToInt64()
    if ($window -le 0 -or $copy.Process.HasExited) { return }
    $capture = "gfxcapture=hwnd=${window}:capture_cursor=0:max_framerate=30:width=1280:height=720:resize_mode=scale_aspect,hwdownload,format=bgra,format=nv12"
    $psi = New-Object System.Diagnostics.ProcessStartInfo "ffmpeg.exe"
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true
    $psi.Arguments = "-nostdin -hide_banner -loglevel error -filter_complex $capture -an -c:v $VideoEncoder -r 30 -g 30 -bf 0 -b:v 2400k -maxrate 2800k -bufsize 2800k -f flv rtmp://127.0.0.1:1935/game-$gameId"
    foreach ($key in @("RINKSIDE_RINK_KEY","RINKSIDE_OBSERVER_KEY")) { $psi.EnvironmentVariables.Remove($key) }
    $copy.Encoder = [Diagnostics.Process]::Start($psi)
}
