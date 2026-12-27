// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/core/fs.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace nuski::settings {

enum class DurableWriteStatus {
    Durable,
    ReplacedSyncFailed,
    FailedBeforeReplace,
};

struct DurableWriteResult {
    DurableWriteStatus status = DurableWriteStatus::FailedBeforeReplace;
    std::string error;
    std::vector<std::filesystem::path> pendingSyncDirs;

    [[nodiscard]] bool durable() const noexcept {
        return status == DurableWriteStatus::Durable;
    }

    [[nodiscard]] bool replaced() const noexcept {
        return status == DurableWriteStatus::Durable ||
               status == DurableWriteStatus::ReplacedSyncFailed;
    }
};

struct DirectoryChainResult {
    bool ok = false;
    std::string error;
    std::string syncError;
    std::vector<std::filesystem::path> createdDirs;
    std::vector<std::filesystem::path> failedSyncDirs;
};

struct DurableIoOps {
    using WriteAtomicFn = std::function<bool(const std::filesystem::path&, std::string_view,
                                             std::string*, bool)>;
    using FsyncDirFn = std::function<bool(const std::filesystem::path&, std::string*)>;
    using CreateDirFn = std::function<bool(const std::filesystem::path&, std::error_code&)>;
    using CreateExclusiveBackupFn = std::function<bool(const std::filesystem::path&,
                                                       const std::filesystem::path&,
                                                       bool&, std::string&)>;

    WriteAtomicFn writeAtomic;
    FsyncDirFn fsyncDir;
    CreateDirFn createDirectory;
    CreateExclusiveBackupFn createExclusiveBackup;

    [[nodiscard]] static inline DurableIoOps system();
};

namespace detail {

inline bool isValidFsPath(const std::filesystem::path& path) {
    using Path = std::filesystem::path;
    return !path.empty() &&
           path.native().find(Path::value_type{}) == Path::string_type::npos;
}

inline void appendUniquePath(std::vector<std::filesystem::path>& list,
                             const std::filesystem::path& item) {
    if (item.empty()) return;
    for (const auto& existing : list) {
        if (existing == item) return;
    }
    list.push_back(item);
}

inline bool invokeWriteAtomic(const DurableIoOps& ops, const std::filesystem::path& path,
                              std::string_view bytes, std::string* error, bool syncParentDir) {
    if (ops.writeAtomic) {
        return ops.writeAtomic(path, bytes, error, syncParentDir);
    }
    return core::AtomicFile::write(path, bytes, error, syncParentDir);
}

inline bool invokeFsyncDir(const DurableIoOps& ops, const std::filesystem::path& dir,
                           std::string* error) {
    if (ops.fsyncDir) {
        return ops.fsyncDir(dir, error);
    }
    return core::fsyncDir(dir, error);
}

inline bool invokeCreateDir(const DurableIoOps& ops, const std::filesystem::path& dir,
                            std::error_code& ec) {
    ec.clear();
    if (ops.createDirectory) {
        return ops.createDirectory(dir, ec);
    }
    return std::filesystem::create_directory(dir, ec);
}

using SyncFileFn = std::function<bool(core::NativeFileHandle, std::string*)>;

inline bool invokeSyncFile(const SyncFileFn& syncFn, core::NativeFileHandle handle,
                           std::string& error) {
    if (syncFn) return syncFn(handle, &error);
    return core::syncFileDurable(handle, &error);
}

#ifdef _WIN32
inline bool writeAllFdWin(int dstFd, const char* data, unsigned int count, std::string& error) {
    unsigned int offset = 0;
    while (offset < count) {
        const int written = ::_write(dstFd, data + offset, count - offset);
        if (written <= 0) {
            error = (written < 0) ? std::generic_category().message(errno)
                                  : "Short write during backup";
            return false;
        }
        offset += static_cast<unsigned int>(written);
    }
    return true;
}

inline bool copyFdLoopWin(int srcFd, int dstFd, std::string& error) {
    std::array<char, 8192> buf{};
    for (;;) {
        const int count = ::_read(srcFd, buf.data(), static_cast<unsigned int>(buf.size()));
        if (count < 0) {
            error = std::generic_category().message(errno);
            return false;
        }
        if (count == 0) return true;
        if (!writeAllFdWin(dstFd, buf.data(), static_cast<unsigned int>(count), error)) {
            return false;
        }
    }
}

inline bool syncFdWin(int fd, const SyncFileFn& syncFn, std::string& error) {
    const std::intptr_t osHandle = ::_get_osfhandle(fd);
    if (osHandle == -1) {
        error = std::generic_category().message(errno);
        return false;
    }
    return invokeSyncFile(syncFn, reinterpret_cast<core::NativeFileHandle>(osHandle), error);
}

inline int openRegularSourceFdWin(const std::filesystem::path& from, std::string& error) {
    std::error_code ec;
    const auto st = std::filesystem::symlink_status(from, ec);
    if (ec || st.type() != std::filesystem::file_type::regular) {
        error = ec ? ec.message() : "Backup source is not a regular file";
        return -1;
    }
    int fd = -1;
    const int openErr = ::_wsopen_s(&fd, from.c_str(), _O_RDONLY | _O_BINARY, _SH_DENYNO, 0);
    if (openErr != 0 || fd < 0) {
        error = std::generic_category().message(openErr != 0 ? openErr : errno);
        return -1;
    }
    return fd;
}

inline int openExclusiveDestFdWin(const std::filesystem::path& to, bool& alreadyExists,
                                  std::string& error) {
    int fd = -1;
    const int openErr = ::_wsopen_s(
        &fd, to.c_str(), _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY,
        _SH_DENYNO, _S_IREAD | _S_IWRITE);
    if (openErr == 0 && fd >= 0) return fd;
    const int code = (openErr != 0) ? openErr : errno;
    if (code == EEXIST) {
        alreadyExists = true;
    } else {
        error = std::generic_category().message(code);
    }
    return -1;
}

inline bool copyExclusiveBackupFile(const std::filesystem::path& from,
                                    const std::filesystem::path& to,
                                    bool& alreadyExists, std::string& error,
                                    const SyncFileFn& syncFn = {}) {
    alreadyExists = false;
    error.clear();
    const int srcFd = openRegularSourceFdWin(from, error);
    if (srcFd < 0) return false;
    const int dstFd = openExclusiveDestFdWin(to, alreadyExists, error);
    if (dstFd < 0) {
        ::_close(srcFd);
        return false;
    }
    const bool ok = copyFdLoopWin(srcFd, dstFd, error) && syncFdWin(dstFd, syncFn, error);
    ::_close(srcFd);
    const int closeRc = ::_close(dstFd);
    if (ok && closeRc == 0) return true;
    if (ok) error = std::generic_category().message(errno);
    std::error_code rmEc;
    std::filesystem::remove(to, rmEc);
    return false;
}

inline bool createBackupEntry(const std::filesystem::path& from,
                              const std::filesystem::path& to,
                              bool& alreadyExists, std::string& error) {
    return copyExclusiveBackupFile(from, to, alreadyExists, error);
}
#else
inline bool writeAllFd(int dstFd, const char* data, std::size_t count, std::string& error) {
    std::size_t offset = 0;
    while (offset < count) {
        const auto written = ::write(dstFd, data + offset, count - offset);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) {
            error = (written < 0) ? std::generic_category().message(errno)
                                  : "Short write during backup";
            return false;
        }
        offset += static_cast<std::size_t>(written);
    }
    return true;
}

