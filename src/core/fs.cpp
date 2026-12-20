// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/core/fs.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <random>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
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

using Word = std::uint32_t;
using Digest = std::array<Word, 8>;
constexpr Digest initial{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                         0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
constexpr std::array<Word, 64> constants{
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

Word bigEndian(const char* bytes) {
    Word result = 0;
    for (std::size_t i = 0; i < 4; ++i) result = (result << 8) | static_cast<unsigned char>(bytes[i]);
    return result;
}

std::array<Word, 64> schedule(const char* block) {
    std::array<Word, 64> words{};
    for (std::size_t i = 0; i < 16; ++i) words[i] = bigEndian(block + 4 * i);
    for (std::size_t i = 16; i < words.size(); ++i) {
        const auto x = words[i - 15];
        const auto y = words[i - 2];
        const auto s0 = std::rotr(x, 7) ^ std::rotr(x, 18) ^ (x >> 3);
        const auto s1 = std::rotr(y, 17) ^ std::rotr(y, 19) ^ (y >> 10);
        words[i] = words[i - 16] + s0 + words[i - 7] + s1;
    }
    return words;
}

void compress(Digest& digest, const char* block) {
    const auto words = schedule(block);
    auto [a, b, c, d, e, f, g, h] = digest;
    for (std::size_t i = 0; i < words.size(); ++i) {
        const auto upper = std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25);
        const auto choose = (e & f) ^ (~e & g);
        const auto t1 = h + upper + choose + constants[i] + words[i];
        const auto lower = std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22);
        const auto majority = (a & b) ^ (a & c) ^ (b & c);
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + lower + majority;
    }
    const Digest result{a, b, c, d, e, f, g, h};
    for (std::size_t i = 0; i < result.size(); ++i) digest[i] += result[i];
}

void finishDigest(Digest& digest, std::string_view tail, std::uint64_t bitLength) {
    std::array<char, 128> padded{};
    std::ranges::copy(tail, padded.begin());
    padded[tail.size()] = static_cast<char>(0x80);
    const auto end = tail.size() < 56 ? 64 : 128;
    for (int i = 1; i <= 8; ++i) {
        padded[end - i] = static_cast<char>(bitLength & 0xFF);
        bitLength >>= 8;
    }
    compress(digest, padded.data());
    if (end == 128) compress(digest, padded.data() + 64);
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

std::string sha256(std::string_view bytes) {
    auto digest = initial;
    const auto bitLength = static_cast<std::uint64_t>(bytes.size()) * 8;
    while (bytes.size() >= 64) {
        compress(digest, bytes.data());
        bytes.remove_prefix(64);
    }
    finishDigest(digest, bytes, bitLength);
    std::string text;
    text.reserve(64);
    for (auto word : digest) {
        for (int shift = 28; shift >= 0; shift -= 4) text += hex[(word >> shift) & 15];
    }
    return text;
}

std::string uuidV4() {
    std::random_device random;
    std::uniform_int_distribution<unsigned> distribution(0, 255);
    std::array<unsigned, 16> bytes{};
    for (auto& byte : bytes) byte = distribution(random);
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
