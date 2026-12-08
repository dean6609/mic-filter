#include "win_bridge.h"
#include "win_bridge_session.h"
#include "bridge_logic.h"
#include "cli_engine.h"
#include <devicetopology.h>
#include <mmdeviceapi.h>
#include <objbase.h>
#include <propvarutil.h>
#include <algorithm>
#include <cstring>
#include <memory>

namespace micfilter {
namespace {

constexpr IID kIidIDeviceTopology = {0x2A07407E, 0x6497, 0x4A18, {0x97, 0x87, 0x32, 0xF7, 0x9B, 0xD0, 0xD9, 0x8F}};

constexpr PROPERTYKEY kPkeyFriendlyName = {{0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}}, 14};
constexpr PROPERTYKEY kPkeyEnumeratorName = {{0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}}, 24};
constexpr PROPERTYKEY kPkeyContainerId = {{0x8C7ED206, 0x3F8A, 0x4827, {0xB3, 0xAB, 0xAE, 0x9E, 0x1F, 0xAE, 0xFC, 0x6C}}, 2};
constexpr PROPERTYKEY kPkeyInterfaceFriendlyName = {{0x026E516E, 0xB814, 0x414B, {0x83, 0xCD, 0x85, 0x6D, 0x6F, 0xEF, 0x48, 0x22}}, 2};

std::string toUtf8(const std::wstring& wide) {
    if (wide.empty()) return {};
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) return {};
    std::string out(static_cast<size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), bytes, nullptr, nullptr);
    return out;
}

std::wstring fromUtf8(const std::string& utf8) {
    if (utf8.empty()) return {};
    const int chars = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (chars <= 0) return {};
    std::wstring out(static_cast<size_t>(chars), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), chars);
    return out;
}

std::wstring readStringProperty(IPropertyStore* store, const PROPERTYKEY& key) {
    PROPVARIANT prop;
    PropVariantInit(&prop);
    std::wstring text;
    if (SUCCEEDED(store->GetValue(key, &prop))) {
        if (prop.vt == VT_LPWSTR && prop.pwszVal) {
            text = prop.pwszVal;
        } else if (prop.vt == VT_CLSID && prop.puuid) {
            wchar_t guid[40]{};
            if (StringFromGUID2(*prop.puuid, guid, 40)) text = guid;
        }
    }
    PropVariantClear(&prop);
    return text;
}

std::wstring readTopologyTarget(IMMDevice* device) {
    IDeviceTopology* topology = nullptr;
    if (FAILED(device->Activate(kIidIDeviceTopology, CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&topology))) || !topology) {
        return {};
    }
    std::wstring target;
    IConnector* connector = nullptr;
    if (SUCCEEDED(topology->GetConnector(0, &connector)) && connector) {
        LPWSTR connectedTo = nullptr;
        if (SUCCEEDED(connector->GetDeviceIdConnectedTo(&connectedTo)) && connectedTo) {
            target = connectedTo;
            CoTaskMemFree(connectedTo);
        }
        connector->Release();
    }
    topology->Release();
    return target;
}

BridgeEndpointInfo toEndpointInfo(const BridgeDevice& device) {
    return {
        toUtf8(device.id),
        toUtf8(device.name),
        toUtf8(device.containerId),
        toUtf8(device.interfaceName),
        toUtf8(device.enumerator),
        toUtf8(device.topologyTarget),
        device.isDefault
    };
}

// Reads the underlying audio adapter's enumerator (e.g. USB, HDAUDIO, ROOT) instead of the
// software endpoint's "SWD" enumerator whenever the adapter is reachable through IDeviceTopology.
void enrichFromAdapter(IMMDeviceEnumerator* enumerator, BridgeDevice& entry) {
    if (!enumerator || entry.topologyTarget.empty()) return;
    IMMDevice* adapter = nullptr;
    if (FAILED(enumerator->GetDevice(entry.topologyTarget.c_str(), &adapter)) || !adapter) return;
    IPropertyStore* store = nullptr;
    if (SUCCEEDED(adapter->OpenPropertyStore(STGM_READ, &store)) && store) {
        const auto adapterEnum = readStringProperty(store, kPkeyEnumeratorName);
        if (!adapterEnum.empty()) entry.enumerator = adapterEnum;
        if (entry.interfaceName.empty()) entry.interfaceName = readStringProperty(store, kPkeyInterfaceFriendlyName);
        store->Release();
    }
    adapter->Release();
}

