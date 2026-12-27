// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "settings_store.h"

#include <nuski/app/application.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nuski::settings {

inline constexpr std::uint64_t kMaxWindowPhysicalAxisPx = 16384;
inline constexpr std::uint64_t kMaxWindowGpuPixels = 64ull * 1024ull * 1024ull;
inline constexpr std::uint32_t kMaxSeedLogicalAxisPx = 2048;
inline constexpr int kStartupRefitWakeMs = 50;
inline constexpr int kStartupRefitExpiryMs = 500;

struct LogicalWindowSize {
    std::uint32_t width = 640;
    std::uint32_t height = 480;

    constexpr bool operator==(const LogicalWindowSize&) const = default;
};

struct WindowSizeBounds {
    std::uint32_t defaultWidth = 640;
    std::uint32_t defaultHeight = 480;
    std::uint32_t minWidth = 240;
    std::uint32_t minHeight = 160;
};

struct SavedWindowState {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool maximized = false;

    constexpr bool operator==(const SavedWindowState&) const = default;
};

struct WindowSeedContext {
    LogicalWindowSize seededNormal{};
    std::optional<SavedWindowState> originalSaved;
    bool truncatedBySeed = false;
};

struct WindowFitResult {
    LogicalWindowSize fittedSize{};
    bool resizeRequested = false;
    bool resizeAccepted = false;
    bool maximizedApplied = false;
    std::shared_ptr<WindowSeedContext> seedContext;
};

