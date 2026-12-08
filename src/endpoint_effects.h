#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <cwchar>
#include <sstream>
#include <string>
#include <vector>
#include "shared.h"

namespace micfilter {

enum class UnavailReason { None, Conflict, MissingEffects, AccessError };

struct SlotReport {
    int slot = 0;
    bool composite = false;
    std::wstring category; // "MicFilter", "Microsoft discovery proxy", or "Other effect"
};

struct EndpointEffectsReport {
    bool available = true;
    bool installed = false;
    bool fxKeyPresent = false;
    bool hasDisableSysFx = false;
    bool effectsDisabled = false;
    UnavailReason reason = UnavailReason::None;
    std::wstring status = L"Ready to install";
    std::vector<SlotReport> slots;
};

struct DiagnoseDevice {
    std::wstring friendlyName;
    std::wstring enumerator;
    std::wstring driverInf;
    std::wstring driverProvider;
    EndpointEffectsReport effects;
};

inline bool isOwnClsidText(const wchar_t* text) {
    return text && (
        _wcsicmp(text, kClsidText) == 0 ||
        _wcsicmp(text, L"{54F530A1-D045-4C70-8999-11CF13E0DDAF}") == 0 ||
        _wcsicmp(text, L"{6C78EB4F-8AE4-4461-BE4A-989C7C14C7B2}") == 0);
}

inline bool isMicrosoftDiscoveryProxy(const wchar_t* text) {
    return text && _wcsicmp(text, L"{889C03C8-ABAD-4004-BF0A-BC7BB825E166}") == 0;
}

inline EndpointEffectsReport inspectEndpointEffects(HKEY root, const std::wstring& fxPath, REGSAM wowFlag = KEY_WOW64_64KEY) {
    EndpointEffectsReport report;
    HKEY key = nullptr;
    const auto opened = RegOpenKeyExW(root, fxPath.c_str(), 0, KEY_QUERY_VALUE | wowFlag, &key);
    if (opened == ERROR_FILE_NOT_FOUND) {
        report.available = false;
        report.reason = UnavailReason::MissingEffects;
        report.status = L"Driver does not support Windows audio effects";
        return report;
    }
    if (opened != ERROR_SUCCESS) {
        report.available = false;
        report.reason = UnavailReason::AccessError;
        report.status = L"Windows could not check this input";
        return report;
    }
    report.fxKeyPresent = true;

    DWORD disableValue = 0;
    DWORD disableBytes = sizeof(disableValue);
    if (RegGetValueW(key, nullptr, L"{1da5d803-d492-4edd-8c23-e0c0ffee7f0e},5", RRF_RT_REG_DWORD, nullptr, &disableValue, &disableBytes) == ERROR_SUCCESS) {
        report.hasDisableSysFx = true;
        report.effectsDisabled = (disableValue != 0);
    }

    auto hasValue = [&](const std::wstring& name) {
        DWORD bytes = 0;
        return RegQueryValueExW(key, name.c_str(), nullptr, nullptr, nullptr, &bytes) == ERROR_SUCCESS && bytes > 2;
    };

    // Legacy post-mix (GFX) slot 2 used by MicFilter on legacy endpoints.
    const auto legacyPostMix = L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},2";
    if (hasValue(legacyPostMix)) {
        wchar_t value[128]{};
        DWORD bytes = sizeof(value);
        const auto read = RegGetValueW(key, nullptr, legacyPostMix, RRF_RT_REG_SZ, nullptr, value, &bytes);
        if (read == ERROR_SUCCESS && isOwnClsidText(value)) {
            report.installed = true;
            report.status = L"Already installed - safe to update";
            report.slots.push_back({2, false, L"MicFilter"});
        } else {
            report.available = false;
            report.reason = UnavailReason::Conflict;
            report.status = L"Another audio app manages this input";
            report.slots.push_back({2, false, L"Other effect"});
        }
    }