std::vector<BridgeDevice> enumerateFlow(EDataFlow flow) {
    std::vector<BridgeDevice> result;
    IMMDeviceEnumerator* enumerator = nullptr;
    if (FAILED(CoCreateInstance(bridge_internal::kClsidMMDeviceEnumerator, nullptr, CLSCTX_ALL,
            bridge_internal::kIidIMMDeviceEnumerator, reinterpret_cast<void**>(&enumerator))) || !enumerator) {
        return result;
    }
    std::wstring defaultId;
    IMMDevice* defaultDevice = nullptr;
    if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(flow, eConsole, &defaultDevice)) && defaultDevice) {
        LPWSTR id = nullptr;
        if (SUCCEEDED(defaultDevice->GetId(&id)) && id) {
            defaultId = id;
            CoTaskMemFree(id);
        }
        defaultDevice->Release();
    }
    IMMDeviceCollection* collection = nullptr;
    if (SUCCEEDED(enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &collection)) && collection) {
        UINT count = 0;
        collection->GetCount(&count);
        for (UINT i = 0; i < count; ++i) {
            IMMDevice* device = nullptr;
            if (FAILED(collection->Item(i, &device)) || !device) continue;
            LPWSTR id = nullptr;
            IPropertyStore* store = nullptr;
            if (SUCCEEDED(device->GetId(&id)) && id && SUCCEEDED(device->OpenPropertyStore(STGM_READ, &store)) && store) {
                BridgeDevice entry;
                entry.id = id;
                entry.name = readStringProperty(store, kPkeyFriendlyName);
                entry.containerId = readStringProperty(store, kPkeyContainerId);
                entry.interfaceName = readStringProperty(store, kPkeyInterfaceFriendlyName);
                entry.enumerator = readStringProperty(store, kPkeyEnumeratorName);
                entry.topologyTarget = readTopologyTarget(device);
                enrichFromAdapter(enumerator, entry);
                entry.isDefault = !defaultId.empty() && _wcsicmp(entry.id.c_str(), defaultId.c_str()) == 0;
                entry.isVirtual = looksLikeVirtualDevice(toEndpointInfo(entry));
                if (!entry.name.empty()) result.push_back(std::move(entry));
            }
            if (store) store->Release();
            if (id) CoTaskMemFree(id);
            device->Release();
        }
        collection->Release();
    }
    enumerator->Release();
    return result;
}

std::wstring readRegString(HKEY key, const wchar_t* name) {
    DWORD bytes = 0;
    if (RegGetValueW(key, nullptr, name, RRF_RT_REG_SZ, nullptr, nullptr, &bytes) != ERROR_SUCCESS || bytes <= sizeof(wchar_t)) {
        return {};
    }
    std::wstring value(bytes / sizeof(wchar_t), L'\0');
    if (RegGetValueW(key, nullptr, name, RRF_RT_REG_SZ, nullptr, value.data(), &bytes) != ERROR_SUCCESS) return {};
    while (!value.empty() && value.back() == L'\0') value.pop_back();
    return value;
}

DWORD readRegDword(HKEY key, const wchar_t* name, DWORD fallback) {
    DWORD value = fallback;
    DWORD bytes = sizeof(value);
    if (RegGetValueW(key, nullptr, name, RRF_RT_REG_DWORD, nullptr, &value, &bytes) != ERROR_SUCCESS) return fallback;
    return value;
}

bool writeRegString(HKEY key, const wchar_t* name, const std::wstring& value) {
    return RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
        static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

bool findMaDeviceId(ma_context& context, ma_device_type type, const std::wstring& endpointId, ma_device_id& outId) {
    ma_device_info* list = nullptr;
    ma_uint32 count = 0;
    const ma_result res = type == ma_device_type_capture
        ? ma_context_get_devices(&context, nullptr, nullptr, &list, &count)
        : ma_context_get_devices(&context, &list, &count, nullptr, nullptr);
    if (res != MA_SUCCESS || !list) return false;
    for (ma_uint32 i = 0; i < count; ++i) {
        if (_wcsicmp(list[i].id.wasapi, endpointId.c_str()) == 0) {
            outId = list[i].id;
            return true;
        }
    }
    return false;
}

} // namespace

