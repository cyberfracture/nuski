#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace nuski::gfx {

struct FontPoint {
    double x{}, y{};
};

enum class CurveKind { Line, Quadratic, Cubic };

struct OutlineSegment {
    CurveKind kind{};
    FontPoint to;
    FontPoint control1;
    FontPoint control2;
};

struct OutlineContour {
    FontPoint start;
    std::vector<OutlineSegment> segments;
};

using GlyphOutline = std::vector<OutlineContour>; // Font units, positive Y up.

struct FontMetrics {
    uint16_t units_per_em{};
    int16_t ascent{}, descent{}, line_gap{};
    uint16_t glyph_count{};
};

struct GlyphMetrics {
    uint16_t advance{};
    int16_t left_bearing{};
};

struct FontNames {
    std::string family, subfamily;
    uint16_t weight{400};
    bool italic{};
    std::array<uint32_t, 4> unicode_ranges{};
};

struct PairAdjustment {
    int32_t first_advance{}, second_advance{};
    int32_t first_x{}, first_y{}, second_x{}, second_y{};
};

struct GlyphBitmap {
    int width{}, height{};
    int bearing_x{}, bearing_y{}; // Pixels from origin to top-left, positive Y up.
    double advance{};
    std::vector<uint8_t> alpha; // Tightly packed R8, top row first.
};

class FontFace {
public:
    // Owns the bytes. Invalid faces, including out-of-range TTC indices, return nullopt.
    static std::optional<FontFace> load(std::span<const uint8_t> bytes, uint32_t index = 0);
    static std::optional<FontFace> loadFile(const std::filesystem::path& path, uint32_t index = 0);

    const FontMetrics& metrics() const noexcept;
    const FontNames& names() const noexcept;
    uint16_t glyphId(char32_t codepoint) const;
    GlyphMetrics glyphMetrics(uint16_t glyph) const;
    PairAdjustment pairAdjustment(uint16_t left, uint16_t right) const;
    int32_t kerning(uint16_t left, uint16_t right) const;
    std::optional<GlyphOutline> outline(uint16_t glyph) const;
    GlyphBitmap rasterize(uint16_t glyph, double px_size, unsigned phase = 0) const;

private:
    struct Data;
    explicit FontFace(std::shared_ptr<const Data> data);
    static std::optional<FontFace> parse(std::vector<uint8_t> bytes, uint32_t index);
    std::shared_ptr<const Data> data_;
};

struct SystemFont {
    std::filesystem::path path;
    uint32_t face_index{};
    FontNames names;
};

std::vector<SystemFont> discoverSystemFonts();
std::optional<SystemFont> defaultSystemFont();

namespace font_detail {

struct InvalidFont {};

// A checked view used by the SFNT and CFF parsers. All offsets are relative to the view.
class Bytes {
public:
    Bytes() = default;
    explicit Bytes(std::span<const uint8_t> bytes) : bytes_(bytes) {}
    size_t size() const { return bytes_.size(); }
    bool has(size_t at, size_t length) const { return at <= size() && length <= size() - at; }
    std::span<const uint8_t> span() const { return bytes_; }

    Bytes slice(size_t at, size_t length) const {
        if (!has(at, length)) throw InvalidFont{};
        return Bytes(bytes_.subspan(at, length));
    }
    Bytes tail(size_t at) const {
        if (at > size()) throw InvalidFont{};
        return slice(at, size() - at);
    }
    uint8_t u8(size_t at) const { return slice(at, 1).bytes_[0]; }
    uint16_t u16(size_t at) const {
        auto bytes = slice(at, 2).bytes_;
        return static_cast<uint16_t>((uint16_t(bytes[0]) << 8) | bytes[1]);
    }
    uint32_t u32(size_t at) const {
        auto bytes = slice(at, 4).bytes_;
        return (uint32_t(bytes[0]) << 24) | (uint32_t(bytes[1]) << 16) |
               (uint32_t(bytes[2]) << 8) | bytes[3];
    }
    int16_t s16(size_t at) const { return std::bit_cast<int16_t>(u16(at)); }
    int32_t s32(size_t at) const { return std::bit_cast<int32_t>(u32(at)); }

private:
    std::span<const uint8_t> bytes_;
};

class Cursor {
public:
    explicit Cursor(Bytes bytes) : bytes_(bytes) {}
    size_t position() const { return pos_; }
    bool done() const { return pos_ == bytes_.size(); }
    Bytes take(size_t count) {
        auto result = bytes_.slice(pos_, count);
        pos_ += count;
        return result;
    }
    uint8_t u8() { return take(1).u8(0); }
    uint16_t u16() { return take(2).u16(0); }
    int8_t s8() { return std::bit_cast<int8_t>(u8()); }
    int16_t s16() { return take(2).s16(0); }
    int32_t s32() { return take(4).s32(0); }

private:
    Bytes bytes_;
    size_t pos_{};
};

struct CffFont {
    std::vector<Bytes> charstrings;
    std::vector<Bytes> global_subrs;
    std::vector<std::vector<Bytes>> local_subrs;
    std::vector<uint8_t> fd_select;
    std::vector<uint16_t> charset;
    std::array<double, 6> matrix{1, 0, 0, 1, 0, 0};
    std::vector<std::array<double, 6>> fd_matrices;
};

std::vector<uint8_t> readFontFile(const std::filesystem::path& path);
uint32_t faceCount(Bytes bytes);
CffFont parseCff(Bytes bytes, uint16_t glyph_count, uint16_t units_per_em);
GlyphOutline decodeCff(const CffFont& font, uint16_t glyph);

} // namespace font_detail
} // namespace nuski::gfx
