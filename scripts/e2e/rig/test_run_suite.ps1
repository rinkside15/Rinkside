# End-to-end runner self-test: real child scripts and retained, repeatable artifacts.
# Failure modes are listed in run_suite.ps1 before its implementation.
param()
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..")).Path
$root = Join-Path $repo ("out\suite-runner-selftest-" + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $root -Force | Out-Null
$ps = Join-Path $PSHOME 'powershell.exe'
$runner = Join-Path $repo 'scripts\e2e\run_suite.ps1'
$failures = 0
function Check($name, $ok) {
    if ($ok) { Write-Host "ok $name" } else { $script:failures++; Write-Host "FAIL $name" }
}
function Json($path) { Get-Content -LiteralPath $path -Raw | ConvertFrom-Json }
function Fixture($name, $body, $extension = 'ps1') {
    $path = Join-Path $root "$name.$extension"
    Set-Content -LiteralPath $path -Value $body -Encoding UTF8
    # Manifest script paths remain relative to the repo, including test fixtures.
    $path.Substring($repo.Length + 1)
}
function Scenario($name, $script, $legacy = $true, $budget = 10, $retries = 0) {
    @{ name=$name; script=$script; args=@('-Out','{out}','-Seed','{seed}');
       tiers=@('smoke'); budget=$budget; game=$false; legacy=$legacy; retries=$retries }
}
function Run($manifest, $out, $extra = '') {
    $code = "& '$($runner.Replace("'", "''"))' -Manifest '$manifest' -Out '$out' $extra; exit `$LASTEXITCODE"
    $enc = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($code))
    $p = Start-Process $ps -ArgumentList '-NoProfile','-NonInteractive','-OutputFormat','Text','-ExecutionPolicy','Bypass','-EncodedCommand',$enc `
        -PassThru -WindowStyle Hidden -RedirectStandardOutput "$out.stdout.txt" -RedirectStandardError "$out.stderr.txt"
    $null = $p.Handle
    if (-not $p.WaitForExit(180000)) {
        $null = Start-Process taskkill.exe -ArgumentList '/T','/F','/PID',([string]$p.Id) -Wait -WindowStyle Hidden
        throw "suite self-test timed out: $out"
    }
    $p.WaitForExit()
    $status = $p.ExitCode
    $p.Dispose()
    $status
}
$pass = Fixture pass 'param($Out,$Seed) Write-Output "seed=$Seed"; [Console]::Error.WriteLine("stderr retained"); exit 0'
$fail = Fixture fail 'param($Out,$Seed) 1..25 | ForEach-Object { Write-Output "failure $_" }; exit 1'
$setup = Fixture setup 'param($Out,$Seed) exit 2'
$flaky = Fixture flaky @'
param($Out,$Seed)
if (Test-Path (Join-Path (Split-Path $Out) 'marker')) { exit 0 }
Set-Content (Join-Path $Out 'marker') first
exit 1
'@
$hang = Fixture hang @'
param($Out,$Seed)
$enc = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes('Start-Sleep 600'))
$child = Start-Process (Join-Path $PSHOME 'powershell.exe') -ArgumentList '-NoProfile','-EncodedCommand',$enc -PassThru -WindowStyle Hidden
Set-Content (Join-Path $Out 'descendant.pid') $child.Id
Start-Sleep 600
'@
$module = (Join-Path $PSScriptRoot 'Rig.psm1').Replace("'", "''")
$rig = Fixture rig @"
param(`$Out,`$Seed)
Import-Module '$module' -DisableNameChecking
Start-Rig -Name fixture -Out `$Out -Lock '' -Seed `$Seed
Verdict 'fixture completed' `$true
exit (Complete-Rig)
"@
$rows = @(
    (Scenario pass $pass), (Scenario hard $fail $true 10 1),
    (Scenario setup $setup $true 10 2), (Scenario intermittent $flaky $true 10 1),
    (Scenario hang $hang $true 0), (Scenario rig $rig $false),
    (Scenario missing $pass $false), (Scenario game $pass $false)
)
$rows[-1].game = $true
$seeded = Scenario seeded $pass
$seeded.seeds = @(1,2,3)
$rows += $seeded
$manifest = Join-Path $root 'manifest.json'
@{scenarios=$rows} | ConvertTo-Json -Depth 8 | Set-Content $manifest -Encoding UTF8
$out = Join-Path $root 'mixed suite'
$exit = Run $manifest $out '-NoReport'
$suite = Json (Join-Path $out 'suite.json')
Check 'mixed suite exits 1' ($exit -eq 1)
Check 'seed expansion and ordering' (($suite.scenarios.name -join ',') -eq 'pass,hard,setup,intermittent,hang,rig,missing,game,seeded-s1,seeded-s2,seeded-s3')
$expected = @('pass','hard','setup','intermittent','hard','pass','missing','setup','pass','pass','pass')
Check 'all classifications' (($suite.scenarios.classification -join ',') -eq ($expected -join ','))
Check 'retry counts; setup never retries' (($suite.scenarios.attempts.Count -gt 0) -and $suite.scenarios[1].attempts.Count -eq 2 -and $suite.scenarios[2].attempts.Count -eq 1)
Check 'retry artifacts retained' ((Test-Path "$out\intermittent\marker") -and (Test-Path "$out\intermittent\attempt-2\result.json"))
$legacy = Json "$out\hard\result.json"
Check 'legacy schema and output tail' ($legacy.result -eq 'FAIL' -and $legacy.checks[0].name -eq 'exit code 0' -and $legacy.problems.Count -eq 20 -and $legacy.problems[-1] -eq 'failure 25' -and $legacy.steps.Count -eq 0)
Check 'stderr captured without ErrorRecord' ((Get-Content "$out\pass\console.txt" -Raw) -match 'stderr retained')
Check 'Complete-Rig result retained' ((Json "$out\rig\result.json").checks[0].name -eq 'fixture completed')
Check 'missing result stays missing' (-not (Test-Path "$out\missing\result.json"))
Check 'game missing build is setup' ((Json "$out\game\result.json").problems -contains 'SETUP: no game build given')
Check 'health artifact' ((Get-Content "$out\machine.txt" -Raw) -match 'no game build given')
$killed = Json "$out\hang\result.json"
Check 'budget kill recorded' ($killed.exit_code -eq 1 -and $killed.problems -contains 'over budget, killed' -and $suite.scenarios[4].over_budget)
Check 'budget includes 60 second grace' ($suite.scenarios[4].seconds -ge 60 -and $suite.scenarios[4].seconds -lt 90)
$descendant = [int](Get-Content "$out\hang\descendant.pid")
Check 'descendant killed' (-not (Get-Process -Id $descendant -ErrorAction SilentlyContinue))
foreach ($n in 1..3) { Check "seed $n substituted" ((Get-Content "$out\seeded-s$n\console.txt" -Raw) -match "seed=$n") }
$clean = Join-Path $root 'clean'
Check 'Only and pass exit' ((Run $manifest $clean '-NoReport -Only pass,rig') -eq 0)
Check 'Only selection' (((Json "$clean\suite.json").scenarios.name -join ',') -eq 'pass,rig')
Check 'setup-only exit' ((Run $manifest (Join-Path $root 'game-only') '-NoReport -Only game') -eq 2)
Check 'output reuse rejected' ((Run $manifest $clean '-NoReport -Only pass') -eq 2)
$env:PY_PYTHON = '3.14'
Check 'report invocation' ((Run $manifest (Join-Path $root 'reported') '-Only pass') -eq 0)
Check 'report artifacts' ((Test-Path "$root\reported\junit.xml") -and (Test-Path "$root\reported\report.html"))
Check 'intermittent remains report failure' ((Run $manifest (Join-Path $root 'flaky-report') '-Only intermittent') -eq 1)
Check 'setup report exits 2' ((Run $manifest (Join-Path $root 'setup-report') '-Only game') -eq 2)
$python = Fixture python @'
import sys
print(repr(sys.argv[1:]))
print('python stderr retained', file=sys.stderr)
assert sys.argv[1:] == ['space here', 'a"b', '', 'trailing\\', "apostrophe's"]
'@ 'py'
$pyScenario = Scenario python $python
$pyScenario.python = $true
$pyScenario.args = @('space here', 'a"b', '', 'trailing\', "apostrophe's")
$pythonManifest = Join-Path $root 'python-manifest.json'
@{scenarios=@($pyScenario)} | ConvertTo-Json -Depth 8 | Set-Content $pythonManifest -Encoding UTF8
Check 'Python launcher and Windows argument quoting' ((Run $pythonManifest (Join-Path $root 'python') '-NoReport') -eq 0)
Check 'Python stderr captured' ((Get-Content "$root\python\python\console.txt" -Raw) -match 'python stderr retained')
Check 'unknown selection rejected' ((Run $manifest (Join-Path $root 'unknown') '-NoReport -Only nonexistent') -eq 2)
Write-Host "Artifacts: $root"
if ($failures) { Write-Host "$failures failed"; exit 1 }
Write-Host 'all passed'
exit 0