inline bool copyFdLoop(int srcFd, int dstFd, std::string& error) {
    std::array<char, 8192> buf{};
    for (;;) {
        const auto count = ::read(srcFd, buf.data(), buf.size());
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) {
            error = std::generic_category().message(errno);
            return false;
        }
        if (count == 0) return true;
        if (!writeAllFd(dstFd, buf.data(), static_cast<std::size_t>(count), error)) return false;
    }
}

inline int openRegularSourceFd(const std::filesystem::path& from, std::string& error) {
    int fd = -1;
    do {
        fd = ::open(from.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        error = std::generic_category().message(errno);
        return -1;
    }
    struct stat st{};
    if (::fstat(fd, &st) != 0) {
        error = std::generic_category().message(errno);
        ::close(fd);
        return -1;
    }
    if (!S_ISREG(st.st_mode)) {
        ::close(fd);
        error = "Backup source is not a regular file";
        return -1;
    }
    return fd;
}

inline int openExclusiveDestFd(const std::filesystem::path& to, bool& alreadyExists,
                               std::string& error) {
    int fd = -1;
    do {
        fd = ::open(to.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    } while (fd < 0 && errno == EINTR);
    if (fd >= 0) return fd;
    if (errno == EEXIST) {
        alreadyExists = true;
    } else {
        error = std::generic_category().message(errno);
    }
    return -1;
}

inline bool copyExclusiveBackupFile(const std::filesystem::path& from,
                                    const std::filesystem::path& to,
                                    bool& alreadyExists, std::string& error,
                                    const SyncFileFn& syncFn = {}) {
    alreadyExists = false;
    error.clear();
    const int srcFd = openRegularSourceFd(from, error);
    if (srcFd < 0) return false;
    const int dstFd = openExclusiveDestFd(to, alreadyExists, error);
    if (dstFd < 0) {
        ::close(srcFd);
        return false;
    }
    const bool ok = copyFdLoop(srcFd, dstFd, error) && invokeSyncFile(syncFn, dstFd, error);
    ::close(srcFd);
    const int closeRc = ::close(dstFd);
    if (ok && closeRc == 0) return true;
    if (ok) error = std::generic_category().message(errno);
    ::unlink(to.c_str());
    return false;
}

inline bool isHardLinkFallbackErrno(int err) noexcept {
    if (err == EXDEV || err == EPERM || err == EMLINK || err == ENOSYS) return true;
#ifdef ENOTSUP
    if (err == ENOTSUP) return true;
#endif
#if defined(EOPNOTSUPP) && (!defined(ENOTSUP) || EOPNOTSUPP != ENOTSUP)
    if (err == EOPNOTSUPP) return true;
#endif
    return false;
}

inline bool createBackupEntry(const std::filesystem::path& from,
                              const std::filesystem::path& to,
                              bool& alreadyExists, std::string& error) {
    if (::link(from.c_str(), to.c_str()) == 0) return true;
    const int err = errno;
    if (err == EEXIST) {
        alreadyExists = true;
        return false;
    }
    if (isHardLinkFallbackErrno(err)) {
        return copyExclusiveBackupFile(from, to, alreadyExists, error);
    }
    error = std::generic_category().message(err);
    return false;
}
#endif

inline bool defaultCreateExclusiveBackup(const DurableIoOps& ops, const std::filesystem::path& from,
                                         const std::filesystem::path& to, bool& alreadyExists,
                                         std::string& error) {
    alreadyExists = false;
    error.clear();
    if (!createBackupEntry(from, to, alreadyExists, error)) return false;
    if (!invokeFsyncDir(ops, to.parent_path(), &error)) {
        std::error_code rmEc;
        std::filesystem::remove(to, rmEc);
        return false;
    }
    return true;
}

inline bool invokeCreateExclusiveBackup(const DurableIoOps& ops, const std::filesystem::path& from,
                                        const std::filesystem::path& to, bool& alreadyExists,
                                        std::string& error) {
    alreadyExists = false;
    error.clear();
    if (ops.createExclusiveBackup) {
        return ops.createExclusiveBackup(from, to, alreadyExists, error);
    }
    return defaultCreateExclusiveBackup(ops, from, to, alreadyExists, error);
}

inline std::filesystem::path trimTrailingSeparator(std::filesystem::path path) {
    if (path.has_relative_path() && !path.has_filename()) {
        path = path.parent_path();
    }
    return path;
}

inline bool classifyAncestor(const std::filesystem::path& current, bool& foundExistingDir,
                             std::string& error) {
    foundExistingDir = false;
    std::error_code ec;
    const auto st = std::filesystem::status(current, ec);
    if (!ec && std::filesystem::is_directory(st)) {
        foundExistingDir = true;
        return true;
    }
    if (!ec && std::filesystem::exists(st)) {
        error = "Path component is not a directory: " + current.string();
        return false;
    }
    std::error_code symEc;
    const auto symSt = std::filesystem::symlink_status(current, symEc);
    if (!symEc && std::filesystem::is_symlink(symSt)) {
        error = "Broken symlink in directory path: " + current.string();
        return false;
    }
    return true;
}

inline bool collectMissingAncestors(const std::filesystem::path& directory,
                                    std::vector<std::filesystem::path>& missing,
                                    std::string& error) {
    auto current = trimTrailingSeparator(directory);
    while (!current.empty()) {
        bool foundDir = false;
        if (!classifyAncestor(current, foundDir, error)) return false;
        if (foundDir) return true;
        missing.push_back(current);
        const auto parent = current.parent_path();
        if (parent == current) {
            error = "Directory root does not exist: " + current.string();
            return false;
        }
        current = parent;
    }
    error = "Invalid directory path";
    return false;
}

inline bool createOneDirectory(const std::filesystem::path& dir, const DurableIoOps& ops,
                               std::vector<std::filesystem::path>& createdDirs,
                               std::vector<std::filesystem::path>& parentsToSync,
                               std::string& error) {
    std::error_code ec;
    if (invokeCreateDir(ops, dir, ec)) {
        createdDirs.push_back(dir);
        appendUniquePath(parentsToSync, dir.parent_path());
        return true;
    }
    std::error_code checkEc;
    if (!ec && std::filesystem::is_directory(dir, checkEc)) {
        return true;
    }
    error = ec ? ec.message() : ("Could not create directory: " + dir.string());
    return false;
}

inline void syncDirectoryList(const std::vector<std::filesystem::path>& dirs,
                              const DurableIoOps& ops,
                              std::vector<std::filesystem::path>& failed,
                              std::string& firstError) {
    for (const auto& dir : dirs) {
        std::string syncError;
        if (!invokeFsyncDir(ops, dir, &syncError)) {
            if (firstError.empty()) firstError = std::move(syncError);
            appendUniquePath(failed, dir);
        }
    }
}

inline DurableWriteResult finalizeDurability(const std::filesystem::path& parent,
                                             std::vector<std::filesystem::path> pending,
                                             std::string firstError,
                                             const DurableIoOps& ops) {
    std::string parentError;
    if (!invokeFsyncDir(ops, parent, &parentError)) {
        if (firstError.empty()) firstError = std::move(parentError);
        appendUniquePath(pending, parent);
    }
    if (pending.empty()) {
        return {DurableWriteStatus::Durable, {}, {}};
    }
    return {DurableWriteStatus::ReplacedSyncFailed, std::move(firstError), std::move(pending)};
}

} // namespace detail

inline bool createExclusiveBackupFile(const std::filesystem::path& from,
                                      const std::filesystem::path& to,
                                      bool& alreadyExists, std::string& error,
                                      const DurableIoOps& ops = {}) {
    return detail::defaultCreateExclusiveBackup(ops, from, to, alreadyExists, error);
}

inline DurableIoOps DurableIoOps::system() {
    return {
        [](const std::filesystem::path& path, std::string_view bytes,
           std::string* error, bool syncParentDir) {
            return core::AtomicFile::write(path, bytes, error, syncParentDir);
        },
        [](const std::filesystem::path& dir, std::string* error) {
            return core::fsyncDir(dir, error);
        },
        [](const std::filesystem::path& dir, std::error_code& ec) {
            return std::filesystem::create_directory(dir, ec);
        },
        [](const std::filesystem::path& from, const std::filesystem::path& to,
           bool& alreadyExists, std::string& error) {
            return createExclusiveBackupFile(from, to, alreadyExists, error);
        },
    };
}

inline DirectoryChainResult ensureDirectoryChain(const std::filesystem::path& directory,
                                                 const DurableIoOps& ops = {}) {
    DirectoryChainResult result;
    if (!detail::isValidFsPath(directory)) {
        result.error = "Invalid directory path";
        return result;
    }
    std::vector<std::filesystem::path> missing;
    if (!detail::collectMissingAncestors(directory, missing, result.error)) {
        return result;
    }
    std::reverse(missing.begin(), missing.end());
    std::vector<std::filesystem::path> parentsToSync;
    for (const auto& dir : missing) {
        if (!detail::createOneDirectory(dir, ops, result.createdDirs, parentsToSync, result.error)) {
            detail::syncDirectoryList(parentsToSync, ops, result.failedSyncDirs, result.syncError);
            return result;
        }
    }
    detail::syncDirectoryList(parentsToSync, ops, result.failedSyncDirs, result.syncError);
    result.ok = true;
    return result;
}

inline DurableWriteResult retryDirSyncs(const std::vector<std::filesystem::path>& dirs,
                                        const DurableIoOps& ops = {}) {
    DurableWriteResult result;
    detail::syncDirectoryList(dirs, ops, result.pendingSyncDirs, result.error);
    result.status = result.pendingSyncDirs.empty() ? DurableWriteStatus::Durable
                                                   : DurableWriteStatus::ReplacedSyncFailed;
    return result;
}

inline DurableWriteResult writeFileDurable(const std::filesystem::path& path,
                                           std::string_view bytes,
                                           const DurableIoOps& ops = {}) {
    if (!detail::isValidFsPath(path)) {
        return {DurableWriteStatus::FailedBeforeReplace, "Invalid file path", {}};
    }
    const auto parent = path.parent_path();
    if (parent.empty()) {
        return {DurableWriteStatus::FailedBeforeReplace, "File path has no parent directory", {}};
    }
    auto dirResult = ensureDirectoryChain(parent, ops);
    if (!dirResult.ok) {
        return {DurableWriteStatus::FailedBeforeReplace, std::move(dirResult.error),
                std::move(dirResult.failedSyncDirs)};
    }
#ifdef _WIN32
    constexpr bool atomicSyncParent = true;
#else
    constexpr bool atomicSyncParent = false;
#endif
    std::string writeError;
    if (!detail::invokeWriteAtomic(ops, path, bytes, &writeError, atomicSyncParent)) {
        return {DurableWriteStatus::FailedBeforeReplace, std::move(writeError),
                std::move(dirResult.failedSyncDirs)};
    }
    return detail::finalizeDurability(parent, std::move(dirResult.failedSyncDirs),
                                      std::move(dirResult.syncError), ops);
}

} // namespace nuski::settings
