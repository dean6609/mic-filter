param([Parameter(Mandatory=$true)][string]$DistributionDirectory)
$ErrorActionPreference='Stop'
$testRoot=Join-Path $PSScriptRoot '..'
. (Join-Path $testRoot 'installer-registry.ps1')
foreach($scriptName in @('install.ps1','installer-registry.ps1')){
    $tokens=$null;$errors=$null
    [Management.Automation.Language.Parser]::ParseFile((Join-Path $DistributionDirectory $scriptName),[ref]$tokens,[ref]$errors) | Out-Null
    if($errors.Count){throw ($errors.Message -join '; ')}
    $bytes=[IO.File]::ReadAllBytes((Join-Path $DistributionDirectory $scriptName))
    if($bytes[0] -ne 239 -or $bytes[1] -ne 187 -or $bytes[2] -ne 191){throw 'UTF-8 BOM missing for Windows PowerShell 5.1.'}
}
$fixture='Software\MicFilter.Tests.'+[guid]::NewGuid().ToString('N')
$base=[Microsoft.Win32.RegistryKey]::OpenBaseKey([Microsoft.Win32.RegistryHive]::CurrentUser,[Microsoft.Win32.RegistryView]::Registry64)
$key=$null
try{
    $created=$base.CreateSubKey($fixture);$created.SetValue('unrelated','preserved');$created.SetValue('effect','old');$created.Dispose()
    $key=Open-EndpointEffectsKey -SubKey $fixture -Hive ([Microsoft.Win32.RegistryHive]::CurrentUser)
    Set-EndpointEffect -Key $key -Name 'effect' -Value 'new'
    if($key.GetValue('effect') -ne 'new' -or $key.GetValue('unrelated') -ne 'preserved'){throw 'Updating one value changed unrelated configuration.'}
    Set-EndpointEffect -Key $key -Name 'effect' -Value 'old'
    if($key.GetValue('effect') -ne 'old'){throw 'The previous value was not restored.'}
    Set-EndpointEffect -Key $key -Name $effectSlot -Value $ownClsid
    Restore-EndpointSnapshot $key $null
    if($key.GetValue($effectSlot)){throw 'Batch restoration did not remove our newly added effect.'}
    Set-EndpointEffect -Key $key -Name $effectSlot -Value '{00000000-0000-0000-0000-000000000099}'
    $rejected=$false;try{Restore-EndpointSnapshot $key $null}catch{$rejected=$true}
    if(-not $rejected -or $key.GetValue($effectSlot) -ne '{00000000-0000-0000-0000-000000000099}'){throw 'Batch restoration overwrote a concurrent third-party effect.'}
    $key.DeleteValue($effectSlot,$false)
    $streamSnapshot=@(Get-StreamSnapshot $key)
    Set-EndpointEffect -Key $key -Name $streamEffectSlot -Value $ownClsid
    $key.SetValue($streamModesSlot,[string[]]$streamModes,[Microsoft.Win32.RegistryValueKind]::MultiString)
    Restore-EndpointSnapshot $key $null $streamSnapshot
    if($key.GetValue($streamEffectSlot) -or $key.GetValue($streamModesSlot)){throw 'Rollback left new stream-effect properties.'}
    Set-EndpointEffect -Key $key -Name $effectSlot -Value $ownClsid
    Set-EndpointEffect -Key $key -Name $streamEffectSlot -Value '{00000000-0000-0000-0000-000000000099}'
    $rejected=$false;try{Restore-EndpointSnapshot $key $null $streamSnapshot}catch{$rejected=$true}
    if(-not $rejected -or $key.GetValue($effectSlot) -ne $ownClsid -or $key.GetValue($streamEffectSlot) -ne '{00000000-0000-0000-0000-000000000099}'){throw 'Modern rollback partially changed an endpoint with a concurrent foreign effect.'}
    $key.DeleteValue($effectSlot,$false);$key.DeleteValue($streamEffectSlot,$false)
    $composite15='{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},15'
    $key.SetValue($composite15,[string[]]@('{889C03C8-ABAD-4004-BF0A-BC7BB825E166}'),[Microsoft.Win32.RegistryValueKind]::MultiString)
    Assert-CompatibleEffectChain $key
    if(-not(Use-StreamEffect $key)){throw 'CompositeFX slot 15 discovery proxy did not select modern SFX mode.'}
    $key.DeleteValue($composite15,$false)
    if(Test-EndpointEffectsDisabled $key){throw 'Absent Disable_SysFx was treated as disabled.'}
    $disableSlot='{1da5d803-d492-4edd-8c23-e0c0ffee7f0e},5'
    $key.SetValue($disableSlot,0,[Microsoft.Win32.RegistryValueKind]::DWord)
    if(Test-EndpointEffectsDisabled $key){throw 'Disable_SysFx=0 was treated as disabled.'}
    $key.SetValue($disableSlot,1,[Microsoft.Win32.RegistryValueKind]::DWord)
    if(-not(Test-EndpointEffectsDisabled $key)){throw 'Disable_SysFx=1 was not detected.'}
    $key.SetValue($disableSlot,'not-a-dword',[Microsoft.Win32.RegistryValueKind]::String)
    if(Test-EndpointEffectsDisabled $key){throw 'Non-DWORD Disable_SysFx threw or returned true.'}
    $key.DeleteValue($disableSlot,$false)
    foreach($compositeSlot in @(13,14,15)){
        $slotName='{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},'+$compositeSlot
        $values=if($compositeSlot -eq 15){[string[]]@('{889C03C8-ABAD-4004-BF0A-BC7BB825E166}','{00000000-0000-0000-0000-000000000099}')}else{[string[]]@('{00000000-0000-0000-0000-000000000099}')}
        $key.SetValue($slotName,[string[]]@($values),[Microsoft.Win32.RegistryValueKind]::MultiString)
        $rejected=$false;try{Assert-CompatibleEffectChain $key}catch{$rejected=$true}
        $key.DeleteValue($slotName,$false)
        if(-not $rejected){throw ('CompositeFX conflict on slot '+$compositeSlot+' was not rejected.')}
    }
    $missingPath=$fixture+'\Capture\'+[guid]::NewGuid().ToString('B')+'\FxProperties'
    $missingParent=$base.CreateSubKey(($missingPath.Substring(0,$missingPath.LastIndexOf('\'))))
    $missingParent.Dispose()
    $missingMessage=$null
    try{$null=Open-EndpointEffectsKey -SubKey $missingPath -Hive ([Microsoft.Win32.RegistryHive]::CurrentUser)}catch{$missingMessage=$_.Exception.Message}
    if($missingMessage -notmatch 'FxProperties' -or $missingMessage -notmatch 'driver' -or $missingMessage -notmatch 'Virtual Microphone' -or $missingMessage -match 'Reconnect the microphone or restart Windows'){throw ('A missing FxProperties key did not produce accurate guidance: '+$missingMessage)}
    $unexpected=$base.OpenSubKey($missingPath)
    if($unexpected){$unexpected.Dispose();throw 'The installer created a missing FxProperties key.'}
}finally{if($key){$key.Dispose()};$base.DeleteSubKeyTree($fixture,$false);$base.Dispose()}
$manifest=Get-Content -LiteralPath (Join-Path $testRoot 'src\setup.manifest') -Raw
if($manifest -notmatch ('version="'+[regex]::Escape($micFilterVersion)+'\.0"')){throw 'setup.manifest version differs from installer-registry.ps1.'}
if((Select-String -LiteralPath (Join-Path $testRoot 'src\setup.cpp') -Pattern ('kVersion\[\]=L"'+[regex]::Escape($micFilterVersion)+'"') -AllMatches).Matches.Count -ne 1){throw 'setup.cpp kVersion differs from installer-registry.ps1.'}
if((Select-String -LiteralPath (Join-Path $testRoot 'src\version.h') -Pattern ('kVersionText\[\]="'+[regex]::Escape($micFilterVersion)+'"') -AllMatches).Matches.Count -ne 1){throw 'version.h differs from installer-registry.ps1.'}
if((Get-Content -LiteralPath (Join-Path $testRoot 'GETTING_STARTED.txt') -TotalCount 1) -notmatch ('^MicFilter '+[regex]::Escape($micFilterVersion)+' ')){throw 'GETTING_STARTED.txt version differs.'}
if((Select-String -LiteralPath (Join-Path $testRoot 'CHANGELOG.md') -Pattern '^## (\S+)' | Select-Object -First 1).Matches[0].Groups[1].Value -ne $micFilterVersion){throw 'CHANGELOG.md does not start with this version.'}
$hashed=Join-Path $DistributionDirectory 'install.ps1'
if((Get-Sha256 $hashed) -ne (Get-FileHash -LiteralPath $hashed -Algorithm SHA256).Hash){throw 'Get-Sha256 differs from Get-FileHash.'}
$tree=Join-Path ([IO.Path]::GetTempPath()) ('MicFilter.Tests.'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path (Join-Path $tree 'logs') -Force | Out-Null
[IO.File]::WriteAllText((Join-Path $tree 'logs\a.log'),'x');[IO.File]::WriteAllText((Join-Path $tree 'b.dll'),'x')
if((Remove-PathOrSchedule -Path $tree) -ne 0 -or (Test-Path -LiteralPath $tree)){throw 'An unused folder was not deleted immediately.'}
if((Remove-PathOrSchedule -Path $tree) -ne 0){throw 'A missing path must be a no-op.'}
$isAdmin=([Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if(-not $isAdmin){
    $failureReport=Join-Path $DistributionDirectory 'test-installer-denied.txt'
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $DistributionDirectory 'install.ps1') -Action Install -EndpointGuid ([guid]::NewGuid()) -SourceDir $DistributionDirectory -ResultPath $failureReport
    if($LASTEXITCODE -ne 1){throw 'The non-elevated installer did not return a failure code.'}
    $message=Get-Content -LiteralPath $failureReport -Raw -Encoding UTF8
    if($message -notmatch 'administrator' -or $message -notmatch 'Step:'){throw 'The report does not identify the error and its step.'}
    if(-not(Test-Path -LiteralPath ([IO.Path]::ChangeExtension($failureReport,'.log')))){throw 'The persistent log was not created.'}
    $uninstallReport=Join-Path $DistributionDirectory 'test-uninstall-denied.txt'
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $DistributionDirectory 'install.ps1') -Action Uninstall -ResultPath $uninstallReport
    if($LASTEXITCODE -ne 1){throw 'The non-elevated uninstaller did not return a failure code.'}
    if((Get-Content -LiteralPath $uninstallReport -Raw -Encoding UTF8) -notmatch 'administrator'){throw 'The uninstall report does not explain the permission error.'}
}
Write-Host 'PASS installer: scripts PS5.1, UTF-8, version consistency, targeted registry value update/restore, folder deletion, persistent failure reports and exit codes.'
