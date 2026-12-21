// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/core/fs.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#else
#include <fcntl.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace nuski::core {
namespace {

using Path = std::filesystem::path;
constexpr std::string_view hex = "0123456789abcdef";

bool failFs(std::string* error, std::string_view message) {
    if (error) *error = std::string(message);
    return false;
}

#ifdef _WIN32
std::error_code lastError() {
    return {static_cast<int>(GetLastError()), std::system_category()};
}

bool isAccessDenied(const std::error_code& ec) noexcept {
    return ec.category() == std::system_category() && ec.value() == ERROR_ACCESS_DENIED;
}

std::error_code validateDirectory(const Path& directory) {
    std::error_code ec;
    const auto info = std::filesystem::status(directory, ec);
    if (ec) {
        return ec;
    }
    if (!std::filesystem::exists(info)) {
        return std::make_error_code(std::errc::no_such_file_or_directory);
    }
    if (!std::filesystem::is_directory(info)) {
        return std::make_error_code(std::errc::not_a_directory);
    }
    return {};
}

std::error_code syncFileHandle(HANDLE handle) {
    if (!handle || handle == INVALID_HANDLE_VALUE) {
        return std::make_error_code(std::errc::bad_file_descriptor);
    }
    if (!FlushFileBuffers(handle)) {
        return lastError();
    }
    return {};
}

std::wstring normalizeWinSlashes(const Path& path) {
    std::wstring wide = path.native();
    std::replace(wide.begin(), wide.end(), L'/', L'\\');
    return wide;
}

std::wstring addLongPrefix(std::wstring wide) {
    if (wide.starts_with(L"\\\\")) return L"\\\\?\\UNC\\" + wide.substr(2);
    return L"\\\\?\\" + wide;
}

std::wstring winLongPath(const Path& path) {
    auto wide = normalizeWinSlashes(path);
    if (wide.size() < 248 || wide.starts_with(L"\\\\?\\") || wide.starts_with(L"\\\\.\\")) {
        return wide;
    }
    if (wide.starts_with(L"\\\\") || (wide.size() >= 2 && wide[1] == L':')) {
        return addLongPrefix(std::move(wide));
    }
    std::error_code ec;
    const auto abs = std::filesystem::absolute(path, ec);
    return ec ? wide : addLongPrefix(normalizeWinSlashes(abs));
}

bool isRetryableMoveError(DWORD code) noexcept {
    return code == ERROR_SHARING_VIOLATION || code == ERROR_ACCESS_DENIED;
}

std::error_code moveFileWithRetry(const Path& source, const Path& destination, DWORD flags) {
    const auto src = winLongPath(source);
    const auto dst = winLongPath(destination);
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (MoveFileExW(src.c_str(), dst.c_str(), flags)) return {};
        const DWORD code = GetLastError();
        if (!isRetryableMoveError(code) || attempt == 4) {
            return {static_cast<int>(code), std::system_category()};
        }
        Sleep(static_cast<DWORD>(5 * (attempt + 1)));
    }
    return lastError();
}

// On Windows/NTFS, unelevated processes cannot open a directory handle with
// GENERIC_WRITE or call FlushFileBuffers on it (NTFS returns ERROR_ACCESS_DENIED).
// AtomicFile::commit relies on MOVEFILE_WRITE_THROUGH when syncParentDir is true
// so NTFS commits the rename metadata durably. Standalone fsyncDir verifies the
// target exists and is a directory, attempts a FILE_FLAG_BACKUP_SEMANTICS flush
// when permitted, and only ignores ERROR_ACCESS_DENIED on the verified directory.
std::error_code syncDirectoryHandle(const Path& directory) {
    if (auto invalid = validateDirectory(directory)) {
        return invalid;
    }
    const auto longDir = winLongPath(directory);
    const HANDLE handle = CreateFileW(
        longDir.c_str(), GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const auto err = lastError();
        return isAccessDenied(err) ? std::error_code{} : err;
    }
    auto status = syncFileHandle(handle);
    if (isAccessDenied(status)) {
        status.clear();
    }
    if (!CloseHandle(handle) && !status) {
        status = lastError();
    }
    return status;
}

