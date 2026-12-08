param([guid]$EndpointGuid,[string]$EndpointList,[ValidateRange(-1,3)][int]$VoicePreset=-1,[string]$ProgressPath,[string]$SummaryPath,[switch]$VirtualMicOnly)
$ErrorActionPreference='Stop'
$source=$PSScriptRoot
$requested=if($VirtualMicOnly){@()}elseif($EndpointList){@($EndpointList.Split(',') | ForEach-Object {[guid]$_})}elseif($EndpointGuid){@($EndpointGuid)}else{throw 'Choose at least one microphone.'}
$endpointTexts=@($requested | ForEach-Object {'{'+$_.ToString()+'}'} | Select-Object -Unique)
$snapshots=@();$confirmedCount=0;$pendingEndpoints=@();$disabledEffectsEndpoints=@()
. (Join-Path $source 'installer-registry.ps1')
$programDir=Join-Path $env:ProgramFiles 'MicFilter'
$dataDir=Join-Path $env:ProgramData 'MicFilter'
if(-not(Test-Path -LiteralPath (Join-Path $dataDir 'state.bin')) -and (Test-Path -LiteralPath (Join-Path $env:ProgramData 'WavoFilter\state.bin'))){$dataDir=Join-Path $env:ProgramData 'WavoFilter'}
$statePath=Join-Path $dataDir 'state.bin'
$backupPath=Join-Path $dataDir 'installation.json'
$configPath='HKLM:\SOFTWARE\Classes\CLSID\'+$ownClsid
$classPath='HKLM:\SOFTWARE\Classes\CLSID\'+$ownClsid+'\InprocServer32'
$effectsKey=$null;$changed=$false;$complete=$false;$exitCode=1;$previousVersionLoaded=$false
$oldControls=$null;$oldDll=$null;$oldConfig=$null;$oldBackup=$null;$rollbackComplete=$true
$logPath=$null;$createdShortcuts=@();$createdProgramFiles=@();$createdStateFiles=@()
$oldStartup=$null;$startupChanged=$false
$uninstallExisted=Test-Path -LiteralPath $uninstallKeyPath;$uninstallWritten=$false
# Console output is for people: short steps and a plain summary. Technical detail goes to the log only.
function Write-Log([string]$Message){if($logPath){[IO.File]::AppendAllText($logPath,[DateTime]::Now.ToString('o')+' '+$Message+[Environment]::NewLine,[Text.UTF8Encoding]::new($false))}}
function Write-Busy([string]$Text,[int]$Tick=0){Write-Host ("`r  "+@('|','/','-','\')[$Tick%4]+'   '+$Text) -NoNewline -ForegroundColor DarkGray}
function Write-Step([string]$Text,[ValidateSet('ok','warn','fail')][string]$Status='ok'){
    $mark=@{ok='  OK  ';warn='  !   ';fail='  X   '}[$Status];$color=@{ok='Green';warn='Yellow';fail='Red'}[$Status]
    Write-Host "`r$mark" -NoNewline -ForegroundColor $color;Write-Host $Text.PadRight(56);Write-Log ($Status.ToUpper()+': '+$Text)
    if($ProgressPath){[IO.File]::WriteAllText($ProgressPath,$Text,[Text.UTF8Encoding]::new($false))}
}
function Write-Note([string]$Text,[string]$Color='Gray'){Write-Host ('  '+$Text) -ForegroundColor $Color;Write-Log $Text}
function Read-State([string]$Path=$statePath) {
    $stream=[IO.File]::Open($Path,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::ReadWrite)
    try{$bytes=New-Object byte[] 64;if($stream.Read($bytes,0,64) -ne 64){throw 'The state file is incomplete.'};return ,$bytes}finally{$stream.Dispose()}
}
function Write-Controls([byte[]]$Controls){$stream=[IO.File]::Open($statePath,[IO.FileMode]::Open,[IO.FileAccess]::Write,[IO.FileShare]::ReadWrite);try{$stream.Write($Controls,0,24);$stream.Flush()}finally{$stream.Dispose()}}
function Run-Native([string]$Executable,[string]$Arguments,[string]$Name){
    $start=[Diagnostics.ProcessStartInfo]::new();$start.FileName=$Executable;$start.Arguments=$Arguments
    $start.UseShellExecute=$false;$start.CreateNoWindow=$true;$start.RedirectStandardOutput=$true;$start.RedirectStandardError=$true
    $start.StandardOutputEncoding=[Text.UTF8Encoding]::new($false);$start.StandardErrorEncoding=[Text.UTF8Encoding]::new($false)
    $process=[Diagnostics.Process]::Start($start)
    $stdout=$process.StandardOutput.ReadToEndAsync();$stderr=$process.StandardError.ReadToEndAsync()
    if(-not $process.WaitForExit(15000)){$process.Kill();$process.Dispose();throw ('Process '+$Name+' did not finish within the time limit.')}
    $process.WaitForExit();$text=$stdout.Result;$errorText=$stderr.Result;$code=$process.ExitCode;$process.Dispose()
    if($errorText){Write-Log $errorText};if($text){Write-Log $text}
    return [pscustomobject]@{Code=$code;Text=$text}
}
function Refresh-SelectedDevice([string]$TargetEndpoint) {Restart-CaptureDevice -EndpointText $TargetEndpoint -Log {param($Message) Write-Log $Message}}
try {
    $administrator=([Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
    if(-not $administrator -or -not [Environment]::Is64BitProcess){throw 'Administrator permission and Windows x64 are required.'}
    New-Item -ItemType Directory -Path (Join-Path $dataDir 'logs') -Force | Out-Null
    $logPath=Join-Path $dataDir ('logs\setup-'+[guid]::NewGuid().ToString('N')+'.log')
    # Preflight every input before touching any effect or closing the tray.
    foreach($endpointText in $endpointTexts){
        $fxSubKey='SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio\Capture\'+$endpointText+'\FxProperties'
        $effectsKey=Open-EndpointEffectsKey -SubKey $fxSubKey
        try{
            Assert-CompatibleEffectChain $effectsKey
            if(Test-EndpointEffectsDisabled $effectsKey){$disabledEffectsEndpoints+=$endpointText;Write-Log ('Audio enhancements are disabled (Disable_SysFx=1) for '+$endpointText)}
            $snapshots+=[pscustomobject]@{Endpoint=$endpointText;Slot=$effectsKey.GetValue($effectSlot);StreamValues=@(Get-StreamSnapshot $effectsKey)}
        }
        finally{$effectsKey.Dispose();$effectsKey=$null}
    }
    if(Test-Path -LiteralPath $statePath){$oldControls=Read-State}
    if(Test-Path -LiteralPath $backupPath){$oldBackup=[IO.File]::ReadAllBytes($backupPath);$null=@(Read-InstallationBackups $backupPath)}
    if(Test-Path -LiteralPath $configPath){$oldConfig=Get-ItemProperty -LiteralPath $configPath}
    if(Test-Path -LiteralPath $classPath){$oldDll=(Get-Item -LiteralPath $classPath).GetValue('')}
    $optionsPath=Join-Path $dataDir 'options.bin'
    if(Test-Path -LiteralPath $machineRunKeyPath){$oldStartup=(Get-Item -LiteralPath $machineRunKeyPath).GetValue('MicFilter')}
    # Both 64-byte settings files can be held open for writing by the tray and audio host.
    $oldOptions=if(Test-Path -LiteralPath $optionsPath){Read-State $optionsPath}else{$null}
    foreach($name in @('MicFilter.exe','install.ps1','installer-registry.ps1')){if(Test-Path -LiteralPath (Join-Path $programDir $name)){Copy-Item -LiteralPath (Join-Path $programDir $name) -Destination (Join-Path $source ('previous-'+$name))}}
    if(Get-Process -Name MicFilter,WavoFilter -ErrorAction SilentlyContinue){
        $quit=Run-Native -Executable (Join-Path $source 'MicFilter.exe') -Arguments '--quit' -Name 'close-tray'
        for($i=0;$i -lt 30 -and (Get-Process -Name MicFilter,WavoFilter -ErrorAction SilentlyContinue);$i++){Start-Sleep -Milliseconds 100}
        if(Get-Process -Name MicFilter,WavoFilter -ErrorAction SilentlyContinue){throw 'Close MicFilter before updating it.'}
    }
    $changed=$true
    if($VirtualMicOnly){
        Write-Step 'Installing MicFilter for Virtual Microphone mode'
        $payloadNames=@('MicFilter.exe','MicFilterAPO.dll','install.ps1','installer-registry.ps1','LICENSE','RNNOISE-LICENSE.txt','SPEEX-LICENSE.txt','MINIAUDIO-LICENSE.txt')
        foreach($name in $payloadNames){if(-not(Test-Path -LiteralPath (Join-Path $source $name))){throw ('Missing '+$name)}}
        New-Item -ItemType Directory -Path $dataDir,$programDir -Force | Out-Null
        foreach($name in $payloadNames){
            $sourceFile=Join-Path $source $name;$destination=Join-Path $programDir $name
            $existed=Test-Path -LiteralPath $destination
            if($sourceFile -ne $destination -and ((-not $existed) -or (Get-Sha256 $sourceFile) -ne (Get-Sha256 $destination))){
                Copy-Item -LiteralPath $sourceFile -Destination $destination -Force
                if(-not $existed){$createdProgramFiles+=$destination}
            }
        }
        if(-not(Test-Path -LiteralPath $statePath)){
            $stateBytes=New-Object byte[] 64
            [BitConverter]::GetBytes([int]0x5741564f).CopyTo($stateBytes,0)
            [BitConverter]::GetBytes([int]1).CopyTo($stateBytes,4)
            [BitConverter]::GetBytes([int]1).CopyTo($stateBytes,8)
            [BitConverter]::GetBytes([int]0).CopyTo($stateBytes,12)
            [BitConverter]::GetBytes([int]20).CopyTo($stateBytes,16)
            [BitConverter]::GetBytes([int]1000).CopyTo($stateBytes,20)
            [IO.File]::WriteAllBytes($statePath,$stateBytes)
            $createdStateFiles+=$statePath
        }
        if(-not(Test-Path -LiteralPath $optionsPath)){
            $optionsBytes=New-Object byte[] 64
            [BitConverter]::GetBytes([int]0x504f464d).CopyTo($optionsBytes,0)
            [BitConverter]::GetBytes([int]1).CopyTo($optionsBytes,4)
            [IO.File]::WriteAllBytes($optionsPath,$optionsBytes)
            $createdStateFiles+=$optionsPath
        }
        foreach($controlFile in @($statePath,$optionsPath)){
            $acl=[IO.File]::GetAccessControl($controlFile)
            foreach($sid in @('S-1-5-32-545','S-1-5-19')){
                $acl.SetAccessRule([Security.AccessControl.FileSystemAccessRule]::new([Security.Principal.SecurityIdentifier]::new($sid),'Read,Write','Allow'))
            }
            [IO.File]::SetAccessControl($controlFile,$acl)
        }
        $controls=Read-State
        $finalControls=if($oldControls){$oldControls}else{$controls}
        if($oldControls){Write-Controls $finalControls}
        if($VoicePreset -ge 0){$stream=[IO.File]::Open($optionsPath,[IO.FileMode]::Open,[IO.FileAccess]::Write,[IO.FileShare]::ReadWrite);try{$stream.Position=8;$stream.Write([BitConverter]::GetBytes($VoicePreset),0,4)}finally{$stream.Dispose()}}
        Write-Step 'Application files installed (no microphone registry keys changed)'
    }else{
    foreach($endpointText in $endpointTexts){
    Write-Step 'Preparing your microphones'
    $installResult=Join-Path $dataDir ('logs\installer-'+[guid]::NewGuid().ToString('N')+'.txt')
    & "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File (Join-Path $source 'install.ps1') -Action Install -EndpointGuid $endpointText -SourceDir $source -ResultPath $installResult -Quiet
    Write-Log ('Installer report: '+$installResult)
    if($LASTEXITCODE -ne 0){
        $reason=Get-Content -LiteralPath $installResult -Encoding UTF8 -ErrorAction SilentlyContinue | Where-Object {$_ -like 'Error: *'} | Select-Object -First 1
        throw $(if($reason){$reason.Substring(7)}else{'Windows did not accept the filter registration.'})
    }
    Write-Step 'Filter installed'
    }
    $controls=Read-State
    $finalControls=if($oldControls){$oldControls}else{$controls}
    $testingControls=New-Object byte[] 64;[Array]::Copy($finalControls,$testingControls,24);[BitConverter]::GetBytes([int]1).CopyTo($testingControls,8);Write-Controls $testingControls
    if($VoicePreset -ge 0){$stream=[IO.File]::Open($optionsPath,[IO.FileMode]::Open,[IO.FileAccess]::Write,[IO.FileShare]::ReadWrite);try{$stream.Position=8;$stream.Write([BitConverter]::GetBytes($VoicePreset),0,4)}finally{$stream.Dispose()}}
    foreach($endpointText in $endpointTexts){
    $telemetryPath=Join-Path $dataDir ('endpoints\'+$endpointText+'.bin')
    Write-Step 'Applying the filter to a microphone'
    $refreshed=Refresh-SelectedDevice $endpointText
    if($refreshed){Write-Step 'Microphone restarted'}else{Write-Step 'Microphone not restarted automatically' 'warn'}
    $before=Read-State $telemetryPath
    for($attempt=0;$attempt -lt 12;$attempt++){
        Write-Step 'Checking microphone audio (nothing is recorded)'
        $probe=Run-Native -Executable (Join-Path $programDir 'MicFilter.exe') -Arguments ('--probe-audio --endpoint '+$endpointText) -Name 'audio-probe'
        if($probe.Code -eq 0 -and $probe.Text -match 'Frames=[1-9][0-9]*'){break};Start-Sleep -Milliseconds 500
    }
    $after=Read-State $telemetryPath
    $callbacks=[BitConverter]::ToInt64($after,40)-[BitConverter]::ToInt64($before,40)
    $filtered=[BitConverter]::ToInt64($after,48)-[BitConverter]::ToInt64($before,48)
    if($probe.Code -ne 0 -or $probe.Text -notmatch 'Frames=[1-9][0-9]*'){throw 'A selected microphone could not capture audio. Close other audio apps, check microphone permissions in Windows Settings, and try again.'}
    $confirmed=$callbacks -gt 0 -and $filtered -gt 0 -and [BitConverter]::ToInt32($after,32) -eq 1
    Write-Log ('Capture received. Effect callbacks: '+$callbacks+'; filtered frames: '+$filtered)
    if($confirmed){$confirmedCount++;Write-Step 'Microphone audio and filtering checked'}
    elseif($disabledEffectsEndpoints -contains $endpointText){$pendingEndpoints+=$endpointText;Write-Step 'Audio works; enable Audio Enhancements in Windows Sound settings' 'warn'}
    else{$pendingEndpoints+=$endpointText;Write-Step 'Audio works; reconnect this microphone to finish' 'warn'}
    }
    Write-Controls $finalControls
    }
    Write-Busy 'Adding shortcuts'
    $shell=New-Object -ComObject WScript.Shell
    foreach($folder in @('AllUsersDesktop','AllUsersPrograms')){
        $shortcutPath=Join-Path ($shell.SpecialFolders.Item($folder)) 'MicFilter.lnk'
        if(-not(Test-Path -LiteralPath $shortcutPath)){$createdShortcuts+=$shortcutPath}
        $shortcut=$shell.CreateShortcut($shortcutPath);$shortcut.TargetPath=Join-Path $programDir 'MicFilter.exe';$shortcut.WorkingDirectory=$programDir;$shortcut.Description='Enable or disable microphone noise suppression';$shortcut.IconLocation=(Join-Path $programDir 'MicFilter.exe')+',0';$shortcut.Save()
    }
    Copy-Item -LiteralPath (Join-Path $source 'GETTING_STARTED.txt') -Destination (Join-Path $programDir 'GETTING_STARTED.txt') -Force
    # Settings > Apps lists MicFilter and runs its uninstaller from here.
    $uninstallWritten=$true
    New-Item -Path $uninstallKeyPath -Force | Out-Null
    $exe=Join-Path $programDir 'MicFilter.exe'
    $sizeKb=[int]((Get-ChildItem -LiteralPath $programDir -File | Measure-Object -Property Length -Sum).Sum/1KB)
    $entries=@{DisplayName='MicFilter';DisplayVersion=$micFilterVersion;Publisher='MicFilter contributors';InstallLocation=$programDir;DisplayIcon=('"'+$exe+'",0');UninstallString=('"'+$exe+'" --uninstall');URLInfoAbout='https://github.com/dean6609/mic-filter';HelpLink='https://github.com/dean6609/mic-filter/issues';InstallDate=[DateTime]::Now.ToString('yyyyMMdd')}
    foreach($entry in $entries.GetEnumerator()){New-ItemProperty -LiteralPath $uninstallKeyPath -Name $entry.Key -Value $entry.Value -PropertyType String -Force | Out-Null}
    foreach($entry in @{NoModify=1;NoRepair=1;EstimatedSize=$sizeKb}.GetEnumerator()){New-ItemProperty -LiteralPath $uninstallKeyPath -Name $entry.Key -Value $entry.Value -PropertyType DWord -Force | Out-Null}
    Write-Step 'Added to the desktop, Start menu and Settings > Apps'
    $startupChanged=$true;Register-MicFilterStartup $exe
    Write-Step 'MicFilter will show its icon when Windows starts'
    $complete=$true;$exitCode=0
    try{
        # Housekeeping after a confirmed install; failures here never roll back the filter.
        $registeredDll=if(Test-Path -LiteralPath $classPath){(Get-Item -LiteralPath $classPath).GetValue('')}else{$null}
        $pending=0
        if($registeredDll){foreach($dll in @(Get-ChildItem -LiteralPath $programDir -Filter 'MicFilterAPO-*.dll' -File)){if($dll.FullName -ne $registeredDll){$pending+=Remove-PathOrSchedule -Path $dll.FullName}}}
        # An older effect DLL that cannot be deleted is still loaded by Windows audio (audiodg.exe),
        # which keeps processing with it until Windows restarts.
        $previousVersionLoaded=$pending -gt 0
        $runPath='HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
        if(Get-ItemProperty -LiteralPath $runPath -Name 'WavoFilter' -ErrorAction SilentlyContinue){New-ItemProperty -LiteralPath $runPath -Name 'MicFilter' -Value ('"'+$exe+'"') -PropertyType String -Force | Out-Null;Remove-ItemProperty -LiteralPath $runPath -Name 'WavoFilter'}
        $legacyDir=Join-Path $env:ProgramFiles 'WavoFilter'
        if(Remove-LegacyRegistrations){
            $legacyShortcut=Join-Path ($shell.SpecialFolders.Item('AllUsersDesktop')) 'Wavo Filter.lnk'
            if((Test-Path -LiteralPath $legacyShortcut) -and $shell.CreateShortcut($legacyShortcut).TargetPath -like ($legacyDir+'\*')){Remove-Item -LiteralPath $legacyShortcut -Force}
            $pending+=Remove-PathOrSchedule -Path $legacyDir
        }
        if($pending){Write-Log ('Older files still in use by Windows audio will be deleted at the next restart: '+$pending)}
    }catch{Write-Log ('Cleanup of older files skipped: '+$_.Exception.Message)}
    Write-Host ''
    if($VirtualMicOnly){
        Write-Note 'MicFilter is installed in Virtual Microphone mode.' 'Green'
        Write-Note 'Open MicFilter from the desktop or Start menu, right-click the tray icon,'
        Write-Note 'and open Virtual microphone to pick your mic and a virtual audio cable.'
        Write-Note 'Then choose that virtual microphone inside your calls or recording apps.'
    }
    elseif($previousVersionLoaded){Write-Note 'Almost done: restart Windows to start using the new version.' 'Yellow';Write-Note 'Until then, your microphone keeps using the previous version.'}
    elseif($confirmedCount -eq $endpointTexts.Count){Write-Note 'All set! MicFilter is ready on your selected microphones.' 'Green'}
    elseif($disabledEffectsEndpoints.Count){Write-Note 'Installed. Turn on Audio Enhancements in Windows Sound settings for your microphone.' 'Yellow'}
    else{Write-Note 'Installed. Reconnect the microphone or restart Windows to start filtering.' 'Yellow'}
    if(-not $VirtualMicOnly){
        if([BitConverter]::ToInt32($finalControls,8)){Write-Note 'Open MicFilter from the desktop or Start menu to change voice options.'}
        else{Write-Note 'The filter is off, as you left it. Open MicFilter and click its icon to turn it on.'}
    }
    Write-Note 'Natural is the default voice sound. Your saved voice sound is kept on updates.'
    Write-Note 'Right-click the MicFilter icon to change Voice sound later.'
    Write-Note 'Click the icon once to turn noise reduction off or on.'
    $summary=if($VirtualMicOnly){'MicFilter is installed in Virtual Microphone mode. Open MicFilter, right-click its tray icon -> Virtual microphone to select your microphone and a virtual audio cable, then choose that virtual microphone in your apps.'}elseif($previousVersionLoaded){'MicFilter is installed. Restart Windows to start using the new version.'}elseif($disabledEffectsEndpoints.Count){'MicFilter is installed and microphone audio works. Turn on Audio Enhancements in Windows Sound settings for your microphone to finish enabling filtering.'}elseif($pendingEndpoints.Count){'MicFilter is installed and microphone audio works. Reconnect your selected microphones or restart Windows to finish enabling filtering.'}else{'All set! Your selected microphones are ready.'}
    $summary+=[Environment]::NewLine+[Environment]::NewLine+'The icon shows when Windows starts. Click it once to turn noise reduction off or on; right-click to change Voice sound. Natural is the default; updates keep your saved choice.'
    if(-not [BitConverter]::ToInt32($finalControls,8)){$summary+=[Environment]::NewLine+'The filter is off, as you left it.'}
    if($SummaryPath){[IO.File]::WriteAllText($SummaryPath,$summary,[Text.UTF8Encoding]::new($false))}
    Write-Note ('Details: '+$logPath) 'DarkGray'
}catch{
    $failureMessage=$_.Exception.Message
    Write-Step 'MicFilter could not be installed' 'fail'
    Write-Note $_.Exception.Message
    Write-Log ($_ | Out-String)
    if($changed){
        try{
            $restoreErrors=@()
            foreach($snapshot in $snapshots){
                $fxSubKey='SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio\Capture\'+$snapshot.Endpoint+'\FxProperties'
                try{$effectsKey=Open-EndpointEffectsKey -SubKey $fxSubKey;Restore-EndpointSnapshot $effectsKey $snapshot.Slot $snapshot.StreamValues}
                catch{$restoreErrors+=$_.Exception.Message}
                finally{if($effectsKey){$effectsKey.Dispose();$effectsKey=$null}}
            }
            if($restoreErrors.Count){$rollbackComplete=$false;throw ($restoreErrors -join ' ')}
            if($oldDll){Set-Item -LiteralPath $classPath -Value $oldDll}else{
                foreach($path in @(('HKLM:\SOFTWARE\Classes\CLSID\'+$ownClsid),('HKLM:\SOFTWARE\Classes\AudioEngine\AudioProcessingObjects\'+$ownClsid))){if(Test-Path -LiteralPath $path){Remove-Item -LiteralPath $path -Recurse -Force}}
            }
            if($oldConfig){
                New-ItemProperty -LiteralPath $configPath -Name 'EndpointGuid' -Value $oldConfig.EndpointGuid -PropertyType String -Force | Out-Null
                if($oldConfig.EndpointGuids){New-ItemProperty -LiteralPath $configPath -Name 'EndpointGuids' -Value $oldConfig.EndpointGuids -PropertyType MultiString -Force | Out-Null}
                else{Remove-ItemProperty -LiteralPath $configPath -Name 'EndpointGuids' -ErrorAction SilentlyContinue}
            }
            if($oldBackup){[IO.File]::WriteAllBytes($backupPath,$oldBackup)}elseif(Test-Path -LiteralPath $backupPath){Remove-Item -LiteralPath $backupPath -Force}
            if($oldOptions){$stream=[IO.File]::Open($optionsPath,[IO.FileMode]::Open,[IO.FileAccess]::Write,[IO.FileShare]::ReadWrite);try{$stream.Write($oldOptions,0,$oldOptions.Length)}finally{$stream.Dispose()}}
            foreach($shortcutPath in $createdShortcuts){if(Test-Path -LiteralPath $shortcutPath){Remove-Item -LiteralPath $shortcutPath -Force}}
            foreach($filePath in $createdProgramFiles){if(Test-Path -LiteralPath $filePath){Remove-Item -LiteralPath $filePath -Force -ErrorAction SilentlyContinue}}
            foreach($filePath in $createdStateFiles){if(Test-Path -LiteralPath $filePath){Remove-Item -LiteralPath $filePath -Force -ErrorAction SilentlyContinue}}
            foreach($endpointText in $endpointTexts){$null=Refresh-SelectedDevice $endpointText};Write-Note 'Your microphones were restored to their previous settings.'
        }catch{$rollbackComplete=$false;$failureMessage+=[Environment]::NewLine+'Some changes could not be restored. Reconnect your microphones or uninstall MicFilter from Windows Settings > Apps to restore them.';Write-Note $failureMessage 'Yellow';Write-Log $_.Exception.Message}
    }
    if($SummaryPath){[IO.File]::WriteAllText($SummaryPath,$failureMessage+[Environment]::NewLine+[Environment]::NewLine+'Setup stopped. Details: '+$logPath,[Text.UTF8Encoding]::new($false))}
    if($logPath){Write-Note ('Details: '+$logPath) 'DarkGray'}
}finally{
    if(-not $complete -and $uninstallWritten -and -not $uninstallExisted -and (Test-Path -LiteralPath $uninstallKeyPath)){Remove-Item -LiteralPath $uninstallKeyPath -Recurse -Force -ErrorAction SilentlyContinue}
    if(-not $complete -and $startupChanged){
        if($oldStartup){New-ItemProperty -LiteralPath $machineRunKeyPath -Name 'MicFilter' -Value $oldStartup -PropertyType String -Force | Out-Null}
        else{Remove-ItemProperty -LiteralPath $machineRunKeyPath -Name 'MicFilter' -ErrorAction SilentlyContinue}
    }
    if(-not $complete -and $rollbackComplete){foreach($name in @('MicFilter.exe','install.ps1','installer-registry.ps1')){if(Test-Path -LiteralPath (Join-Path $source ('previous-'+$name))){Copy-Item -LiteralPath (Join-Path $source ('previous-'+$name)) -Destination (Join-Path $programDir $name) -Force}}}
    if(-not $complete -and $oldControls -and (Test-Path -LiteralPath $statePath)){Write-Controls $oldControls}
    if($effectsKey){$effectsKey.Dispose()}
}
exit $exitCode