    // Legacy pre-mix (1) and modern SFX/MFX/EFX slots (5, 6, 7).
    for (int slotIndex : {1, 5, 6, 7}) {
        const auto name = L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d}," + std::to_wstring(slotIndex);
        if (!hasValue(name)) continue;
        wchar_t effect[128]{};
        DWORD effectBytes = sizeof(effect);
        const auto read = RegGetValueW(key, nullptr, name.c_str(), RRF_RT_REG_SZ, nullptr, effect, &effectBytes);
        const bool discoveryOnly = slotIndex == 7 && read == ERROR_SUCCESS && isMicrosoftDiscoveryProxy(effect);
        const bool ownedStream = slotIndex == 5 && read == ERROR_SUCCESS && isOwnClsidText(effect);
        if (ownedStream) {
            report.installed = true;
            if (report.available) report.status = L"Already installed - safe to update";
            report.slots.push_back({slotIndex, false, L"MicFilter"});
        } else if (discoveryOnly) {
            report.slots.push_back({slotIndex, false, L"Microsoft discovery proxy"});
        } else {
            report.available = false;
            report.reason = UnavailReason::Conflict;
            report.status = L"Uses manufacturer audio enhancements";
            report.slots.push_back({slotIndex, false, L"Other effect"});
        }
    }

    // Modern CompositeFX multi-string slots (13, 14, 15).
    for (int slotIndex : {13, 14, 15}) {
        const auto name = L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d}," + std::to_wstring(slotIndex);
        DWORD type = 0, cb = 0;
        const auto probe = RegGetValueW(key, nullptr, name.c_str(), RRF_RT_REG_MULTI_SZ | RRF_RT_REG_SZ, &type, nullptr, &cb);
        if (probe == ERROR_FILE_NOT_FOUND) continue;
        if (probe != ERROR_SUCCESS) {
            if (hasValue(name)) {
                report.available = false;
                report.reason = UnavailReason::Conflict;
                report.status = L"Uses manufacturer audio enhancements";
                report.slots.push_back({slotIndex, true, L"Other effect"});
            }
            continue;
        }
        if (cb <= sizeof(wchar_t)) continue;
        std::vector<wchar_t> buffer(cb / sizeof(wchar_t) + 2, L'\0');
        DWORD readBytes = cb;
        if (RegGetValueW(key, nullptr, name.c_str(), RRF_RT_REG_MULTI_SZ | RRF_RT_REG_SZ, &type, buffer.data(), &readBytes) != ERROR_SUCCESS) {
            report.available = false;
            report.reason = UnavailReason::Conflict;
            report.status = L"Uses manufacturer audio enhancements";
            report.slots.push_back({slotIndex, true, L"Other effect"});
            continue;
        }
        const size_t chars = std::min<size_t>(readBytes / sizeof(wchar_t), buffer.size() - 2);
        buffer[chars] = L'\0';
        buffer[chars + 1] = L'\0';
        for (size_t offset = 0; offset < chars;) {
            const wchar_t* entry = buffer.data() + offset;
            const size_t len = wcslen(entry);
            if (len == 0) {
                ++offset;
                continue;
            }
            const bool discoveryOnly = slotIndex == 15 && isMicrosoftDiscoveryProxy(entry);
            const bool ownedStream = slotIndex == 13 && isOwnClsidText(entry);
            if (ownedStream) {
                report.installed = true;
                if (report.available) report.status = L"Already installed - safe to update";
                report.slots.push_back({slotIndex, true, L"MicFilter"});
            } else if (discoveryOnly) {
                report.slots.push_back({slotIndex, true, L"Microsoft discovery proxy"});
            } else {
                report.available = false;
                report.reason = UnavailReason::Conflict;
                report.status = L"Uses manufacturer audio enhancements";
                report.slots.push_back({slotIndex, true, L"Other effect"});
            }
            offset += len + 1;
        }
    }

    RegCloseKey(key);
    return report;
}

inline std::wstring formatDiagnoseReport(const std::wstring& versionText, const std::wstring& osInfo, const std::vector<DiagnoseDevice>& devices) {
    std::wostringstream out;
    out << L"MicFilter " << versionText << L" - Read-only Windows Audio Diagnostics\n";
    out << L"No registry keys or microphone settings were modified.\n";
    out << L"Privacy note: device GUIDs, container IDs, serial numbers, and third-party CLSIDs are omitted.\n";
    out << L"Review friendly microphone names below before posting publicly (Bluetooth names can include personal names).\n\n";
    out << L"Windows: " << (osInfo.empty() ? L"Unknown" : osInfo) << L"\n";
    out << L"Active capture inputs: " << devices.size() << L"\n";
    for (size_t i = 0; i < devices.size(); ++i) {
        const auto& d = devices[i];
        out << L"\n[" << (i + 1) << L"] " << (d.friendlyName.empty() ? L"(unnamed input)" : d.friendlyName) << L"\n";
        out << L"    Enumerator:      " << (d.enumerator.empty() ? L"(unknown)" : d.enumerator) << L"\n";
        out << L"    Driver INF:      " << (d.driverInf.empty() ? L"(unknown)" : d.driverInf) << L"\n";
        out << L"    Driver provider: " << (d.driverProvider.empty() ? L"(unknown)" : d.driverProvider) << L"\n";
        out << L"    FxProperties:    " << (d.effects.fxKeyPresent ? L"Present" : L"Missing") << L"\n";
        if (d.effects.fxKeyPresent) {
            out << L"    Audio enhancements (Disable_SysFx): ";
            if (!d.effects.hasDisableSysFx) out << L"Not set (enabled by default)\n";
            else out << (d.effects.effectsDisabled ? L"Disabled (1) - enable in Windows Sound settings\n" : L"Enabled (0)\n");
            out << L"    Effect slots:    ";
            if (d.effects.slots.empty()) {
                out << L"(none)\n";
            } else {
                for (size_t s = 0; s < d.effects.slots.size(); ++s) {
                    if (s) out << L", ";
                    out << (d.effects.slots[s].composite ? L"CompositeFX," : L"FX,")
                        << d.effects.slots[s].slot << L"=" << d.effects.slots[s].category;
                }
                out << L"\n";
            }
        }
        out << L"    APO status:      " << d.effects.status << L"\n";
        if (!d.effects.available && (d.effects.reason == UnavailReason::MissingEffects || d.effects.reason == UnavailReason::Conflict)) {
            out << L"    Recommendation:  Use Virtual Microphone mode (MicFilter-Setup.exe --virtual-mic) with a virtual audio cable.\n";
        } else if (d.effects.available && d.effects.effectsDisabled) {
            out << L"    Warning:         Enable Audio Enhancements in Windows Sound settings so Windows runs MicFilter.\n";
        }
    }
    return out.str();
}

} // namespace micfilter