namespace detail {

inline double sanitizeWindowScale(float scale) noexcept {
    if (!std::isfinite(scale) || scale <= 0.0f) return 1.0;
    return static_cast<double>(scale);
}

inline std::optional<std::uint64_t> waylandFractionalStep120(double scale) noexcept {
    const double scaled120 = scale * 120.0;
    if (!std::isfinite(scaled120) || scaled120 < 29.5 || scaled120 > 1920.5) return std::nullopt;
    const auto step = static_cast<std::uint64_t>(std::llround(scaled120));
    if (step < 30 || step > 1920) return std::nullopt;
    if (std::fabs(scale - static_cast<double>(step) / 120.0) > 1e-6) return std::nullopt;
    return step;
}

inline std::uint64_t physicalExtentPx(std::uint64_t logical, double scale) noexcept {
    if (const auto step = waylandFractionalStep120(scale)) {
        if (logical > (std::numeric_limits<std::uint64_t>::max() - 60ull) / *step) {
            return std::numeric_limits<std::uint64_t>::max();
        }
        return std::max<std::uint64_t>(1, (logical * *step + 60ull) / 120ull);
    }
    const double scaled = std::round(static_cast<double>(logical) * scale);
    if (!std::isfinite(scaled) || scaled >= kMaxExactInt64Double) {
        return std::numeric_limits<std::uint64_t>::max();
    }
    if (scaled < 1.0) return 1;
    return static_cast<std::uint64_t>(scaled);
}

inline std::uint64_t maxLogicalAxisForScale(double scale) noexcept {
    const double limit = std::floor(static_cast<double>(kMaxWindowPhysicalAxisPx) / scale);
    if (!std::isfinite(limit) ||
        limit >= static_cast<double>(std::numeric_limits<std::uint32_t>::max())) {
        return std::numeric_limits<std::uint32_t>::max();
    }
    std::uint64_t axis = (limit >= 1.0) ? static_cast<std::uint64_t>(limit) : 1;
    while (axis < std::numeric_limits<std::uint32_t>::max() &&
           physicalExtentPx(axis + 1, scale) <= kMaxWindowPhysicalAxisPx) {
        ++axis;
    }
    while (axis > 1 && physicalExtentPx(axis, scale) > kMaxWindowPhysicalAxisPx) {
        --axis;
    }
    return axis;
}

inline std::optional<std::uint64_t> workAreaAxisLimit(float extent) noexcept {
    if (!std::isfinite(extent) || extent <= 0.0f) return std::nullopt;
    const double floored = std::floor(static_cast<double>(extent));
    if (!(floored >= 1.0)) return std::uint64_t{1};
    if (floored >= static_cast<double>(std::numeric_limits<std::uint32_t>::max())) {
        return std::uint64_t{std::numeric_limits<std::uint32_t>::max()};
    }
    return static_cast<std::uint64_t>(floored);
}

inline std::uint64_t clampAxisWithBounds(std::uint64_t desired, std::uint32_t fallback,
                                         std::uint32_t minPx, std::uint64_t maxPx) noexcept {
    const std::uint64_t safeMax = std::max<std::uint64_t>(1, maxPx);
    const std::uint64_t safeMin =
        std::min<std::uint64_t>(std::max<std::uint64_t>(1, minPx), safeMax);
    const std::uint64_t target = (desired > 0) ? desired : std::max<std::uint32_t>(1, fallback);
    return std::clamp(target, safeMin, safeMax);
}

inline bool exceedsGpuPixelBudget(std::uint64_t w, std::uint64_t h, double scale) noexcept {
    const std::uint64_t pw = physicalExtentPx(w, scale);
    const std::uint64_t ph = physicalExtentPx(h, scale);
    return pw > kMaxWindowGpuPixels / std::max<std::uint64_t>(1, ph);
}

inline void applyGpuPixelCap(std::uint64_t& w, std::uint64_t& h,
                             std::uint64_t minW, std::uint64_t minH,
                             double scale) noexcept {
    if (!exceedsGpuPixelBudget(w, h, scale)) return;
    if (exceedsGpuPixelBudget(minW, minH, scale)) {
        minW = 1;
        minH = 1;
    }
    const std::uint64_t extent = std::max(w, h);
    const auto candidateAt = [&](std::uint64_t n) noexcept {
        return LogicalWindowSize{
            static_cast<std::uint32_t>(std::max(minW, (n * w) / extent)),
            static_cast<std::uint32_t>(std::max(minH, (n * h) / extent)),
        };
    };
    std::uint64_t low = 1;
    std::uint64_t high = extent;
    while (low < high) {
        const std::uint64_t mid = (low + high + 1) / 2;
        const auto size = candidateAt(mid);
        if (!exceedsGpuPixelBudget(size.width, size.height, scale)) low = mid;
        else high = mid - 1;
    }
    const auto best = candidateAt(low);
    w = best.width;
    h = best.height;
}

inline bool sameFloat(float a, float b) noexcept {
    if (std::isnan(a) && std::isnan(b)) return true;
    return a == b;
}

inline bool sameRect(gfx::RectF a, gfx::RectF b) noexcept {
    return sameFloat(a.x, b.x) && sameFloat(a.y, b.y) &&
           sameFloat(a.width, b.width) && sameFloat(a.height, b.height);
}

inline bool extractPositiveUint32(const core::JsonValue::Object& obj, std::string_view key,
                                  bool& present, std::uint32_t& out) {
    present = false;
    const auto it = obj.find(std::string(key));
    if (it == obj.end()) return true;
    present = true;
    const auto* value = it->second.getIf<std::int64_t>();
    if (!value || *value < 1 ||
        *value > static_cast<std::int64_t>(std::numeric_limits<std::uint32_t>::max())) {
        return false;
    }
    out = static_cast<std::uint32_t>(*value);
    return true;
}

inline bool extractOptionalBool(const core::JsonValue::Object& obj, std::string_view key,
                                bool& present, bool& out) {
    present = false;
    const auto it = obj.find(std::string(key));
    if (it == obj.end()) return true;
    present = true;
    const auto* value = it->second.getIf<bool>();
    if (!value) return false;
    out = *value;
    return true;
}

inline bool validWindowFieldPresence(bool hasW, bool hasH, bool hasMax) noexcept {
    if (hasW != hasH) return false;
    return hasW || !hasMax;
}

inline bool parseWindowEntry(const core::JsonValue& entry,
                             std::optional<SavedWindowState>& stateOut) {
    stateOut.reset();
    const auto* obj = entry.getIf<core::JsonValue::Object>();
    if (!obj) return false;
    bool hasW = false;
    bool hasH = false;
    bool hasMax = false;
    SavedWindowState state;
    if (!extractPositiveUint32(*obj, "width", hasW, state.width) ||
        !extractPositiveUint32(*obj, "height", hasH, state.height) ||
        !extractOptionalBool(*obj, "maximized", hasMax, state.maximized)) {
        return false;
    }
    if (!validWindowFieldPresence(hasW, hasH, hasMax)) return false;
    if (hasW) stateOut = state;
    return true;
}

inline bool parseWindowStateMap(const core::JsonValue::Object& windowsObj,
                                std::map<std::string, SavedWindowState>& out) {
    out.clear();
    for (const auto& [windowId, entry] : windowsObj) {
        std::optional<SavedWindowState> parsed;
        if (windowId.empty() || !parseWindowEntry(entry, parsed)) {
            out.clear();
            return false;
        }
        if (parsed) out.emplace(windowId, *parsed);
    }
    return true;
}

struct ParsedWindowStateDoc {
    LoadState state = LoadState::Malformed;
    std::map<std::string, SavedWindowState> windows;
    core::JsonValue::Object retained;
    bool lossyLargeInteger = false;
    std::string error;
};

inline ParsedWindowStateDoc parseWindowStateRoot(const core::JsonValue::Object& rootObj,
                                                 bool lossyDouble) {
    ParsedWindowStateDoc doc;
    doc.lossyLargeInteger = lossyDouble;
    const auto verIt = rootObj.find("version");
    if (verIt == rootObj.end()) {
        doc.error = "Malformed window state object (missing version)";
        return doc;
    }
    const auto* ver = verIt->second.getIf<std::int64_t>();
    if (!ver || *ver < 1) {
        doc.error = "Invalid window state version field";
        return doc;
    }
    if (*ver > 1) {
        doc.state = LoadState::UnsupportedNewerVersion;
        doc.error = "Window state file uses unsupported newer version";
        return doc;
    }
    const auto winIt = rootObj.find("windows");
    const auto* winObj = (winIt != rootObj.end())
                             ? winIt->second.getIf<core::JsonValue::Object>()
                             : nullptr;
    if (!winObj || !parseWindowStateMap(*winObj, doc.windows)) {
        doc.error = "Malformed v1 window state map";
        return doc;
    }
    doc.retained = rootObj;
    doc.state = LoadState::Loaded;
    return doc;
}

inline ParsedWindowStateDoc parseWindowStateJson(std::string_view bytes) {
    ParsedWindowStateDoc doc;
    core::JsonParseOptions parseOpts;
    parseOpts.rejectDuplicateKeys = true;
    parseOpts.maxDepth = kMaxJsonDepth;
    core::ParseError parseErr;
    auto parsed = core::JsonValue::parse(bytes, parseOpts, &parseErr);
    if (!parsed) {
        doc.error = parseErr.message.empty() ? "Malformed JSON" : parseErr.message;
        return doc;
    }
    const auto* rootObj = parsed->getIf<core::JsonValue::Object>();
    if (!rootObj) {
        doc.error = "Window state root must be a JSON object";
        return doc;
    }
    return parseWindowStateRoot(*rootObj, hasLossyIntegralDouble(*parsed));
}

inline std::uint64_t desiredAxisDimension(std::uint32_t savedPx, std::uint32_t currentPx,
                                          std::uint32_t defaultPx) noexcept {
    if (savedPx > 0) return savedPx;
    return (currentPx > 0) ? currentPx : defaultPx;
}

inline core::JsonValue::Object mergeWindowStateObject(const core::JsonValue::Object& base,
                                                      std::string_view windowId,
                                                      const SavedWindowState& state) {
    core::JsonValue::Object root = base;
    root["version"] = std::int64_t{1};
    core::JsonValue::Object windows;
    if (const auto it = root.find("windows"); it != root.end()) {
        if (const auto* existing = it->second.getIf<core::JsonValue::Object>()) {
            windows = *existing;
        }
    }
    const std::string key(windowId);
    core::JsonValue::Object entry;
    if (const auto it = windows.find(key); it != windows.end()) {
        if (const auto* existing = it->second.getIf<core::JsonValue::Object>()) {
            entry = *existing;
        }
    }
    entry["width"] = static_cast<std::int64_t>(state.width);
    entry["height"] = static_cast<std::int64_t>(state.height);
    entry["maximized"] = state.maximized;
    windows[key] = core::JsonValue(std::move(entry));
    root["windows"] = core::JsonValue(std::move(windows));
    return root;
}

} // namespace detail

