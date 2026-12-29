// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/gfx/font.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace nuski::gfx {
namespace {

namespace fs = std::filesystem;
using Path = fs::path;

constexpr uint32_t max_entries = 65536;
constexpr uint32_t max_string = 16384;
constexpr std::string_view cache_magic = "NUSKIFT2";

#if defined(_WIN32)
Path environment(const wchar_t* name) {
#if defined(_MSC_VER)
    wchar_t* buf = nullptr;
    std::size_t len = 0;
    if (_wdupenv_s(&buf, &len, name) != 0 || buf == nullptr) return {};
    Path result = *buf ? Path(buf) : Path{};
    std::free(buf);
    return result;
#else
    const wchar_t* value = _wgetenv(name);
    return value && *value ? Path(value) : Path{};
#endif
}
#else
Path environment(const char* name) {
    auto value = std::getenv(name);
    return value && *value ? Path(value) : Path{};
}
#endif

Path under(const Path& root, const Path& relative) {
    if (root.empty()) return {};
    return root / relative;
}

#if !defined(_WIN32)
[[maybe_unused]] Path xdg(const char* variable, const Path& fallback) {
    auto value = environment(variable);
    return value.is_absolute() ? value : fallback;
}
#endif

std::vector<Path> fontRoots() {
#if defined(_WIN32)
    return {under(environment(L"WINDIR"), "Fonts"),
            under(environment(L"LOCALAPPDATA"), "Microsoft/Windows/Fonts")};
#elif defined(__APPLE__)
    return {"/System/Library/Fonts", "/Library/Fonts", "/Network/Library/Fonts",
            under(environment("HOME"), "Library/Fonts")};
#else
    auto home = environment("HOME");
    return {"/usr/share/fonts", "/usr/local/share/fonts",
            "/run/host/fonts", "/run/host/user-fonts",
            under(home, ".local/share/fonts"),
            under(xdg("XDG_DATA_HOME", {}), "fonts"), under(home, ".fonts")};
#endif
}

Path cachePath() {
#if defined(_WIN32)
    auto root = environment(L"LOCALAPPDATA");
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

std::string pathToCacheBytes(const Path& path) {
#if defined(_WIN32)
    try {
        auto u8 = path.generic_u8string();
        return {reinterpret_cast<const char*>(u8.data()), u8.size()};
    } catch (const std::exception&) {
        return {};
    }
#else
    return path.generic_string();
#endif
}

Path pathFromCacheBytes(std::string_view raw) {
#if defined(_WIN32)
    return Path(fromBytes(raw));
#else
    return Path(raw);
#endif
}

bool isFont(const Path& path) {
    try {
#if defined(_WIN32)
        auto ext = folded(path.extension().u8string());
#else
        auto ext = folded(fromBytes(path.extension().native()));
#endif
        return ext == u8".ttf" || ext == u8".otf" || ext == u8".ttc" || ext == u8".otc";
    } catch (const std::exception&) {
        return false;
    }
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

void visitDirectoryEntry(std::vector<FileStamp>& items, fs::recursive_directory_iterator& it) {
    std::error_code entryErr;
    const auto& entry = *it;
    if (entry.is_directory(entryErr)) {
        if (it.depth() >= 16) it.disable_recursion_pending();
        record(items, entry.path(), false);
        return;
    }
    if (!entryErr && isFont(entry.path()) && entry.is_regular_file(entryErr)) {
        record(items, entry.path(), true);
    }
}

void visitRoot(std::vector<FileStamp>& items, const Path& root) {
    std::error_code error;
    if (root.empty() || !fs::is_directory(root, error)) return;
    record(items, root, false);
    auto options = fs::directory_options::skip_permission_denied;
#if !defined(_WIN32) && !defined(__APPLE__)
    options |= fs::directory_options::follow_directory_symlink;
#endif
    for (fs::recursive_directory_iterator it(root, options, error), end;
         !error && it != end; it.increment(error)) {
        visitDirectoryEntry(items, it);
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
        for (auto ch : pathToCacheBytes(item.path)) hash = mix(hash, uint8_t(ch));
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
    result.path = pathFromCacheBytes(readString(stream));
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
    auto path = pathToCacheBytes(font.path);
    writeString(stream, path);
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
    const Path winFonts = under(environment(L"WINDIR"), "Fonts");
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
    for (const auto& path : candidates) {
        std::error_code ec;
        if (!fs::is_regular_file(path, ec)) continue;
        auto face = FontFace::loadFile(path, 0);
        if (!face) continue;
        SystemFont candidate{path, 0, face->names()};
        if (want.empty() || folded(fromBytes(candidate.names.family)) == want) return candidate;
    }
    return std::nullopt;
}

bool monospaceProbe(const FontFace& face) {
    if (face.isFixedPitch()) return true;
    const auto narrow = face.glyphId(U'i');
    const auto wide = face.glyphId(U'W');
    return narrow && wide && face.glyphMetrics(narrow).advance == face.glyphMetrics(wide).advance;
}

std::optional<SystemFont> loadMonospaceCandidate(const Path& path, uint32_t index = 0) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) return std::nullopt;
    auto face = FontFace::loadFile(path, index);
    if (!face || !monospaceProbe(*face)) return std::nullopt;
    return SystemFont{path, index, face->names()};
}

std::optional<SystemFont> fastMonospaceFont() {
#if defined(_WIN32)
    const Path winFonts = under(environment(L"WINDIR"), "Fonts");
    const std::array<Path, 4> candidates{under(winFonts, "consola.ttf"), under(winFonts, "CascadiaMono.ttf"),
                                         under(winFonts, "cour.ttf"), under(winFonts, "lucon.ttf")};
#elif defined(__APPLE__)
    const std::array<Path, 4> candidates{"/System/Library/Fonts/Menlo.ttc",
                                         "/System/Library/Fonts/Monaco.ttf",
                                         "/System/Library/Fonts/Courier.ttc",
                                         "/System/Library/Fonts/Supplemental/Courier New.ttf"};
#else
    const std::array<Path, 8> candidates{
        "/usr/share/fonts/noto/NotoSansMono-Regular.ttf",
        "/usr/share/fonts/TTF/NotoSansMono-Regular.ttf",
        "/usr/share/fonts/liberation/LiberationMono-Regular.ttf",
        "/usr/share/fonts/TTF/LiberationMono-Regular.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "/usr/share/fonts/ubuntu/UbuntuMono-Regular.ttf",
    };
#endif
    for (const auto& path : candidates) {
        if (auto font = loadMonospaceCandidate(path)) return font;
    }
    return std::nullopt;
}

std::optional<SystemFont> findMonospaceFamily(std::span<const SystemFont> fonts,
                                              std::span<const std::string_view> families) {
    for (auto family : families) {
        const auto desired = folded(fromBytes(family));
        for (const auto& font : fonts) {
            if (folded(fromBytes(font.names.family)) != desired) continue;
            if (auto loaded = loadMonospaceCandidate(font.path, font.face_index)) return loaded;
        }
    }
    return std::nullopt;
}

std::optional<SystemFont> scanFixedPitchFaces(std::span<const SystemFont> fonts) {
    const SystemFont* best = nullptr;
    int bestScore = 0;
    for (const auto& font : fonts) {
        auto face = FontFace::loadFile(font.path, font.face_index);
        if (!face || !face->isFixedPitch()) continue;
        const int score = styleScore(font);
        if (!best || score < bestScore) {
            best = &font;
            bestScore = score;
        }
    }
    return best ? std::optional<SystemFont>(*best) : std::nullopt;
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

struct UnicodeRangeBit {
    char32_t first;
    char32_t last;
    int bit;
};

int unicodeRangeBit(char32_t cp) {
    constexpr std::array<UnicodeRangeBit, 23> table{{
        {0x0000, 0x007f, 0},  {0x0080, 0x00ff, 1},  {0x0100, 0x017f, 2},  {0x0180, 0x024f, 3},
        {0x0300, 0x036f, 6},  {0x0370, 0x03ff, 7},  {0x0400, 0x04ff, 9},  {0x0590, 0x05ff, 11},
        {0x0600, 0x06ff, 13}, {0x0900, 0x097f, 15}, {0x0e00, 0x0e7f, 24}, {0x2000, 0x206f, 31},
        {0x2190, 0x21ff, 37}, {0x2200, 0x22ff, 38}, {0x25a0, 0x25ff, 45}, {0x2600, 0x26ff, 46},
        {0x2700, 0x27bf, 47}, {0x3000, 0x303f, 48}, {0x3040, 0x309f, 49}, {0x30a0, 0x30ff, 50},
        {0x4e00, 0x9fff, 59}, {0xac00, 0xd7af, 56}, {0x1f300, 0x1faff, 57},
    }};
    for (const auto& entry : table) {
        if (cp >= entry.first && cp <= entry.last) return entry.bit;
    }
    return -1;
}

bool hasRangeHint(const FontNames& names, char32_t cp) {
    int bit = unicodeRangeBit(cp);
    if (bit < 0) return false;
    return (names.unicode_ranges[size_t(bit) / 32] & (1u << (bit % 32))) != 0;
}

bool hasAnyRangeBits(const FontNames& names) {
    return (names.unicode_ranges[0] | names.unicode_ranges[1] |
            names.unicode_ranges[2] | names.unicode_ranges[3]) != 0;
}

bool candidateMayCover(const FontNames& names, char32_t cp) {
    int bit = unicodeRangeBit(cp);
    if (bit < 0 || !hasAnyRangeBits(names)) return true;
    return (names.unicode_ranges[size_t(bit) / 32] & (1u << (bit % 32))) != 0;
}

bool matchesLazyPass(const FontNames& names, char32_t cp, bool hintedPass) {
    bool hinted = hasRangeHint(names, cp);
    return hintedPass ? hinted : (!hinted && candidateMayCover(names, cp));
}

bool samePrimaryStyle(const FontNames& a, const FontNames& b) {
    return !a.family.empty() && folded(fromBytes(a.family)) == folded(fromBytes(b.family)) &&
           a.weight == b.weight && a.italic == b.italic;
}

bool alreadyAdded(std::span<const SystemFont> list, const SystemFont& candidate) {
    for (const auto& item : list) {
        if (item.path == candidate.path && item.face_index == candidate.face_index) return true;
    }
    return false;
}

void appendUniqueFallback(std::vector<SystemFont>& out, const SystemFont& font, const FontNames& primary) {
    if (out.size() >= 32 || samePrimaryStyle(font.names, primary) || alreadyAdded(out, font)) return;
    out.push_back(font);
}

void addRankedFamilies(std::vector<SystemFont>& out, std::span<const SystemFont> fonts,
                       std::span<const std::string_view> families, const FontNames& primary) {
    for (auto family : families) {
        if (auto* match = selectFamily(fonts, family)) appendUniqueFallback(out, *match, primary);
    }
}

bool isBetterRangeFont(int bits, const SystemFont& cand, int bestBits, const SystemFont* best) {
    if (!best) return true;
    return bits > bestBits || (bits == bestBits && styleScore(cand) < styleScore(*best));
}

const SystemFont* bestByRangeMask(std::span<const SystemFont> fonts, std::span<const SystemFont> chosen,
                                  const FontNames& primary, uint32_t word1Mask) {
    const SystemFont* best = nullptr;
    int bestBits = 0;
    for (const auto& font : fonts) {
        int bits = std::popcount(font.names.unicode_ranges[1] & word1Mask);
        if (bits == 0 || samePrimaryStyle(font.names, primary) || alreadyAdded(chosen, font)) continue;
        if (isBetterRangeFont(bits, font, bestBits, best)) {
            best = &font;
            bestBits = bits;
        }
    }
    return best;
}

int matchPenalty(const FontNames& names, uint16_t weight, bool italic) {
    int italicCost = (names.italic != italic) ? 10000 : 0;
    return italicCost + std::abs(int(names.weight) - int(weight));
}

bool isBetterFace(int penalty, uint32_t index, int bestPenalty, uint32_t bestId, bool found) {
    if (!found) return true;
    return penalty < bestPenalty || (penalty == bestPenalty && index < bestId);
}

bool tryCandidateFace(const std::deque<FontFace>& faces, uint32_t index, char32_t cp,
                      uint16_t weight, bool italic, uint32_t& bestId, int& bestPenalty, bool& found) {
    int penalty = matchPenalty(faces[index].names(), weight, italic);
    if (!isBetterFace(penalty, index, bestPenalty, bestId, found)) return false;
    if (faces[index].glyphId(cp) == 0) return false;
    bestId = index;
    bestPenalty = penalty;
    found = true;
    return penalty == 0 && index == 0;
}

std::optional<uint32_t> findLoadedFace(const std::deque<FontFace>& faces, char32_t cp,
                                       uint16_t weight, bool italic) {
    uint32_t bestId = 0;
    int bestPenalty = std::numeric_limits<int>::max();
    bool found = false;
    for (uint32_t i = 0; i < faces.size(); ++i) {
        if (!hasRangeHint(faces[i].names(), cp)) continue;
        if (tryCandidateFace(faces, i, cp, weight, italic, bestId, bestPenalty, found)) return bestId;
    }
    for (uint32_t i = 0; i < faces.size(); ++i) {
        if (hasRangeHint(faces[i].names(), cp)) continue;
        if (tryCandidateFace(faces, i, cp, weight, italic, bestId, bestPenalty, found)) return bestId;
    }
    return found ? std::optional<uint32_t>(bestId) : std::nullopt;
}

bool isSmpEmoji(char32_t cp) noexcept {
    return cp >= 0x1f300 && cp <= 0x1faff;
}

std::optional<uint32_t> findLoadedColorFace(const std::deque<FontFace>& faces, char32_t cp) {
    for (uint32_t i = 0; i < faces.size(); ++i) {
        const auto glyph = faces[i].glyphId(cp);
        if (glyph && faces[i].hasColorGlyph(glyph)) return i;
    }
    return std::nullopt;
}

std::uint64_t nextFontCollectionRevision() noexcept {
    static std::atomic<std::uint64_t> counter{0};
    return counter.fetch_add(1, std::memory_order_relaxed) + 1;
}

} // namespace

FontCollection::FontCollection(FontFace primary) : revision_(nextFontCollectionRevision()) {
    faces_.push_back(std::move(primary));
}

FontCollection::FontCollection(const FontCollection& other)
    : revision_(nextFontCollectionRevision()) {
    std::lock_guard lock(other.mutex_);
    faces_ = other.faces_;
    fallback_candidates_ = other.fallback_candidates_;
    tried_candidates_ = other.tried_candidates_;
    missing_cache_ = other.missing_cache_;
    system_fallbacks_enabled_ = other.system_fallbacks_enabled_;
    system_fallbacks_discovered_ = other.system_fallbacks_discovered_;
}

FontCollection::FontCollection(FontCollection&& other) noexcept
    : revision_(nextFontCollectionRevision()) {
    std::lock_guard lock(other.mutex_);
    faces_ = std::move(other.faces_);
    fallback_candidates_ = std::move(other.fallback_candidates_);
    tried_candidates_ = std::move(other.tried_candidates_);
    missing_cache_ = std::move(other.missing_cache_);
    system_fallbacks_enabled_ = other.system_fallbacks_enabled_;
    system_fallbacks_discovered_ = other.system_fallbacks_discovered_;
}

FontCollection& FontCollection::operator=(const FontCollection& other) {
    if (this != &other) {
        std::scoped_lock lock(mutex_, other.mutex_);
        faces_ = other.faces_;
        fallback_candidates_ = other.fallback_candidates_;
        tried_candidates_ = other.tried_candidates_;
        missing_cache_ = other.missing_cache_;
        system_fallbacks_enabled_ = other.system_fallbacks_enabled_;
        system_fallbacks_discovered_ = other.system_fallbacks_discovered_;
        revision_ = nextFontCollectionRevision();
    } else {
        std::lock_guard lock(mutex_);
        revision_ = nextFontCollectionRevision();
    }
    return *this;
}

FontCollection& FontCollection::operator=(FontCollection&& other) noexcept {
    if (this != &other) {
        std::scoped_lock lock(mutex_, other.mutex_);
        faces_ = std::move(other.faces_);
        fallback_candidates_ = std::move(other.fallback_candidates_);
        tried_candidates_ = std::move(other.tried_candidates_);
        missing_cache_ = std::move(other.missing_cache_);
        system_fallbacks_enabled_ = other.system_fallbacks_enabled_;
        system_fallbacks_discovered_ = other.system_fallbacks_discovered_;
        revision_ = nextFontCollectionRevision();
    } else {
        std::lock_guard lock(mutex_);
        revision_ = nextFontCollectionRevision();
    }
    return *this;
}

std::uint32_t FontCollection::addFace(FontFace face) {
    std::lock_guard lock(mutex_);
    if (faces_.size() >= std::numeric_limits<std::uint16_t>::max())
        throw std::length_error("FontCollection face limit exceeded");
    auto id = static_cast<std::uint32_t>(faces_.size());
    faces_.push_back(std::move(face));
    missing_cache_.clear();
    revision_ = nextFontCollectionRevision();
    return id;
}

std::uint16_t FontCollection::addFallback(FontFace face) {
    return static_cast<std::uint16_t>(addFace(std::move(face)));
}

void FontCollection::clearFallbacks() {
    std::lock_guard lock(mutex_);
    if (faces_.size() > 1) faces_.erase(faces_.begin() + 1, faces_.end());
    fallback_candidates_.clear();
    tried_candidates_.clear();
    missing_cache_.clear();
    system_fallbacks_enabled_ = false;
    system_fallbacks_discovered_ = false;
    revision_ = nextFontCollectionRevision();
}

void FontCollection::setFallbackCandidates(std::vector<SystemFont> candidates) {
    std::lock_guard lock(mutex_);
    fallback_candidates_ = std::move(candidates);
    tried_candidates_.assign(fallback_candidates_.size(), 0);
    missing_cache_.clear();
}

void FontCollection::enableSystemFallbacks() {
    std::lock_guard lock(mutex_);
    system_fallbacks_enabled_ = true;
    system_fallbacks_discovered_ = false;
    missing_cache_.clear();
}

void FontCollection::ensureSystemFallbacks() const {
    if (!system_fallbacks_enabled_ || system_fallbacks_discovered_) return;
    system_fallbacks_discovered_ = true;
    for (auto& cand : defaultFallbackFonts(faces_[0])) {
        if (!alreadyAdded(fallback_candidates_, cand)) {
            fallback_candidates_.push_back(std::move(cand));
            tried_candidates_.push_back(0);
        }
    }
}

bool FontCollection::isMissingCached(char32_t cp) const noexcept {
    return std::binary_search(missing_cache_.begin(), missing_cache_.end(), cp);
}

void FontCollection::cacheMissing(char32_t cp) const {
    if (missing_cache_.size() >= 65536) return;
    auto it = std::lower_bound(missing_cache_.begin(), missing_cache_.end(), cp);
    if (it == missing_cache_.end() || *it != cp) missing_cache_.insert(it, cp);
}

namespace {

#if defined(__linux__)
std::span<const std::string_view> commonFacePaths(char32_t cp) {
    static constexpr std::string_view symbols[]{
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/noto/NotoSansSymbols2-Regular.ttf",
        "/usr/share/fonts/truetype/noto/NotoSansSymbols2-Regular.ttf",
    };
    static constexpr std::string_view emoji[]{
        "/usr/share/fonts/noto/NotoColorEmoji.ttf",
        "/usr/share/fonts/truetype/noto/NotoColorEmoji.ttf",
    };
    static constexpr std::string_view cjk[]{
        "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    };
    if (isSmpEmoji(cp)) return emoji;
    if ((cp >= 0x2e80 && cp <= 0x9fff) || (cp >= 0xac00 && cp <= 0xd7af)) return cjk;
    return symbols;
}

// A missing UI symbol should not require indexing every installed font.
// Keep explicit candidates first and let the normal glyph checks decide
// whether we can skip catalog discovery for this code point.
bool offerCommonFace(char32_t cp, std::vector<SystemFont>& list, std::vector<std::uint8_t>& tried) {
    for (auto path : commonFacePaths(cp)) {
        std::error_code ec;
        SystemFont candidate{Path(path), 0, {}};
        if (!fs::is_regular_file(candidate.path, ec) || alreadyAdded(list, candidate)) continue;
        list.push_back(std::move(candidate));
        tried.push_back(0);
        return true;
    }
    return false;
}
#endif

bool useLazyCandidate(const FontNames& names, char32_t cp, bool hintedPass, bool colorOnly) {
    return colorOnly || matchesLazyPass(names, cp, hintedPass);
}

bool faceHasRequestedGlyph(const FontFace& face, char32_t cp, bool colorOnly) {
    const auto glyph = face.glyphId(cp);
    return glyph != 0 && (!colorOnly || face.hasColorGlyph(glyph));
}

} // namespace

std::optional<std::uint32_t> FontCollection::tryLazyCandidates(char32_t cp, bool hintedPass, bool colorOnly) const {
    for (size_t i = 0; i < fallback_candidates_.size(); ++i) {
        if (tried_candidates_[i]) continue;
        const auto& cand = fallback_candidates_[i];
        if (!useLazyCandidate(cand.names, cp, hintedPass, colorOnly)) continue;
        tried_candidates_[i] = 1;
        auto loaded = FontFace::loadFile(cand.path, cand.face_index);
        if (!loaded || faces_.size() >= std::numeric_limits<std::uint16_t>::max()) continue;
        auto id = static_cast<std::uint32_t>(faces_.size());
        faces_.push_back(std::move(*loaded));
        revision_ = nextFontCollectionRevision();
        if (faceHasRequestedGlyph(faces_[id], cp, colorOnly)) return id;
    }
    return std::nullopt;
}

std::optional<std::uint32_t> FontCollection::resolveLazyColor(char32_t cp) const {
#if defined(__linux__)
    if (system_fallbacks_enabled_ && !system_fallbacks_discovered_ &&
        offerCommonFace(cp, fallback_candidates_, tried_candidates_)) {
        if (auto id = tryLazyCandidates(cp, true, true)) return id;
    }
#endif
    ensureSystemFallbacks();
    if (auto id = tryLazyCandidates(cp, true, true)) return id;
    return tryLazyCandidates(cp, false, true);
}

std::optional<std::uint32_t> FontCollection::resolveLazy(char32_t cp) const {
    if (isMissingCached(cp)) return std::nullopt;
#if defined(__linux__)
    if (system_fallbacks_enabled_ && !system_fallbacks_discovered_ &&
        offerCommonFace(cp, fallback_candidates_, tried_candidates_)) {
        if (auto id = tryLazyCandidates(cp, true, false)) return id;
        if (auto id = tryLazyCandidates(cp, false, false)) return id;
    }
#endif
    ensureSystemFallbacks();
    if (auto id = tryLazyCandidates(cp, true, false)) return id;
    if (auto id = tryLazyCandidates(cp, false, false)) return id;
    cacheMissing(cp);
    return std::nullopt;
}

const FontFace& FontCollection::primary() const noexcept {
    std::lock_guard lock(mutex_);
    return faces_[0];
}

const FontFace& FontCollection::face(std::uint32_t faceId) const noexcept {
    std::lock_guard lock(mutex_);
    return faceId < faces_.size() ? faces_[faceId] : faces_[0];
}

std::size_t FontCollection::faceCount() const noexcept {
    std::lock_guard lock(mutex_);
    return faces_.size();
}

std::uint64_t FontCollection::revision() const noexcept {
    std::lock_guard lock(mutex_);
    return revision_;
}

bool FontCollection::hasGlyph(char32_t cp) const {
    std::lock_guard lock(mutex_);
    for (const auto& f : faces_) {
        if (hasRangeHint(f.names(), cp) && f.glyphId(cp) != 0) return true;
    }
    for (const auto& f : faces_) {
        if (!hasRangeHint(f.names(), cp) && f.glyphId(cp) != 0) return true;
    }
    return resolveLazy(cp).has_value();
}

std::uint32_t FontCollection::resolve(char32_t cp, std::uint16_t weight, bool italic) const {
    std::lock_guard lock(mutex_);
    if (isSmpEmoji(cp)) {
        if (auto color = findLoadedColorFace(faces_, cp)) return *color;
        if (auto lazyColor = resolveLazyColor(cp)) return *lazyColor;
    }
    if (auto id = findLoadedFace(faces_, cp, weight, italic)) return *id;
    if (auto lazyId = resolveLazy(cp)) return *lazyId;
    return 0;
}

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

std::optional<SystemFont> defaultMonospaceFont() {
    if (auto fast = fastMonospaceFont()) return fast;
    auto fonts = discoverSystemFonts();
    if (fonts.empty()) return std::nullopt;
#if defined(_WIN32)
    constexpr std::array<std::string_view, 4> families{"Consolas", "Cascadia Mono", "Courier New", "Lucida Console"};
#elif defined(__APPLE__)
    constexpr std::array<std::string_view, 4> families{"Menlo", "Monaco", "Courier New", "Courier"};
#else
    constexpr std::array<std::string_view, 8> families{
        "Noto Sans Mono", "DejaVu Sans Mono", "Liberation Mono", "Ubuntu Mono",
        "FreeMono", "Source Code Pro", "Courier New", "Monospace",
    };
#endif
    if (auto named = findMonospaceFamily(fonts, families)) return named;
    return scanFixedPitchFaces(fonts);
}

std::vector<SystemFont> defaultFallbackFonts(const FontFace& primary) {
    auto fonts = discoverSystemFonts();
    if (fonts.empty()) return {};
    std::vector<SystemFont> out;
#if defined(_WIN32)
    constexpr std::array<std::string_view, 13> families{
        "Segoe UI", "Arial", "Tahoma",
        "Segoe UI Symbol", "Cambria Math", "Segoe UI Emoji",
        "Yu Gothic UI", "Yu Gothic", "Meiryo", "Microsoft YaHei", "Malgun Gothic", "SimSun", "MS Gothic",
    };
#elif defined(__APPLE__)
    constexpr std::array<std::string_view, 13> families{
        "Helvetica Neue", "Arial Unicode MS", "SF Pro", "Lucida Grande",
        "Apple Symbols", "STIX Two Math", "STIXGeneral", "Symbol",
        "Hiragino Sans", "PingFang SC", "PingFang TC", "Apple SD Gothic Neo", "Songti SC",
    };
#else
    constexpr std::array<std::string_view, 19> families{
        "Noto Sans", "DejaVu Sans", "Liberation Sans", "Ubuntu", "FreeSans",
        "Noto Sans Symbols 2", "Noto Sans Symbols", "Noto Sans Math", "STIX Two Math", "Symbola",
        "Noto Color Emoji", "Noto Sans CJK SC", "Noto Sans CJK JP", "Noto Sans CJK TC", "Noto Sans CJK KR",
        "Source Han Sans SC", "Source Han Sans JP", "WenQuanYi Zen Hei", "Droid Sans Fallback",
    };
#endif
    const auto& primaryNames = primary.names();
    addRankedFamilies(out, fonts, families, primaryNames);
    constexpr std::array<uint32_t, 3> categoryMasks{
        (1u << 16) | (1u << 17) | (1u << 18) | (1u << 24) | (1u << 27),
        (1u << 5) | (1u << 13) | (1u << 14) | (1u << 15),
        (1u << 6),
    };
    for (auto mask : categoryMasks) {
        if (auto* extra = bestByRangeMask(fonts, out, primaryNames, mask))
            appendUniqueFallback(out, *extra, primaryNames);
    }
    return out;
}

} // namespace nuski::gfx
