param([Parameter(Mandatory=$true)][string]$DistributionDirectory)
$ErrorActionPreference='Stop'
$setup=Join-Path $DistributionDirectory 'MicFilter-Setup.exe'
$output=Join-Path $DistributionDirectory 'package-self-test.txt'
$process=Start-Process -FilePath $setup -ArgumentList '--self-test --no-pause' -WindowStyle Hidden -PassThru -RedirectStandardOutput $output
# PowerShell 5.1 reports a null ExitCode unless the process handle is opened while it runs.
$null=$process.Handle
if(-not $process.WaitForExit(15000)){$process.Kill();throw 'The package test did not finish.'}
$process.Refresh();$text=Get-Content -LiteralPath $output -Raw -Encoding Unicode
if($process.ExitCode -ne 0 -or $text -notmatch 'PASS package'){throw ('Package test failed: '+$text)}
function Test-ConsoleFlow([string]$Answers,[string]$Expected,[string]$Mode='--test-console',[int]$ExpectedCode=0){
    $start=[Diagnostics.ProcessStartInfo]::new();$start.FileName=$setup;$start.Arguments=$Mode+' --no-pause'
    $start.UseShellExecute=$false;$start.CreateNoWindow=$true;$start.RedirectStandardInput=$true;$start.RedirectStandardOutput=$true;$start.RedirectStandardError=$true
    $start.StandardOutputEncoding=[Text.Encoding]::Unicode;$start.StandardErrorEncoding=[Text.Encoding]::Unicode
    $console=[Diagnostics.Process]::Start($start)
    $out=$console.StandardOutput.ReadToEndAsync();$errors=$console.StandardError.ReadToEndAsync()
    $console.StandardInput.Write($Answers);$console.StandardInput.Close()
    if(-not $console.WaitForExit(15000)){$console.Kill();$console.Dispose();throw 'Console selection did not finish.'}
    $code=$console.ExitCode;$console.Dispose()
    $text=$out.Result+$errors.Result
    if($code -ne $ExpectedCode -or $text -notmatch [regex]::Escape($Expected)){throw ('Console flow failed: '+$text)}
    if($Mode -ne '--test-console' -and $text -match 'Your choice:'){throw 'Single-input setup unexpectedly asked for a selection.'}
}
Test-ConsoleFlow '' 'TEST console selection=1 voice=default' '--test-console-single'
Test-ConsoleFlow "N`n" 'These microphones use other audio effects.' '--test-console-blocked' 1
Test-ConsoleFlow "N`n" 'driver does not register capture audio effects' '--test-console-missing' 1
Test-ConsoleFlow "Y`n" 'TEST console mode=virtual-mic' '--test-console-missing' 0
Test-ConsoleFlow "1`n2`n`n" 'TEST console selection=1,2 voice=default'
Test-ConsoleFlow "A`n1`n`n" 'TEST console selection=2 voice=default'
Test-ConsoleFlow "1`n2,3`n`n" 'TEST console selection=1 voice=default'
Test-ConsoleFlow "V`n" 'TEST console mode=virtual-mic'
$diagStart=[Diagnostics.ProcessStartInfo]::new();$diagStart.FileName=$setup;$diagStart.Arguments='--diagnose --no-pause'
$diagStart.UseShellExecute=$false;$diagStart.CreateNoWindow=$true;$diagStart.RedirectStandardOutput=$true;$diagStart.RedirectStandardError=$true
$diagStart.StandardOutputEncoding=[Text.Encoding]::Unicode;$diagStart.StandardErrorEncoding=[Text.Encoding]::Unicode
$diagProc=[Diagnostics.Process]::Start($diagStart);$diagOut=$diagProc.StandardOutput.ReadToEndAsync();$diagErr=$diagProc.StandardError.ReadToEndAsync()
if(-not $diagProc.WaitForExit(15000)){$diagProc.Kill();$diagProc.Dispose();throw 'Diagnostic command timed out.'}
$diagCode=$diagProc.ExitCode;$diagProc.Dispose();$diagText=$diagOut.Result+$diagErr.Result
if($diagCode -ne 0 -or $diagText -notmatch 'Read-only Windows Audio Diagnostics' -or $diagText -match '\{[0-9A-Fa-f-]{36}\}'){throw ('Diagnose output failed verification: '+$diagText)}
$trayTest=Start-Process -FilePath (Join-Path $DistributionDirectory 'MicFilter.exe') -ArgumentList '--self-test-menu' -WindowStyle Hidden -PassThru
$null=$trayTest.Handle
if(-not $trayTest.WaitForExit(10000)){$trayTest.Kill();throw 'The tray menu test timed out.'}
$trayTest.Refresh();if($trayTest.ExitCode -ne 0){throw 'The compact tray menu test failed.'}
foreach($name in @('setup-install.ps1','install.ps1','installer-registry.ps1')){
    $tokens=$null;$errors=$null;[Management.Automation.Language.Parser]::ParseFile((Join-Path $DistributionDirectory $name),[ref]$tokens,[ref]$errors) | Out-Null
    if($errors.Count){throw ($errors.Message -join '; ')}
    $bytes=[IO.File]::ReadAllBytes((Join-Path $DistributionDirectory $name));if($bytes[0] -ne 239 -or $bytes[1] -ne 187 -or $bytes[2] -ne 191){throw ('UTF-8 BOM missing: '+$name)}
}
Write-Host 'PASS package: embedded resources/icons, isolated extraction, automatic single-input selection, conflict protection, persistent multi-input console flow without voice prompt, PS5.1 scripts.'