[[nodiscard]] inline LogicalWindowSize clampLogicalWindowSize(
    std::uint64_t desiredWidth, std::uint64_t desiredHeight,
    const WindowSizeBounds& bounds,
    std::optional<gfx::RectF> workArea = std::nullopt,
    float scale = 1.0f) noexcept {
    const double safeScale = detail::sanitizeWindowScale(scale);
    const std::uint64_t axisCap = detail::maxLogicalAxisForScale(safeScale);
    std::uint64_t maxW = axisCap;
    std::uint64_t maxH = axisCap;
    if (workArea) {
        if (const auto waW = detail::workAreaAxisLimit(workArea->width)) {
            maxW = std::min(maxW, *waW);
        }
        if (const auto waH = detail::workAreaAxisLimit(workArea->height)) {
            maxH = std::min(maxH, *waH);
        }
    }
    const std::uint64_t safeMinW =
        std::min<std::uint64_t>(std::max<std::uint64_t>(1, bounds.minWidth), maxW);
    const std::uint64_t safeMinH =
        std::min<std::uint64_t>(std::max<std::uint64_t>(1, bounds.minHeight), maxH);
    std::uint64_t w =
        detail::clampAxisWithBounds(desiredWidth, bounds.defaultWidth, bounds.minWidth, maxW);
    std::uint64_t h =
        detail::clampAxisWithBounds(desiredHeight, bounds.defaultHeight, bounds.minHeight, maxH);
    detail::applyGpuPixelCap(w, h, safeMinW, safeMinH, safeScale);
    return {static_cast<std::uint32_t>(std::max<std::uint64_t>(1, w)),
            static_cast<std::uint32_t>(std::max<std::uint64_t>(1, h))};
}

class WindowStateStore {
    struct InMemoryTag {};

    explicit WindowStateStore(InMemoryTag) : inMemory_(true) {}

public:
    WindowStateStore() : WindowStateStore(detail::defaultProfileDir(), DurableIoOps{}) {}

    explicit WindowStateStore(DurableIoOps ops)
        : WindowStateStore(detail::defaultProfileDir(), std::move(ops)) {}

    explicit WindowStateStore(std::filesystem::path profileDir, DurableIoOps ops = {})
        : ops_(std::move(ops)) {
        if (!detail::isValidAbsoluteDir(profileDir)) {
            pathInvalid_ = true;
            loadState_ = LoadState::Inaccessible;
            loadError_ = "Profile directory must be an absolute path";
            return;
        }
        profileDir_ = std::move(profileDir);
        statePath_ = profileDir_ / "window-state.json";
        lockPath_ = profileDir_ / "window-state.json.lock";
    }

    [[nodiscard]] static WindowStateStore inMemory() {
        return WindowStateStore(InMemoryTag{});
    }

    [[nodiscard]] bool isInMemory() const noexcept { return inMemory_; }
    [[nodiscard]] LoadState loadState() const noexcept { return loadState_; }
    [[nodiscard]] const std::filesystem::path& profileDir() const noexcept { return profileDir_; }
    [[nodiscard]] const std::filesystem::path& statePath() const noexcept { return statePath_; }
    [[nodiscard]] const std::filesystem::path& lockPath() const noexcept { return lockPath_; }
    [[nodiscard]] const std::string& loadError() const noexcept { return loadError_; }
    [[nodiscard]] const std::string& durabilityError() const noexcept { return durabilityError_; }
    [[nodiscard]] const std::string& lastError() const noexcept {
        return !loadError_.empty() ? loadError_ : durabilityError_;
    }
    [[nodiscard]] bool hasPendingDurabilitySync() const noexcept {
        return !pendingSyncDirs_.empty();
    }
    [[nodiscard]] const std::vector<std::filesystem::path>& pendingSyncDirs() const noexcept {
        return pendingSyncDirs_;
    }
    [[nodiscard]] const std::map<std::string, SavedWindowState>& windows() const noexcept {
        return windows_;
    }

    [[nodiscard]] std::optional<SavedWindowState> stateFor(std::string_view windowId) const {
        const auto it = windows_.find(std::string(windowId));
        if (it == windows_.end()) return std::nullopt;
        return it->second;
    }

    [[nodiscard]] bool isReadOnly() const noexcept {
        if (inMemory_) return false;
        if (pathInvalid_ || lossyLargeInteger_) return true;
        return loadState_ != LoadState::Missing && loadState_ != LoadState::Loaded;
    }

    void setLockTimeoutMs(int timeoutMs) noexcept { lockTimeoutMs_ = timeoutMs; }
    void setIoOps(DurableIoOps ops) { ops_ = std::move(ops); }

    LoadState load() {
        if (inMemory_) {
            pendingSyncDirs_.clear();
            loadError_.clear();
            durabilityError_.clear();
            return loadState_;
        }
        lossyLargeInteger_ = false;
        windows_.clear();
        retainedRoot_.clear();
        if (pathInvalid_) {
            pendingSyncDirs_.clear();
            loadState_ = LoadState::Inaccessible;
            loadError_ = "Profile directory must be an absolute path";
            durabilityError_.clear();
            return loadState_;
        }
        retryExistingPendingSyncs();
        return loadFromDisk();
    }

