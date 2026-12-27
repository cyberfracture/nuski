// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "durable_write.h"

#include <nuski/core/file_lock.h>
#include <nuski/core/json.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace nuski::settings {

using AppearanceOptions = std::array<bool, 3>;

inline constexpr AppearanceOptions kDefaultAppearance{true, false, true};
inline constexpr std::size_t kMaxSettingsBytes = 64 * 1024;
inline constexpr unsigned kMaxJsonDepth = 16;
inline constexpr int kLockTimeoutMs = 250;
inline constexpr double kMaxExactInt64Double = 9223372036854775808.0;

enum class LoadState {
    Missing,
    Loaded,
    Migrated,
    UnsupportedNewerVersion,
    Malformed,
    Oversized,
    SymlinkReadOnly,
    Inaccessible,
};

enum class SaveStatus {
    Durable,
    ReplacedSyncFailed,
    FailedBeforeReplace,
    ConflictExternalChange,
    LockBusy,
    ReadOnlyBlocked,
    SizeExceeded,
};

struct SaveResult {
    SaveStatus status = SaveStatus::FailedBeforeReplace;
    std::string error;
    std::vector<std::filesystem::path> pendingSyncDirs;
    std::filesystem::path backupPath;

    [[nodiscard]] bool persisted() const noexcept {
        return status == SaveStatus::Durable || status == SaveStatus::ReplacedSyncFailed;
    }
};

namespace detail {

enum class FileReadKind {
    Missing,
    Ok,
    Oversized,
    SymlinkReadOnly,
    Inaccessible,
};

struct FileReadResult {
    FileReadKind kind = FileReadKind::Inaccessible;
    std::string bytes;
    std::string error;
};

inline bool isValidAbsoluteDir(const std::filesystem::path& dir) {
    return isValidFsPath(dir) && dir.is_absolute();
}

inline std::filesystem::path defaultProfileDir() {
    const auto config = core::StandardPaths::configDir();
    if (!isValidAbsoluteDir(config)) return {};
    return config / "nuski" / "settings";
}

inline bool isLossyDoubleValue(double value) noexcept {
    if (!std::isfinite(value)) return true;
    return std::trunc(value) == value && std::fabs(value) >= kMaxExactInt64Double;
}

inline bool hasLossyIntegralDouble(const core::JsonValue& value);

inline bool arrayHasLossyIntegralDouble(const core::JsonValue::Array& array) {
    for (const auto& item : array) {
        if (hasLossyIntegralDouble(item)) return true;
    }
    return false;
}

inline bool objectHasLossyIntegralDouble(const core::JsonValue::Object& object) {
    for (const auto& [key, entry] : object) {
        (void)key;
        if (hasLossyIntegralDouble(entry)) return true;
    }
    return false;
}

inline bool hasLossyIntegralDouble(const core::JsonValue& value) {
    if (const auto* real = value.getIf<double>()) {
        return isLossyDoubleValue(*real);
    }
    if (const auto* array = value.getIf<core::JsonValue::Array>()) {
        return arrayHasLossyIntegralDouble(*array);
    }
    if (const auto* object = value.getIf<core::JsonValue::Object>()) {
        return objectHasLossyIntegralDouble(*object);
    }
    return false;
}

inline bool isNotFoundError(const std::error_code& ec) noexcept {
    return ec == std::errc::no_such_file_or_directory;
}

#ifndef _WIN32
inline int openReadNoFollow(const std::filesystem::path& path, int& errOut) {
    errOut = 0;
    int fd = -1;
    do {
        fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) errOut = errno;
    return fd;
}

inline FileReadResult readFdBounded(int fd, std::size_t maxBytes) {
    FileReadResult result;
    result.kind = FileReadKind::Ok;
    std::array<char, 4096> chunk{};
    while (result.bytes.size() <= maxBytes) {
        const auto remaining = (maxBytes + 1) - result.bytes.size();
        const auto toRead = std::min(chunk.size(), remaining);
        const auto count = ::read(fd, chunk.data(), toRead);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) {
            result.kind = FileReadKind::Inaccessible;
            result.error = std::generic_category().message(errno);
            return result;
        }
        if (count == 0) break;
        result.bytes.append(chunk.data(), static_cast<std::size_t>(count));
    }
    if (result.bytes.size() > maxBytes) {
        result.kind = FileReadKind::Oversized;
        result.bytes.clear();
        result.error = "Settings file exceeds 64 KiB limit";
    }
    return result;
}

