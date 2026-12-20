# MediaMTX runs this from its working directory while a match has readers.
param([ValidatePattern('^RinkSide-[a-f0-9]{32}$')][string]$Name)
$ErrorActionPreference = "Stop"
$signal = [Threading.EventWaitHandle]::OpenExisting($Name)
try {
    while ($signal.Set()) { Start-Sleep -Milliseconds 500 }
} finally { $signal.Dispose() }