    SaveResult save(std::string_view windowId, const SavedWindowState& state) {
        if (windowId.empty()) {
            return {SaveStatus::FailedBeforeReplace, "Window ID must not be empty", {}, {}};
        }
        if (state.width == 0 || state.height == 0) {
            return {SaveStatus::FailedBeforeReplace, "Window dimensions must be positive", {}, {}};
        }
        if (inMemory_) return saveInMemory(windowId, state);
        if (isReadOnly()) {
            return {SaveStatus::ReadOnlyBlocked,
                    loadError_.empty() ? "Window state file is read-only" : loadError_, {}, {}};
        }
        return writeMergedWithLock(windowId, state);
    }

    SaveResult retryDurabilitySync() {
        if (inMemory_ || pendingSyncDirs_.empty()) {
            durabilityError_.clear();
            return {SaveStatus::Durable, {}, {}, {}};
        }
        auto retry = retryDirSyncs(pendingSyncDirs_, ops_);
        pendingSyncDirs_ = retry.pendingSyncDirs;
        if (retry.durable()) {
            durabilityError_.clear();
            return {SaveStatus::Durable, {}, {}, {}};
        }
        durabilityError_ = retry.error;
        return {SaveStatus::ReplacedSyncFailed, std::move(retry.error), pendingSyncDirs_, {}};
    }

private:
    void retryExistingPendingSyncs() {
        if (pendingSyncDirs_.empty()) {
            durabilityError_.clear();
            return;
        }
        auto retry = retryDirSyncs(pendingSyncDirs_, ops_);
        pendingSyncDirs_ = std::move(retry.pendingSyncDirs);
        durabilityError_ = retry.durable() ? std::string{} : std::move(retry.error);
    }

    void recordPendingSyncs(const std::vector<std::filesystem::path>& dirs,
                            const std::string& err) {
        if (dirs.empty()) return;
        detail::mergePendingDirs(pendingSyncDirs_, dirs);
        if (durabilityError_.empty() && !err.empty()) {
            durabilityError_ = err;
        }
    }

    LoadState loadFromDisk() {
        std::string lockErr;
        if (!detail::validateLockPath(lockPath_, lockErr)) {
            loadState_ = LoadState::Inaccessible;
            loadError_ = std::move(lockErr);
            return loadState_;
        }
        const auto raw = detail::readSettingsFileBounded(statePath_, kMaxSettingsBytes);
        if (raw.kind != detail::FileReadKind::Ok) {
            return applyReadFailure(raw);
        }
        return applyParsedDocument(detail::parseWindowStateJson(raw.bytes));
    }

    LoadState applyReadFailure(const detail::FileReadResult& raw) {
        windows_.clear();
        retainedRoot_.clear();
        loadError_ = raw.error;
        switch (raw.kind) {
        case detail::FileReadKind::Missing: loadState_ = LoadState::Missing; break;
        case detail::FileReadKind::Oversized: loadState_ = LoadState::Oversized; break;
        case detail::FileReadKind::SymlinkReadOnly: loadState_ = LoadState::SymlinkReadOnly; break;
        case detail::FileReadKind::Inaccessible:
        case detail::FileReadKind::Ok: loadState_ = LoadState::Inaccessible; break;
        }
        return loadState_;
    }

    LoadState applyParsedDocument(detail::ParsedWindowStateDoc doc) {
        loadState_ = doc.state;
        if (doc.state == LoadState::Loaded) {
            windows_ = std::move(doc.windows);
            retainedRoot_ = std::move(doc.retained);
        } else {
            windows_.clear();
            retainedRoot_.clear();
        }
        lossyLargeInteger_ = doc.lossyLargeInteger;
        if (lossyLargeInteger_ && doc.error.empty()) {
            loadError_ = "Window state file contains a high-precision number and is read-only";
        } else {
            loadError_ = std::move(doc.error);
        }
        return loadState_;
    }

    SaveResult saveInMemory(std::string_view windowId, const SavedWindowState& state) {
        retainedRoot_ = detail::mergeWindowStateObject(retainedRoot_, windowId, state);
        windows_[std::string(windowId)] = state;
        loadState_ = LoadState::Loaded;
        loadError_.clear();
        durabilityError_.clear();
        return {SaveStatus::Durable, {}, {}, {}};
    }

    bool loadMergeBaseUnderLock(core::JsonValue::Object& baseOut,
                                std::map<std::string, SavedWindowState>& windowsOut,
                                SaveStatus& failureStatus, std::string& error) {
        baseOut.clear();
        windowsOut.clear();
        const auto raw = detail::readSettingsFileBounded(statePath_, kMaxSettingsBytes);
        if (raw.kind == detail::FileReadKind::Missing) return true;
        if (raw.kind != detail::FileReadKind::Ok) {
            applyReadFailure(raw);
            failureStatus = SaveStatus::ReadOnlyBlocked;
            error = loadError_;
            return false;
        }
        auto parsed = detail::parseWindowStateJson(raw.bytes);
        if (parsed.state != LoadState::Loaded || parsed.lossyLargeInteger) {
            applyParsedDocument(std::move(parsed));
            failureStatus = SaveStatus::ReadOnlyBlocked;
            error = loadError_;
            return false;
        }
        baseOut = std::move(parsed.retained);
        windowsOut = std::move(parsed.windows);
        return true;
    }

    void reconcilePendingSyncs(DurableWriteResult& writeRes,
                               const std::vector<std::filesystem::path>& ancestorSyncFails,
                               const std::string& ancestorErr) {
        detail::mergePendingDirs(writeRes.pendingSyncDirs, ancestorSyncFails);
        if (writeRes.error.empty() && !ancestorSyncFails.empty()) {
            writeRes.error = ancestorErr;
        }
        const auto priorToRetry =
            detail::filterUnlistedPaths(pendingSyncDirs_, writeRes.pendingSyncDirs);
        if (!priorToRetry.empty()) {
            auto priorRetry = retryDirSyncs(priorToRetry, ops_);
            detail::mergePendingDirs(writeRes.pendingSyncDirs, priorRetry.pendingSyncDirs);
            if (writeRes.error.empty() && !priorRetry.error.empty()) {
                writeRes.error = std::move(priorRetry.error);
            }
        }
        if (!writeRes.pendingSyncDirs.empty()) {
            writeRes.status = DurableWriteStatus::ReplacedSyncFailed;
        }
    }