inline FileReadResult mapOpenFailure(int err) {
    if (err == ENOENT) return {FileReadKind::Missing, {}, {}};
    if (err == ELOOP) return {FileReadKind::SymlinkReadOnly, {}, "Settings file is a symbolic link"};
    return {FileReadKind::Inaccessible, {}, std::generic_category().message(err)};
}

inline FileReadResult readVerifiedRegularFile(const std::filesystem::path& path,
                                              std::size_t maxBytes) {
    int err = 0;
    const int fd = openReadNoFollow(path, err);
    if (fd < 0) return mapOpenFailure(err);
    struct stat info{};
    if (::fstat(fd, &info) != 0) {
        const int statErr = errno;
        ::close(fd);
        return {FileReadKind::Inaccessible, {}, std::generic_category().message(statErr)};
    }
    if (!S_ISREG(info.st_mode)) {
        ::close(fd);
        return {FileReadKind::Inaccessible, {}, "Settings target is not a regular file"};
    }
    if (info.st_size > static_cast<off_t>(maxBytes)) {
        ::close(fd);
        return {FileReadKind::Oversized, {}, "Settings file exceeds 64 KiB limit"};
    }
    auto result = readFdBounded(fd, maxBytes);
    ::close(fd);
    return result;
}
#else
inline FileReadResult readVerifiedRegularFile(const std::filesystem::path& path,
                                              std::size_t maxBytes) {
    std::error_code sizeEc;
    const auto size = std::filesystem::file_size(path, sizeEc);
    if (!sizeEc && size > maxBytes) {
        return {FileReadKind::Oversized, {}, "Settings file exceeds 64 KiB limit"};
    }
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return {FileReadKind::Inaccessible, {}, "Could not open settings file"};
    }
    std::string data(maxBytes + 1, '\0');
    stream.read(data.data(), static_cast<std::streamsize>(data.size()));
    const auto readCount = static_cast<std::size_t>(stream.gcount());
    if (stream.bad()) {
        return {FileReadKind::Inaccessible, {}, "Failed to read settings file"};
    }
    if (readCount > maxBytes) {
        return {FileReadKind::Oversized, {}, "Settings file exceeds 64 KiB limit"};
    }
    data.resize(readCount);
    return {FileReadKind::Ok, std::move(data), {}};
}
#endif

inline FileReadResult readSettingsFileBounded(const std::filesystem::path& path,
                                              std::size_t maxBytes) {
    std::error_code ec;
    const auto st = std::filesystem::symlink_status(path, ec);
    if (isNotFoundError(ec) || (!ec && st.type() == std::filesystem::file_type::not_found)) {
        return {FileReadKind::Missing, {}, {}};
    }
    if (ec) {
        return {FileReadKind::Inaccessible, {}, ec.message()};
    }
    if (st.type() == std::filesystem::file_type::symlink) {
        return {FileReadKind::SymlinkReadOnly, {}, "Settings file is a symbolic link"};
    }
    if (st.type() != std::filesystem::file_type::regular) {
        return {FileReadKind::Inaccessible, {}, "Settings target is not a regular file"};
    }
    return readVerifiedRegularFile(path, maxBytes);
}

inline bool validateLockPath(const std::filesystem::path& lockPath, std::string& error) {
    std::error_code ec;
    const auto st = std::filesystem::symlink_status(lockPath, ec);
    if (isNotFoundError(ec) || (!ec && st.type() == std::filesystem::file_type::not_found)) {
        return true;
    }
    if (ec) {
        error = ec.message();
        return false;
    }
    if (st.type() == std::filesystem::file_type::symlink) {
        error = "Settings lock file is a symbolic link";
        return false;
    }
    if (st.type() != std::filesystem::file_type::regular) {
        error = "Settings lock target is not a regular file";
        return false;
    }
    return true;
}

inline bool extractBoolField(const core::JsonValue::Object& object, std::string_view key,
                             bool fallback, bool& out) {
    const auto it = object.find(std::string(key));
    if (it == object.end()) {
        out = fallback;
        return true;
    }
    const auto* value = it->second.getIf<bool>();
    if (!value) return false;
    out = *value;
    return true;
}

inline bool extractAppearanceFields(const core::JsonValue::Object& object, AppearanceOptions& out) {
    return extractBoolField(object, "dark", kDefaultAppearance[0], out[0]) &&
           extractBoolField(object, "compact", kDefaultAppearance[1], out[1]) &&
           extractBoolField(object, "tips", kDefaultAppearance[2], out[2]);
}

