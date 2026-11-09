# Runs smoke_boot.ps1 against a stand-in GUI process instead of the game: a large window with a
# small visible window above it, which is what Process.MainWindowHandle picks. The script must
# find the large one. No game, network or credentials are needed.
$ErrorActionPreference = "Stop"
$build = Join-Path ([System.IO.Path]::GetTempPath()) ("rinkside-smoke-boot-test-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $build | Out-Null
$exe = Join-Path $build 'fixture.exe'
Add-Type -OutputType WindowsApplication -OutputAssembly $exe -ReferencedAssemblies System.Windows.Forms, System.Drawing @'
using System; using System.Drawing; using System.Windows.Forms;
static class Fixture {
  [STAThread] static void Main() {
    var big = new Form { Text = "big", Size = new Size(800, 600), StartPosition = FormStartPosition.Manual, Location = new Point(40, 40) };
    big.Shown += (s, e) => new Form { Text = "small", Size = new Size(200, 150), StartPosition = FormStartPosition.Manual, Location = new Point(60, 60) }.Show();
    var quit = new Timer { Interval = 60000 };  // never outlives a failed run
    quit.Tick += (s, e) => Application.Exit(); quit.Start();
    Application.Run(big);
  }
}
'@
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'smoke_boot.ps1') -Exe $exe -BootWait 5 -Tag smoke_boot_test
$code = $LASTEXITCODE
Get-Process -Name fixture -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe } | Stop-Process -Force
Start-Sleep -Milliseconds 500
Remove-Item -LiteralPath $build, (Join-Path $env:TEMP 'smoke_boot_test_boot.png') -Recurse -Force -ErrorAction SilentlyContinue
if ($code -ne 0) { throw "smoke_boot.ps1 did not find the stand-in's window" }
Write-Host "smoke boot test passed"