    SaveResult commitWrite(std::map<std::string, SavedWindowState> mergedWindows,
                           core::JsonValue::Object nextRoot, const std::string& bytes,
                           const std::vector<std::filesystem::path>& ancestorSyncFails,
                           const std::string& ancestorErr) {
        auto writeRes = writeFileDurable(statePath_, bytes, ops_);
        if (!writeRes.replaced()) {
            recordPendingSyncs(ancestorSyncFails, ancestorErr);
            recordPendingSyncs(writeRes.pendingSyncDirs, writeRes.error);
            return {SaveStatus::FailedBeforeReplace, std::move(writeRes.error),
                    pendingSyncDirs_, {}};
        }
        reconcilePendingSyncs(writeRes, ancestorSyncFails, ancestorErr);
        windows_ = std::move(mergedWindows);
        retainedRoot_ = std::move(nextRoot);
        loadState_ = LoadState::Loaded;
        lossyLargeInteger_ = false;
        loadError_.clear();
        pendingSyncDirs_ = writeRes.pendingSyncDirs;
        durabilityError_ = writeRes.error;
        const auto status = writeRes.durable() ? SaveStatus::Durable
                                               : SaveStatus::ReplacedSyncFailed;
        return {status, std::move(writeRes.error), pendingSyncDirs_, {}};
    }

    SaveResult mergeAndCommitUnderLock(std::string_view windowId, const SavedWindowState& state,
                                       const std::vector<std::filesystem::path>& ancestorSyncFails,
                                       const std::string& ancestorErr) {
        core::JsonValue::Object baseRoot;
        std::map<std::string, SavedWindowState> mergedWindows;
        SaveStatus failStatus = SaveStatus::FailedBeforeReplace;
        std::string failErr;
        if (!loadMergeBaseUnderLock(baseRoot, mergedWindows, failStatus, failErr)) {
            recordPendingSyncs(ancestorSyncFails, ancestorErr);
            return {failStatus, std::move(failErr), pendingSyncDirs_, {}};
        }
        auto nextRoot = detail::mergeWindowStateObject(baseRoot, windowId, state);
        auto bytes = detail::serializeBounded(core::JsonValue(nextRoot), failStatus, failErr);
        if (!bytes) {
            recordPendingSyncs(ancestorSyncFails, ancestorErr);
            return {failStatus, std::move(failErr), pendingSyncDirs_, {}};
        }
        mergedWindows[std::string(windowId)] = state;
        return commitWrite(std::move(mergedWindows), std::move(nextRoot), *bytes,
                           ancestorSyncFails, ancestorErr);
    }

    SaveResult writeMergedWithLock(std::string_view windowId, const SavedWindowState& state) {
        auto dirRes = ensureDirectoryChain(profileDir_, ops_);
        if (!dirRes.ok) {
            recordPendingSyncs(dirRes.failedSyncDirs, dirRes.syncError);
            return {SaveStatus::FailedBeforeReplace, std::move(dirRes.error),
                    pendingSyncDirs_, {}};
        }
        core::FileLock lock(lockPath_);
        SaveStatus lockFail = SaveStatus::FailedBeforeReplace;
        std::string lockErr;
        if (!detail::acquireSettingsLock(lockPath_, lockTimeoutMs_, lock, lockFail, lockErr)) {
            recordPendingSyncs(dirRes.failedSyncDirs, dirRes.syncError);
            if (lockFail == SaveStatus::ReadOnlyBlocked) {
                loadState_ = LoadState::Inaccessible;
                loadError_ = lockErr;
            }
            return {lockFail, std::move(lockErr), pendingSyncDirs_, {}};
        }
        auto result =
            mergeAndCommitUnderLock(windowId, state, dirRes.failedSyncDirs, dirRes.syncError);
        lock.unlock();
        return result;
    }

    DurableIoOps ops_;
    std::filesystem::path profileDir_;
    std::filesystem::path statePath_;
    std::filesystem::path lockPath_;
    std::map<std::string, SavedWindowState> windows_;
    core::JsonValue::Object retainedRoot_;
    std::vector<std::filesystem::path> pendingSyncDirs_;
    LoadState loadState_ = LoadState::Missing;
    std::string loadError_;
    std::string durabilityError_;
    int lockTimeoutMs_ = kLockTimeoutMs;
    bool inMemory_ = false;
    bool pathInvalid_ = false;
    bool lossyLargeInteger_ = false;
};

[[nodiscard]] inline WindowStateStore defaultWindowStateStoreFor(
    const SettingsStore& settingsStore) {
    if (settingsStore.isInMemory()) return WindowStateStore::inMemory();
    return WindowStateStore(settingsStore.profileDir());
}

[[nodiscard]] inline bool isFloatingWindowState(const window::WindowStateEvent& st) noexcept {
    return !st.maximized && !st.fullscreen && !st.minimized;
}