class TemporaryFile {
public:
    explicit TemporaryFile(const Path& destination) {
        auto parent = destination.parent_path();
        for (int attempt = 0; attempt < 16; ++attempt) {
            path = parent / (".nuski-" + uuidV4());
            const auto longTemp = winLongPath(path);
            handle = CreateFileW(longTemp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
            if (handle != INVALID_HANDLE_VALUE) return;
            error = lastError();
            if (error.value() != ERROR_FILE_EXISTS) break;
        }
        path.clear();
    }

    TemporaryFile(const TemporaryFile&) = delete;
    TemporaryFile& operator=(const TemporaryFile&) = delete;

    ~TemporaryFile() { discard(); }

    void discard() noexcept {
        if (handle != INVALID_HANDLE_VALUE) {
            CloseHandle(handle);
            handle = INVALID_HANDLE_VALUE;
        }
        if (!path.empty()) {
            const auto longTemp = winLongPath(path);
            DeleteFileW(longTemp.c_str());
            path.clear();
        }
    }

    std::error_code finish(const Path& destination, bool syncParentDir) {
        if (auto status = syncFileHandle(handle)) return status;
        const auto file = handle;
        handle = INVALID_HANDLE_VALUE;
        if (!CloseHandle(file)) return lastError();
        // On Windows/NTFS, MOVEFILE_WRITE_THROUGH flushes the rename metadata
        // durably without requiring an elevated GENERIC_WRITE directory handle.
        const DWORD flags = MOVEFILE_REPLACE_EXISTING |
                            (syncParentDir ? MOVEFILE_WRITE_THROUGH : DWORD{0});
        if (auto status = moveFileWithRetry(path, destination, flags)) {
            return status;
        }
        path.clear();
        return {};
    }

    std::error_code write(std::string_view bytes) const {
        while (!bytes.empty()) {
            const auto chunk = static_cast<DWORD>(std::min<std::size_t>(bytes.size(), 1 << 20));
            DWORD written = 0;
            if (!WriteFile(handle, bytes.data(), chunk, &written, nullptr)) return lastError();
            if (!written) return std::make_error_code(std::errc::io_error);
            bytes.remove_prefix(written);
        }
        return {};
    }

    Path path;
    HANDLE handle = INVALID_HANDLE_VALUE;
    std::error_code error;
};

Path environmentPath(const wchar_t* name) {
    const auto size = GetEnvironmentVariableW(name, nullptr, 0);
    if (!size) return {};
    std::wstring value(size, L'\0');
    const auto read = GetEnvironmentVariableW(name, value.data(), size);
    if (!read || read >= size) return {};
    value.resize(read);
    return value;
}
#else
Path parentDirectory(const Path& destination) {
    auto parent = destination.parent_path();
    return parent.empty() ? Path(".") : parent;
}

std::error_code lastError() { return {errno, std::generic_category()}; }

std::error_code fsyncRetry(int fd) {
    int result = 0;
    do { result = ::fsync(fd); } while (result < 0 && errno == EINTR);
    return result == 0 ? std::error_code{} : lastError();
}

#ifdef __APPLE__
bool isFullFsyncUnsupported(int code) noexcept {
    return code == ENOTSUP || code == EINVAL || code == ENOTTY;
}

std::error_code syncFileHandle(int fd) {
    if (fd < 0) {
        return std::make_error_code(std::errc::bad_file_descriptor);
    }
    int result = 0;
    do { result = ::fcntl(fd, F_FULLFSYNC); } while (result < 0 && errno == EINTR);
    if (result == 0) {
        return {};
    }
    if (isFullFsyncUnsupported(errno)) {
        return fsyncRetry(fd);
    }
    return lastError();
}
#else
std::error_code syncFileHandle(int fd) {
    if (fd < 0) {
        return std::make_error_code(std::errc::bad_file_descriptor);
    }
    return fsyncRetry(fd);
}
#endif

std::error_code syncDirectoryHandle(const Path& directory) {
    int fd = -1;
    do { fd = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC); }
    while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        return lastError();
    }
    auto status = syncFileHandle(fd);
    if (::close(fd) != 0 && !status) {
        status = lastError();
    }
    return status;
}

