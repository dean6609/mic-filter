#include <windows.h>
#include <initguid.h>
#include <sddl.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <shellapi.h>
#include <mmdeviceapi.h>
#include <devicetopology.h>
#include <functiondiscoverykeys_devpkey.h>
#include <propvarutil.h>
#include <fcntl.h>
#include <io.h>
#include <iostream>
#include <string>
#include <vector>
#include <filesystem>
#include <stdexcept>
#include <algorithm>
#include "audio_check.h"
#include "endpoint_effects.h"
#include "shared.h"
#include "setup_selection.h"

namespace {
constexpr wchar_t kVersion[]=L"0.7.2";
constexpr WORD kGreen=FOREGROUND_GREEN|FOREGROUND_INTENSITY;
constexpr WORD kYellow=FOREGROUND_RED|FOREGROUND_GREEN|FOREGROUND_INTENSITY;
constexpr WORD kRed=FOREGROUND_RED|FOREGROUND_INTENSITY,kGray=FOREGROUND_INTENSITY,kWhite=FOREGROUND_RED|FOREGROUND_GREEN|FOREGROUND_BLUE|FOREGROUND_INTENSITY;
// Everything shown is also appended to %TEMP%\MicFilter-Setup.log, so a message that scrolled
// away or a window that closed can still be read.
void logLine(const std::wstring& text){
    wchar_t temp[MAX_PATH+1]{};if(!GetTempPathW(MAX_PATH+1,temp))return;
    SYSTEMTIME now{};GetLocalTime(&now);wchar_t stamp[64]{};
    swprintf(stamp,64,L"%04u-%02u-%02u %02u:%02u:%02u [%lu] ",now.wYear,now.wMonth,now.wDay,now.wHour,now.wMinute,now.wSecond,GetCurrentProcessId());
    const std::wstring line=stamp+text+L"\r\n";
    const int bytes=WideCharToMultiByte(CP_UTF8,0,line.data(),static_cast<int>(line.size()),nullptr,0,nullptr,nullptr);std::string utf8(bytes,'\0');
    WideCharToMultiByte(CP_UTF8,0,line.data(),static_cast<int>(line.size()),utf8.data(),bytes,nullptr,nullptr);
    HANDLE file=CreateFileW((std::wstring(temp)+L"MicFilter-Setup.log").c_str(),FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE)return;DWORD written=0;WriteFile(file,utf8.data(),static_cast<DWORD>(utf8.size()),&written,nullptr);CloseHandle(file);
}
// Console output is for people: short colored lines. setup-install.ps1 uses the same layout.
void colored(WORD color,const std::wstring& text){
    HANDLE out=GetStdHandle(STD_OUTPUT_HANDLE);CONSOLE_SCREEN_BUFFER_INFO info{};const bool console=GetConsoleScreenBufferInfo(out,&info)!=0;
    std::wcout<<std::flush;if(console)SetConsoleTextAttribute(out,color);std::wcout<<text<<std::flush;if(console)SetConsoleTextAttribute(out,info.wAttributes);
}
void step(const wchar_t* mark,WORD color,const std::wstring& text){colored(color,mark);std::wcout<<text<<L"\n"<<std::flush;logLine(mark+text);}
void ok(const std::wstring& text){step(L"  OK  ",kGreen,text);}
void failed(const std::wstring& text){step(L"  X   ",kRed,text);}
void detail(const std::wstring& text){colored(kGray,text);logLine(text);}
// Framed title, the same look as the Linux/macOS terminal app.
void banner(const std::wstring& title,const std::wstring& tagline){
    constexpr WORD kTeal=FOREGROUND_GREEN|FOREGROUND_BLUE|FOREGROUND_INTENSITY;
    const size_t width=std::max(title.size(),tagline.size())+4;const std::wstring edge(width,L'─');
    colored(kTeal,L"\n  ┌"+edge+L"┐\n  │  ");colored(kWhite,title+std::wstring(width-2-title.size(),L' '));
    colored(kTeal,L"│\n  │  ");colored(kGray,tagline+std::wstring(width-2-tagline.size(),L' '));
    colored(kTeal,L"│\n  └"+edge+L"┘\n\n");logLine(title);
}
struct Payload {WORD id;const wchar_t* name;};
constexpr Payload payloads[]={{101,L"MicFilter.exe"},{102,L"MicFilterAPO.dll"},{103,L"install.ps1"},{104,L"installer-registry.ps1"},{105,L"LICENSE"},{106,L"RNNOISE-LICENSE.txt"},{107,L"SPEEX-LICENSE.txt"},{108,L"setup-install.ps1"},{109,L"GETTING_STARTED.txt"},{110,L"MINIAUDIO-LICENSE.txt"}};
struct Device {std::wstring id,name,guid,status,enumerator,driverInf,driverProvider;bool available=true,installed=false,effectsDisabled=false;micfilter::UnavailReason reason=micfilter::UnavailReason::None;micfilter::EndpointEffectsReport effects;};
constexpr PROPERTYKEY kPkeyEnumeratorName={{0xA45C254E,0xDF1C,0x4EFD,{0x80,0x20,0x67,0xD1,0x46,0xA8,0x50,0xE0}},24};
constexpr PROPERTYKEY kPkeyDriverInfPath={{0xA8B865DD,0x2E3D,0x4094,{0xAD,0x97,0xE5,0x93,0xA7,0x0C,0x75,0xD6}},5};
constexpr PROPERTYKEY kPkeyDriverProvider={{0xA8B865DD,0x2E3D,0x4094,{0xAD,0x97,0xE5,0x93,0xA7,0x0C,0x75,0xD6}},9};
constexpr IID kIidIDeviceTopology={0x2A07407E,0x6497,0x4A18,{0x97,0x87,0x32,0xF7,0x9B,0xD0,0xD9,0x8F}};
void availability(Device& device){
    const auto path=L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\Capture\\"+device.guid+L"\\FxProperties";
    device.effects=micfilter::inspectEndpointEffects(HKEY_LOCAL_MACHINE,path);
    device.available=device.effects.available;
    device.installed=device.effects.installed;
    device.effectsDisabled=device.effects.effectsDisabled;
    device.reason=device.effects.reason;
    device.status=device.effects.status;
}
std::wstring readCurrentVersionString(const wchar_t* name){
    wchar_t value[256]{};DWORD bytes=sizeof(value);
    return RegGetValueW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",name,RRF_RT_REG_SZ|RRF_SUBKEY_WOW6464KEY,nullptr,value,&bytes)==ERROR_SUCCESS?value:L"";
}
std::wstring windowsVersionSummary(){
    auto product=readCurrentVersionString(L"ProductName");
    auto display=readCurrentVersionString(L"DisplayVersion");
    if(display.empty())display=readCurrentVersionString(L"ReleaseId");
    const auto build=readCurrentVersionString(L"CurrentBuild");
    if(!build.empty()&&_wtoi(build.c_str())>=22000){
        const auto pos=product.find(L"Windows 10");
        if(pos!=std::wstring::npos)product.replace(pos,10,L"Windows 11");
    }
    DWORD ubr=0,ubrBytes=sizeof(ubr);
    const bool hasUbr=RegGetValueW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",L"UBR",RRF_RT_REG_DWORD|RRF_SUBKEY_WOW6464KEY,nullptr,&ubr,&ubrBytes)==ERROR_SUCCESS;
    std::wstring summary=product.empty()?L"Windows":product;
    if(!display.empty())summary+=L" "+display;
    if(!build.empty()){summary+=L" (Build "+build;if(hasUbr)summary+=L"."+std::to_wstring(ubr);summary+=L")";}
    return summary;
}
std::wstring writeDiagnoseFile(const std::wstring& report){
    wchar_t temp[MAX_PATH+1]{};if(!GetTempPathW(MAX_PATH+1,temp))return L"";
    const auto path=std::wstring(temp)+L"MicFilter-Diagnose.txt";
    const int bytes=WideCharToMultiByte(CP_UTF8,0,report.data(),static_cast<int>(report.size()),nullptr,0,nullptr,nullptr);
    std::string utf8(bytes>0?static_cast<size_t>(bytes):0,'\0');
    if(bytes>0)WideCharToMultiByte(CP_UTF8,0,report.data(),static_cast<int>(report.size()),utf8.data(),bytes,nullptr,nullptr);
    HANDLE file=CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE)return L"";
    DWORD written=0;const bool okWrite=WriteFile(file,utf8.data(),static_cast<DWORD>(utf8.size()),&written,nullptr)!=0&&written==utf8.size();
    CloseHandle(file);return okWrite?path:L"";
}
std::wstring property(IPropertyStore* store,const PROPERTYKEY& key){PROPVARIANT p;PropVariantInit(&p);std::wstring text;if(SUCCEEDED(store->GetValue(key,&p))&&p.vt==VT_LPWSTR&&p.pwszVal)text=p.pwszVal;PropVariantClear(&p);return text;}
std::vector<Device> microphones(){
    std::vector<Device> devices;IMMDeviceEnumerator* enumerator=nullptr;IMMDeviceCollection* collection=nullptr;
    if(FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,__uuidof(IMMDeviceEnumerator),reinterpret_cast<void**>(&enumerator))))throw std::runtime_error("Could not enumerate Windows microphones.");
    if(SUCCEEDED(enumerator->EnumAudioEndpoints(eCapture,DEVICE_STATE_ACTIVE,&collection))){
        UINT count=0;collection->GetCount(&count);
        for(UINT i=0;i<count;++i){IMMDevice* device=nullptr;IPropertyStore* store=nullptr;LPWSTR id=nullptr;
            if(SUCCEEDED(collection->Item(i,&device))){
                if(SUCCEEDED(device->GetId(&id))&&SUCCEEDED(device->OpenPropertyStore(STGM_READ,&store))){
                    const auto rawGuid=property(store,PKEY_AudioEndpoint_GUID);
                    constexpr GUID kEmptyGuid{};
                    GUID parsed{};wchar_t normalized[40]{};
                    if(!rawGuid.empty()&&SUCCEEDED(CLSIDFromString(rawGuid.c_str(),&parsed))&&parsed!=kEmptyGuid&&StringFromGUID2(parsed,normalized,40)){
                        Device d;d.id=id;d.name=property(store,PKEY_Device_FriendlyName);d.guid=normalized;
                        d.enumerator=property(store,kPkeyEnumeratorName);
                        d.driverInf=property(store,kPkeyDriverInfPath);
                        d.driverProvider=property(store,kPkeyDriverProvider);
                        // Resolve underlying audio adapter via IDeviceTopology so enumerator/INF reflect the real driver instead of SWD.
                        IDeviceTopology* topology=nullptr;
                        if(SUCCEEDED(device->Activate(kIidIDeviceTopology,CLSCTX_ALL,nullptr,reinterpret_cast<void**>(&topology)))&&topology){
                            IConnector* connector=nullptr;
                            if(SUCCEEDED(topology->GetConnector(0,&connector))&&connector){
                                LPWSTR adapterId=nullptr;
                                if(SUCCEEDED(connector->GetDeviceIdConnectedTo(&adapterId))&&adapterId){
                                    IMMDevice* adapter=nullptr;
                                    if(SUCCEEDED(enumerator->GetDevice(adapterId,&adapter))&&adapter){
                                        IPropertyStore* adapterStore=nullptr;
                                        if(SUCCEEDED(adapter->OpenPropertyStore(STGM_READ,&adapterStore))&&adapterStore){
                                            const auto aEnum=property(adapterStore,kPkeyEnumeratorName);
                                            const auto aInf=property(adapterStore,kPkeyDriverInfPath);
                                            const auto aProv=property(adapterStore,kPkeyDriverProvider);
                                            if(!aEnum.empty())d.enumerator=aEnum;
                                            if(!aInf.empty())d.driverInf=aInf;
                                            if(!aProv.empty())d.driverProvider=aProv;
                                            adapterStore->Release();
                                        }
                                        adapter->Release();
                                    }
                                    CoTaskMemFree(adapterId);
                                }
                                connector->Release();
                            }
                            topology->Release();
                        }
                        devices.push_back(std::move(d));
                    }
                }
                if(store)store->Release();if(id)CoTaskMemFree(id);device->Release();
            }
        }collection->Release();
    }enumerator->Release();return devices;
}
bool admin(){SID_IDENTIFIER_AUTHORITY authority=SECURITY_NT_AUTHORITY;PSID sid=nullptr;BOOL member=FALSE;if(AllocateAndInitializeSid(&authority,2,SECURITY_BUILTIN_DOMAIN_RID,DOMAIN_ALIAS_RID_ADMINS,0,0,0,0,0,0,&sid)){CheckTokenMembership(nullptr,sid,&member);FreeSid(sid);}return member!=FALSE;}
std::wstring unique(){GUID id{};wchar_t text[40]{};if(FAILED(CoCreateGuid(&id))||!StringFromGUID2(id,text,40))throw std::runtime_error("Could not create a unique staging folder.");return text;}
void extract(const std::wstring& directory){
    for(const auto& entry:payloads){auto resource=FindResourceW(nullptr,MAKEINTRESOURCEW(entry.id),RT_RCDATA);auto loaded=resource?LoadResource(nullptr,resource):nullptr;const auto size=resource?SizeofResource(nullptr,resource):0;const auto* data=loaded?LockResource(loaded):nullptr;
        if(!data||!size)throw std::runtime_error("The installer is missing embedded components.");
        HANDLE file=CreateFileW((directory+L"\\"+entry.name).c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);if(file==INVALID_HANDLE_VALUE)throw std::runtime_error("Could not extract a component.");DWORD written=0;const bool ok=WriteFile(file,data,size,&written,nullptr)!=0;CloseHandle(file);if(!ok||written!=size)throw std::runtime_error("Component extraction was incomplete.");
    }
}
int elevate(const std::wstring& arguments){
    wchar_t path[32768]{};GetModuleFileNameW(nullptr,path,32768);SHELLEXECUTEINFOW launch{};launch.cbSize=sizeof(launch);launch.fMask=SEE_MASK_NOCLOSEPROCESS;launch.lpVerb=L"runas";launch.lpFile=path;launch.lpParameters=arguments.c_str();launch.nShow=SW_SHOWNORMAL;
    std::wcout<<L"  Windows will ask for administrator permission.\n"<<std::flush;
    if(!ShellExecuteExW(&launch)){
        const auto error=GetLastError();
        failed(error==ERROR_CANCELLED?L"Setup needs administrator permission to install. Nothing was changed.":L"Setup could not start (Windows error "+std::to_wstring(error)+L"). Nothing was changed.");
        return -1;
    }
    // Hide the console only when setup owns it (double-click), never a terminal the user launched it from.
    DWORD processes[4]{};const auto console=GetConsoleWindow();if(console&&GetConsoleProcessList(processes,4)<=1)ShowWindow(console,SW_HIDE);
    WaitForSingleObject(launch.hProcess,INFINITE);DWORD code=1;GetExitCodeProcess(launch.hProcess,&code);CloseHandle(launch.hProcess);
    logLine(L"Administrator setup exited with code "+std::to_wstring(code));
    return static_cast<int>(code);
}
// Administrator-only folder under Program Files for the extracted scripts.
std::wstring createStaging(){
    PWSTR programFiles=nullptr;if(FAILED(SHGetKnownFolderPath(FOLDERID_ProgramFiles,0,nullptr,&programFiles)))throw std::runtime_error("Program Files is unavailable.");const auto staging=std::wstring(programFiles)+L"\\MicFilter-Setup-"+unique();CoTaskMemFree(programFiles);
    PSECURITY_DESCRIPTOR descriptor=nullptr;if(!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)",SDDL_REVISION_1,&descriptor,nullptr))throw std::runtime_error("Could not secure the staging folder.");SECURITY_ATTRIBUTES attributes{sizeof(attributes),descriptor,FALSE};const auto created=CreateDirectoryW(staging.c_str(),&attributes);LocalFree(descriptor);if(!created)throw std::runtime_error("Could not create the staging folder.");
    return staging;
}
// Runs "<staging>\<scriptAndArguments>" in this console and returns its exit code.
int runScript(const std::wstring& staging,const std::wstring& scriptAndArguments){
    wchar_t system[32768]{};GetSystemDirectoryW(system,32768);const auto powershell=std::wstring(system)+L"\\WindowsPowerShell\\v1.0\\powershell.exe";
    auto command=L"\""+powershell+L"\" -NoProfile -ExecutionPolicy Bypass -File \""+staging+L"\\"+scriptAndArguments;
    STARTUPINFOW startup{};startup.cb=sizeof(startup);PROCESS_INFORMATION process{};
    if(!CreateProcessW(powershell.c_str(),command.data(),nullptr,nullptr,TRUE,0,nullptr,staging.c_str(),&startup,&process))throw std::runtime_error("Could not start the installation script.");
    WaitForSingleObject(process.hProcess,INFINITE);
    DWORD code=1;GetExitCodeProcess(process.hProcess,&code);CloseHandle(process.hThread);CloseHandle(process.hProcess);return static_cast<int>(code);
}
void pause(){detail(L"\n  Press Enter to close.\n");std::wstring ignored;std::getline(std::wcin,ignored);}
void verifyIcons(const std::wstring& path){
    const auto module=LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_AS_DATAFILE|LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if(!module)throw std::runtime_error("Could not read icon resources.");
    bool valid=true;
    for(int size:{16,24,32,48,64,128,256}){
        auto icon=static_cast<HICON>(LoadImageW(module,MAKEINTRESOURCEW(1),IMAGE_ICON,size,size,0));
        if(!icon)valid=false;else DestroyIcon(icon);
    }
    FreeLibrary(module);if(!valid)throw std::runtime_error("An embedded icon size could not be loaded by Windows.");
}
}
namespace {
std::vector<size_t> chooseMicrophones(const std::vector<Device>& devices,bool& chooseVirtualMic){
    chooseVirtualMic=false;
    if(devices.size()==1&&devices.front().available){
        ok(L"Only one microphone found - selected automatically: "+devices.front().name);
        if(devices.front().effectsDisabled)colored(kYellow,L"        Audio enhancements are turned off in Windows Sound settings for this input.\n");
        return {0};
    }
    std::vector<bool> available,checked;
    const auto ready=std::count_if(devices.begin(),devices.end(),[](const auto& device){return device.available;});
    for(const auto& device:devices){available.push_back(device.available);checked.push_back(device.available&&(device.installed||ready==1));}
    micfilter::SetupSelection selection(available,checked);
    for(;;){
        colored(kWhite,L"  Choose your microphones\n\n");
        for(size_t i=0;i<devices.size();++i){
            const auto& device=devices[i];
            colored(!device.available?kGray:selection.checked(i)?kGreen:kWhite,
                std::wstring(L"    ")+(!device.available?L"[-] ":selection.checked(i)?L"[x] ":L"[ ] ")+std::to_wstring(i+1)+L". "+device.name+L"\n");
            if(!device.available)colored(kYellow,L"        "+device.status+(device.reason==micfilter::UnavailReason::Conflict?L". Its effects will be kept.\n":L".\n"));
            else if(device.installed)detail(L"        Already installed - safe to update.\n");
            if(device.available&&device.effectsDisabled)colored(kYellow,L"        Audio enhancements are turned off in Windows Sound settings.\n");
        }
        if(!ready){
            const bool anyConflict=std::any_of(devices.begin(),devices.end(),[](const auto& d){return !d.available&&d.reason==micfilter::UnavailReason::Conflict;});
            const bool anyMissing=std::any_of(devices.begin(),devices.end(),[](const auto& d){return !d.available&&d.reason==micfilter::UnavailReason::MissingEffects;});
            if(anyMissing){
                colored(kYellow,L"\n  Windows only creates an audio effects store (FxProperties) when a microphone's\n"
                    L"  driver registers capture effects. Reconnecting or restarting Windows will not\n"
                    L"  create it for this driver.\n");
            }
            if(anyConflict||anyMissing){
                detail(L"\n  You can still use MicFilter in Virtual Microphone mode (works with any\n"
                    L"  microphone and a Windows virtual audio cable driver, without changing\n"
                    L"  Windows audio registry keys).\n");
                std::wcout<<L"\n  Install in Virtual Microphone mode instead? (Y/N): "<<std::flush;
                std::wstring answer;
                if(std::getline(std::wcin,answer)){
                    const auto first=answer.find_first_not_of(L" \t\r\n");
                    if(first!=std::wstring::npos&&(answer[first]==L'y'||answer[first]==L'Y')){
                        chooseVirtualMic=true;
                        return {};
                    }
                }
            }
            if(anyMissing&&anyConflict)throw std::runtime_error("None of these microphones can use Windows audio effects (missing driver effects store or existing audio effects). Run MicFilter-Setup.exe --virtual-mic to use Virtual Microphone mode, or --diagnose for details.");
            if(anyConflict)throw std::runtime_error("These microphones use other audio effects. Connect another microphone, remove the other app's effect, or run MicFilter-Setup.exe --virtual-mic for Virtual Microphone mode.");
            if(anyMissing)throw std::runtime_error("Windows has not created an effects store (FxProperties) for your microphone because its driver does not register capture audio effects. Run MicFilter-Setup.exe --virtual-mic for Virtual Microphone mode, or --diagnose for details.");
            throw std::runtime_error("Windows could not check microphone effect settings. Restart Windows and try again.");
        }
        const bool anyUnavailable=static_cast<size_t>(ready)<devices.size();
        detail(anyUnavailable
            ?L"\n  Type numbers to check or uncheck (example: 1,2).\n  A selects all available inputs. V installs Virtual Microphone mode instead.\n  Enter continues with [x]. 0 cancels.\n"
            :L"\n  Type numbers to check or uncheck (example: 1,2).\n  A selects all available inputs. Enter continues with [x]. 0 cancels.\n");
        std::wcout<<L"\n  Your choice: "<<std::flush;
        std::wstring answer;if(!std::getline(std::wcin,answer))throw std::runtime_error("Cancelled. Nothing was changed.");
        if(anyUnavailable){
            const auto first=answer.find_first_not_of(L" \t\r\n");
            const auto last=answer.find_last_not_of(L" \t\r\n");
            if(first!=std::wstring::npos&&first==last&&(answer[first]==L'v'||answer[first]==L'V')){
                chooseVirtualMic=true;
                return {};
            }
        }
        switch(selection.apply(answer)){
        case micfilter::SelectionResult::Continue:return selection.selected();
        case micfilter::SelectionResult::Cancel:throw std::runtime_error("Cancelled. Nothing was changed.");
        case micfilter::SelectionResult::Empty:colored(kYellow,L"  Check at least one microphone before continuing.\n");break;
        case micfilter::SelectionResult::Unavailable:{
            const bool anyMissing=std::any_of(devices.begin(),devices.end(),[](const auto& d){return !d.available&&d.reason==micfilter::UnavailReason::MissingEffects;});
            const bool anyConflict=std::any_of(devices.begin(),devices.end(),[](const auto& d){return !d.available&&d.reason==micfilter::UnavailReason::Conflict;});
            if(anyMissing&&!anyConflict)colored(kYellow,L"  That input's driver does not support Windows audio effects. Choose an available microphone, or run --virtual-mic.\n");
            else if(anyConflict&&!anyMissing)colored(kYellow,L"  That input has another audio effect. Choose an available microphone, or run --virtual-mic.\n");
            else colored(kYellow,L"  That input cannot use Windows audio effects. Choose an available microphone, or run --virtual-mic.\n");
            break;
        }
        case micfilter::SelectionResult::Invalid:colored(kYellow,L"  Use the shown numbers, A, Enter or 0. Your checks were kept.\n");break;
        case micfilter::SelectionResult::Changed:break;
        }
        std::wcout<<L"\n";
    }
}
}
int wmain(int argc,wchar_t** argv){
    SetEnvironmentVariableW(L"PSModulePath",nullptr);
    SetUnhandledExceptionFilter([](EXCEPTION_POINTERS* e)->LONG{
        wchar_t code[16]{};swprintf(code,16,L"0x%08lX",e&&e->ExceptionRecord?e->ExceptionRecord->ExceptionCode:0UL);
        logLine(std::wstring(L"Setup closed unexpectedly, exception ")+code);return EXCEPTION_CONTINUE_SEARCH;});
    logLine(std::wstring(L"Started: ")+GetCommandLineW()+(admin()?L" (administrator)":L""));
    _setmode(_fileno(stdout),_O_U16TEXT);_setmode(_fileno(stderr),_O_U16TEXT);SetConsoleTitleW(L"MicFilter - installation");
    bool noPause=false,selfTest=false,testConsole=false,testSingle=false,testBlocked=false,testMissing=false,list=false,checkInputs=false,diagnose=false,virtualMic=false,uninstall=false;std::vector<std::wstring> requested;int preset=-1;
    for(int i=1;i<argc;++i){
        const std::wstring arg=argv[i];
        if(arg==L"--no-pause")noPause=true;else if(arg==L"--self-test")selfTest=true;else if(arg==L"--list-devices")list=true;else if(arg==L"--uninstall")uninstall=true;
        else if(arg==L"--diagnose")diagnose=true;
        else if(arg==L"--virtual-mic")virtualMic=true;
        else if(arg==L"--check-inputs")list=checkInputs=true;
        else if(arg==L"--test-console")selfTest=testConsole=true;
        else if(arg==L"--test-console-single")selfTest=testConsole=testSingle=true;
        else if(arg==L"--test-console-blocked")selfTest=testConsole=testSingle=testBlocked=true;
        else if(arg==L"--test-console-missing")selfTest=testConsole=testSingle=testMissing=true;
        else if(arg==L"--preset"&&i+1<argc){const std::wstring value=argv[++i];if(value.size()!=1||value[0]<L'0'||value[0]>L'3'){std::wcerr<<L"Invalid voice choice.\n";return 2;}preset=value[0]-L'0';}
        else if(arg==L"--endpoint"&&i+1<argc){GUID guid{};if(FAILED(CLSIDFromString(argv[++i],&guid))){std::wcerr<<L"Invalid microphone identifier.\n";return 2;}wchar_t text[40]{};StringFromGUID2(guid,text,40);if(std::find(requested.begin(),requested.end(),text)==requested.end())requested.push_back(text);}
        else{std::wcerr<<L"Unknown option.\n";return 2;}
    }
    SYSTEM_INFO systemInfo{};GetNativeSystemInfo(&systemInfo);
    if(!selfTest&&systemInfo.wProcessorArchitecture!=PROCESSOR_ARCHITECTURE_AMD64){std::wcerr<<L"This installer requires Windows on an x64 processor (Intel/AMD).\n";if(!noPause&&!list&&!diagnose)pause();return 2;}
    if(!selfTest&&!list&&!diagnose&&!admin()){
        std::wstring args=uninstall?L"--uninstall ":virtualMic?L"--virtual-mic ":L"";for(const auto& guid:requested)args+=L"--endpoint "+guid+L" ";if(preset>=0)args+=L"--preset "+std::to_wstring(preset)+L" ";if(noPause)args+=L"--no-pause";
        const int code=elevate(args);if(code==-1&&!noPause)pause();return code==-1?1:code;
    }
    CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);int result=1;std::wstring staging;bool ownsStaging=false;
    HANDLE installationMutex=nullptr;
    try{
        if(selfTest){
            if(!micfilter::selectionSelfTest())throw std::runtime_error("Microphone checklist parsing failed.");
            HICON appIcon=nullptr;wchar_t executable[32768]{};GetModuleFileNameW(nullptr,executable,32768);
            if(ExtractIconExW(executable,0,&appIcon,nullptr,1)!=1||!appIcon)throw std::runtime_error("The installer icon is missing.");DestroyIcon(appIcon);
            verifyIcons(executable);
            wchar_t temp[32768]{};if(!GetTempPathW(32768,temp))throw std::runtime_error("No temporary folder is available.");
            staging=std::wstring(temp)+L"MicFilter-package-test-"+unique();if(!CreateDirectoryW(staging.c_str(),nullptr))throw std::runtime_error("Could not create the test directory.");ownsStaging=true;extract(staging);
            for(const auto& entry:payloads){const auto path=staging+L"\\"+entry.name;if(std::filesystem::file_size(path)==0)throw std::runtime_error("Empty resource.");if(entry.id<=102){HANDLE file=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);char magic[2]{};DWORD bytes=0;const auto ok=ReadFile(file,magic,2,&bytes,nullptr);CloseHandle(file);if(!ok||bytes!=2||magic[0]!='M'||magic[1]!='Z')throw std::runtime_error("Invalid embedded binary.");}}
            HICON applicationIcon=nullptr;
            if(ExtractIconExW((staging+L"\\MicFilter.exe").c_str(),0,&applicationIcon,nullptr,1)!=1||!applicationIcon)throw std::runtime_error("The application icon is missing.");DestroyIcon(applicationIcon);
            verifyIcons(staging+L"\\MicFilter.exe");
            const auto sampleDiag=micfilter::formatDiagnoseReport(kVersion,L"Windows 10 Test (Build 19045)",{{L"USB Microphone",L"USB",L"wdma_usb.inf",L"Microsoft",{false,false,false,false,false,micfilter::UnavailReason::MissingEffects,L"Driver does not support Windows audio effects",{}}}});
            if(sampleDiag.find(L"FxProperties:    Missing")==std::wstring::npos||sampleDiag.find(L"{")!=std::wstring::npos)throw std::runtime_error("Diagnostic report formatting or privacy check failed.");
            std::wcout<<L"PASS package: 10 resources, EXE/DLL/icons, persistent multi-input checklist, privacy-safe diagnostics; no microphone changes.\n";result=0;
            if(testConsole){
                std::vector<Device> fixture{{L"",L"Desktop microphone",L"",L"Ready to install",L"",L"",L"",true,false,false,micfilter::UnavailReason::None,{}},{L"",L"Headset microphone",L"",L"Ready to install",L"",L"",L"",true,false,false,micfilter::UnavailReason::None,{}},{L"",L"Other microphone",L"",L"Uses another audio effect",L"",L"",L"",false,false,false,micfilter::UnavailReason::Conflict,{}}};
                if(testSingle)fixture.resize(1);
                if(testBlocked){fixture.front().available=false;fixture.front().reason=micfilter::UnavailReason::Conflict;fixture.front().status=L"Uses another audio effect";}
                if(testMissing){fixture.front().available=false;fixture.front().reason=micfilter::UnavailReason::MissingEffects;fixture.front().status=L"Driver does not support Windows audio effects";}
                bool chooseVirtual=false;
                const auto choices=chooseMicrophones(fixture,chooseVirtual);
                if(chooseVirtual){std::wcout<<L"TEST console mode=virtual-mic\n";}
                else{
                    std::wcout<<L"TEST console selection=";
                    for(size_t i=0;i<choices.size();++i){if(i)std::wcout<<L",";std::wcout<<choices[i]+1;}
                    std::wcout<<L" voice=default\n";
                }
            }
        }else if(diagnose){
            auto devices=microphones();
            std::vector<micfilter::DiagnoseDevice> diag;
            diag.reserve(devices.size());
            for(auto& device:devices){
                availability(device);
                diag.push_back({device.name,device.enumerator,device.driverInf,device.driverProvider,device.effects});
            }
            const auto report=micfilter::formatDiagnoseReport(kVersion,windowsVersionSummary(),diag);
            std::wcout<<report<<L"\n";
            if(!noPause){
                const auto savedPath=writeDiagnoseFile(report);
                if(!savedPath.empty())detail(L"Saved report to: "+savedPath+L"\n");
            }
            result=0;
        }else{
            if(!list){
                installationMutex=CreateMutexW(nullptr,FALSE,L"Global\\MicFilter.Setup.Installation");
                if(!installationMutex)throw std::runtime_error("Windows could not reserve setup. Close other setup windows and try again.");
                const auto acquired=WaitForSingleObject(installationMutex,0);
                if(acquired!=WAIT_OBJECT_0&&acquired!=WAIT_ABANDONED){CloseHandle(installationMutex);installationMutex=nullptr;throw std::runtime_error("MicFilter setup is already running. Finish the other setup window and try again.");}
            }
            if(uninstall){
                banner(std::wstring(L"MicFilter ")+kVersion+L" - uninstall",L"Your microphones go back to how they were.");
                staging=createStaging();ownsStaging=true;extract(staging);result=runScript(staging,L"install.ps1\" -Action Uninstall -Quiet -ShowResult");
                if(result==0)ok(L"MicFilter was removed.");else failed(L"Uninstall did not complete. The message window explains why.");
            }else if(virtualMic){
                banner(std::wstring(L"MicFilter ")+kVersion+L" - Virtual Microphone mode",L"Works with any microphone and a virtual audio cable.");
                staging=createStaging();ownsStaging=true;extract(staging);
                std::wstring args=L"setup-install.ps1\" -VirtualMicOnly";if(preset>=0)args+=L" -VoicePreset "+std::to_wstring(preset);
                result=runScript(staging,args);
            }else{
                auto devices=microphones();for(auto& device:devices)availability(device);
                if(list){
                    if(checkInputs){const auto ready=std::count_if(devices.begin(),devices.end(),[](const auto& device){return device.available;});std::wcout<<L"Ready inputs="<<ready<<L" Unavailable inputs="<<devices.size()-ready<<L"\n";}
                    else for(const auto& d:devices)std::wcout<<d.name<<L" | "<<d.guid<<L"\n";
                    result=0;
                }
                else{
                    banner(std::wstring(L"MicFilter ")+kVersion,L"Less background noise. Nothing is recorded or uploaded.");
                    if(devices.empty())throw std::runtime_error("No microphone found. Connect one, enable it in Windows Settings and run setup again.");
                    std::vector<size_t> choices;bool chooseVirtual=false;
                    if(requested.empty())choices=chooseMicrophones(devices,chooseVirtual);
                    else for(const auto& guid:requested){bool found=false;for(size_t i=0;i<devices.size();++i)if(_wcsicmp(devices[i].guid.c_str(),guid.c_str())==0){choices.push_back(i);found=true;break;}if(!found)throw std::runtime_error("A selected microphone is no longer connected. Reconnect it and run setup again.");}
                    if(chooseVirtual){
                        staging=createStaging();ownsStaging=true;extract(staging);
                        std::wstring args=L"setup-install.ps1\" -VirtualMicOnly";if(preset>=0)args+=L" -VoicePreset "+std::to_wstring(preset);
                        result=runScript(staging,args);
                    }else{
                        std::wstring endpointList;
                        for(auto choice:choices){
                            const auto& selected=devices[choice];
                            if(!selected.available){
                                if(selected.reason==micfilter::UnavailReason::MissingEffects)throw std::runtime_error("Windows has not created an effects store (FxProperties) for a selected microphone because its driver does not register capture audio effects. Run MicFilter-Setup.exe --virtual-mic for Virtual Microphone mode, or --diagnose for details.");
                                if(selected.reason==micfilter::UnavailReason::AccessError)throw std::runtime_error("Windows could not check effect settings for a selected microphone. Restart Windows and try again, or choose another input.");
                                throw std::runtime_error("A selected microphone uses another audio effect. Its configuration was kept. Choose an available input, or run MicFilter-Setup.exe --virtual-mic for Virtual Microphone mode.");
                            }
                            std::wstring report;bool compatible=false;
                            if(FAILED(checkAudio(selected.id,report,false,&compatible))){logLine(report);throw std::runtime_error("Windows could not open a selected microphone. Close audio apps, check microphone permissions in Windows Settings and try again.");}
                            if(!compatible){logLine(report);throw std::runtime_error("A selected microphone uses an unsupported format (1-8 channels, 8-192 kHz). Nothing was changed.");}
                            ok(L"Microphone ready: "+selected.name);
                            if(!endpointList.empty())endpointList+=L",";endpointList+=selected.guid;
                        }
                        staging=createStaging();ownsStaging=true;extract(staging);
                        std::wstring args=L"setup-install.ps1\" -EndpointList \""+endpointList+L"\"";if(preset>=0)args+=L" -VoicePreset "+std::to_wstring(preset);
                        result=runScript(staging,args);
                    }
                }
            }
        }
    }catch(const std::exception& error){const std::string text=error.what();std::wcout<<L"\n";failed(std::wstring(text.begin(),text.end()));result=1;}
    catch(...){std::wcout<<L"\n";failed(L"Setup stopped because of an unexpected error. Nothing else was changed.");result=1;}
    logLine(L"Finished with code "+std::to_wstring(result));
    if(installationMutex){ReleaseMutex(installationMutex);CloseHandle(installationMutex);}
    // Only this process's newly created, unpredictable staging/test directory is removed.
    if(ownsStaging){std::error_code error;std::filesystem::remove_all(staging,error);if(error)std::wcerr<<L"Could not clean up the staging folder: "<<staging<<L"\n";}
    CoUninitialize();if(!noPause&&!selfTest&&!list)pause();return result;
}
