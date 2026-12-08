#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace micfilter::bridge_internal {

constexpr CLSID kClsidMMDeviceEnumerator = {0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
constexpr IID kIidIMMDeviceEnumerator = {0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
constexpr IID kIidIAudioSessionManager2 = {0x77AA99A0, 0x1BD6, 0x484F, {0x8B, 0xC7, 0x2C, 0x65, 0x4C, 0x9A, 0x9B, 0x6F}};
constexpr IID kIidIAudioSessionNotification = {0x641DD20B, 0x4D41, 0x49CC, {0xAB, 0xA3, 0x17, 0x4B, 0x94, 0x77, 0xBB, 0x08}};
constexpr IID kIidIAudioSessionEvents = {0x24918ACC, 0x64B3, 0x37C1, {0x8C, 0xA9, 0x74, 0xA6, 0x6E, 0x99, 0x57, 0xA8}};

// Thread-safe shared wrapper around an auto-reset Win32 Event so late COM callbacks
// can never call SetEvent on a closed or reused handle.
class WakeSignal {
    std::mutex mutex_;
    HANDLE handle_ = nullptr;
    std::atomic<bool> sessionDirty_{true};

public:
    WakeSignal() : handle_(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {}
    ~WakeSignal() { close(); }
    WakeSignal(const WakeSignal&) = delete;
    WakeSignal& operator=(const WakeSignal&) = delete;

    bool valid() {
        std::lock_guard<std::mutex> lock(mutex_);
        return handle_ != nullptr;
    }
    void signal(bool markSessionDirty = false) {
        if (markSessionDirty) sessionDirty_.store(true, std::memory_order_release);
        std::lock_guard<std::mutex> lock(mutex_);
        if (handle_) SetEvent(handle_);
    }
    bool consumeSessionDirty() { return sessionDirty_.exchange(false, std::memory_order_acq_rel); }
    void wait(DWORD ms) {
        HANDLE h = nullptr;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            h = handle_;
        }
        if (h) WaitForSingleObject(h, ms);
        else Sleep(ms);
    }
    void close() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (handle_) {
            CloseHandle(handle_);
            handle_ = nullptr;
        }
    }
};

// Lightweight COM callbacks for on-demand virtual microphone capture.
// Callbacks NEVER start/stop audio or call back into COM; they only signal WakeSignal.
class SessionEventSink final : public IAudioSessionEvents {
    volatile LONG refs_ = 1;
    std::shared_ptr<WakeSignal> wake_;
public:
    explicit SessionEventSink(std::shared_ptr<WakeSignal> wake) : wake_(std::move(wake)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != __uuidof(IUnknown) && iid != kIidIAudioSessionEvents) return E_NOINTERFACE;
        *out = this;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs_); }
    ULONG STDMETHODCALLTYPE Release() override {
        const auto next = InterlockedDecrement(&refs_);
        if (!next) delete this;
        return next;
    }
    HRESULT STDMETHODCALLTYPE OnDisplayNameChanged(LPCWSTR, LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnIconPathChanged(LPCWSTR, LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnSimpleVolumeChanged(float, BOOL, LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnChannelVolumeChanged(DWORD, float[], DWORD, LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnGroupingParamChanged(LPCGUID, LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnStateChanged(AudioSessionState) override {
        if (wake_) wake_->signal(true);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnSessionDisconnected(AudioSessionDisconnectReason) override {
        if (wake_) wake_->signal(true);
        return S_OK;
    }
};

class SessionCreatedSink final : public IAudioSessionNotification {
    volatile LONG refs_ = 1;
    std::shared_ptr<WakeSignal> wake_;
public:
    explicit SessionCreatedSink(std::shared_ptr<WakeSignal> wake) : wake_(std::move(wake)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != __uuidof(IUnknown) && iid != kIidIAudioSessionNotification) return E_NOINTERFACE;
        *out = this;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs_); }
    ULONG STDMETHODCALLTYPE Release() override {
        const auto next = InterlockedDecrement(&refs_);
        if (!next) delete this;
        return next;
    }
    HRESULT STDMETHODCALLTYPE OnSessionCreated(IAudioSessionControl*) override {
        if (wake_) wake_->signal(true);
        return S_OK;
    }
};

// Watches active capture sessions on the virtual microphone's capture endpoint (MTA thread only).
// Refreshes on notification wakeup (or a 2-second fallback) and resets cleanly if AudioSrv restarts.
class SessionWatcher {
    std::shared_ptr<WakeSignal> wake_;
    IMMDevice* device_ = nullptr;
    IAudioSessionManager2* manager_ = nullptr;
    SessionCreatedSink* createdSink_ = nullptr;
    SessionEventSink* eventSink_ = nullptr;
    std::vector<IAudioSessionControl*> watched_;
    std::wstring endpointId_;
    unsigned cachedActive_ = 0;
    ULONGLONG lastRefreshTick_ = 0;

    void clearWatched() {
        for (auto* control : watched_) {
            if (eventSink_) control->UnregisterAudioSessionNotification(eventSink_);
            control->Release();
        }
        watched_.clear();
    }

public:
    explicit SessionWatcher(std::shared_ptr<WakeSignal> wake) : wake_(std::move(wake)) {}
    ~SessionWatcher() { reset(); }

    bool attached() const { return manager_ != nullptr; }

    void reset() {
        clearWatched();
        if (manager_ && createdSink_) manager_->UnregisterSessionNotification(createdSink_);
        if (createdSink_) { createdSink_->Release(); createdSink_ = nullptr; }
        if (eventSink_) { eventSink_->Release(); eventSink_ = nullptr; }
        if (manager_) { manager_->Release(); manager_ = nullptr; }
        if (device_) { device_->Release(); device_ = nullptr; }
        endpointId_.clear();
        cachedActive_ = 0;
        lastRefreshTick_ = 0;
    }

    bool attach(const std::wstring& captureEndpointId) {
        if (manager_ && _wcsicmp(endpointId_.c_str(), captureEndpointId.c_str()) == 0) return true;
        reset();
        if (captureEndpointId.empty()) return false;
        IMMDeviceEnumerator* enumerator = nullptr;
        if (FAILED(CoCreateInstance(kClsidMMDeviceEnumerator, nullptr, CLSCTX_ALL, kIidIMMDeviceEnumerator, reinterpret_cast<void**>(&enumerator))) || !enumerator) {
            return false;
        }
        const HRESULT got = enumerator->GetDevice(captureEndpointId.c_str(), &device_);
        enumerator->Release();
        if (FAILED(got) || !device_) return false;
        if (FAILED(device_->Activate(kIidIAudioSessionManager2, CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&manager_))) || !manager_) {
            reset();
            return false;
        }
        createdSink_ = new SessionCreatedSink(wake_);
        eventSink_ = new SessionEventSink(wake_);
        if (FAILED(manager_->RegisterSessionNotification(createdSink_))) {
            reset();
            return false;
        }
        endpointId_ = captureEndpointId;
        // Mandatory Windows Audio requirement: enumerate + GetCount() activates OnSessionCreated notifications.
        return refresh(GetTickCount64(), true);
    }

    bool refresh(ULONGLONG nowTick, bool force = false) {
        if (!manager_) return false;
        const bool dirty = wake_ && wake_->consumeSessionDirty();
        if (!force && !dirty && lastRefreshTick_ != 0 && (nowTick - lastRefreshTick_) < 2000) {
            return true;
        }
        IAudioSessionEnumerator* enumerator = nullptr;
        if (FAILED(manager_->GetSessionEnumerator(&enumerator)) || !enumerator) {
            // AudioSrv may have restarted or the virtual cable reset; drop dead manager so caller re-attaches.
            reset();
            return false;
        }
        clearWatched();
        int count = 0;
        unsigned active = 0;
        if (SUCCEEDED(enumerator->GetCount(&count)) && count > 0) {
            for (int i = 0; i < count; ++i) {
                IAudioSessionControl* control = nullptr;
                if (FAILED(enumerator->GetSession(i, &control)) || !control) continue;
                AudioSessionState state = AudioSessionStateInactive;
                if (SUCCEEDED(control->GetState(&state)) && state == AudioSessionStateActive) ++active;
                if (eventSink_ && SUCCEEDED(control->RegisterAudioSessionNotification(eventSink_))) {
                    watched_.push_back(control);
                } else {
                    control->Release();
                }
            }
        }
        enumerator->Release();
        cachedActive_ = active;
        lastRefreshTick_ = nowTick;
        return true;
    }

    unsigned activeCount() const { return cachedActive_; }
};

} // namespace micfilter::bridge_internal
