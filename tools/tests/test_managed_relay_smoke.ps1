# Smoke run of ZamboniDedicated --managed on loopback: builds the relay, then checks the
# stdout events and exit codes for bad arguments, join/stop, stdin EOF and a taken UDP port.
$ErrorActionPreference = "Stop"
$project = Join-Path $PSScriptRoot '../../online/zamboni/ZamboniDedicated/ZamboniDedicated.csproj'
& dotnet build $project -c Debug -nologo -v quiet
if ($LASTEXITCODE -ne 0) { throw "ZamboniDedicated build failed" }
$dll = Join-Path $PSScriptRoot '../../online/zamboni/ZamboniDedicated/bin/Debug/net8.0/ZamboniDedicated.dll'

function Check([bool]$condition, [string]$message) { if (!$condition) { throw "FAIL: $message" } }

function Free-UdpPort {
    $probe = [System.Net.Sockets.UdpClient]::new([System.Net.IPEndPoint]::new([System.Net.IPAddress]::Loopback, 0))
    $port = $probe.Client.LocalEndPoint.Port
    $probe.Close()
    $port
}

function Start-Relay([string[]]$relayArgs) {
    # Windows PowerShell 5.1 has no ArgumentList; every argument here is a flag or a number.
    $info = [System.Diagnostics.ProcessStartInfo]::new('dotnet', "`"$dll`" $($relayArgs -join ' ')")
    $info.RedirectStandardInput = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $info.UseShellExecute = $false
    $info.Environment['NHL_DEDICATED_BIND'] = '127.0.0.1'
    $process = [System.Diagnostics.Process]::Start($info)
    # Drain stderr (the relay's log) so the pipe never fills.
    $null = $process.StandardError.ReadToEndAsync()
    $process
}

function Read-Event($process) {
    $task = $process.StandardOutput.ReadLineAsync()
    if (!$task.Wait(10000)) { throw "FAIL: no stdout line within 10 s" }
    $task.Result
}

function Wait-Exit($process, [int]$ms) {
    if (!$process.WaitForExit($ms)) { $process.Kill(); throw "FAIL: relay still running after $ms ms" }
    $process.ExitCode
}

$checks = 0

$relay = Start-Relay @('--managed', '--port', '17600')
Check ((Wait-Exit $relay 10000) -eq 2) "missing --max-players exits 2"
Check ($null -eq $relay.StandardOutput.ReadLine()) "bad arguments write nothing to stdout"
$checks++

$port = Free-UdpPort
$relay = Start-Relay @('--managed', '--port', $port, '--max-players', '12')
try {
    Check ((Read-Event $relay) -eq "{`"ev`":`"ready`",`"port`":$port}") "ready is the first line"
    $relay.StandardInput.Write("{`"cmd`":`"join`",`"id`":7,`"slot`":3,`"ip`":`"127.0.0.1`"}`n")
    $relay.StandardInput.Flush()
    Check ((Read-Event $relay) -eq '{"ev":"join_result","id":7,"ok":true}') "join answers join_result"
    $relay.StandardInput.Write("garbage`n")
    $relay.StandardInput.Flush()
    Check ((Read-Event $relay) -like '{"ev":"error","msg":*}') "a bad line answers error"
    $relay.StandardInput.Write("{`"cmd`":`"stop`"}`n")
    $relay.StandardInput.Flush()
    $stopwatch = [System.Diagnostics.Stopwatch]::StartNew()
    Check ((Read-Event $relay) -eq '{"ev":"stopped"}') "stop answers stopped"
    Check ((Wait-Exit $relay 5000) -eq 0) "stop exits 0"
    Check ($stopwatch.ElapsedMilliseconds -lt 2000) "stop exits within 2 s ($($stopwatch.ElapsedMilliseconds) ms)"
    Check ($null -eq $relay.StandardOutput.ReadLine()) "nothing after stopped"
    $checks += 6
} finally { if (!$relay.HasExited) { $relay.Kill() } }

$port = Free-UdpPort
$relay = Start-Relay @('--managed', '--port', $port, '--max-players', '2', '--tps', '60', '--log-level', '0')
try {
    Check ((Read-Event $relay) -eq "{`"ev`":`"ready`",`"port`":$port}") "ready with all flags"
    $relay.StandardInput.Close()
    Check ((Read-Event $relay) -eq '{"ev":"stopped"}') "stdin EOF answers stopped"
    Check ((Wait-Exit $relay 5000) -eq 0) "stdin EOF exits 0"
    $checks += 3
} finally { if (!$relay.HasExited) { $relay.Kill() } }

$port = Free-UdpPort
$holder = [System.Net.Sockets.UdpClient]::new([System.Net.IPEndPoint]::new([System.Net.IPAddress]::Loopback, $port))
try {
    $relay = Start-Relay @('--managed', '--port', $port, '--max-players', '12')
    Check ((Wait-Exit $relay 10000) -eq 3) "a taken UDP port exits 3"
    Check ($null -eq $relay.StandardOutput.ReadLine()) "no ready when the bind fails"
    $checks += 2
} finally { $holder.Close(); if (!$relay.HasExited) { $relay.Kill() } }

"Managed relay smoke run: $checks checks passed"