BridgeConfig loadBridgeConfig(HKEY root, const wchar_t* subkey) {
    BridgeConfig config;
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, subkey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return config;
    config.enabled = readRegDword(key, L"Enabled", 0) != 0;
    config.onDemand = readRegDword(key, L"OnDemand", 1) != 0;
    config.inputId = readRegString(key, L"InputId");
    config.inputName = readRegString(key, L"InputName");
    config.outputId = readRegString(key, L"OutputId");
    config.outputName = readRegString(key, L"OutputName");
    RegCloseKey(key);
    return config;
}

bool saveBridgeConfig(const BridgeConfig& config, HKEY root, const wchar_t* subkey) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(root, subkey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) return false;
    const DWORD enabled = config.enabled ? 1 : 0;
    const DWORD onDemand = config.onDemand ? 1 : 0;
    bool ok = RegSetValueExW(key, L"Enabled", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&enabled), sizeof(enabled)) == ERROR_SUCCESS;
    ok = ok && RegSetValueExW(key, L"OnDemand", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&onDemand), sizeof(onDemand)) == ERROR_SUCCESS;
    ok = ok && writeRegString(key, L"InputId", config.inputId);
    ok = ok && writeRegString(key, L"InputName", config.inputName);
    ok = ok && writeRegString(key, L"OutputId", config.outputId);
    ok = ok && writeRegString(key, L"OutputName", config.outputName);
    RegCloseKey(key);
    return ok;
}

void deleteBridgeConfig(HKEY root, const wchar_t* subkey) {
    RegDeleteTreeW(root, subkey);
    const std::wstring path(subkey);
    const auto slash = path.find_last_of(L'\\');
    if (slash != std::wstring::npos && slash > 0) {
        // Removes the parent key (e.g. Software\MicFilter) only if it is now completely empty.
        RegDeleteKeyW(root, path.substr(0, slash).c_str());
    }
}

std::vector<BridgeDevice> enumerateBridgeOutputs() {
    auto raw = enumerateFlow(eRender);
    std::vector<BridgeEndpointInfo> info;
    info.reserve(raw.size());
    for (const auto& device : raw) info.push_back(toEndpointInfo(device));
    const auto order = rankVirtualOutputs(info);
    std::vector<BridgeDevice> ordered;
    ordered.reserve(raw.size());
    for (size_t index : order) ordered.push_back(std::move(raw[index]));
    return ordered;
}

std::vector<BridgeDevice> enumerateBridgeInputs(const BridgeDevice* selectedOutput) {
    auto raw = enumerateFlow(eCapture);
    std::vector<BridgeDevice> filtered;
    filtered.reserve(raw.size());
    const BridgeEndpointInfo outInfo = selectedOutput ? toEndpointInfo(*selectedOutput) : BridgeEndpointInfo{};
    for (auto& device : raw) {
        if (selectedOutput && sharesAudioDevice(toEndpointInfo(device), outInfo)) {
            continue;
        }
        filtered.push_back(std::move(device));
    }
    return filtered;
}

void WindowsBridge::configure(const BridgeConfig& config) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        config_ = config;
        status_.configured = !config.inputId.empty() && !config.outputId.empty();
        status_.enabled = config.enabled;
        status_.inputName = config.inputName;
        status_.outputName = config.outputName;
        if (!config.enabled) {
            status_.running = false;
            status_.waitingForApp = false;
            status_.error.clear();
        }
    }
    configDirty_.store(true);
    if (worker_.joinable() && !workerRunning_.load()) {
        worker_.join();
        if (wake_) wake_->close();
        wake_.reset();
    }
    if (!worker_.joinable() && config.enabled && !config.inputId.empty() && !config.outputId.empty()) {
        auto wake = std::make_shared<bridge_internal::WakeSignal>();
        if (!wake->valid()) {
            std::lock_guard<std::mutex> lock(mutex_);
            status_.error = L"Could not start the virtual microphone worker.";
            return;
        }
        stopRequested_.store(false);
        workerRunning_.store(true);
        wake_ = wake;
        worker_ = std::thread([this, wake] { workerLoop(wake); });
    } else if (wake_) {
        wake_->signal();
    }
}

