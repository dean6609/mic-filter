#include "shared.h"
#include <initguid.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <propvarutil.h>
#include <shellapi.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <objbase.h>
#include <algorithm>
#include <vector>
#include <iostream>
#include <sstream>
#include <filesystem>
#include "audio_check.h"
#include "apo_sdk.h"
#include "endpoint_effects.h"
#include "tray_menu.h"
#include "win_bridge.h"

namespace {
constexpr UINT trayMessage=WM_APP+1,refreshMessage=WM_APP+2,uiRefreshMessage=WM_APP+3,quitForUpdateMessage=WM_APP+4;
constexpr UINT idToggle=100,idInstall=101,idRemove=102,idExit=103,idInfo=104,idStartup=105;
constexpr UINT idReference=110,idGentle=111,idNoGate=112,idWetFull=113,idWetPartial=114;
constexpr UINT idInstallerLog=115,idUninstall=116;
constexpr UINT idVoice=120; // idVoice+preset, presets 0..3
constexpr UINT idAddMicrophones=130,idBridgeToggle=131,idBridgeOnDemand=132,idBridgeHelp=133;
constexpr UINT idDevice=1000,idBridgeInput=2000,idBridgeOutput=3000;
struct Device{std::wstring id,name,guid;};
std::vector<Device> devices;
std::vector<std::wstring> menuGuids;
std::vector<micfilter::BridgeDevice> menuBridgeInputs,menuBridgeOutputs;
Device selected;
micfilter::StateMapping mapping;
micfilter::StateMapping endpointTelemetry;
micfilter::OptionsMapping options;
micfilter::BridgeConfig bridgeConfig;
micfilter::WindowsBridge bridge;
bool bridgeLoaded=false,preserveBridgeOnExit=false;
HWND window=nullptr;
NOTIFYICONDATAW tray{};
HICON icons[3]{};
std::wstring status;
std::wstring configuredGuid;
UINT taskbarCreated=0;
HANDLE installerProcess=nullptr;
bool installerRemoving=false;
std::wstring installerResultPath,lastInstallerLog,installerEndpointGuid;
HANDLE activityProcess=nullptr,activityPipe=nullptr;
Device activityDevice;
micfilter::StateMapping activityTelemetry;
LONG64 activityCallbacks=0,activityFrames=0;
ULONGLONG activityStarted=0;
HWND existingTray(){auto current=FindWindowW(micfilter::kWindowClass,nullptr);return current?current:FindWindowW(L"WavoFilter.Native.Tray.v1",nullptr);}
void printUtf8(const std::wstring& text){const int count=WideCharToMultiByte(CP_UTF8,0,text.data(),static_cast<int>(text.size()),nullptr,0,nullptr,nullptr);std::string bytes(count,'\0');WideCharToMultiByte(CP_UTF8,0,text.data(),static_cast<int>(text.size()),bytes.data(),count,nullptr,nullptr);DWORD written=0;WriteFile(GetStdHandle(STD_OUTPUT_HANDLE),bytes.data(),static_cast<DWORD>(bytes.size()),&written,nullptr);}
void checkCom(){
    class Outer final:public IUnknown {
        ULONG references_=1;
    public:
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void** out) override{if(!out)return E_POINTER;*out=nullptr;if(iid!=__uuidof(IUnknown))return E_NOINTERFACE;*out=this;AddRef();return S_OK;}
        ULONG STDMETHODCALLTYPE AddRef() override{return ++references_;}
        ULONG STDMETHODCALLTYPE Release() override{return --references_;}
    } outer;
    IUnknown* object=nullptr;
    const auto normal=CoCreateInstance(micfilter::kClsid,nullptr,CLSCTX_INPROC_SERVER,__uuidof(IUnknown),reinterpret_cast<void**>(&object));if(object)object->Release();object=nullptr;
    const auto aggregate=CoCreateInstance(micfilter::kClsid,&outer,CLSCTX_INPROC_SERVER,__uuidof(IUnknown),reinterpret_cast<void**>(&object));
    std::wostringstream report;report<<L"Windows COM normal HRESULT=0x"<<std::hex<<static_cast<unsigned long>(normal)<<L"\nWindows COM aggregate HRESULT=0x"<<static_cast<unsigned long>(aggregate)<<L"\n";
    if(object){IAudioProcessingObject* apo=nullptr;const auto queried=object->QueryInterface(__uuidof(IAudioProcessingObject),reinterpret_cast<void**>(&apo));report<<L"Windows COM APO interface HRESULT=0x"<<static_cast<unsigned long>(queried)<<L"\n";if(apo)apo->Release();object->Release();}
    printUtf8(report.str());
}
std::wstring executableDirectory(){wchar_t p[32768]{};GetModuleFileNameW(nullptr,p,32768);std::wstring s=p;return s.substr(0,s.find_last_of(L"\\/"));}
std::wstring logDirectory(){wchar_t path[32768]{};const auto count=GetEnvironmentVariableW(L"LOCALAPPDATA",path,32768);return count&&count<32768?std::wstring(path)+L"\\MicFilter\\logs":L"";}
std::wstring latestInstallerLog(){
    const auto directory=logDirectory();if(directory.empty())return L"";
    WIN32_FIND_DATAW entry{};HANDLE files=FindFirstFileW((directory+L"\\installer-*.log").c_str(),&entry);if(files==INVALID_HANDLE_VALUE)return L"";
    FILETIME latest{};std::wstring result;
    do{if(!(entry.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)&&CompareFileTime(&entry.ftLastWriteTime,&latest)>0){latest=entry.ftLastWriteTime;result=directory+L"\\"+entry.cFileName;}}while(FindNextFileW(files,&entry));
    FindClose(files);return result;
}
std::wstring readResult(const std::wstring& path){
    HANDLE file=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);if(file==INVALID_HANDLE_VALUE)return L"";
    LARGE_INTEGER length{};if(!GetFileSizeEx(file,&length)||length.QuadPart<=0||length.QuadPart>65536){CloseHandle(file);return L"";}
    std::string bytes(static_cast<size_t>(length.QuadPart),'\0');DWORD count=0;const bool ok=ReadFile(file,bytes.data(),static_cast<DWORD>(bytes.size()),&count,nullptr)!=0;CloseHandle(file);if(!ok)return L"";
    const int characters=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data(),count,nullptr,0);if(!characters)return L"";
    std::wstring result(characters,L'\0');MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data(),count,result.data(),characters);return result;
}
std::wstring prop(IPropertyStore* store,const PROPERTYKEY& key){PROPVARIANT value;PropVariantInit(&value);std::wstring result;if(SUCCEEDED(store->GetValue(key,&value))&&value.vt==VT_LPWSTR&&value.pwszVal)result=value.pwszVal;PropVariantClear(&value);return result;}
void enumerate(){
    const auto previous=selected.guid;devices.clear();selected={};
    wchar_t configured[128]{};DWORD configuredBytes=sizeof(configured);
    const auto configuration=L"SOFTWARE\\Classes\\CLSID\\"+std::wstring(micfilter::kClsidText);
    configuredGuid=RegGetValueW(HKEY_LOCAL_MACHINE,configuration.c_str(),L"EndpointGuid",RRF_RT_REG_SZ|RRF_SUBKEY_WOW6464KEY,nullptr,configured,&configuredBytes)==ERROR_SUCCESS?configured:L"";
    IMMDeviceEnumerator* enumerator=nullptr;IMMDeviceCollection* collection=nullptr;
    if(FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,__uuidof(IMMDeviceEnumerator),reinterpret_cast<void**>(&enumerator))))return;
    if(SUCCEEDED(enumerator->EnumAudioEndpoints(eCapture,DEVICE_STATE_ACTIVE,&collection))){
        UINT count=0;collection->GetCount(&count);
        for(UINT i=0;i<count;++i){IMMDevice* device=nullptr;IPropertyStore* store=nullptr;LPWSTR id=nullptr;
            if(SUCCEEDED(collection->Item(i,&device))){
                if(SUCCEEDED(device->GetId(&id))&&SUCCEEDED(device->OpenPropertyStore(STGM_READ,&store))){
                    Device d{id,prop(store,PKEY_Device_FriendlyName),prop(store,PKEY_AudioEndpoint_GUID)};
                    devices.push_back(d);
                    if(!configuredGuid.empty()){if(_wcsicmp(d.guid.c_str(),configuredGuid.c_str())==0)selected=d;}
                }
                if(store)store->Release();if(id)CoTaskMemFree(id);device->Release();
            }
        }collection->Release();
    }enumerator->Release();
    // Prefer the user's tray selection, then any connected input actually attached to our APO.
    for(const auto& d:devices){
        const auto path=L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\Capture\\"+d.guid+L"\\FxProperties";
        for(const auto* slot:{L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},2",L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},5"}){
            wchar_t value[128]{};DWORD bytes=sizeof(value);
            if(RegGetValueW(HKEY_LOCAL_MACHINE,path.c_str(),slot,RRF_RT_REG_SZ|RRF_SUBKEY_WOW6464KEY,nullptr,value,&bytes)==ERROR_SUCCESS&&_wcsicmp(value,micfilter::kClsidText)==0){
                if(selected.id.empty()||_wcsicmp(d.guid.c_str(),previous.c_str())==0)selected=d;break;
            }
        }
    }
    if(configuredGuid.empty()&&devices.size()==1)selected=devices.front();
    endpointTelemetry.close();if(!selected.guid.empty())endpointTelemetry.openEndpoint(selected.guid);
}
bool installed(const Device& device){
    if(device.guid.empty())return false;
    const auto path=L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\Capture\\"+device.guid+L"\\FxProperties";
    return micfilter::inspectEndpointEffects(HKEY_LOCAL_MACHINE,path).installed;
}
bool installed(){return installed(selected);}
bool componentizedEndpoint(){
    if(selected.guid.empty())return false;
    const auto path=L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\Capture\\"+selected.guid+L"\\FxProperties";
    wchar_t value[1024]{};DWORD bytes=sizeof(value);
    return RegGetValueW(HKEY_LOCAL_MACHINE,path.c_str(),L"{9e6136e0-57ab-4949-b57a-3627be142855},100",RRF_RT_REG_SZ|RRF_SUBKEY_WOW6464KEY,nullptr,value,&bytes)==ERROR_SUCCESS&&value[0];
}
std::wstring telemetryText(micfilter::SharedState* p){
    if(!p||!micfilter::read(p->producerPid))return L"Effect activity: not observed.\nEffect format: not checked.\n";
    std::wstring text=micfilter::recentAudio(p)?L"Effect activity: recent.\nActive format: ":L"Effect activity: stopped; historical data.\nLast format: ";
    text+=std::to_wstring(micfilter::read(p->sampleRate))+L" Hz / "+std::to_wstring(micfilter::read(p->channels))+L" channels\nEffect callbacks: "+std::to_wstring(micfilter::read(p->callbacks))+L"\nFiltered frames: "+std::to_wstring(micfilter::read(p->processedFrames))+L"\n";
    return text;
}
HICON createIcon(COLORREF color){
    HDC screen=GetDC(nullptr),dc=CreateCompatibleDC(screen);
    HBITMAP bitmap=CreateCompatibleBitmap(screen,32,32),old=static_cast<HBITMAP>(SelectObject(dc,bitmap));
    RECT area{0,0,32,32};FillRect(dc,&area,static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    HBRUSH brush=CreateSolidBrush(color);HGDIOBJ oldBrush=SelectObject(dc,brush);HPEN pen=CreatePen(PS_SOLID,2,color);HGDIOBJ oldPen=SelectObject(dc,pen);
    RoundRect(dc,11,3,22,22,10,10);SelectObject(dc,GetStockObject(NULL_BRUSH));Arc(dc,7,10,26,27,7,15,26,15);
    MoveToEx(dc,16,25,nullptr);LineTo(dc,16,30);MoveToEx(dc,10,30,nullptr);LineTo(dc,23,30);
    SelectObject(dc,oldPen);SelectObject(dc,oldBrush);DeleteObject(pen);DeleteObject(brush);SelectObject(dc,old);
    BYTE maskBits[128]{};HBITMAP mask=CreateBitmap(32,32,1,1,maskBits);ICONINFO info{TRUE,0,0,mask,bitmap};HICON icon=CreateIconIndirect(&info);
    DeleteObject(mask);DeleteObject(bitmap);DeleteDC(dc);ReleaseDC(nullptr,screen);return icon;
}
void syncBridgeControls(){
    auto* state=mapping.get();
    auto* option=options.get();
    const bool filterOn=!state||micfilter::read(state->enabled)!=0;
    const LONG rawVoice=option?micfilter::read(option->voicePreset):0;
    const LONG rawSilence=state?micfilter::read(state->thresholdPermille):0;
    const LONG rawWet=state?micfilter::read(state->wetPermille):1000;
    const unsigned voice=rawVoice>=0&&rawVoice<4?static_cast<unsigned>(rawVoice):0U;
    const unsigned silence=static_cast<unsigned>(std::clamp<LONG>(rawSilence,0,1000));
    const unsigned wet=static_cast<unsigned>(std::clamp<LONG>(rawWet,0,1000));
    bridge.setProcessingControls(filterOn,voice,silence,wet);
}
void showVirtualCableHelp(){
    MessageBoxW(window,
        L"Virtual Microphone mode sends your cleaned voice into a virtual audio cable, which you select as your microphone in calls or recordings.\n\n"
        L"If you do not have a virtual audio cable installed yet:\n"
        L"1. Install a Windows virtual audio cable driver.\n"
        L"2. Right-click MicFilter -> Virtual microphone -> Virtual output device and pick the virtual cable's playback input.\n"
        L"3. Pick your physical microphone under Microphone input and turn on Use virtual microphone.\n"
        L"4. Inside your call or recording apps, choose the virtual cable's recording microphone.\n\n"
        L"MicFilter never modifies Windows audio registry permissions or installs kernel drivers.",
        L"MicFilter - Virtual microphone",MB_OK|MB_ICONINFORMATION);
}
void update(){
    if(!mapping.get())mapping.open();
    if(!options.get())options.open();
    auto* state=mapping.get();int icon=2;
    syncBridgeControls();
    const auto bridgeState=bridge.status();
    const bool apoInstalled=installed();
    if(activityProcess)status=L"Checking your microphone...";
    else if(installerProcess)status=L"Updating your microphone...";
    else if(bridgeConfig.enabled){
        const bool filterOn=!state||micfilter::read(state->enabled)!=0;
        const std::wstring target=bridgeState.virtualMicAppName.empty()?L"":L" -> "+bridgeState.virtualMicAppName;
        if(!bridgeState.error.empty()){status=L"Virtual mic: "+bridgeState.error;icon=2;}
        else if(!bridgeState.configured){status=L"Virtual mic: pick input and output";icon=2;}
        else if(!filterOn){status=L"Virtual mic: Noise reduction Off";icon=1;}
        else if(bridgeState.waitingForApp){status=L"Virtual mic ready"+target;icon=0;}
        else if(bridgeState.running&&!bridgeState.healthy){status=L"Virtual mic: engine error";icon=2;}
        else if(bridgeState.running){status=L"Virtual mic active"+target;icon=0;}
        else{status=L"Virtual mic: Starting...";icon=2;}
    }
    else if(devices.empty())status=L"Connect your microphone";
    else if(!apoInstalled){status=L"Add a microphone or enable Virtual microphone";icon=1;}
    else if(!state)status=L"Run setup to finish";
    else if(!micfilter::read(state->enabled)){status=L"Noise reduction: Off";icon=1;}
    else if(micfilter::recentAudio(endpointTelemetry.get())){
        if(micfilter::read(endpointTelemetry.get()->formatSupported)&&micfilter::read(endpointTelemetry.get()->processedFrames)>0){status=L"Reducing noise now";icon=0;}
        else status=L"Check microphone activity";
    }else status=L"Turned on - check microphone activity";
    tray.hIcon=icons[icon];auto tip=L"MicFilter - "+status;wcsncpy_s(tray.szTip,tip.c_str(),_TRUNCATE);Shell_NotifyIconW(NIM_MODIFY,&tray);
}
void toggle(){
    // Left-click always toggles noise reduction (bit-exact bypass) without cutting off virtual mic audio.
    if((installed()||bridgeConfig.enabled)&&mapping.get()){
        auto* p=mapping.get();
        InterlockedExchange(&p->enabled,!micfilter::read(p->enabled));
        update();return;
    }
    if(!bridgeConfig.inputId.empty()&&!bridgeConfig.outputId.empty()){
        bridgeConfig.enabled=true;
        if(auto* p=mapping.get())InterlockedExchange(&p->enabled,1);
        micfilter::saveBridgeConfig(bridgeConfig);
        bridge.configure(bridgeConfig);
        update();return;
    }
    MessageBoxW(window,L"Run MicFilter-Setup.exe to attach the Windows audio effect, or right-click this icon -> Virtual microphone to choose a microphone and virtual audio cable.",L"MicFilter",MB_OK|MB_ICONINFORMATION);
}
void installer(bool remove){
    if(installerProcess)return;
    if(selected.guid.empty()){MessageBoxW(window,L"Connect the selected microphone to install or remove its effect.",L"MicFilter",MB_OK);return;}
    const auto dir=executableDirectory();
    const auto logs=logDirectory();
    const int made=logs.empty()?ERROR_PATH_NOT_FOUND:SHCreateDirectoryExW(window,logs.c_str(),nullptr);
    if(made!=ERROR_SUCCESS&&made!=ERROR_ALREADY_EXISTS&&made!=ERROR_FILE_EXISTS){MessageBoxW(window,L"Could not create the folder for the installation report.",L"MicFilter",MB_OK|MB_ICONERROR);return;}
    GUID attempt{};wchar_t attemptText[40]{};if(FAILED(CoCreateGuid(&attempt))||!StringFromGUID2(attempt,attemptText,40))return;
    installerResultPath=logs+L"\\installer-"+attemptText+L".txt";
    installerEndpointGuid=selected.guid;
    lastInstallerLog=logs+L"\\installer-"+attemptText+L".log";
    // GUID comes from PKEY_AudioEndpoint_GUID. It is validated again by the script.
    const auto args=L"-NoProfile -ExecutionPolicy Bypass -File \""+dir+L"\\install.ps1\" -Action "+(remove?L"Remove":L"Install")+L" -EndpointGuid \""+selected.guid+L"\" -SourceDir \""+dir+L"\" -ResultPath \""+installerResultPath+L"\"";
    SHELLEXECUTEINFOW info{};info.cbSize=sizeof(info);info.fMask=SEE_MASK_NOCLOSEPROCESS;info.hwnd=window;info.lpVerb=L"runas";
    wchar_t systemDirectory[32768]{};GetSystemDirectoryW(systemDirectory,32768);
    const auto powershell=std::wstring(systemDirectory)+L"\\WindowsPowerShell\\v1.0\\powershell.exe";
    info.lpFile=powershell.c_str();info.lpParameters=args.c_str();info.nShow=SW_HIDE;
    if(ShellExecuteExW(&info)){installerProcess=info.hProcess;installerRemoving=remove;update();}
    else{const auto error=GetLastError();const auto message=error==ERROR_CANCELLED?L"Installation cancelled at the Windows administrator prompt.":L"Could not start the installer. Windows error: "+std::to_wstring(error);MessageBoxW(window,message.c_str(),L"MicFilter",MB_OK|MB_ICONINFORMATION);}
}
void installerFinished(){
    if(!installerProcess)return;
    DWORD code=1;
    const bool gotExit=GetExitCodeProcess(installerProcess,&code)!=FALSE;
    if(gotExit&&code==STILL_ACTIVE)return;
    if(!gotExit)code=1;
    CloseHandle(installerProcess);installerProcess=nullptr;
    const bool removing=installerRemoving;installerRemoving=false;
    const auto endpointGuid=std::move(installerEndpointGuid);installerEndpointGuid.clear();
    const auto resultPath=std::move(installerResultPath);installerResultPath.clear();
    enumerate();update();
    const bool targetInstalled=installed(Device{L"",L"",endpointGuid});
    const bool success=gotExit&&code==0&&(removing?!targetInstalled:targetInstalled);
    auto message=readResult(resultPath);
    if(!resultPath.empty())DeleteFileW(resultPath.c_str());
    if(message.empty())message=L"The installer exited with code "+std::to_wstring(code)+L" and did not produce a report.\nCheck that all application files are present.\n\nExpected log: "+lastInstallerLog;
    else if(code==0&&!success)message=L"The installer finished, but the microphone change was not confirmed.\n\n"+message;
    MessageBoxW(window,message.c_str(),success?L"MicFilter - operation completed":L"MicFilter - installation failed",MB_OK|(success?MB_ICONINFORMATION:MB_ICONERROR));
}
// Starts the elevated uninstaller (install.ps1 -Action Uninstall). It waits for this process to
// exit before deleting the program folder, and shows its own result message.
bool uninstall(HWND owner){
    if(MessageBoxW(owner,L"Remove MicFilter from this computer?\n\nMicrophones return to their previous configuration. MicFilter files, shortcuts and settings are deleted.",L"Uninstall MicFilter",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES)return false;
    const auto args=L"-NoProfile -ExecutionPolicy Bypass -File \""+executableDirectory()+L"\\install.ps1\" -Action Uninstall -ShowResult -WaitForPid "+std::to_wstring(GetCurrentProcessId());
    wchar_t systemDirectory[32768]{};GetSystemDirectoryW(systemDirectory,32768);
    const auto powershell=std::wstring(systemDirectory)+L"\\WindowsPowerShell\\v1.0\\powershell.exe";
    SHELLEXECUTEINFOW info{};info.cbSize=sizeof(info);info.hwnd=owner;info.lpVerb=L"runas";info.lpFile=powershell.c_str();info.lpParameters=args.c_str();info.nShow=SW_HIDE;
    if(!ShellExecuteExW(&info)){
        const auto error=GetLastError();
        if(error!=ERROR_CANCELLED){const auto message=L"Could not start the uninstaller. Windows error: "+std::to_wstring(error);MessageBoxW(owner,message.c_str(),L"MicFilter",MB_OK|MB_ICONERROR);}
        return false;
    }
    // Per-user data. The elevated script runs as the approving administrator, who may be another account.
    micfilter::deleteBridgeConfig();
    bridgeConfig={};bridgeLoaded=false;
    RegDeleteKeyValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",L"MicFilter");
    RegDeleteKeyValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",L"WavoFilter");
    const auto logs=logDirectory();
    if(!logs.empty()){std::error_code ignored;std::filesystem::remove_all(std::filesystem::path(logs).parent_path(),ignored);}
    return true;
}
void openInstallerLog(){
    const auto log=latestInstallerLog();if(log.empty()){MessageBoxW(window,L"No installation logs are available yet.",L"MicFilter",MB_OK);return;}
    const auto argument=L"\""+log+L"\"";ShellExecuteW(window,L"open",L"notepad.exe",argument.c_str(),nullptr,SW_SHOWNORMAL);
}
void startup(){
    constexpr auto path=L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    DWORD size=0;
    if(RegGetValueW(HKEY_LOCAL_MACHINE,path,L"MicFilter",RRF_RT_REG_SZ|RRF_SUBKEY_WOW6464KEY,nullptr,nullptr,&size)==ERROR_SUCCESS){
        // Machine-wide setup already launches the tray for this account; avoid duplicate starts.
        RegDeleteKeyValueW(HKEY_CURRENT_USER,path,L"MicFilter");return;
    }
    HKEY key=nullptr;if(RegCreateKeyExW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",0,nullptr,0,KEY_SET_VALUE,nullptr,&key,nullptr)!=ERROR_SUCCESS)return;
    wchar_t executable[32768]{};GetModuleFileNameW(nullptr,executable,32768);std::wstring launchPath=executable;
    PWSTR programFiles=nullptr;
    if(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFiles,0,nullptr,&programFiles))){
        const auto installedPath=std::wstring(programFiles)+L"\\MicFilter\\MicFilter.exe";CoTaskMemFree(programFiles);
        if(GetFileAttributesW(installedPath.c_str())!=INVALID_FILE_ATTRIBUTES)launchPath=installedPath;
    }
    std::wstring value=L"\""+launchPath+L"\"";
    RegSetValueExW(key,L"MicFilter",0,REG_SZ,reinterpret_cast<const BYTE*>(value.c_str()),static_cast<DWORD>((value.size()+1)*2));
    RegCloseKey(key);
}
void details(){
    update();std::wstring text=L"Status: "+status+L"\nMicrophone: "+(selected.name.empty()?L"Microphone not detected":selected.name)+L"\nEngine: RNNoise model from Werman v1.21\n";
    text+=telemetryText(endpointTelemetry.get());
    text+=L"\nVoice and enable/disable controls apply to every installed microphone.\nActivity above belongs only to the microphone selected in the menu.\n";
    if(!installed()&&!bridgeConfig.enabled)text+=L"\nThe effect is not installed. Run MicFilter-Setup.exe to select a microphone, or enable Virtual microphone.";
    else if(bridgeConfig.enabled){
        const auto bs=bridge.status();
        text+=L"\nVirtual microphone input: "+(bs.inputName.empty()?L"(none)":bs.inputName)+L"\nVirtual output device: "+(bs.outputName.empty()?L"(none)":bs.outputName);
        if(!bs.virtualMicAppName.empty())text+=L"\nChoose in apps: "+bs.virtualMicAppName;
        text+=L"\n";
    }
    else text+=L"\nOne click: enable/disable. Right-click: options.\nThe filter keeps its setting after reboot and works without this icon.\nExit disables the filter; opening the app does not enable it.\nOpen an app that uses the microphone to check effect activity.";
    const auto log=latestInstallerLog();if(!log.empty())text+=L"\n\nLatest installation log:\n"+log;
    MessageBoxW(window,text.c_str(),L"MicFilter - diagnostics",MB_OK|MB_ICONINFORMATION);
}
void checkMicrophoneActivity(){
    if(activityProcess||installerProcess||selected.guid.empty())return;
    activityDevice=selected;activityTelemetry.close();activityTelemetry.openEndpoint(selected.guid);
    auto* telemetry=activityTelemetry.get();
    activityCallbacks=telemetry?micfilter::read(telemetry->callbacks):0;
    activityFrames=telemetry?micfilter::read(telemetry->processedFrames):0;
    SECURITY_ATTRIBUTES attributes{sizeof(attributes),nullptr,TRUE};HANDLE writePipe=nullptr;
    if(!CreatePipe(&activityPipe,&writePipe,&attributes,0))return;
    SetHandleInformation(activityPipe,HANDLE_FLAG_INHERIT,0);
    const auto executable=executableDirectory()+L"\\MicFilter.exe";
    auto command=L"\""+executable+L"\" --probe-audio --endpoint \""+selected.guid+L"\"";
    STARTUPINFOW startupInfo{};startupInfo.cb=sizeof(startupInfo);startupInfo.dwFlags=STARTF_USESTDHANDLES;
    startupInfo.hStdOutput=writePipe;startupInfo.hStdError=writePipe;startupInfo.hStdInput=GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION child{};
    const bool started=CreateProcessW(executable.c_str(),command.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW,nullptr,nullptr,&startupInfo,&child)!=FALSE;
    CloseHandle(writePipe);
    if(!started){CloseHandle(activityPipe);activityPipe=nullptr;activityTelemetry.close();MessageBoxW(window,L"Could not check this microphone. Run setup again if its application files are missing.",L"MicFilter",MB_OK|MB_ICONINFORMATION);return;}
    activityProcess=child.hProcess;CloseHandle(child.hThread);activityStarted=GetTickCount64();update();
}
void activityFinished(){
    if(!activityProcess)return;
    DWORD code=1;
    const bool gotExit=GetExitCodeProcess(activityProcess,&code)!=FALSE;
    if(gotExit&&code==STILL_ACTIVE){if(GetTickCount64()-activityStarted<15000)return;TerminateProcess(activityProcess,1);return;}
    if(!gotExit)code=1;
    std::string report;char chunk[1024]{};DWORD bytes=0;
    if(gotExit&&activityPipe){while(report.size()<8192&&ReadFile(activityPipe,chunk,sizeof(chunk),&bytes,nullptr)&&bytes)report.append(chunk,bytes);}
    CloseHandle(activityProcess);if(activityPipe)CloseHandle(activityPipe);activityProcess=activityPipe=nullptr;activityStarted=0;
    UINT64 captured=0;const auto marker=report.find("Frames=");if(marker!=std::string::npos){std::istringstream value(report.substr(marker+7));value>>captured;}
    auto* telemetry=activityTelemetry.get();auto* state=mapping.get();
    const bool observed=telemetry&&micfilter::read(telemetry->callbacks)>activityCallbacks;
    const bool filtered=observed&&micfilter::read(telemetry->processedFrames)>activityFrames&&micfilter::read(telemetry->formatSupported);
    std::wstring message=activityDevice.name+L"\n\n";
    if(!state||!micfilter::read(state->enabled))message+=L"Noise reduction is off. Click the MicFilter icon once to turn it on, then check again.";
    else if(code!=0||!captured)message+=L"Windows could not open this microphone. Close other audio apps and check microphone permissions in Windows Settings.";
    else if(filtered)message+=L"Noise reduction is working on this microphone.";
    else if(observed)message+=L"Windows opened MicFilter, but noise reduction did not run. Check that it is turned on, then try again.";
    else{
        const auto fxPath=L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\Capture\\"+activityDevice.guid+L"\\FxProperties";
        const auto fx=micfilter::inspectEndpointEffects(HKEY_LOCAL_MACHINE,fxPath);
        if(fx.effectsDisabled)message+=L"Microphone audio works, but Windows Audio Enhancements are turned off for this microphone.\n\nTurn on Audio Enhancements in this microphone's Windows Sound settings, then check again.";
        else message+=L"Microphone audio works, but MicFilter noise reduction was not detected on this input.\n\nCheck Audio enhancements in this microphone's Windows sound settings. If they are already on, this driver may need Virtual microphone mode (right-click MicFilter -> Virtual microphone).";
    }
    message+=L"\n\nThis check saves no recordings.";
    activityTelemetry.close();update();MessageBoxW(window,message.c_str(),L"MicFilter - Microphone activity",MB_OK|MB_ICONINFORMATION);
}
void menu(){
    update();auto* state=mapping.get();if(!options.get())options.open();auto* option=options.get();
    const bool controlsReady=(installed()||bridgeConfig.enabled)&&state!=nullptr;
    micfilter::TrayMenuSettings settings{status,controlsReady,option!=nullptr,installerProcess||activityProcess,
        option?micfilter::read(option->voicePreset):0,state?micfilter::read(state->thresholdPermille):0,state?micfilter::read(state->wetPermille):1000,{},
        bridgeConfig.enabled,bridgeConfig.onDemand,false,{},{}};
    menuGuids.clear();
    for(const auto& device:devices)if(installed(device)){
        settings.inputs.push_back({device.name,idDevice+static_cast<UINT>(menuGuids.size()),_wcsicmp(device.guid.c_str(),selected.guid.c_str())==0});
        menuGuids.push_back(device.guid);
    }
    menuBridgeOutputs=micfilter::enumerateBridgeOutputs();
    const micfilter::BridgeDevice* chosenOutput=nullptr;
    for(size_t i=0;i<menuBridgeOutputs.size();++i){
        const auto& out=menuBridgeOutputs[i];
        if(out.isVirtual)settings.bridgeHasVirtualOutput=true;
        const bool isSelected=!bridgeConfig.outputId.empty()&&_wcsicmp(out.id.c_str(),bridgeConfig.outputId.c_str())==0;
        if(isSelected)chosenOutput=&out;
        settings.bridgeOutputs.push_back({out.name+(out.isVirtual?L" (virtual)":L""),idBridgeOutput+static_cast<UINT>(i),isSelected});
    }
    menuBridgeInputs=micfilter::enumerateBridgeInputs(chosenOutput);
    for(size_t i=0;i<menuBridgeInputs.size();++i){
        const auto& in=menuBridgeInputs[i];
        const bool isSelected=!bridgeConfig.inputId.empty()&&_wcsicmp(in.id.c_str(),bridgeConfig.inputId.c_str())==0;
        settings.bridgeInputs.push_back({in.name,idBridgeInput+static_cast<UINT>(i),isSelected});
    }
    HMENU m=micfilter::createTrayMenu(settings);
    POINT point{};GetCursorPos(&point);SetForegroundWindow(window);const auto command=TrackPopupMenu(m,TPM_RETURNCMD|TPM_RIGHTBUTTON,point.x,point.y,0,window,nullptr);DestroyMenu(m);
    if(command)PostMessageW(window,WM_COMMAND,command,0);PostMessageW(window,WM_NULL,0,0);Shell_NotifyIconW(NIM_SETFOCUS,&tray);
}
class Notifications final:public IMMNotificationClient {
    volatile LONG refs_=1;
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void** p) override{if(!p)return E_POINTER;*p=nullptr;if(iid!=__uuidof(IUnknown)&&iid!=__uuidof(IMMNotificationClient))return E_NOINTERFACE;*p=this;AddRef();return S_OK;}
    ULONG STDMETHODCALLTYPE AddRef() override{return InterlockedIncrement(&refs_);}
    ULONG STDMETHODCALLTYPE Release() override{auto n=InterlockedDecrement(&refs_);if(!n)delete this;return n;}
    HRESULT changed(UINT message){PostMessageW(window,message,0,0);return S_OK;}
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR,DWORD)override{return changed(refreshMessage);}
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR)override{return changed(refreshMessage);}
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR)override{return changed(refreshMessage);}
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow,ERole,LPCWSTR)override{return changed(uiRefreshMessage);}
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR,const PROPERTYKEY)override{return changed(uiRefreshMessage);}
};
LRESULT CALLBACK procedure(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
    if(msg==taskbarCreated){Shell_NotifyIconW(NIM_ADD,&tray);Shell_NotifyIconW(NIM_SETVERSION,&tray);update();return 0;}
    switch(msg){
    case trayMessage:{const auto event=LOWORD(lp);if(event==NIN_SELECT||event==NIN_KEYSELECT)toggle();else if(event==WM_CONTEXTMENU)menu();return 0;}
    case WM_TIMER:installerFinished();activityFinished();update();return 0;
    case refreshMessage:enumerate();bridge.notifyDevicesChanged();update();return 0;
    case uiRefreshMessage:enumerate();update();return 0;
    case quitForUpdateMessage:preserveBridgeOnExit=true;DestroyWindow(hwnd);return 0;
    case micfilter::kControlMessage:update();return 0;
    case WM_COMMAND:{auto* p=mapping.get();
        if(LOWORD(wp)>=idDevice&&static_cast<size_t>(LOWORD(wp)-idDevice)<menuGuids.size()){
            const auto targetGuid=menuGuids[LOWORD(wp)-idDevice];
            if(!activityProcess){
                for(const auto& device:devices){
                    if(_wcsicmp(device.guid.c_str(),targetGuid.c_str())==0){
                        selected=device;endpointTelemetry.close();endpointTelemetry.openEndpoint(selected.guid);checkMicrophoneActivity();break;
                    }
                }
            }
            update();return 0;
        }
        if(LOWORD(wp)>=idBridgeInput&&static_cast<size_t>(LOWORD(wp)-idBridgeInput)<menuBridgeInputs.size()){
            const auto& chosen=menuBridgeInputs[LOWORD(wp)-idBridgeInput];
            bridgeConfig.inputId=chosen.id;bridgeConfig.inputName=chosen.name;
            micfilter::saveBridgeConfig(bridgeConfig);bridge.configure(bridgeConfig);
            for(const auto& device:devices){
                if(_wcsicmp(device.id.c_str(),chosen.id.c_str())==0&&installed(device)){
                    MessageBoxW(hwnd,L"This microphone already uses the MicFilter Windows audio effect. Using Virtual microphone on the same input processes noise reduction twice. You only need one mode per microphone.",L"MicFilter - Virtual microphone",MB_OK|MB_ICONINFORMATION);
                    break;
                }
            }
            update();return 0;
        }
        if(LOWORD(wp)>=idBridgeOutput&&static_cast<size_t>(LOWORD(wp)-idBridgeOutput)<menuBridgeOutputs.size()){
            const auto& chosen=menuBridgeOutputs[LOWORD(wp)-idBridgeOutput];
            bridgeConfig.outputId=chosen.id;bridgeConfig.outputName=chosen.name;
            micfilter::saveBridgeConfig(bridgeConfig);bridge.configure(bridgeConfig);
            update();return 0;
        }
        switch(LOWORD(wp)){
        case idToggle:toggle();break;case idInfo:details();break;case idInstallerLog:openInstallerLog();break;case idInstall:installer(false);break;case idRemove:installer(true);break;
        case idUninstall:if(!installerProcess&&uninstall(hwnd))DestroyWindow(hwnd);break;
        case idStartup:startup();break;case idReference:if(p)InterlockedExchange(&p->thresholdPermille,850);break;
        case idGentle:if(p)InterlockedExchange(&p->thresholdPermille,600);break;case idNoGate:if(p)InterlockedExchange(&p->thresholdPermille,0);break;
        case idWetFull:if(p)InterlockedExchange(&p->wetPermille,1000);break;case idWetPartial:if(p)InterlockedExchange(&p->wetPermille,850);break;
        case idVoice+0:case idVoice+1:case idVoice+2:case idVoice+3:if(auto* o=options.get())InterlockedExchange(&o->voicePreset,static_cast<LONG>(LOWORD(wp)-idVoice));break;
        case idBridgeToggle:{
            if(!bridgeConfig.enabled&&(bridgeConfig.inputId.empty()||bridgeConfig.outputId.empty())){
                showVirtualCableHelp();break;
            }
            bridgeConfig.enabled=!bridgeConfig.enabled;
            if(bridgeConfig.enabled&&p&&!installed())InterlockedExchange(&p->enabled,1);
            micfilter::saveBridgeConfig(bridgeConfig);bridge.configure(bridgeConfig);
            break;
        }
        case idBridgeOnDemand:
            bridgeConfig.onDemand=!bridgeConfig.onDemand;
            micfilter::saveBridgeConfig(bridgeConfig);bridge.configure(bridgeConfig);
            break;
        case idBridgeHelp:showVirtualCableHelp();break;
        case idAddMicrophones:MessageBoxW(hwnd,L"Run your downloaded MicFilter-Setup.exe again.\n\nType microphone numbers to check or uncheck them, then press Enter to continue. Already installed inputs update safely; your saved controls and other microphones are kept.",L"Add microphones",MB_OK|MB_ICONINFORMATION);break;
        case idExit:DestroyWindow(hwnd);break;}update();return 0;}
    case WM_CLOSE:if(installerProcess||activityProcess)return 0;DestroyWindow(hwnd);return 0;
    case WM_DESTROY:
        if(!preserveBridgeOnExit&&bridgeLoaded&&bridgeConfig.enabled){bridgeConfig.enabled=false;micfilter::saveBridgeConfig(bridgeConfig);}
        bridge.shutdown();
        if(!preserveBridgeOnExit)if(auto* p=mapping.get())InterlockedExchange(&p->enabled,0);
        Shell_NotifyIconW(NIM_DELETE,&tray);PostQuitMessage(0);return 0;
    }return DefWindowProcW(hwnd,msg,wp,lp);
}
bool controllerSelfTest(){
    // Exercise the real window message handler against private controls, never the installed
    // microphone. Older launchers can still send kControlMessage to an existing new tray.
    wchar_t previous[32768]{},temp[32768]{},text[40]{};GUID id{};
    const auto length=GetEnvironmentVariableW(L"ProgramData",previous,32768);
    if(!length||length>=32768||!GetTempPathW(32768,temp)||FAILED(CoCreateGuid(&id))||!StringFromGUID2(id,text,40))return false;
    const auto root=std::wstring(temp)+L"MicFilter-controller-test-"+text,directory=root+L"\\MicFilter",file=directory+L"\\state.bin";
    if(!CreateDirectoryW(root.c_str(),nullptr))return false;
    bool passed=false;
    if(CreateDirectoryW(directory.c_str(),nullptr)){
        micfilter::SharedState state{};state.magic=micfilter::kMagic;state.version=micfilter::kStateVersion;state.enabled=1;
        HANDLE handle=CreateFileW(file.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,0,nullptr);DWORD bytes=0;
        const bool written=handle!=INVALID_HANDLE_VALUE&&WriteFile(handle,&state,sizeof(state),&bytes,nullptr)&&bytes==sizeof(state);
        if(handle!=INVALID_HANDLE_VALUE)CloseHandle(handle);
        if(written&&SetEnvironmentVariableW(L"ProgramData",root.c_str())&&mapping.open()){
            WNDCLASSW cls{};cls.hInstance=GetModuleHandleW(nullptr);cls.lpfnWndProc=procedure;cls.lpszClassName=L"MicFilter.Controller.PrivateTest";RegisterClassW(&cls);
            window=CreateWindowExW(0,cls.lpszClassName,L"Private controller test",0,0,0,0,0,nullptr,nullptr,cls.hInstance,nullptr);
            if(window){
                SendMessageW(window,micfilter::kControlMessage,0,0);passed=micfilter::read(mapping.get()->enabled)==1;
                InterlockedExchange(&mapping.get()->enabled,0);SendMessageW(window,micfilter::kControlMessage,0,0);
                passed=passed&&micfilter::read(mapping.get()->enabled)==0;
                InterlockedExchange(&mapping.get()->enabled,1);DestroyWindow(window);window=nullptr;
                passed=passed&&micfilter::read(mapping.get()->enabled)==0;
            }
            mapping.close();
        }
        SetEnvironmentVariableW(L"ProgramData",previous);DeleteFileW(file.c_str());RemoveDirectoryW(directory.c_str());
    }
    RemoveDirectoryW(root.c_str());return passed;
}
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,LPWSTR,int){
    // Windows PowerShell 5.1 must build its own module path; one inherited from PowerShell 7 breaks cmdlet loading.
    SetEnvironmentVariableW(L"PSModulePath",nullptr);
    CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    int argc=0;auto** argv=CommandLineToArgvW(GetCommandLineW(),&argc);
    if(argc==2&&std::wstring(argv[1])==L"--self-test-menu"){
        const bool passed=micfilter::trayMenuSelfTest()&&controllerSelfTest()&&micfilter::winBridgeSelfTest();printUtf8(passed?L"PASS tray: compact menu, saved on/off state on reopening, exit disables, virtual microphone config; private controls.\n":L"FAIL tray/controller.\n");
        LocalFree(argv);CoUninitialize();return passed?0:1;
    }
    enumerate();
    if(argc>1){std::wstring command=argv[1];mapping.open();int result=0;
        if(argc>2){
            if(argc!=4||std::wstring(argv[2])!=L"--endpoint"){LocalFree(argv);CoUninitialize();return 2;}
            GUID guid{};if(FAILED(CLSIDFromString(argv[3],&guid))){LocalFree(argv);CoUninitialize();return 2;}
            selected={};for(const auto& d:devices)if(_wcsicmp(d.guid.c_str(),argv[3])==0)selected=d;
            endpointTelemetry.close();if(!selected.guid.empty())endpointTelemetry.openEndpoint(selected.guid);
        }
        if(command==L"--devices"||command==L"--status"){
            std::wostringstream output;for(const auto& d:devices)output<<d.name<<L" | "<<d.guid<<L"\n";
            output<<L"Selected microphone detected: "<<(!selected.id.empty())<<L"\nMicFilter APO installed: "<<installed()<<L"\n";
            output<<L"Microsoft Voice Clarity association: "<<componentizedEndpoint()<<L"\n";
            if(auto* p=mapping.get())output<<L"Enabled: "<<micfilter::read(p->enabled)<<L"\n";
            output<<telemetryText(endpointTelemetry.get());
            printUtf8(output.str());
        }else if(command==L"--check-com"){
            checkCom();
        }else if(command==L"--check-audio"||command==L"--probe-audio"){
            if(selected.id.empty()){printUtf8(L"Selected microphone not detected.\n");result=2;}
            else {std::wstring report;result=FAILED(checkAudio(selected.id,report,command==L"--probe-audio"))?1:0;printUtf8(report);}
        }else if(command==L"--quit"){
            if(auto existing=existingTray())PostMessageW(existing,quitForUpdateMessage,0,0);
        }else if(command==L"--uninstall"){
            // Used by Settings > Apps. A running tray handles it so it can close itself first.
            if(auto existing=existingTray())PostMessageW(existing,WM_COMMAND,idUninstall,0);
            else result=uninstall(nullptr)?0:1;
        }else if(command==L"--install"){
            if(auto existing=existingTray())PostMessageW(existing,WM_COMMAND,idInstall,0);
            else result=2;
        }else if(command==L"--enable"||command==L"--disable"||command==L"--toggle"){
            auto* p=mapping.get();if(!p||!installed())result=2;
            else InterlockedExchange(&p->enabled,command==L"--enable"?1:command==L"--disable"?0:!micfilter::read(p->enabled));
        }else result=2;
        LocalFree(argv);CoUninitialize();return result;
    }LocalFree(argv);
    startup();
    HANDLE singleton=CreateMutexW(nullptr,FALSE,L"Local\\MicFilter.Tray.v1");
    if(!singleton){CoUninitialize();return 1;}
    if(GetLastError()==ERROR_ALREADY_EXISTS){CloseHandle(singleton);CoUninitialize();return 0;}
    icons[0]=createIcon(RGB(75,210,125));icons[1]=createIcon(RGB(160,165,175));icons[2]=createIcon(RGB(240,180,65));
    WNDCLASSW cls{};cls.hInstance=instance;cls.lpfnWndProc=procedure;cls.lpszClassName=micfilter::kWindowClass;RegisterClassW(&cls);
    window=CreateWindowExW(0,micfilter::kWindowClass,L"MicFilter",0,0,0,0,0,nullptr,nullptr,instance,nullptr);
    if(!window){for(auto& icon:icons){if(icon){DestroyIcon(icon);icon=nullptr;}}CloseHandle(singleton);CoUninitialize();return 1;}
    bridgeConfig=micfilter::loadBridgeConfig();bridgeLoaded=true;
    if(bridgeConfig.enabled)bridge.configure(bridgeConfig);
    taskbarCreated=RegisterWindowMessageW(L"TaskbarCreated");tray.cbSize=sizeof(tray);tray.hWnd=window;tray.uID=1;tray.uFlags=NIF_ICON|NIF_MESSAGE|NIF_TIP|NIF_SHOWTIP;
    tray.uCallbackMessage=trayMessage;tray.hIcon=icons[2];tray.uVersion=NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_ADD,&tray);Shell_NotifyIconW(NIM_SETVERSION,&tray);SetTimer(window,1,1000,nullptr);update();
    IMMDeviceEnumerator* notifier=nullptr;auto* callback=new Notifications;
    if(SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,__uuidof(IMMDeviceEnumerator),reinterpret_cast<void**>(&notifier))))notifier->RegisterEndpointNotificationCallback(callback);
    MSG message{};while(GetMessageW(&message,nullptr,0,0)>0){TranslateMessage(&message);DispatchMessageW(&message);}
    if(notifier){notifier->UnregisterEndpointNotificationCallback(callback);notifier->Release();}callback->Release();
    for(auto& icon:icons){if(icon){DestroyIcon(icon);icon=nullptr;}}CloseHandle(singleton);CoUninitialize();return 0;
}
