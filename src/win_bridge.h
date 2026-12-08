#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace micfilter {

namespace bridge_internal { class WakeSignal; }

// Per-user Virtual Microphone mode configuration (stored in HKCU\Software\MicFilter\Bridge).
// Touches no HKLM\MMDevices registry keys and requires no administrator privileges.
struct BridgeConfig {
    bool enabled = false;
    bool onDemand = true;
    std::wstring inputId;
    std::wstring inputName;
    std::wstring outputId;
    std::wstring outputName;
};

struct BridgeDevice {
    std::wstring id;
    std::wstring name;
    std::wstring containerId;
    std::wstring interfaceName;
    std::wstring enumerator;
    std::wstring topologyTarget;
    bool isVirtual = false;
    bool isDefault = false;
};

struct BridgeStatus {
    bool configured = false;
    bool enabled = false;
    bool running = false;
    bool waitingForApp = false;
    bool healthy = true;
    std::wstring inputName;
    std::wstring outputName;
    std::wstring virtualMicAppName;
    std::wstring error;
};

BridgeConfig loadBridgeConfig(HKEY root = HKEY_CURRENT_USER, const wchar_t* subkey = L"Software\\MicFilter\\Bridge");
bool saveBridgeConfig(const BridgeConfig& config, HKEY root = HKEY_CURRENT_USER, const wchar_t* subkey = L"Software\\MicFilter\\Bridge");
void deleteBridgeConfig(HKEY root = HKEY_CURRENT_USER, const wchar_t* subkey = L"Software\\MicFilter\\Bridge");

// Enumerates active Windows capture/playback devices for Virtual Microphone mode.
// Output list orders virtual/loopback devices first; input list excludes loopback endpoints
// matching the chosen virtual output to prevent feedback loops.
std::vector<BridgeDevice> enumerateBridgeOutputs();
std::vector<BridgeDevice> enumerateBridgeInputs(const BridgeDevice* selectedOutput = nullptr);

class WindowsBridge {
    std::mutex mutex_;
    BridgeConfig config_;
    BridgeStatus status_;
    std::atomic<bool> filterEnabled_{true};
    std::atomic<unsigned> voice_{0};
    std::atomic<unsigned> silencePermille_{0};
    std::atomic<unsigned> wetPermille_{1000};
    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> configDirty_{false};
    std::atomic<bool> devicesDirty_{false};
    std::atomic<bool> workerRunning_{false};
    std::shared_ptr<bridge_internal::WakeSignal> wake_;
    std::thread worker_;

    void workerLoop(std::shared_ptr<bridge_internal::WakeSignal> wake);

public:
    WindowsBridge() = default;
    ~WindowsBridge() { shutdown(); }
    WindowsBridge(const WindowsBridge&) = delete;
    WindowsBridge& operator=(const WindowsBridge&) = delete;

    void configure(const BridgeConfig& config);
    void setProcessingControls(bool filterEnabled, unsigned voice, unsigned silencePermille, unsigned wetPermille);
    void notifyDevicesChanged();
    BridgeStatus status();
    void shutdown();
};

bool winBridgeSelfTest();

} // namespace micfilter
