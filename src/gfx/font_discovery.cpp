#include <nuski/gfx/font.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <string_view>
#include <utility>

namespace nuski::gfx {
namespace {

namespace fs = std::filesystem;
using Path = fs::path;

constexpr uint32_t max_entries = 65536;
constexpr uint32_t max_string = 16384;
constexpr std::string_view cache_magic = "NUSKIFT1";

Path environment(const char* name) {
    auto value = std::getenv(name);
    return value && *value ? Path(value) : Path{};
}

Path under(const Path& root, const Path& relative) {
    if (root.empty()) return {};
    return root / relative;
}

[[maybe_unused]] Path xdg(const char* variable, const Path& fallback) {
    auto value = environment(variable);
    return value.is_absolute() ? value : fallback;
}

std::vector<Path> fontRoots() {
#if defined(_WIN32)
    return {under(environment("WINDIR"), "Fonts"),
            under(environment("LOCALAPPDATA"), "Microsoft/Windows/Fonts")};
#elif defined(__APPLE__)
    return {"/System/Library/Fonts", "/Library/Fonts", "/Network/Library/Fonts",
            under(environment("HOME"), "Library/Fonts")};
#else
    auto home = environment("HOME");
    return {"/usr/share/fonts", "/usr/local/share/fonts", under(home, ".local/share/fonts"),
            under(xdg("XDG_DATA_HOME", {}), "fonts"), under(home, ".fonts")};
#endif
}

Path cachePath() {
#if defined(_WIN32)
    auto root = environment("LOCALAPPDATA");
#elif defined(__APPLE__)
    auto root = under(environment("HOME"), "Library/Caches");
#else
    auto root = xdg("XDG_CACHE_HOME", under(environment("HOME"), ".cache"));
#endif
    return under(root, "nuski/font_index_v1.bin");
}

std::u8string folded(std::u8string text) {
    for (auto& ch : text) {
        if (ch >= u8'A' && ch <= u8'Z') ch += u8'a' - u8'A';
    }
    return text;
}

std::u8string fromBytes(std::string_view text) {
    return {text.begin(), text.end()};
}

bool isFont(const Path& path) {
    auto ext = folded(path.extension().u8string());
    return ext == u8".ttf" || ext == u8".otf" || ext == u8".ttc" || ext == u8".otc";
}

struct FileStamp {
    Path path;
    uint64_t mtime{};
    uint64_t size{};
    bool is_font{};
};

void record(std::vector<FileStamp>& items, const Path& path, bool is_font) {
    std::error_code error;
    auto time = fs::last_write_time(path, error);
    if (error) return;
    uint64_t size = 0;
    if (is_font) {
        size = fs::file_size(path, error);
        if (error) return;
    }
    items.push_back({path, static_cast<uint64_t>(time.time_since_epoch().count()), size, is_font});
}

void visitRoot(std::vector<FileStamp>& items, const Path& root) {
    std::error_code error;
    if (root.empty() || !fs::is_directory(root, error)) return;
    record(items, root, false);
    auto options = fs::directory_options::skip_permission_denied;
    for (fs::recursive_directory_iterator it(root, options, error), end; it != end; it.increment(error)) {
        const auto& entry = *it;
        if (entry.is_directory(error)) record(items, entry.path(), false);
        else if (isFont(entry.path()) && entry.is_regular_file(error)) record(items, entry.path(), true);
    }
}

std::vector<FileStamp> catalog() {
    std::vector<FileStamp> items;
    for (const auto& root : fontRoots()) visitRoot(items, root);
    auto pathLess = [](const FileStamp& a, const FileStamp& b) { return a.path < b.path; };
    auto samePath = [](const FileStamp& a, const FileStamp& b) { return a.path == b.path; };
    std::sort(items.begin(), items.end(), pathLess);
    items.erase(std::unique(items.begin(), items.end(), samePath), items.end());
    return items;
}

uint64_t mix(uint64_t hash, uint8_t byte) { return (hash ^ byte) * 1099511628211ull; }

uint64_t mixInteger(uint64_t hash, uint64_t value) {
    for (unsigned shift = 0; shift < 64; shift += 8) hash = mix(hash, uint8_t(value >> shift));
    return hash;
}

uint64_t fingerprint(std::span<const FileStamp> items) {
    uint64_t hash = 14695981039346656037ull;
    for (const auto& item : items) {
        for (auto ch : item.path.generic_u8string()) hash = mix(hash, uint8_t(ch));
        hash = mix(hash, item.is_font ? 1 : 0);
        hash = mixInteger(hash, item.mtime);
        hash = mixInteger(hash, item.size);
    }
    return hash;
}

uint64_t readInt(std::istream& stream, unsigned bytes) {
    uint64_t result = 0;
    for (unsigned i = 0; i < bytes; ++i) {
        int c = stream.get();
        if (c == std::char_traits<char>::eof()) throw font_detail::InvalidFont{};
        result |= uint64_t(c) << (8 * i);
    }
    return result;
}

std::string readString(std::istream& stream) {
    auto size = readInt(stream, 4);
    if (size > max_string) throw font_detail::InvalidFont{};
    std::string value(static_cast<size_t>(size), '\0');
    if (!stream.read(value.data(), static_cast<std::streamsize>(size))) throw font_detail::InvalidFont{};
    return value;
}

SystemFont readEntry(std::istream& stream) {
    SystemFont result;
    result.path = Path(fromBytes(readString(stream)));
    result.face_index = static_cast<uint32_t>(readInt(stream, 4));
    result.names.family = readString(stream);
    result.names.subfamily = readString(stream);
    result.names.weight = static_cast<uint16_t>(readInt(stream, 2));
    result.names.italic = readInt(stream, 1) != 0;
    for (auto& bits : result.names.unicode_ranges) bits = static_cast<uint32_t>(readInt(stream, 4));
    return result;
}

std::optional<std::vector<SystemFont>> loadCache(const Path& path, uint64_t key) {
    std::ifstream stream(path, std::ios::binary);
    std::array<char, cache_magic.size()> magic{};
    if (!stream.read(magic.data(), magic.size())) return std::nullopt;
    if (std::string_view(magic.data(), magic.size()) != cache_magic) return std::nullopt;
    try {
        if (readInt(stream, 8) != key) return std::nullopt;
        auto count = readInt(stream, 4);
        if (count > max_entries) return std::nullopt;
        std::vector<SystemFont> result;
        for (size_t i = 0; i < count; ++i) result.push_back(readEntry(stream));
        if (stream.peek() != std::char_traits<char>::eof()) return std::nullopt;
        return result;
    } catch (const font_detail::InvalidFont&) {
        return std::nullopt;
    } catch (const fs::filesystem_error&) {
        return std::nullopt;
    }
}

void writeInt(std::ostream& stream, uint64_t value, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i) stream.put(static_cast<char>(uint8_t(value >> (8 * i))));
}

void writeString(std::ostream& stream, std::string_view value) {
    if (value.size() > max_string) {
        stream.setstate(std::ios::failbit);
        return;
    }
    writeInt(stream, value.size(), 4);
    stream.write(value.data(), static_cast<std::streamsize>(value.size()));
}

void writeEntry(std::ostream& stream, const SystemFont& font) {
    auto path = font.path.generic_u8string();
    writeString(stream, {reinterpret_cast<const char*>(path.data()), path.size()});
    writeInt(stream, font.face_index, 4);
    writeString(stream, font.names.family);
    writeString(stream, font.names.subfamily);
    writeInt(stream, font.names.weight, 2);
    writeInt(stream, font.names.italic, 1);
    for (auto bits : font.names.unicode_ranges) writeInt(stream, bits, 4);
}

Path temporaryDirectory(const Path& parent) {
    static std::atomic<uint64_t> sequence{0};
    auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
    std::error_code error;
    for (unsigned i = 0; i < 8; ++i) {
        auto name = ".font-index-" + std::to_string(tick) + "-" + std::to_string(sequence++);
        auto directory = parent / name;
        if (fs::create_directory(directory, error)) return directory;
        if (error) break;
    }
    return {};
}

void saveCache(const Path& path, uint64_t key, const std::vector<SystemFont>& fonts) {
    if (path.empty() || fonts.size() > max_entries) return;
    std::error_code error;
    auto parent = path.parent_path();
    fs::create_directories(parent, error);
    if (error) return;
    auto directory = temporaryDirectory(parent);
    if (directory.empty()) return;
    auto temporary = directory / path.filename();
    std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
    stream.write(cache_magic.data(), cache_magic.size());
    writeInt(stream, key, 8);
    writeInt(stream, fonts.size(), 4);
    for (const auto& font : fonts) writeEntry(stream, font);
    stream.close();
    if (stream) fs::rename(temporary, path, error);
    fs::remove(temporary, error);
    fs::remove(directory, error);
}

std::vector<SystemFont> indexFonts(std::span<const FileStamp> items) {
    std::vector<SystemFont> result;
    for (const auto& item : items) {
        if (!item.is_font) continue;
        auto bytes = font_detail::readFontFile(item.path);
        auto count = font_detail::faceCount(font_detail::Bytes(bytes));
        for (uint32_t index = 0; index < std::min(count, 4096u); ++index) {
            if (auto face = FontFace::load(bytes, index)) result.push_back({item.path, index, face->names()});
        }
    }
    return result;
}

#if !defined(_WIN32) && !defined(__APPLE__)
std::string_view trimmed(std::string_view value) {
    constexpr std::string_view spaces = " \t\r";
    auto first = value.find_first_not_of(spaces);
    if (first == std::string_view::npos) return {};
    return value.substr(first, value.find_last_not_of(spaces) - first + 1);
}

std::string kdeFamily() {
    auto config = xdg("XDG_CONFIG_HOME", under(environment("HOME"), ".config"));
    std::ifstream stream(under(config, "kdeglobals"));
    std::string line;
    bool general = false;
    while (std::getline(stream, line)) {
        auto text = trimmed(line);
        if (text.starts_with('[')) general = text == "[General]";
        if (!general) continue;
        auto equals = text.find('=');
        if (equals == std::string_view::npos || trimmed(text.substr(0, equals)) != "font") continue;
        auto value = text.substr(equals + 1);
        return std::string(trimmed(value.substr(0, value.find(','))));
    }
    return {};
}
#endif

int styleScore(const SystemFont& font) {
    return std::abs(int(font.names.weight) - 400) + (font.names.italic ? 1000 : 0);
}

const SystemFont* selectFamily(std::span<const SystemFont> fonts, std::string_view family) {
    auto desired = folded(fromBytes(family));
    const SystemFont* best = nullptr;
    for (const auto& font : fonts) {
        if (folded(fromBytes(font.names.family)) != desired) continue;
        if (!best || styleScore(font) < styleScore(*best)) best = &font;
    }
    return best;
}

std::optional<SystemFont> fastDefaultFont(std::string_view preferred) {
#if defined(_WIN32)
    const Path winFonts = under(environment("WINDIR"), "Fonts");
    const std::array<Path, 2> candidates{under(winFonts, "segoeui.ttf"), under(winFonts, "arial.ttf")};
#elif defined(__APPLE__)
    const std::array<Path, 2> candidates{"/System/Library/Fonts/HelveticaNeue.ttc",
                                         "/System/Library/Fonts/Supplemental/Arial.ttf"};
#else
    const std::array<Path, 6> candidates{
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/TTF/NotoSans-Regular.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/TTF/LiberationSans-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    };
#endif
    const auto want = folded(fromBytes(preferred));
    std::optional<SystemFont> fallback;
    for (const auto& path : candidates) {
        std::error_code ec;
        if (!fs::is_regular_file(path, ec)) continue;
        auto face = FontFace::loadFile(path, 0);
        if (!face) continue;
        SystemFont candidate{path, 0, face->names()};
        if (want.empty() || folded(fromBytes(candidate.names.family)) == want) return candidate;
        if (!fallback) fallback = std::move(candidate);
    }
    return fallback;
}

std::string preferredUiFamily() {
#if !defined(_WIN32) && !defined(__APPLE__)
    return kdeFamily();
#else
    return {};
#endif
}

std::optional<SystemFont> selectDefaultFrom(std::span<const SystemFont> fonts, std::string_view preferred) {
    if (!preferred.empty()) {
        if (auto font = selectFamily(fonts, preferred)) return *font;
    }
#if defined(_WIN32)
    constexpr std::array priorities{"Segoe UI", "Arial"};
#elif defined(__APPLE__)
    constexpr std::array priorities{"Helvetica Neue", "Helvetica", "Arial"};
#else
    constexpr std::array priorities{"Noto Sans", "Liberation Sans", "DejaVu Sans"};
#endif
    for (auto family : priorities) {
        if (auto font = selectFamily(fonts, family)) return *font;
    }
    return *std::min_element(fonts.begin(), fonts.end(), [](const auto& a, const auto& b) {
        return styleScore(a) < styleScore(b);
    });
}

} // namespace

std::vector<SystemFont> discoverSystemFonts() {
    auto items = catalog();
    auto key = fingerprint(items);
    auto path = cachePath();
    if (auto cache = loadCache(path, key)) return std::move(*cache);
    auto fonts = indexFonts(items);
    saveCache(path, key, fonts);
    return fonts;
}

std::optional<SystemFont> defaultSystemFont() {
    const auto preferred = preferredUiFamily();
    if (auto fast = fastDefaultFont(preferred)) return fast;
    auto fonts = discoverSystemFonts();
    if (fonts.empty()) return std::nullopt;
    return selectDefaultFrom(fonts, preferred);
}

} // namespace nuski::gfx
