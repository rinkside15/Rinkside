<#
Sequential rig suite for Windows PowerShell 5.1.
Failure modes (listed before implementation, per AGENTS.md):
- Invalid manifest, duplicate/unsafe names, unknown selection, escaped script paths,
  invalid budgets/retries/seeds, or an empty tier: reject as setup errors.
- Missing executables/scripts, failed child launch, unavailable Python: report setup.
- Existing output artifacts: refuse reuse so stale results cannot pass a new run.
- Missing game build, invalid paths, low disk, running copy, or failed health query:
  record SETUP without stopping a game the user may be playing.
- Quotes, spaces, empty arguments and native stderr: encoded launcher and file capture.
- Child hangs or leaves descendants: budget plus 60 seconds, taskkill /T /F /PID.
- Failed attempts and later passes: retain artifacts and classify intermittent as failure.
- Setup failures: do not retry. Non-legacy rigs dying without results: leave missing.
- Legacy scripts without results: synthesize the Complete-Rig schema from exit/output.
- Interrupted suite or write failure: atomically checkpoint after every scenario.
- Malformed/inconsistent results: fail visibly rather than allowing an exit-0 false pass.
- Reporter failure: return its exit code; NoReport uses the same result precedence.
#>
param(
    [ValidateSet('smoke','pr','nightly')][string]$Tier = 'smoke',
    [string]$Out = '', [string]$Exe = '', [string]$GameRoot = '',
    [string]$Profile = '', [int]$Seed = 1, [string[]]$Only = @(),
    [string]$Manifest = 'scripts\e2e\rig\suite.json', [switch]$NoReport
)
if (-not $env:NHL_MUTE) { $env:NHL_MUTE = "1" }   # test copies stay silent (NHL_MUTE=0 to hear them)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$utf8 = New-Object Text.UTF8Encoding $false
function Absolute([string]$path) {
    if (-not [IO.Path]::IsPathRooted($path)) { $path = Join-Path $repo $path }
    [IO.Path]::GetFullPath($path)
}
function Save-Json($path, $value) {
    # A reader sees either the previous checkpoint or the complete new one.
    $temp = "$path.tmp"
    [IO.File]::WriteAllText($temp, ($value | ConvertTo-Json -Depth 6), $utf8)
    if (Test-Path -LiteralPath $path) {
        # PS 5.1 coerces a null backup filename to an illegal empty path.
        [IO.File]::Replace($temp, $path, "$path.bak")
        Remove-Item -LiteralPath "$path.bak"
    }
    else { [IO.File]::Move($temp, $path) }
}
function Literal([string]$value) { "'" + $value.Replace("'", "''") + "'" }
function Quote-Native([string]$value) {
    # CommandLineToArgvW quoting, including trailing backslashes and empty args.
    '"' + ([regex]::Replace(([regex]::Replace($value, '(\\*)"', '$1$1\"')), '(\\+)$', '$1$1')) + '"'
}
function Result($dir, $name, $code, $seconds, $started, $seedValue, $problems, $setupResult = $false) {
    $status = if ($code -eq 0) { 'PASS' } elseif ($setupResult) { 'SETUP' } else { 'FAIL' }
    Save-Json (Join-Path $dir 'result.json') ([ordered]@{
        rig=$name; result=$status; exit_code=$code; seconds=$seconds; started_utc=$started
        host=$env:COMPUTERNAME; build=$build; seed=$seedValue; env=@{}
        checks=@(@{name='exit code 0'; pass=($code -eq 0); detail=($problems -join "`n")})
        problems=@($problems); crashes=@(); steps=@()
    })
}
function Machine-Health {
    $lines = New-Object Collections.Generic.List[string]
    if (-not $Exe -or -not $GameRoot) { $lines.Add('SETUP: no game build given') }
    else {
        if (-not (Test-Path -LiteralPath $Exe -PathType Leaf)) { $lines.Add("SETUP: exe does not exist: $Exe") }
        if (-not (Test-Path -LiteralPath $GameRoot -PathType Container)) { $lines.Add("SETUP: game root does not exist: $GameRoot") }
        try {
            foreach ($copy in @(Get-CimInstance Win32_Process -Filter "Name='nhllegacy.exe'")) {
                if (-not $copy.ExecutablePath) { throw 'cannot inspect running nhllegacy.exe path' }
                if ([IO.Path]::GetFullPath($copy.ExecutablePath) -eq $Exe) {
                    $lines.Add('SETUP: a copy of this build is already running')
                }
            }
        } catch { $lines.Add("SETUP: process health query failed: $($_.Exception.Message)") }
    }
    try {
        $drive = New-Object IO.DriveInfo ([IO.Path]::GetPathRoot($Out))
        if ($drive.AvailableFreeSpace -le 5GB) { $lines.Add('SETUP: output drive has at most 5 GB free') }
        $lines.Add("Free bytes on output drive: $($drive.AvailableFreeSpace)")
    } catch { $lines.Add("SETUP: disk health query failed: $($_.Exception.Message)") }
    $issues = @($lines | Where-Object { $_ -like 'SETUP:*' })
    if (-not $issues.Count) { $lines.Add('PASS: machine health') }
    $lines | Set-Content -LiteralPath (Join-Path $Out 'machine.txt') -Encoding UTF8
    $lines | ForEach-Object { Write-Host $_ }
    $issues -join '; '
}
try {
    $Manifest = Absolute $Manifest
    $inputManifest = Get-Content -LiteralPath $Manifest -Raw | ConvertFrom-Json
    if (-not $inputManifest -or -not ($inputManifest.scenarios -is [Array])) { throw 'manifest needs a scenarios array' }
    $selected = @($Only | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
    $found = @{}
    $names = @{}
    $runs = @()
    foreach ($s in $inputManifest.scenarios) {
        if ($s.name -notmatch '^[a-zA-Z0-9][a-zA-Z0-9_-]*$') { throw 'unsafe scenario name' }
        if (-not $s.script -or [IO.Path]::IsPathRooted($s.script)) { throw "script must be repo-relative: $($s.name)" }
        $scriptPath = Absolute $s.script
        if (-not $scriptPath.StartsWith($repo + '\', [StringComparison]::OrdinalIgnoreCase)) { throw 'script escapes repo' }
        if (-not ($s.args -is [Array]) -or -not ($s.tiers -is [Array])) { throw "args and tiers must be arrays: $($s.name)" }
        if ($null -eq $s.budget -or $s.budget -is [string] -or [double]$s.budget -lt 0 -or
            [double]::IsNaN([double]$s.budget) -or [double]::IsInfinity([double]$s.budget)) { throw 'invalid budget' }
        if ($null -eq $s.retries -or $s.retries -is [string] -or $s.retries -lt 0 -or $s.retries -ne [int]$s.retries) { throw 'invalid retries' }
        $seeds = @($Seed)
        $expand = $null -ne $s.PSObject.Properties['seeds']
        if ($expand) {
            if (-not ($s.seeds -is [Array]) -or -not $s.seeds.Count) { throw 'seeds must be a nonempty array' }
            $seeds = $s.seeds
        }
        foreach ($seedValue in $seeds) {
            if ($seedValue -is [string] -or $seedValue -ne [int]$seedValue) { throw 'seeds must be integers' }
            $name = $s.name
            if ($expand) { $name += "-s$seedValue" }
            if ($names.ContainsKey($name)) { throw "duplicate scenario: $name" }
            $names[$name] = $true
            if ($s.tiers -notcontains $Tier) { continue }
            $matches = @($selected | Where-Object { $_ -eq $name -or $_ -eq $s.name })
            if ($selected.Count -and -not $matches.Count) { continue }
            foreach ($match in $matches) { $found[$match] = $true }
            $runs += @{name=$name; scenario=$s; seed=$seedValue; script=$scriptPath}
        }
    }
    foreach ($selection in $selected) { if (-not $found.ContainsKey($selection)) { throw "not in tier $Tier`: $selection" } }
    if (-not $runs.Count) { throw 'no scenarios selected' }
    if (-not $Out) { $Out = "out\suite\$Tier-$(Get-Date -Format yyyyMMdd-HHmmss)" }
    $Out = Absolute $Out
    if ((Test-Path -LiteralPath $Out) -and @(Get-ChildItem -LiteralPath $Out -Force).Count) { throw "output folder must be empty: $Out" }
    New-Item -ItemType Directory -Path $Out -Force | Out-Null
    if ($Exe) { $Exe = Absolute $Exe }
    if ($GameRoot) { $GameRoot = Absolute $GameRoot }
    if ($Profile) { $Profile = Absolute $Profile }
    $build = $null
    if ($Exe -and (Test-Path -LiteralPath $Exe -PathType Leaf)) {
        $file = Get-Item -LiteralPath $Exe
        $build = @{exe=$Exe; bytes=$file.Length; modified_utc=$file.LastWriteTimeUtc.ToString('o');
            sha256_16=(Get-FileHash -LiteralPath $Exe -Algorithm SHA256).Hash.Substring(0,16).ToLowerInvariant()}
    }
    $suite = [ordered]@{suite=(Split-Path $Out -Leaf); tier=$Tier; started_utc=[DateTime]::UtcNow.ToString('o'); scenarios=@()}
    $suitePath = Join-Path $Out 'suite.json'
    Save-Json $suitePath $suite
    $healthChecked = $false
    $healthProblem = ''
    $outcome = 0
    foreach ($run in $runs) {
        $s = $run.scenario
        $dir = Join-Path $Out $run.name
        $entry = [ordered]@{name=$run.name; dir=$run.name; exit_code=0; seconds=0; budget=$s.budget;
            over_budget=$false; attempts=@(); classification='missing'}
        if ($s.game -and -not $healthChecked) {
            $healthProblem = Machine-Health
            $healthChecked = $true
        }
        for ($attempt = 1; $attempt -le (1 + $s.retries); $attempt++) {
            $relative = $run.name
            if ($attempt -gt 1) { $relative += "\attempt-$attempt" }
            $attemptDir = Join-Path $Out $relative
            New-Item -ItemType Directory -Path $attemptDir -Force | Out-Null
            $console = Join-Path $attemptDir 'console.txt'
            $stderr = Join-Path $attemptDir 'stderr.txt'
            $started = [DateTime]::UtcNow.ToString('o')
            $watch = [Diagnostics.Stopwatch]::StartNew()
            $code = 0; $killed = $false; $problem = ''; $syntheticSetup = $false
            $p = $null
            Write-Host "Running $($run.name), attempt $attempt"
            try {
                if ($s.game -and $healthProblem) { throw $healthProblem }
                if (-not (Test-Path -LiteralPath $run.script -PathType Leaf)) { throw "script does not exist: $($run.script)" }
                $argsExpanded = @()
                foreach ($arg in $s.args) {
                    $argsExpanded += ([string]$arg).Replace('{out}', $attemptDir).Replace('{exe}', $Exe).Replace('{gameroot}', $GameRoot).Replace('{profile}', $Profile).Replace('{seed}', [string]$run.seed)
                }
                if ($s.python) {
                    $program = (Get-Command py -CommandType Application -ErrorAction Stop | Select-Object -First 1).Source
                    $arguments = (@($run.script) + $argsExpanded | ForEach-Object { Quote-Native $_ }) -join ' '
                } else {
                    $program = Join-Path $PSHOME 'powershell.exe'
                    $invocation = '$ProgressPreference = ''SilentlyContinue''; & ' + (Literal $run.script)
                    foreach ($arg in $argsExpanded) {
                        # Quoted '-Out' is positional text in PowerShell, not a parameter.
                        if ($arg -match '^-[A-Za-z][A-Za-z0-9_-]*$') { $invocation += ' ' + $arg }
                        else { $invocation += ' ' + (Literal $arg) }
                    }
                    $invocation += '; if ($null -eq $LASTEXITCODE) { exit 0 }; exit $LASTEXITCODE'
                    $encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($invocation))
                    $arguments = "-NoProfile -NonInteractive -OutputFormat Text -ExecutionPolicy Bypass -EncodedCommand $encoded"
                }
                $p = Start-Process $program -ArgumentList $arguments -WorkingDirectory $repo -PassThru -WindowStyle Hidden `
                    -RedirectStandardOutput $console -RedirectStandardError $stderr
                $null = $p.Handle # Keep the handle so ExitCode is available after the wait.
                while (-not $p.WaitForExit(200)) {
                    if ($watch.Elapsed.TotalSeconds -gt ([double]$s.budget + 60)) {
                        $kill = Start-Process taskkill.exe -ArgumentList '/T','/F','/PID',([string]$p.Id) -PassThru -Wait -WindowStyle Hidden `
                            -RedirectStandardOutput (Join-Path $attemptDir 'taskkill.txt') -RedirectStandardError (Join-Path $attemptDir 'taskkill-stderr.txt')
                        if ($kill.ExitCode -ne 0 -and -not $p.HasExited) { throw 'taskkill failed to stop scenario tree' }
                        $killed = $true; $problem = 'over budget, killed'; break
                    }
                }
                $p.WaitForExit()
                $code = $p.ExitCode
                if ($killed) { $code = 1 }
                if ($code -notin 0,1,2) { $problem = "unexpected child exit code $code"; $code = 1 }
            } catch {
                $code = 2; $syntheticSetup = $true; $problem = $_.Exception.Message
                if ($p -and -not $p.HasExited) {
                    $null = Start-Process taskkill.exe -ArgumentList '/T','/F','/PID',([string]$p.Id) -Wait -WindowStyle Hidden
                    $code = 1; $syntheticSetup = $false
                }
            } finally { if ($p) { $p.Dispose() } }
            if (-not (Test-Path -LiteralPath $console)) { [IO.File]::WriteAllText($console, '', $utf8) }
            if (Test-Path -LiteralPath $stderr) {
                [IO.File]::AppendAllText($console, [IO.File]::ReadAllText($stderr), $utf8)
            }
            if ($problem) { Add-Content -LiteralPath $console -Value $problem -Encoding UTF8 }
            $seconds = [Math]::Round($watch.Elapsed.TotalSeconds, 3)
            $resultPath = Join-Path $attemptDir 'result.json'
            if ($s.legacy -or $syntheticSetup) {
                $problems = @()
                # PS 5.1's Get-Content strings carry provider metadata which ConvertTo-Json
                # recursively serializes. ToString strips it and keeps problems as strings.
                if ($code -ne 0) { $problems = @(Get-Content -LiteralPath $console -Tail 20 | ForEach-Object { $_.ToString() }) }
                Result $attemptDir $run.name $code $seconds $started $run.seed $problems $syntheticSetup
            }
            $classification = 'missing'
            if (Test-Path -LiteralPath $resultPath) {
                try {
                    $result = Get-Content -LiteralPath $resultPath -Raw | ConvertFrom-Json
                    if ($result.result -notin 'PASS','FAIL','SETUP') { throw 'invalid result' }
                    # Preserve a native result, but do not let a crash/timeout after Complete-Rig pass.
                    if ($code -ne 0 -and $result.result -eq 'PASS') {
                        $result.result = 'FAIL'; $result.exit_code = $code
                        $result.problems = @($result.problems) + @("child failed after result.json: $problem")
                        Save-Json $resultPath $result
                    }
                    if ($killed -and $result.problems -notcontains 'over budget, killed') {
                        $result.problems = @($result.problems) + @('over budget, killed')
                        Save-Json $resultPath $result
                    }
                    if ($result.result -eq 'FAIL') { $outcome = 1; if ($code -eq 0) { $code = 1 } }
                    if ($result.result -eq 'SETUP' -and $code -eq 0) { $code = 2 }
                    $classification = if ($code -eq 2) { 'setup' } elseif ($code -eq 0) { 'pass' } else { 'hard' }
                } catch { $classification = 'hard'; $code = 1; $outcome = 1 }
            } else { $outcome = 1 }
            if ($code -eq 2 -and $outcome -eq 0) { $outcome = 2 }
            if ($classification -eq 'pass' -and $attempt -gt 1) { $classification = 'intermittent'; $outcome = 1 }
            $entry.attempts += @([ordered]@{dir=$relative; exit_code=$code; seconds=$seconds; over_budget=($seconds -gt $s.budget)})
            $entry.exit_code = $code; $entry.seconds += $seconds
            $entry.over_budget = $entry.over_budget -or ($seconds -gt $s.budget)
            $entry.classification = $classification
            # Only exit 1 is eligible for another attempt; a missing exit-0 run is a failure already.
            if ($code -ne 1) { break }
        }
        $suite.scenarios += @($entry)
        Save-Json $suitePath $suite
        Write-Host "$($run.name): $($entry.classification)"
    }
    if (-not $NoReport) {
        $html = Join-Path $Out 'report.html'
        # Invoke Python directly through Start-Process, keeping native stderr out of PS's error stream.
        $reportArgs = @((Join-Path $repo 'tools\analysis\suite_report.py'), $Out, '--junit', (Join-Path $Out 'junit.xml'),
            '--html', $html, '--history', (Join-Path $repo 'out\suite\history.jsonl'))
        $reportCommand = ($reportArgs | ForEach-Object { Quote-Native $_ }) -join ' '
        $report = Start-Process py -ArgumentList $reportCommand -WorkingDirectory $repo -Wait -PassThru -WindowStyle Hidden `
            -RedirectStandardOutput (Join-Path $Out 'report-console.txt') -RedirectStandardError (Join-Path $Out 'report-stderr.txt')
        Get-Content -LiteralPath (Join-Path $Out 'report-console.txt') | ForEach-Object { Write-Host $_ }
        Get-Content -LiteralPath (Join-Path $Out 'report-stderr.txt') | ForEach-Object { Write-Host $_ }
        Write-Host "HTML: $html"
        exit $report.ExitCode
    }
    exit $outcome
} catch {
    Write-Host "SETUP: $($_.Exception.Message)"
    exit 2
}