void WindowsBridge::setProcessingControls(bool filterEnabled, unsigned voice, unsigned silencePermille, unsigned wetPermille) {
    voice = voice < 4 ? voice : 0;
    silencePermille = std::min(silencePermille, 1000U);
    wetPermille = std::min(wetPermille, 1000U);
    const bool changed =
        filterEnabled_.exchange(filterEnabled, std::memory_order_relaxed) != filterEnabled ||
        voice_.exchange(voice, std::memory_order_relaxed) != voice ||
        silencePermille_.exchange(silencePermille, std::memory_order_relaxed) != silencePermille ||
        wetPermille_.exchange(wetPermille, std::memory_order_relaxed) != wetPermille;
    if (changed && wake_) wake_->signal();
}

void WindowsBridge::notifyDevicesChanged() {
    devicesDirty_.store(true);
    if (wake_) wake_->signal();
}

BridgeStatus WindowsBridge::status() {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

void WindowsBridge::shutdown() {
    stopRequested_.store(true);
    if (wake_) wake_->signal();
    if (worker_.joinable()) worker_.join();
    if (wake_) {
        wake_->close();
        wake_.reset();
    }
}

void WindowsBridge::workerLoop(std::shared_ptr<bridge_internal::WakeSignal> wake) {
    // Dedicated MTA thread for miniaudio WASAPI and IAudioSessionManager2.
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ma_context context{};
    const ma_backend backends[] = {ma_backend_wasapi};
    const bool contextReady = ma_context_init(backends, 1, nullptr, &context) == MA_SUCCESS;
    auto engine = std::make_unique<cli::Engine>();
    bridge_internal::SessionWatcher watcher(wake);
    SessionGate gate;
    bool engineActive = false;
    bool sameDeviceBlocked = false;
    std::wstring activeInputId, activeOutputId, pairedCapId, pairedAppName;
    bool activeOnDemand = true;
    std::uint64_t lastFrames = 0;
    ULONGLONG lastAudioTick = GetTickCount64();

    auto publishStatus = [&](const BridgeConfig& cfg, bool running, bool waiting, bool healthy, const std::wstring& err) {
        std::lock_guard<std::mutex> lock(mutex_);
        status_.configured = !cfg.inputId.empty() && !cfg.outputId.empty();
        status_.enabled = cfg.enabled;
        status_.running = running;
        status_.waitingForApp = waiting;
        status_.healthy = healthy;
        status_.inputName = cfg.inputName;
        status_.outputName = cfg.outputName;
        status_.virtualMicAppName = pairedAppName.empty() ? cfg.outputName : pairedAppName;
        status_.error = err;
    };

    auto stopEngine = [&] {
        if (engineActive) {
            engine->stop();
            engineActive = false;
        }
    };

    auto resolvePairing = [&](const BridgeConfig& cfg) {
        pairedCapId.clear();
        pairedAppName.clear();
        sameDeviceBlocked = false;
        const auto outputs = enumerateBridgeOutputs();
        BridgeDevice selectedOut;
        bool foundOut = false;
        for (const auto& out : outputs) {
            if (_wcsicmp(out.id.c_str(), cfg.outputId.c_str()) == 0) {
                selectedOut = out;
                foundOut = true;
                break;
            }
        }
        if (!foundOut) return;
        const auto allCaptures = enumerateFlow(eCapture);
        const auto outInfo = toEndpointInfo(selectedOut);
        for (const auto& cap : allCaptures) {
            const bool same = sharesAudioDevice(toEndpointInfo(cap), outInfo);
            if (!same) continue;
            if (_wcsicmp(cap.id.c_str(), cfg.inputId.c_str()) == 0) {
                sameDeviceBlocked = true;
            }
            // Only treat a virtual capture endpoint paired with a virtual output as the app-facing virtual mic.
            if (selectedOut.isVirtual && cap.isVirtual && pairedCapId.empty()) {
                pairedCapId = cap.id;
                pairedAppName = cap.name;
            }
        }
    };

    while (!stopRequested_.load()) {
        BridgeConfig cfg;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            cfg = config_;
        }
        const bool cfgDirty = configDirty_.exchange(false);
        const bool devDirty = devicesDirty_.exchange(false);
        const ULONGLONG now = GetTickCount64();

        engine->enabled.store(filterEnabled_.load(std::memory_order_relaxed), std::memory_order_relaxed);
        engine->voice.store(voice_.load(std::memory_order_relaxed), std::memory_order_relaxed);
        engine->silencePermille.store(silencePermille_.load(std::memory_order_relaxed), std::memory_order_relaxed);
        engine->wetPermille.store(wetPermille_.load(std::memory_order_relaxed), std::memory_order_relaxed);

        // Exit cleanly when disabled or unconfigured so no idle thread or audio context remains open.
        if (!cfg.enabled || cfg.inputId.empty() || cfg.outputId.empty()) {
            stopEngine();
            watcher.reset();
            publishStatus(cfg, false, false, true, L"");
            break;
        }

        if (!contextReady) {
            stopEngine();
            watcher.reset();
            publishStatus(cfg, false, false, false, L"Windows WASAPI audio could not be initialized.");
            wake->wait(500);
            continue;
        }

        const bool selectionChanged = cfgDirty && (
            _wcsicmp(activeInputId.c_str(), cfg.inputId.c_str()) != 0 ||
            _wcsicmp(activeOutputId.c_str(), cfg.outputId.c_str()) != 0 ||
            activeOnDemand != cfg.onDemand);

        if (selectionChanged || activeInputId.empty()) {
            stopEngine();
            watcher.reset();
            activeInputId = cfg.inputId;
            activeOutputId = cfg.outputId;
            activeOnDemand = cfg.onDemand;
            resolvePairing(cfg);
            if (cfg.onDemand && !pairedCapId.empty() && !sameDeviceBlocked) {
                watcher.attach(pairedCapId);
            }
        } else if (devDirty) {
            // Re-evaluate device availability without disrupting a healthy running stream.
            resolvePairing(cfg);
            if (sameDeviceBlocked) {
                stopEngine();
                watcher.reset();
            } else if (cfg.onDemand && !pairedCapId.empty() && !watcher.attached()) {
                watcher.attach(pairedCapId);
            } else if (engineActive) {
                ma_device_id inCheck{}, outCheck{};
                if (!findMaDeviceId(context, ma_device_type_capture, cfg.inputId, inCheck) ||
                    !findMaDeviceId(context, ma_device_type_playback, cfg.outputId, outCheck)) {
                    stopEngine();
                }
            }
        }

        if (sameDeviceBlocked) {
            stopEngine();
            publishStatus(cfg, false, false, false, L"The chosen microphone and virtual output belong to the same device.");
            wake->wait(1000);
            continue;
        }

        if (cfg.onDemand && !pairedCapId.empty() && !watcher.attached()) {
            watcher.attach(pairedCapId);
        }

        bool wantCapture = true;
        if (cfg.onDemand && watcher.attached()) {
            if (watcher.refresh(now)) {
                gate.setKeepActive(false, now);
                gate.setActiveSessions(watcher.activeCount(), now);
                wantCapture = gate.capturing();
            } else {
                // Watcher reset after AudioSrv disruption; keep audio flowing until re-attached.
                gate.setKeepActive(true, now);
                wantCapture = true;
            }
        } else {
            gate.setKeepActive(true, now);
            wantCapture = true;
        }

        if (!wantCapture) {
            stopEngine();
            publishStatus(cfg, false, true, true, L"");
            wake->wait(250);
            continue;
        }

        if (engineActive) {
            const auto frames = engine->capturedFrames.load(std::memory_order_relaxed);
            if (frames != lastFrames) {
                lastFrames = frames;
                lastAudioTick = now;
            }
            const bool stalled = (now - lastAudioTick) > 8000;
            if (engine->lost.load() || !engine->devicesRunning() || stalled) {
                stopEngine();
                publishStatus(cfg, false, false, false, L"Audio device disconnected; waiting to reconnect...");
                wake->wait(500);
                continue;
            }
            publishStatus(cfg, true, false, engine->healthy.load(std::memory_order_relaxed), L"");
            wake->wait(250);
            continue;
        }

        ma_device_id inId{}, outId{};
        if (!findMaDeviceId(context, ma_device_type_capture, cfg.inputId, inId) ||
            !findMaDeviceId(context, ma_device_type_playback, cfg.outputId, outId)) {
            publishStatus(cfg, false, false, false, L"Waiting for the selected microphone and virtual output device...");
            wake->wait(500);
            continue;
        }
        std::string startError;
        if (!engine->start(context, inId, outId, startError)) {
            publishStatus(cfg, false, false, false, fromUtf8(startError));
            wake->wait(1000);
            continue;
        }
        engineActive = true;
        lastFrames = 0;
        lastAudioTick = now;
        publishStatus(cfg, true, false, true, L"");
        wake->wait(250);
    }

    stopEngine();
    watcher.reset();
    if (contextReady) ma_context_uninit(&context);
    if (SUCCEEDED(comResult)) CoUninitialize();
    workerRunning_.store(false);
}