inline core::JsonValue::Object buildV1Object(const core::JsonValue::Object& base,
                                             const AppearanceOptions& options) {
    core::JsonValue::Object root = base;
    root["version"] = std::int64_t{1};
    core::JsonValue::Object appearance;
    if (const auto it = root.find("appearance"); it != root.end()) {
        if (const auto* existing = it->second.getIf<core::JsonValue::Object>()) {
            appearance = *existing;
        }
    }
    appearance["dark"] = options[0];
    appearance["compact"] = options[1];
    appearance["tips"] = options[2];
    root["appearance"] = core::JsonValue(std::move(appearance));
    return root;
}

inline bool hasAnyLegacyAppearanceKey(const core::JsonValue::Object& object) {
    return object.contains("dark") || object.contains("compact") || object.contains("tips");
}

inline bool parseLegacyV0Object(const core::JsonValue::Object& rootObj, bool requireLegacyKey,
                                AppearanceOptions& options, core::JsonValue::Object& retained) {
    if (requireLegacyKey && !hasAnyLegacyAppearanceKey(rootObj)) return false;
    if (!extractAppearanceFields(rootObj, options)) return false;
    core::JsonValue::Object preserved;
    for (const auto& [key, val] : rootObj) {
        if (key == "dark" || key == "compact" || key == "tips" || key == "version") continue;
        preserved.emplace(key, val);
    }
    retained = buildV1Object(preserved, options);
    return true;
}

inline bool parseV1Object(const core::JsonValue::Object& rootObj, AppearanceOptions& options,
                          core::JsonValue::Object& retained) {
    const auto appIt = rootObj.find("appearance");
    if (appIt == rootObj.end()) return false;
    const auto* appObj = appIt->second.getIf<core::JsonValue::Object>();
    if (!appObj) return false;
    if (!extractAppearanceFields(*appObj, options)) return false;
    retained = rootObj;
    return true;
}

struct ParsedDocument {
    LoadState state = LoadState::Malformed;
    AppearanceOptions options = kDefaultAppearance;
    core::JsonValue::Object retained;
    bool lossyLargeInteger = false;
    std::string error;
};

inline ParsedDocument parseVersionedRoot(const core::JsonValue::Object& rootObj, bool lossyDouble) {
    ParsedDocument doc;
    doc.lossyLargeInteger = lossyDouble;
    const auto verIt = rootObj.find("version");
    if (verIt == rootObj.end()) {
        if (!parseLegacyV0Object(rootObj, true, doc.options, doc.retained)) {
            doc.error = "Malformed settings object (missing version)";
            return doc;
        }
        doc.state = LoadState::Migrated;
        return doc;
    }
    const auto* ver = verIt->second.getIf<std::int64_t>();
    if (!ver || *ver < 0) {
        doc.error = "Invalid settings version field";
        return doc;
    }
    if (*ver == 0) {
        if (!parseLegacyV0Object(rootObj, false, doc.options, doc.retained)) {
            doc.error = "Malformed legacy settings fields";
            return doc;
        }
        doc.state = LoadState::Migrated;
        return doc;
    }
    if (*ver > 1) {
        doc.state = LoadState::UnsupportedNewerVersion;
        doc.error = "Settings file uses unsupported newer version";
        return doc;
    }
    if (!parseV1Object(rootObj, doc.options, doc.retained)) {
        doc.error = "Malformed v1 appearance settings";
        return doc;
    }
    doc.state = LoadState::Loaded;
    return doc;
}

inline ParsedDocument parseSettingsJson(std::string_view bytes) {
    ParsedDocument doc;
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
        doc.error = "Settings root must be a JSON object";
        return doc;
    }
    const bool lossyDouble = hasLossyIntegralDouble(*parsed);
    return parseVersionedRoot(*rootObj, lossyDouble);
}

