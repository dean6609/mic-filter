#pragma once
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <vector>

namespace micfilter {

// Portable, platform-neutral logic for Virtual Microphone bridge mode:
// virtual cable ranking, feedback-loop prevention, and on-demand session gating.
struct BridgeEndpointInfo {
    std::string id;
    std::string name;
    std::string containerId;
    std::string interfaceName;
    std::string enumerator;
    std::string topologyTarget;
    bool isDefault = false;
};

namespace bridge_detail {
inline std::string lowerAscii(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}
inline bool containsLower(const std::string& haystackLower, const char* needle) {
    return haystackLower.find(needle) != std::string::npos;
}
// Empty, all-zero, and Windows' base-computer container ({00000000-0000-0000-FFFF-FFFFFFFFFFFF})
// are shared by unrelated onboard devices and root-enumerated virtual drivers, so they cannot
// identify whether two endpoints belong to the same physical or virtual device.
inline bool isNonIdentifyingContainerId(const std::string& text) {
    if (text.empty()) return true;
    const auto lower = lowerAscii(text);
    return lower == "{00000000-0000-0000-0000-000000000000}" ||
           lower == "00000000-0000-0000-0000-000000000000" ||
           lower == "{00000000-0000-0000-ffff-ffffffffffff}" ||
           lower == "00000000-0000-0000-ffff-ffffffffffff";
}
inline bool equalIgnoreCase(const std::string& a, const std::string& b) {
    return !a.empty() && !b.empty() && lowerAscii(a) == lowerAscii(b);
}
} // namespace bridge_detail

// Brand-agnostic check for virtual/loopback audio cables.
// Windows kernel virtual audio cables enumerate under ROOT\MEDIA (or expose root#media in their
// topology target), or carry generic virtual-cable/loopback labels (excluding surround headsets).
inline bool looksLikeVirtualDevice(const BridgeEndpointInfo& endpoint) {
    const auto enumerator = bridge_detail::lowerAscii(endpoint.enumerator);
    if (enumerator == "root" || enumerator == "root\\media") return true;
    const auto topology = bridge_detail::lowerAscii(endpoint.topologyTarget);
    if (bridge_detail::containsLower(topology, "root#media")) return true;
    const auto combined = bridge_detail::lowerAscii(endpoint.name + " " + endpoint.interfaceName);
    if (bridge_detail::containsLower(combined, "cable") ||
        bridge_detail::containsLower(combined, "loopback")) {
        return true;
    }
    if (bridge_detail::containsLower(combined, "virtual") &&
        !bridge_detail::containsLower(combined, "surround") &&
        !bridge_detail::containsLower(combined, "headset") &&
        !bridge_detail::containsLower(combined, "headphone")) {
        return true;
    }
    return false;
}

// Returns true when a capture endpoint and a playback endpoint belong to the same audio adapter
// or virtual loopback pair (so routing capture -> playback would create a feedback loop, OR so
// MicFilter can find a virtual cable's capture side to monitor listener apps).
inline bool sharesAudioDevice(
    const BridgeEndpointInfo& capture,
    const BridgeEndpointInfo& playback,
    const std::string& captureTopologyTarget = {},
    const std::string& playbackTopologyTarget = {}) {
    const std::string& capTopo = !captureTopologyTarget.empty() ? captureTopologyTarget : capture.topologyTarget;
    const std::string& playTopo = !playbackTopologyTarget.empty() ? playbackTopologyTarget : playback.topologyTarget;
    if (bridge_detail::equalIgnoreCase(capTopo, playTopo)) return true;
    if (!bridge_detail::isNonIdentifyingContainerId(capture.containerId) &&
        !bridge_detail::isNonIdentifyingContainerId(playback.containerId) &&
        bridge_detail::equalIgnoreCase(capture.containerId, playback.containerId)) {
        return true;
    }
    if ((looksLikeVirtualDevice(capture) || looksLikeVirtualDevice(playback)) &&
        bridge_detail::equalIgnoreCase(capture.interfaceName, playback.interfaceName)) {
        return true;
    }
    return false;
}

// Orders virtual/loopback playback endpoints first while preserving original order within each group.
inline std::vector<size_t> rankVirtualOutputs(const std::vector<BridgeEndpointInfo>& outputs) {
    std::vector<size_t> virtualIndices, otherIndices;
    virtualIndices.reserve(outputs.size());
    otherIndices.reserve(outputs.size());
    for (size_t i = 0; i < outputs.size(); ++i) {
        if (looksLikeVirtualDevice(outputs[i])) virtualIndices.push_back(i);
        else otherIndices.push_back(i);
    }
    virtualIndices.insert(virtualIndices.end(), otherIndices.begin(), otherIndices.end());
    return virtualIndices;
}

// Deterministic on-demand capture gate:
// - Starts capture immediately when an app listens on the virtual microphone (or keepActive is set).
// - Keeps capture alive for kReleaseDelayMs after the last listener stops to avoid clipping short
//   probes and thrashing Bluetooth hands-free profiles.
class SessionGate {
public:
    static constexpr std::uint64_t kReleaseDelayMs = 1500;

private:
    unsigned activeSessions_ = 0;
    bool keepActive_ = false;
    bool capturing_ = false;
    bool idlePending_ = false;
    std::uint64_t idleSinceMs_ = 0;

public:
    void setKeepActive(bool keepActive, std::uint64_t nowMs) {
        keepActive_ = keepActive;
        update(nowMs);
    }
    void setActiveSessions(unsigned count, std::uint64_t nowMs) {
        activeSessions_ = count;
        update(nowMs);
    }
    bool update(std::uint64_t nowMs) {
        if (keepActive_ || activeSessions_ > 0) {
            capturing_ = true;
            idlePending_ = false;
            return true;
        }
        if (!capturing_) {
            idlePending_ = false;
            return false;
        }
        if (!idlePending_) {
            idlePending_ = true;
            idleSinceMs_ = nowMs;
            return true;
        }
        if (nowMs >= idleSinceMs_ && (nowMs - idleSinceMs_) >= kReleaseDelayMs) {
            capturing_ = false;
            idlePending_ = false;
            return false;
        }
        return true;
    }
    bool capturing() const { return capturing_; }
    unsigned activeSessions() const { return activeSessions_; }
    bool keepActive() const { return keepActive_; }
};

} // namespace micfilter