int openTempFile(const Path& candidate) {
    int fd = -1;
    do {
        fd = ::open(candidate.c_str(),
                    O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    } while (fd < 0 && errno == EINTR);
    return fd;
}

std::error_code preserveExistingMode(int fd, const Path& destination) {
    struct stat info{};
    if (::lstat(destination.c_str(), &info) != 0) {
        return errno == ENOENT ? std::error_code{} : lastError();
    }
    if (!S_ISREG(info.st_mode)) {
        return {};
    }
    int rc = 0;
    do { rc = ::fchmod(fd, info.st_mode & 0777); } while (rc < 0 && errno == EINTR);
    return rc == 0 ? std::error_code{} : lastError();
}

class TemporaryFile {
public:
    explicit TemporaryFile(const Path& destination) {
        // O_EXCL gives each writer ownership of its temporary name.
        auto parent = destination.parent_path();
        for (int attempt = 0; attempt < 16; ++attempt) {
            path = parent / (".nuski-" + uuidV4());
            fd = openTempFile(path);
            if (fd >= 0) return;
            error = lastError();
            if (error.value() != EEXIST) break;
        }
        path.clear();
    }

    TemporaryFile(const TemporaryFile&) = delete;
    TemporaryFile& operator=(const TemporaryFile&) = delete;

    ~TemporaryFile() { discard(); }

    void discard() noexcept {
        if (fd >= 0) {
            ::close(fd);
            fd = -1;
        }
        if (!path.empty()) {
            ::unlink(path.c_str());
            path.clear();
        }
    }

    std::error_code finish(const Path& destination, bool syncParentDir) {
        if (auto status = preserveExistingMode(fd, destination)) return status;
        if (auto status = syncFileHandle(fd)) return status;
        const int file = fd;
        fd = -1;
        if (::close(file) != 0) return lastError();
        if (::rename(path.c_str(), destination.c_str()) != 0) return lastError();
        path.clear();
        if (syncParentDir) {
            return syncDirectoryHandle(parentDirectory(destination));
        }
        return {};
    }

    std::error_code write(std::string_view bytes) const {
        while (!bytes.empty()) {
            const auto size = std::min<std::size_t>(bytes.size(), 1 << 20);
            const auto written = ::write(fd, bytes.data(), size);
            if (written < 0 && errno == EINTR) continue;
            if (written < 0) return lastError();
            if (!written) return std::make_error_code(std::errc::io_error);
            bytes.remove_prefix(static_cast<std::size_t>(written));
        }
        return {};
    }

    Path path;
    int fd = -1;
    std::error_code error;
};

Path environmentPath(const char* name) {
    const char* value = std::getenv(name);
    return value ? Path(value) : Path{};
}

Path passwdHome() {
    std::vector<char> buffer(1024);
    while (buffer.size() <= (1 << 20)) {
        passwd entry{};
        passwd* result = nullptr;
        const int error = getpwuid_r(getuid(), &entry, buffer.data(), buffer.size(), &result);
        if (error != ERANGE) return result ? Path(result->pw_dir) : Path{};
        buffer.resize(buffer.size() * 2);
    }
    return {};
}
#endif

#ifndef __APPLE__
Path withFallback(Path preferred, Path fallback) {
    return preferred.is_absolute() ? preferred : fallback;
}
#endif

bool validPath(const Path& path) {
    return !path.empty() && path.native().find(Path::value_type{}) == Path::string_type::npos;
}

bool regular(const Path& path) {
    std::error_code error;
    return std::filesystem::is_regular_file(path, error);
}

#ifdef _WIN32
std::vector<Path> executableExtensions() {
    auto value = environmentPath(L"PATHEXT").native();
    if (value.empty()) value = L".COM;.EXE;.BAT;.CMD";
    std::vector<Path> extensions;
    std::wstring_view remaining(value);
    while (!remaining.empty()) {
        const auto end = remaining.find(L';');
        const auto suffix = remaining.substr(0, end);
        if (suffix.starts_with(L'.')) extensions.emplace_back(suffix);
        if (end == std::wstring_view::npos) break;
        remaining.remove_prefix(end + 1);
    }
    return extensions;
}

std::optional<Path> executable(const Path& path) {
    if (path.has_extension()) return regular(path) ? std::optional(path) : std::nullopt;
    const auto extensions = executableExtensions();
    for (const auto& suffix : extensions) {
        auto candidate = path;
        candidate += suffix.native();
        if (regular(candidate)) return candidate;
    }
    return std::nullopt;
}
#else
std::optional<Path> executable(const Path& path) {
    if (regular(path) && ::access(path.c_str(), X_OK) == 0) return path;
    return std::nullopt;
}
#endif

#ifdef _WIN32
constexpr wchar_t pathSeparator = L';';
Path searchPath() { return environmentPath(L"PATH"); }
#else
constexpr char pathSeparator = ':';
Path searchPath() {
    if (const auto* value = std::getenv("PATH")) return value;
    return "/bin:/usr/bin";
}
#endif

std::optional<Path> absoluteExecutable(const Path& candidate) {
    const auto result = executable(candidate);
    if (!result) return std::nullopt;
    std::error_code error;
    auto absolute = std::filesystem::absolute(*result, error);
    if (error) return std::nullopt;
    return absolute;
}

} // namespace

bool syncFileDurable(NativeFileHandle handle, std::string* error) {
    if (error) error->clear();
    if (const auto status = syncFileHandle(handle)) return failFs(error, status.message());
    return true;
}

bool fsyncDir(const Path& directory, std::string* error) {
    if (error) error->clear();
    if (!validPath(directory)) return failFs(error, "Invalid directory path");
    if (const auto status = syncDirectoryHandle(directory)) return failFs(error, status.message());
    return true;
}

struct AtomicFile::Impl {
    explicit Impl(Path target) : destination(std::move(target)) {
        if (!validPath(destination)) {
            openError = "Invalid file path";
            return;
        }
        temp.emplace(destination);
        if (temp->path.empty()) {
            openError = temp->error.message();
            temp.reset();
        }
    }