bool winBridgeSelfTest() {
    GUID guid{};
    wchar_t guidText[40]{};
    if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid, guidText, 40)) return false;
    const std::wstring testParent = std::wstring(L"Software\\MicFilter.BridgeTest.") + guidText;
    const std::wstring testSubkey = testParent + L"\\Bridge";

    BridgeConfig saved;
    saved.enabled = true;
    saved.onDemand = false;
    saved.inputId = L"{0.0.1.00000000}.{11111111-1111-1111-1111-111111111111}";
    saved.inputName = L"USB Microphone";
    saved.outputId = L"{0.0.0.00000000}.{22222222-2222-2222-2222-222222222222}";
    saved.outputName = L"Virtual Cable Input";

    bool ok = saveBridgeConfig(saved, HKEY_CURRENT_USER, testSubkey.c_str());
    const auto loaded = loadBridgeConfig(HKEY_CURRENT_USER, testSubkey.c_str());
    ok = ok && loaded.enabled == saved.enabled && loaded.onDemand == saved.onDemand &&
         loaded.inputId == saved.inputId && loaded.inputName == saved.inputName &&
         loaded.outputId == saved.outputId && loaded.outputName == saved.outputName;
    deleteBridgeConfig(HKEY_CURRENT_USER, testSubkey.c_str());
    const auto afterDelete = loadBridgeConfig(HKEY_CURRENT_USER, testSubkey.c_str());
    ok = ok && !afterDelete.enabled && afterDelete.onDemand && afterDelete.inputId.empty();
    // Verify parent key was also cleaned up when empty.
    HKEY leftover = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, testParent.c_str(), 0, KEY_QUERY_VALUE, &leftover) == ERROR_SUCCESS) {
        RegCloseKey(leftover);
        RegDeleteTreeW(HKEY_CURRENT_USER, testParent.c_str());
        ok = false;
    }

#if defined(MICFILTER_ENABLE_NULL_BACKEND)
    ma_context nullContext{};
    const ma_backend nullBackends[] = {ma_backend_null};
    if (ok) {
        if (ma_context_init(nullBackends, 1, nullptr, &nullContext) == MA_SUCCESS) {
            ma_device_info* playback = nullptr;
            ma_device_info* capture = nullptr;
            ma_uint32 playbackCount = 0, captureCount = 0;
            if (ma_context_get_devices(&nullContext, &playback, &playbackCount, &capture, &captureCount) == MA_SUCCESS &&
                playbackCount > 0 && captureCount > 0) {
                cli::Engine engine;
                std::string error;
                ok = engine.start(nullContext, capture[0].id, playback[0].id, error);
                if (ok) {
                    Sleep(60);
                    ok = engine.devicesRunning() && engine.healthy.load();
                    engine.stop();
                    ok = ok && !engine.devicesRunning();
                }
            } else {
                ok = false;
            }
            ma_context_uninit(&nullContext);
        } else {
            ok = false;
        }
    }
#endif
    return ok;
}

} // namespace micfilter