namespace detail {

[[nodiscard]] inline std::optional<std::uint32_t> roundedPositiveUint32(float value) noexcept {
    if (!std::isfinite(value)) return std::nullopt;
    const double rounded = std::round(static_cast<double>(value));
    if (!(rounded >= 1.0) ||
        rounded > static_cast<double>(std::numeric_limits<std::uint32_t>::max())) {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(rounded);
}

[[nodiscard]] inline bool shouldRestoreSeedTruncatedNormal(
    const SavedWindowState& captured,
    const WindowSeedContext* seedContext) noexcept {
    return seedContext && seedContext->truncatedBySeed && seedContext->originalSaved &&
           captured.width == seedContext->seededNormal.width &&
           captured.height == seedContext->seededNormal.height;
}

[[nodiscard]] inline std::optional<LogicalWindowSize> pendingFitSize(
    const window::Window& win, const WindowFitResult& fit) noexcept {
    if (!fit.resizeRequested || !fit.resizeAccepted) return std::nullopt;
    if (win.logicalWidth() == fit.fittedSize.width &&
        win.logicalHeight() == fit.fittedSize.height) {
        return std::nullopt;
    }
    return fit.fittedSize;
}

} // namespace detail

[[nodiscard]] inline std::optional<SavedWindowState> captureWindowState(
    const window::Window& win,
    const WindowSeedContext* seedContext = nullptr) noexcept {
    const auto normal = win.normalLogicalSize();
    const auto width = detail::roundedPositiveUint32(normal.width);
    const auto height = detail::roundedPositiveUint32(normal.height);
    if (!width || !height) return std::nullopt;
    SavedWindowState out{*width, *height, win.presentationState().maximized};
    if (detail::shouldRestoreSeedTruncatedNormal(out, seedContext)) {
        out.width = seedContext->originalSaved->width;
        out.height = seedContext->originalSaved->height;
    }
    return out;
}

namespace detail {

[[nodiscard]] inline bool actualPhysicalOversized(const window::Window& win) noexcept {
    const std::uint64_t pw = win.physicalWidth();
    const std::uint64_t ph = win.physicalHeight();
    if (pw > kMaxWindowPhysicalAxisPx || ph > kMaxWindowPhysicalAxisPx) return true;
    return ph > 0 && pw > kMaxWindowGpuPixels / ph;
}

[[nodiscard]] inline float effectiveClampScale(const window::Window& win, float curScale,
                                               std::uint32_t curW, std::uint32_t curH,
                                               bool oversized) noexcept {
    if (!oversized || curW == 0 || curH == 0) return curScale;
    const double ratioW =
        static_cast<double>(win.physicalWidth()) / static_cast<double>(curW);
    const double ratioH =
        static_cast<double>(win.physicalHeight()) / static_cast<double>(curH);
    const double effective = std::max(sanitizeWindowScale(curScale), std::max(ratioW, ratioH));
    if (!std::isfinite(effective)) return curScale;
    return static_cast<float>(effective);
}

[[nodiscard]] inline LogicalWindowSize nudgeOversizedResult(LogicalWindowSize clamped,
                                                            std::uint32_t curW,
                                                            std::uint32_t curH,
                                                            bool oversized) noexcept {
    if (!oversized || clamped.width != curW || clamped.height != curH) return clamped;
    if (clamped.width >= clamped.height && clamped.width > 1) {
        --clamped.width;
    } else if (clamped.height > 1) {
        --clamped.height;
    }
    return clamped;
}

[[nodiscard]] inline std::shared_ptr<WindowSeedContext> makeWindowSeedContext(
    const window::Window& win, LogicalWindowSize fallbackSize,
    const SavedWindowState* saved) {
    auto ctx = std::make_shared<WindowSeedContext>();
    if (const auto captured = captureWindowState(win)) {
        ctx->seededNormal = {captured->width, captured->height};
    } else {
        ctx->seededNormal = fallbackSize;
    }
    if (saved) {
        ctx->originalSaved = *saved;
        ctx->truncatedBySeed =
            saved->width > ctx->seededNormal.width ||
            saved->height > ctx->seededNormal.height;
    }
    return ctx;
}

} // namespace detail

[[nodiscard]] inline bool refitWindowIfOversized(window::Window& win,
                                                 const WindowSizeBounds& bounds) {
    if (win.isClosed() || !isFloatingWindowState(win.presentationState())) return false;
    const std::uint32_t curW = win.logicalWidth();
    const std::uint32_t curH = win.logicalHeight();
    if (curW == 0 || curH == 0) return false;
    const auto clamped =
        clampLogicalWindowSize(curW, curH, bounds, win.availableWorkArea(), win.scale());
    if (curW <= clamped.width && curH <= clamped.height) return false;
    return win.requestSize(clamped.width, clamped.height);
}

struct StartupRefitGuard {
    app::WindowSession* session = nullptr;
    WeakRef<ui::Widget> root;
    std::optional<SavedWindowState> saved;
    WindowSizeBounds bounds{};
    LogicalWindowSize expectedSize{};
    std::optional<LogicalWindowSize> pendingRequest;
    std::shared_ptr<WindowSeedContext> seedContext;
    EventLoop* loop = nullptr;
    EventLoop::TimerId wakeTimer = 0;
    EventLoop::TimerId expiryTimer = 0;
    float lastScale = 1.0f;
    gfx::RectF lastWorkArea{};
    std::uint32_t remaining = 2;

    StartupRefitGuard() = default;
    StartupRefitGuard(const StartupRefitGuard&) = delete;
    StartupRefitGuard& operator=(const StartupRefitGuard&) = delete;

    StartupRefitGuard(StartupRefitGuard&& other) noexcept
        : session(std::exchange(other.session, nullptr)),
          root(std::move(other.root)),
          saved(other.saved),
          bounds(other.bounds),
          expectedSize(other.expectedSize),
          pendingRequest(other.pendingRequest),
          seedContext(std::move(other.seedContext)),
          loop(std::exchange(other.loop, nullptr)),
          wakeTimer(std::exchange(other.wakeTimer, 0)),
          expiryTimer(std::exchange(other.expiryTimer, 0)),
          lastScale(other.lastScale),
          lastWorkArea(other.lastWorkArea),
          remaining(std::exchange(other.remaining, 0)) {}