inline std::optional<std::string> serializeBounded(const core::JsonValue& doc,
                                                   SaveStatus& failureStatus,
                                                   std::string& error) {
    try {
        std::string pretty = doc.serialize(2, kMaxJsonDepth);
        if (pretty.size() < kMaxSettingsBytes) pretty.push_back('\n');
        if (pretty.size() <= kMaxSettingsBytes) return pretty;
        std::string compact = doc.serialize(0, kMaxJsonDepth);
        if (compact.size() < kMaxSettingsBytes) compact.push_back('\n');
        if (compact.size() <= kMaxSettingsBytes) return compact;
        failureStatus = SaveStatus::SizeExceeded;
        error = "Serialized settings exceed 64 KiB limit";
        return std::nullopt;
    } catch (const std::invalid_argument& ex) {
        failureStatus = SaveStatus::FailedBeforeReplace;
        error = ex.what();
        return std::nullopt;
    }
}

inline std::filesystem::path backupPathForSlot(const std::filesystem::path& settingsPath, int slot) {
    std::filesystem::path candidate = settingsPath;
    candidate += ".bak";
    if (slot > 0) {
        candidate += "." + std::to_string(slot);
    }
    return candidate;
}

inline bool acquireSettingsLock(const std::filesystem::path& lockPath, int timeoutMs,
                                core::FileLock& lock, SaveStatus& failureStatus,
                                std::string& error) {
    if (!validateLockPath(lockPath, error)) {
        failureStatus = SaveStatus::ReadOnlyBlocked;
        return false;
    }
    std::string lockErr;
    if (lock.lock(timeoutMs, &lockErr)) return true;
    error = std::move(lockErr);
    failureStatus = (error == "File lock is busy") ? SaveStatus::LockBusy
                                                   : SaveStatus::FailedBeforeReplace;
    return false;
}

inline bool matchesLoadedBytes(const FileReadResult& current,
                               const std::optional<std::string>& lastLoaded) {
    if (current.kind == FileReadKind::Missing) return !lastLoaded.has_value();
    if (current.kind == FileReadKind::Ok) {
        return lastLoaded.has_value() && current.bytes == *lastLoaded;
    }
    return false;
}

inline void mergePendingDirs(std::vector<std::filesystem::path>& target,
                             const std::vector<std::filesystem::path>& extra) {
    for (const auto& dir : extra) {
        appendUniquePath(target, dir);
    }
}

inline std::vector<std::filesystem::path> filterUnlistedPaths(
    const std::vector<std::filesystem::path>& candidates,
    const std::vector<std::filesystem::path>& excluded) {
    std::vector<std::filesystem::path> filtered;
    for (const auto& dir : candidates) {
        if (std::find(excluded.begin(), excluded.end(), dir) == excluded.end()) {
            appendUniquePath(filtered, dir);
        }
    }
    return filtered;
}

} // namespace detail

class SettingsStore {
public:
    SettingsStore() : SettingsStore(detail::defaultProfileDir(), DurableIoOps{}) {}

    explicit SettingsStore(DurableIoOps ops)
        : SettingsStore(detail::defaultProfileDir(), std::move(ops)) {}

    explicit SettingsStore(std::filesystem::path profileDir, DurableIoOps ops = {})
        : ops_(std::move(ops)) {
        if (!detail::isValidAbsoluteDir(profileDir)) {
            pathInvalid_ = true;
            loadState_ = LoadState::Inaccessible;
            loadError_ = "Profile directory must be an absolute path";
            return;
        }
        profileDir_ = std::move(profileDir);
        settingsPath_ = profileDir_ / "settings.json";
        lockPath_ = profileDir_ / "settings.json.lock";
    }

    [[nodiscard]] static SettingsStore inMemory() {
        SettingsStore store;
        store.inMemory_ = true;
        store.pathInvalid_ = false;
        store.profileDir_.clear();
        store.settingsPath_.clear();
        store.lockPath_.clear();
        store.loadState_ = LoadState::Missing;
        store.loadError_.clear();
        store.durabilityError_.clear();
        return store;
    }

    [[nodiscard]] bool isInMemory() const noexcept { return inMemory_; }
    [[nodiscard]] LoadState loadState() const noexcept { return loadState_; }
    [[nodiscard]] const AppearanceOptions& options() const noexcept { return savedOptions_; }
    [[nodiscard]] const std::filesystem::path& profileDir() const noexcept { return profileDir_; }
    [[nodiscard]] const std::filesystem::path& settingsPath() const noexcept { return settingsPath_; }
    [[nodiscard]] const std::filesystem::path& lockPath() const noexcept { return lockPath_; }
    [[nodiscard]] const std::string& loadError() const noexcept { return loadError_; }
    [[nodiscard]] const std::string& durabilityError() const noexcept { return durabilityError_; }
    [[nodiscard]] const std::string& lastError() const noexcept {
        return !loadError_.empty() ? loadError_ : durabilityError_;
    }
    [[nodiscard]] bool hasPendingDurabilitySync() const noexcept { return !pendingSyncDirs_.empty(); }
    [[nodiscard]] const std::vector<std::filesystem::path>& pendingSyncDirs() const noexcept {
        return pendingSyncDirs_;
    }