    [[nodiscard]] bool isOpen() const noexcept {
        return !finalized && temp.has_value() && !temp->path.empty();
    }

    Path destination;
    std::optional<TemporaryFile> temp;
    std::string openError;
    bool finalized = false;
};

AtomicFile::AtomicFile(Path destination)
    : impl_(std::make_unique<Impl>(std::move(destination))) {}

AtomicFile::~AtomicFile() = default;
AtomicFile::AtomicFile(AtomicFile&&) noexcept = default;
AtomicFile& AtomicFile::operator=(AtomicFile&&) noexcept = default;

bool AtomicFile::append(std::string_view bytes, std::string* error) {
    if (error) error->clear();
    if (!impl_ || impl_->finalized) return failFs(error, "AtomicFile is not open");
    if (!impl_->temp) return failFs(error, impl_->openError);
    if (const auto status = impl_->temp->write(bytes)) return failFs(error, status.message());
    return true;
}

bool AtomicFile::commit(bool syncParentDir, std::string* error) {
    if (error) error->clear();
    if (!impl_ || impl_->finalized) return failFs(error, "AtomicFile is not open");
    impl_->finalized = true;
    if (!impl_->temp) return failFs(error, impl_->openError);
    const auto status = impl_->temp->finish(impl_->destination, syncParentDir);
    impl_->temp.reset();
    if (status) return failFs(error, status.message());
    return true;
}

void AtomicFile::abort() noexcept {
    if (!impl_) return;
    impl_->finalized = true;
    impl_->temp.reset();
}

bool AtomicFile::isOpen() const noexcept { return impl_ && impl_->isOpen(); }

bool AtomicFile::write(const Path& path, std::string_view bytes, std::string* error,
                       bool syncParentDir) {
    AtomicFile file(path);
    if (!file.append(bytes, error)) return false;
    return file.commit(syncParentDir, error);
}

Path StandardPaths::homeDir() {
#ifdef _WIN32
    return environmentPath(L"USERPROFILE");
#else
    const auto home = environmentPath("HOME");
    if (home.is_absolute()) return home;
    return passwdHome();
#endif
}

Path StandardPaths::configDir() {
#ifdef _WIN32
    return withFallback(environmentPath(L"APPDATA"), homeDir() / "AppData/Roaming");
#elif defined(__APPLE__)
    return homeDir() / "Library/Application Support";
#else
    return withFallback(environmentPath("XDG_CONFIG_HOME"), homeDir() / ".config");
#endif
}

Path StandardPaths::cacheDir() {
#ifdef _WIN32
    return withFallback(environmentPath(L"LOCALAPPDATA"), homeDir() / "AppData/Local");
#elif defined(__APPLE__)
    return homeDir() / "Library/Caches";
#else
    return withFallback(environmentPath("XDG_CACHE_HOME"), homeDir() / ".cache");
#endif
}

Path StandardPaths::runtimeDir() {
    std::error_code error;
    const auto temporary = std::filesystem::temp_directory_path(error);
#ifdef _WIN32
    return withFallback(temporary, cacheDir() / "Temp");
#elif defined(__APPLE__)
    return temporary;
#else
    return withFallback(environmentPath("XDG_RUNTIME_DIR"),
                        temporary / ("nuski-" + std::to_string(getuid())));
#endif
}

std::optional<Path> StandardPaths::findExecutable(const Path& name) {
    if (!validPath(name)) return std::nullopt;
    if (name.has_parent_path() || name.has_root_path()) return absoluteExecutable(name);
    const auto search = searchPath().native();
    std::basic_string_view<Path::value_type> remaining(search);
    for (;;) {
        const auto end = remaining.find(pathSeparator);
        auto directory = Path(remaining.substr(0, end));
        if (directory.empty()) directory = ".";
        if (auto result = absoluteExecutable(directory / name)) return result;
        if (end == decltype(remaining)::npos) return std::nullopt;
        remaining.remove_prefix(end + 1);
    }
}

std::string uuidV4() {
    std::array<unsigned char, 16> bytes{};
#ifdef _WIN32
    if (BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(bytes.size()),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
        throw std::runtime_error("Could not generate UUID bytes");
#elif defined(__linux__)
    if (::getentropy(bytes.data(), bytes.size()) != 0)
        throw std::system_error(lastError(), "Could not generate UUID bytes");
#else
    ::arc4random_buf(bytes.data(), bytes.size());
#endif
    bytes[6] = (bytes[6] & 0x0F) | 0x40;
    bytes[8] = (bytes[8] & 0x3F) | 0x80;
    std::string text;
    text.reserve(36);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) text += '-';
        text += hex[bytes[i] >> 4];
        text += hex[bytes[i] & 15];
    }
    return text;
}

} // namespace nuski::core