    StartupRefitGuard& operator=(StartupRefitGuard&& other) noexcept {
        if (this == &other) return *this;
        cancelTimers();
        session = std::exchange(other.session, nullptr);
        root = std::move(other.root);
        saved = other.saved;
        bounds = other.bounds;
        expectedSize = other.expectedSize;
        pendingRequest = other.pendingRequest;
        seedContext = std::move(other.seedContext);
        loop = std::exchange(other.loop, nullptr);
        wakeTimer = std::exchange(other.wakeTimer, 0);
        expiryTimer = std::exchange(other.expiryTimer, 0);
        lastScale = other.lastScale;
        lastWorkArea = other.lastWorkArea;
        remaining = std::exchange(other.remaining, 0);
        return *this;
    }

    ~StartupRefitGuard() { cancelTimers(); }

    void cancelTimers() noexcept {
        if (!loop) {
            wakeTimer = 0;
            expiryTimer = 0;
            return;
        }
        if (wakeTimer != 0) {
            const auto id = std::exchange(wakeTimer, 0);
            (void)loop->cancelTimer(id);
        }
        if (expiryTimer != 0) {
            const auto id = std::exchange(expiryTimer, 0);
            (void)loop->cancelTimer(id);
        }
    }

    void expire() noexcept {
        remaining = 0;
        cancelTimers();
    }

    void clearTruncatedIfResolved(LogicalWindowSize size) noexcept {
        if (!seedContext || !seedContext->truncatedBySeed) return;
        if (!seedContext->originalSaved ||
            (size.width >= seedContext->originalSaved->width &&
             size.height >= seedContext->originalSaved->height)) {
            seedContext->truncatedBySeed = false;
        }
    }

    bool shouldSkip(window::Window* win) noexcept {
        if (!win || win->isClosed() || remaining == 0) {
            expire();
            return true;
        }
        if (!isFloatingWindowState(win->presentationState())) {
            expire();
            return true;
        }
        return false;
    }

    bool matchesTrackedSize(std::uint32_t curW, std::uint32_t curH) const noexcept {
        if (curW == expectedSize.width && curH == expectedSize.height) return true;
        return pendingRequest &&
               curW == pendingRequest->width && curH == pendingRequest->height;
    }

    void syncPendingRequest(std::uint32_t curW, std::uint32_t curH) noexcept {
        if (pendingRequest &&
            curW == pendingRequest->width && curH == pendingRequest->height) {
            expectedSize = *pendingRequest;
            pendingRequest.reset();
            clearTruncatedIfResolved(expectedSize);
        }
    }

    LogicalWindowSize desiredDimensions(std::uint32_t curW, std::uint32_t curH) const noexcept {
        const std::uint32_t savedW = saved ? saved->width : 0u;
        const std::uint32_t savedH = saved ? saved->height : 0u;
        return {
            static_cast<std::uint32_t>(
                detail::desiredAxisDimension(savedW, curW, bounds.defaultWidth)),
            static_cast<std::uint32_t>(
                detail::desiredAxisDimension(savedH, curH, bounds.defaultHeight)),
        };
    }

    void requestTrackedSize(window::Window& win, LogicalWindowSize target) {
        pendingRequest = target;
        const bool accepted = win.requestSize(target.width, target.height);
        if (win.logicalWidth() == target.width && win.logicalHeight() == target.height) {
            expectedSize = target;
            pendingRequest.reset();
            lastScale = win.scale();
            lastWorkArea = win.availableWorkArea();
            clearTruncatedIfResolved(target);
        } else if (!accepted) {
            pendingRequest.reset();
        }
        if (--remaining == 0) cancelTimers();
    }

    void clearTruncatedIfNormalChanged(const window::Window& win) noexcept {
        if (!seedContext || !seedContext->truncatedBySeed) return;
        const auto normal = captureWindowState(win);
        if (!normal ||
            normal->width != seedContext->seededNormal.width ||
            normal->height != seedContext->seededNormal.height) {
            seedContext->truncatedBySeed = false;
        }
    }

    void trackSeedNormalIfExpired(const window::Window* win) noexcept {
        if (seedContext && seedContext->truncatedBySeed && win && !win->isClosed()) {
            clearTruncatedIfNormalChanged(*win);
        }
    }

    bool shouldRefitNow(bool oversized, float curScale,
                        gfx::RectF curWorkArea) const noexcept {
        if (oversized) return true;
        return !detail::sameFloat(curScale, lastScale) ||
               !detail::sameRect(curWorkArea, lastWorkArea);
    }

    void onWindowFrame(window::Window* win) {
        if (remaining == 0) {
            trackSeedNormalIfExpired(win);
            return;
        }
        if (shouldSkip(win)) return;
        const std::uint32_t curW = win->logicalWidth();
        const std::uint32_t curH = win->logicalHeight();
        if (!matchesTrackedSize(curW, curH)) {
            clearTruncatedIfNormalChanged(*win);
            expire();
            return;
        }
        syncPendingRequest(curW, curH);
        const float curScale = win->scale();
        const gfx::RectF curWorkArea = win->availableWorkArea();
        const bool oversized = detail::actualPhysicalOversized(*win);
        if (!shouldRefitNow(oversized, curScale, curWorkArea)) return;
        lastScale = curScale;
        lastWorkArea = curWorkArea;
        const auto desired = desiredDimensions(curW, curH);
        const float effectiveScale =
            detail::effectiveClampScale(*win, curScale, curW, curH, oversized);
        const auto clamped = detail::nudgeOversizedResult(
            clampLogicalWindowSize(desired.width, desired.height, bounds, curWorkArea,
                                   effectiveScale),
            curW, curH, oversized);
        if (clamped.width != curW || clamped.height != curH) {
            requestTrackedSize(*win, clamped);
        }
    }

