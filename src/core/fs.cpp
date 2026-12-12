#include "nuski/core/fs.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <random>
#include <system_error>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <pwd.h>
#include <unistd.h>
#endif

namespace nuski::core {
namespace {

using Path = std::filesystem::path;
constexpr std::string_view hex = "0123456789abcdef";

#ifdef _WIN32
std::error_code lastError() {
    return {static_cast<int>(GetLastError()), std::system_category()};
}

class TemporaryFile {
public:
    explicit TemporaryFile(const Path& destination) {
        auto parent = destination.parent_path();
        for (int attempt = 0; attempt < 16; ++attempt) {
            path = parent / (".nuski-" + uuidV4());
            handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
            if (handle != INVALID_HANDLE_VALUE) return;
            error = lastError();
            if (error.value() != ERROR_FILE_EXISTS) break;
        }
        path.clear();
    }

    ~TemporaryFile() {
        if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
        if (!path.empty()) DeleteFileW(path.c_str());
    }

    std::error_code finish(const Path& destination) {
        if (!FlushFileBuffers(handle)) return lastError();
        const auto file = handle;
        handle = INVALID_HANDLE_VALUE;
        if (!CloseHandle(file)) return lastError();
        if (!MoveFileExW(path.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING |
                                                           MOVEFILE_WRITE_THROUGH))
            return lastError();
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
std::error_code lastError() { return {errno, std::generic_category()}; }

class TemporaryFile {
public:
    explicit TemporaryFile(const Path& destination) {
        // O_EXCL gives each writer ownership of its temporary name.
        auto parent = destination.parent_path();
        for (int attempt = 0; attempt < 16; ++attempt) {
            path = parent / (".nuski-" + uuidV4());
            fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
            if (fd >= 0) return;
            error = lastError();
            if (error.value() != EEXIST) break;
        }
        path.clear();
    }

    ~TemporaryFile() {
        if (fd >= 0) ::close(fd);
        if (!path.empty()) ::unlink(path.c_str());
    }

    std::error_code finish(const Path& destination) {
        int result;
        do { result = ::fsync(fd); } while (result < 0 && errno == EINTR);
        if (result < 0) return lastError();
        const int file = fd;
        fd = -1;
        if (::close(file) != 0) return lastError();
        if (::rename(path.c_str(), destination.c_str()) != 0) return lastError();
        path.clear();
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

bool AtomicFile::write(const Path& path, std::string_view bytes, std::string* error) {
    if (error) error->clear();
    if (!validPath(path)) {
        if (error) *error = "Invalid file path";
        return false;
    }
    TemporaryFile temp(path);
    auto status = temp.error;
    if (temp.path.empty()) {
        if (error) *error = status.message();
        return false;
    }
    status = temp.write(bytes);
    if (!status) status = temp.finish(path);
    if (status && error) *error = status.message();
    return !status;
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