    [[nodiscard]] bool isReadOnly() const noexcept {
        if (inMemory_) return false;
        if (pathInvalid_ || lossyLargeInteger_) return true;
        return isReadOnlyState(loadState_);
    }

    [[nodiscard]] bool canReset() const noexcept {
        if (inMemory_ || pathInvalid_ || !isReadOnly()) return false;
        return loadState_ != LoadState::SymlinkReadOnly &&
               loadState_ != LoadState::Inaccessible;
    }

    void setLockTimeoutMs(int timeoutMs) noexcept { lockTimeoutMs_ = timeoutMs; }
    void setIoOps(DurableIoOps ops) { ops_ = std::move(ops); }

    LoadState load() {
        lossyLargeInteger_ = false;
        lastLoadedBytes_.reset();
        retainedRoot_.clear();
        if (inMemory_) {
            pendingSyncDirs_.clear();
            loadError_.clear();
            durabilityError_.clear();
            return loadState_;
        }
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

    SaveResult save(const AppearanceOptions& draft, bool overwriteConflict = false) {
        if (inMemory_) return saveInMemory(draft);
        if (isReadOnly()) {
            return {SaveStatus::ReadOnlyBlocked,
                    loadError_.empty() ? "Settings file is read-only" : loadError_, {}, {}};
        }
        auto nextRoot = detail::buildV1Object(retainedRoot_, draft);
        SaveStatus serStatus = SaveStatus::FailedBeforeReplace;
        std::string serError;
        auto bytes = detail::serializeBounded(core::JsonValue(nextRoot), serStatus, serError);
        if (!bytes) return {serStatus, std::move(serError), {}, {}};
        return writeWithLock(draft, std::move(nextRoot), *bytes, overwriteConflict);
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

    SaveResult resetWithBackup() {
        if (inMemory_) return resetInMemory();
        if (pathInvalid_ || loadState_ == LoadState::SymlinkReadOnly ||
            loadState_ == LoadState::Inaccessible) {
            return {SaveStatus::ReadOnlyBlocked,
                    loadError_.empty() ? "Settings cannot be reset in this state" : loadError_,
                    {}, {}};
        }
        return performLockedReset();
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
            savedOptions_ = kDefaultAppearance;
            loadState_ = LoadState::Inaccessible;
            loadError_ = std::move(lockErr);
            return loadState_;
        }
        const auto raw = detail::readSettingsFileBounded(settingsPath_, kMaxSettingsBytes);
        if (raw.kind != detail::FileReadKind::Ok) {
            return applyReadFailure(raw);
        }
        lastLoadedBytes_ = raw.bytes;
        return applyParsedDocument(detail::parseSettingsJson(raw.bytes));
    }

    LoadState applyReadFailure(const detail::FileReadResult& raw) {
        savedOptions_ = kDefaultAppearance;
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

    LoadState applyParsedDocument(detail::ParsedDocument doc) {
        loadState_ = doc.state;
        savedOptions_ = doc.options;
        retainedRoot_ = std::move(doc.retained);
        lossyLargeInteger_ = doc.lossyLargeInteger;
        if (lossyLargeInteger_ && doc.error.empty()) {
            loadError_ = "Settings file contains a high-precision number and is read-only";
        } else {
            loadError_ = std::move(doc.error);
        }
        return loadState_;
    }

    SaveResult saveInMemory(const AppearanceOptions& draft) {
        savedOptions_ = draft;
        retainedRoot_ = detail::buildV1Object(retainedRoot_, draft);
        loadState_ = LoadState::Loaded;
        loadError_.clear();
        durabilityError_.clear();
        return {SaveStatus::Durable, {}, {}, {}};
    }

    SaveResult resetInMemory() {
        savedOptions_ = kDefaultAppearance;
        retainedRoot_ = detail::buildV1Object({}, kDefaultAppearance);
        loadState_ = LoadState::Loaded;
        lossyLargeInteger_ = false;
        loadError_.clear();
        durabilityError_.clear();
        return {SaveStatus::Durable, {}, {}, {}};
    }

    static bool isReadOnlyState(LoadState state) noexcept {
        return state != LoadState::Missing &&
               state != LoadState::Loaded &&
               state != LoadState::Migrated;
    }

    bool rejectUnwritableTarget(const detail::FileReadResult& current,
                                SaveStatus& failureStatus, std::string& error) {
        loadState_ = (current.kind == detail::FileReadKind::SymlinkReadOnly)
                         ? LoadState::SymlinkReadOnly
                         : LoadState::Inaccessible;
        loadError_ = current.error;
        failureStatus = SaveStatus::ReadOnlyBlocked;
        error = current.error;
        return false;
    }

    bool checkConflictUnderLock(bool overwriteConflict, SaveStatus& failureStatus,
                                std::string& error) {
        const auto current = detail::readSettingsFileBounded(settingsPath_, kMaxSettingsBytes);
        if (current.kind == detail::FileReadKind::SymlinkReadOnly ||
            current.kind == detail::FileReadKind::Inaccessible) {
            return rejectUnwritableTarget(current, failureStatus, error);
        }
        if (overwriteConflict) return true;
        if (!detail::matchesLoadedBytes(current, lastLoadedBytes_)) {
            failureStatus = SaveStatus::ConflictExternalChange;
            error = "Settings file changed externally on disk";
            return false;
        }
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

    SaveResult commitWrite(const AppearanceOptions& draft, core::JsonValue::Object nextRoot,
                           const std::string& bytes,
                           const std::vector<std::filesystem::path>& ancestorSyncFails,
                           const std::string& ancestorErr,
                           const std::filesystem::path& backupPath) {
        auto writeRes = writeFileDurable(settingsPath_, bytes, ops_);
        if (!writeRes.replaced()) {
            recordPendingSyncs(ancestorSyncFails, ancestorErr);
            recordPendingSyncs(writeRes.pendingSyncDirs, writeRes.error);
            return {SaveStatus::FailedBeforeReplace, std::move(writeRes.error),
                    pendingSyncDirs_, backupPath};
        }
        reconcilePendingSyncs(writeRes, ancestorSyncFails, ancestorErr);
        savedOptions_ = draft;
        retainedRoot_ = std::move(nextRoot);
        lastLoadedBytes_ = bytes;
        loadState_ = LoadState::Loaded;
        lossyLargeInteger_ = false;
        loadError_.clear();
        pendingSyncDirs_ = writeRes.pendingSyncDirs;
        durabilityError_ = writeRes.error;
        const auto status = writeRes.durable() ? SaveStatus::Durable
                                               : SaveStatus::ReplacedSyncFailed;
        return {status, std::move(writeRes.error), pendingSyncDirs_, backupPath};
    }

    SaveResult writeWithLock(const AppearanceOptions& draft, core::JsonValue::Object nextRoot,
                             const std::string& bytes, bool overwriteConflict) {
        auto dirRes = ensureDirectoryChain(profileDir_, ops_);
        if (!dirRes.ok) {
            recordPendingSyncs(dirRes.failedSyncDirs, dirRes.syncError);
            return {SaveStatus::FailedBeforeReplace, std::move(dirRes.error),
                    dirRes.failedSyncDirs, {}};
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
            return {lockFail, std::move(lockErr), {}, {}};
        }
        SaveStatus checkFail = SaveStatus::FailedBeforeReplace;
        std::string checkErr;
        if (!checkConflictUnderLock(overwriteConflict, checkFail, checkErr)) {
            recordPendingSyncs(dirRes.failedSyncDirs, dirRes.syncError);
            lock.unlock();
            return {checkFail, std::move(checkErr), {}, {}};
        }
        auto result = commitWrite(draft, std::move(nextRoot), bytes,
                                  dirRes.failedSyncDirs, dirRes.syncError, {});
        lock.unlock();
        return result;
    }

    enum class BackupTarget { Absent, Regular, Blocked };

    BackupTarget inspectBackupTarget(SaveStatus& failureStatus, std::string& error) {
        std::error_code ec;
        const auto st = std::filesystem::symlink_status(settingsPath_, ec);
        if (detail::isNotFoundError(ec) ||
            (!ec && st.type() == std::filesystem::file_type::not_found)) {
            return BackupTarget::Absent;
        }
        if (!ec && st.type() == std::filesystem::file_type::regular) {
            return BackupTarget::Regular;
        }
        loadState_ = (!ec && st.type() == std::filesystem::file_type::symlink)
                         ? LoadState::SymlinkReadOnly
                         : LoadState::Inaccessible;
        loadError_ = ec ? ec.message() : "Settings target is not a regular file";
        failureStatus = SaveStatus::ReadOnlyBlocked;
        error = loadError_;
        return BackupTarget::Blocked;
    }

    bool backupRegularTargetUnderLock(std::filesystem::path& backupOut, SaveStatus& failureStatus,
                                      std::string& error) {
        const auto kind = inspectBackupTarget(failureStatus, error);
        if (kind == BackupTarget::Absent) return true;
        if (kind == BackupTarget::Blocked) return false;
        for (int slot = 0; slot <= 9; ++slot) {
            const auto candidate = detail::backupPathForSlot(settingsPath_, slot);
            bool alreadyExists = false;
            std::string backupErr;
            if (detail::invokeCreateExclusiveBackup(ops_, settingsPath_, candidate,
                                                    alreadyExists, backupErr)) {
                backupOut = candidate;
                if (!detail::invokeFsyncDir(ops_, profileDir_, &backupErr)) {
                    recordPendingSyncs({profileDir_}, backupErr);
                    failureStatus = SaveStatus::FailedBeforeReplace;
                    error = std::move(backupErr);
                    return false;
                }
                return true;
            }
            if (!alreadyExists) {
                failureStatus = SaveStatus::FailedBeforeReplace;
                error = std::move(backupErr);
                return false;
            }
        }
        failureStatus = SaveStatus::FailedBeforeReplace;
        error = "All backup slots (.bak through .bak.9) are occupied";
        return false;
    }

    SaveResult performLockedReset() {
        auto dirRes = ensureDirectoryChain(profileDir_, ops_);
        if (!dirRes.ok) {
            recordPendingSyncs(dirRes.failedSyncDirs, dirRes.syncError);
            return {SaveStatus::FailedBeforeReplace, std::move(dirRes.error),
                    dirRes.failedSyncDirs, {}};
        }
        core::FileLock lock(lockPath_);
        SaveStatus failStatus = SaveStatus::FailedBeforeReplace;
        std::string failErr;
        if (!detail::acquireSettingsLock(lockPath_, lockTimeoutMs_, lock, failStatus, failErr)) {
            recordPendingSyncs(dirRes.failedSyncDirs, dirRes.syncError);
            if (failStatus == SaveStatus::ReadOnlyBlocked) {
                loadState_ = LoadState::Inaccessible;
                loadError_ = failErr;
            }
            return {failStatus, std::move(failErr), {}, {}};
        }
        std::filesystem::path backupPath;
        if (!backupRegularTargetUnderLock(backupPath, failStatus, failErr)) {
            recordPendingSyncs(dirRes.failedSyncDirs, dirRes.syncError);
            lock.unlock();
            return {failStatus, std::move(failErr), pendingSyncDirs_, std::move(backupPath)};
        }
        auto freshRoot = detail::buildV1Object({}, kDefaultAppearance);
        SaveStatus serStatus = SaveStatus::FailedBeforeReplace;
        std::string serErr;
        auto bytes = detail::serializeBounded(core::JsonValue(freshRoot), serStatus, serErr);
        if (!bytes) {
            recordPendingSyncs(dirRes.failedSyncDirs, dirRes.syncError);
            lock.unlock();
            return {serStatus, std::move(serErr), pendingSyncDirs_, std::move(backupPath)};
        }
        auto result = commitWrite(kDefaultAppearance, std::move(freshRoot), *bytes,
                                  dirRes.failedSyncDirs, dirRes.syncError, backupPath);
        lock.unlock();
        return result;
    }

    DurableIoOps ops_;
    std::filesystem::path profileDir_;
    std::filesystem::path settingsPath_;
    std::filesystem::path lockPath_;
    AppearanceOptions savedOptions_ = kDefaultAppearance;
    core::JsonValue::Object retainedRoot_;
    std::optional<std::string> lastLoadedBytes_;
    std::vector<std::filesystem::path> pendingSyncDirs_;
    LoadState loadState_ = LoadState::Missing;
    std::string loadError_;
    std::string durabilityError_;
    int lockTimeoutMs_ = kLockTimeoutMs;
    bool inMemory_ = false;
    bool pathInvalid_ = false;
    bool lossyLargeInteger_ = false;
};

} // namespace nuski::settings