    void onFrame() {
        if (!root.alive() || !session) {
            expire();
            return;
        }
        onWindowFrame(session->context().window);
    }
};

[[nodiscard]] inline StartupRefitGuard makeStartupRefitGuard(
    const window::Window& win, std::optional<SavedWindowState> saved,
    WindowSizeBounds bounds,
    std::optional<LogicalWindowSize> initialPending = std::nullopt,
    std::shared_ptr<WindowSeedContext> seedContext = nullptr) {
    StartupRefitGuard guard;
    guard.saved = saved;
    guard.bounds = bounds;
    guard.expectedSize = LogicalWindowSize{win.logicalWidth(), win.logicalHeight()};
    guard.pendingRequest = initialPending;
    guard.seedContext = std::move(seedContext);
    guard.lastScale = win.scale();
    guard.lastWorkArea = win.availableWorkArea();
    guard.remaining = 2;
    return guard;
}

inline void installStartupRefitGuard(
    app::WindowSession& session, std::optional<SavedWindowState> saved,
    WindowSizeBounds bounds,
    std::optional<LogicalWindowSize> initialPending = std::nullopt,
    std::shared_ptr<WindowSeedContext> seedContext = nullptr) {
    auto* win = session.context().window;
    if (!win) return;
    auto guard = std::make_shared<StartupRefitGuard>(
        makeStartupRefitGuard(*win, saved, bounds, initialPending, std::move(seedContext)));
    guard->session = &session;
    guard->root = WeakRef<ui::Widget>(session.root());
    if (EventLoop* loop = session.context().loop) {
        guard->loop = loop;
        const std::weak_ptr<StartupRefitGuard> weakGuard = guard;
        guard->wakeTimer = loop->addTimer(kStartupRefitWakeMs, false, [weakGuard] {
            if (auto g = weakGuard.lock()) {
                g->wakeTimer = 0;
                g->onFrame();
            }
        });
        guard->expiryTimer = loop->addTimer(kStartupRefitExpiryMs, false, [weakGuard] {
            if (auto g = weakGuard.lock()) {
                g->expiryTimer = 0;
                g->expire();
            }
        });
    }
    auto previous = std::move(session.onFrame);
    session.onFrame = [guard = std::move(guard),
                       previous = std::move(previous)](const app::FrameReport& report) {
        guard->onFrame();
        if (previous) previous(report);
    };
}

inline void seedWindowConfig(window::WindowConfig& config, const SavedWindowState* saved,
                             const WindowSizeBounds& bounds) noexcept {
    const SavedWindowState effective = saved ? *saved : SavedWindowState{};
    const std::uint32_t seedMinW = std::clamp<std::uint32_t>(
        bounds.minWidth, 1u, kMaxSeedLogicalAxisPx);
    const std::uint32_t seedMinH = std::clamp<std::uint32_t>(
        bounds.minHeight, 1u, kMaxSeedLogicalAxisPx);
    WindowSizeBounds seedBounds = bounds;
    seedBounds.minWidth = seedMinW;
    seedBounds.minHeight = seedMinH;
    const std::uint64_t desiredW = (effective.width > 0) ? effective.width : bounds.defaultWidth;
    const std::uint64_t desiredH = (effective.height > 0) ? effective.height : bounds.defaultHeight;
    const gfx::RectF seedCap{
        0.0f, 0.0f, static_cast<float>(kMaxSeedLogicalAxisPx),
        static_cast<float>(kMaxSeedLogicalAxisPx)};
    const auto clamped =
        clampLogicalWindowSize(desiredW, desiredH, seedBounds, seedCap, config.scale);
    config.width = clamped.width;
    config.height = clamped.height;
    config.minWidth = std::min(seedMinW, config.width);
    config.minHeight = std::min(seedMinH, config.height);
    config.visible = false;
}

template <class CreateFn>
[[nodiscard]] inline window::WindowHandle createWindowWithSeedFallback(
    window::WindowConfig& config, const SavedWindowState* saved,
    const WindowSizeBounds& bounds, CreateFn&& createFn) {
    seedWindowConfig(config, saved, bounds);
    auto handle = createFn(config);
    if (handle || !saved) return handle;
    seedWindowConfig(config, nullptr, bounds);
    return createFn(config);
}

inline WindowFitResult fitAndShowWindow(window::Window& win, const SavedWindowState* saved,
                                        const WindowSizeBounds& bounds,
                                        bool showAfterFit = true) {
    WindowFitResult result;
    const SavedWindowState effective = saved ? *saved : SavedWindowState{};
    const std::uint64_t desiredW =
        detail::desiredAxisDimension(effective.width, win.logicalWidth(), bounds.defaultWidth);
    const std::uint64_t desiredH =
        detail::desiredAxisDimension(effective.height, win.logicalHeight(), bounds.defaultHeight);
    result.fittedSize =
        clampLogicalWindowSize(desiredW, desiredH, bounds, win.availableWorkArea(), win.scale());
    if (result.fittedSize.width != win.logicalWidth() ||
        result.fittedSize.height != win.logicalHeight()) {
        result.resizeRequested = true;
        result.resizeAccepted =
            win.requestSize(result.fittedSize.width, result.fittedSize.height);
    }
    if (effective.maximized) {
        win.setMaximized(true);
        result.maximizedApplied = true;
    }
    result.seedContext = detail::makeWindowSeedContext(win, result.fittedSize, saved);
    if (showAfterFit) win.show();
    return result;
}

inline WindowFitResult fitAndShowWindow(app::WindowSession& session, const SavedWindowState* saved,
                                        const WindowSizeBounds& bounds) {
    auto* win = session.context().window;
    if (!win) return {};
    auto result = fitAndShowWindow(*win, saved, bounds, false);
    installStartupRefitGuard(
        session, saved ? std::optional<SavedWindowState>(*saved) : std::nullopt, bounds,
        detail::pendingFitSize(*win, result), result.seedContext);
    session.show();
    return result;
}

inline std::optional<SaveResult> saveSessionWindowState(
    WindowStateStore& store, std::string_view windowId, app::WindowSession* session,
    const WindowSeedContext* seedContext = nullptr) {
    if (!session) return std::nullopt;
    const auto* win = session->context().window;
    if (!win) return std::nullopt;
    const auto captured = captureWindowState(*win, seedContext);
    if (!captured) return std::nullopt;
    return store.save(windowId, *captured);
}

} // namespace nuski::settings
