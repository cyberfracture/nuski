#include <nuski/gfx/text_layout.h>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>

namespace nuski::gfx {
namespace {

uint8_t byteAt(std::string_view text, size_t at) { return static_cast<uint8_t>(text[at]); }
bool continuation(uint8_t byte) { return (byte & 0xc0) == 0x80; }

unsigned utf8Length(uint8_t byte) {
    if (byte < 0x80) return 1;
    if (byte >= 0xc2 && byte <= 0xdf) return 2;
    if (byte >= 0xe0 && byte <= 0xef) return 3;
    return byte >= 0xf0 && byte <= 0xf4 ? 4 : 0;
}

Utf8Scalar multibyte(std::string_view text, size_t at, unsigned length) {
    constexpr std::array<char32_t, 5> minimum{0, 0, 0x80, 0x800, 0x10000};
    constexpr std::array<uint8_t, 5> mask{0, 0, 0x1f, 0x0f, 0x07};
    const Utf8Scalar invalid{0xfffd, at + 1};
    if (length == 0 || length > text.size() - at) return invalid;
    char32_t cp = byteAt(text, at) & mask[length];
    for (unsigned i = 1; i < length; ++i) {
        auto byte = byteAt(text, at + i);
        if (!continuation(byte)) return invalid;
        cp = (cp << 6) | (byte & 0x3f);
    }
    if (cp < minimum[length] || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) return invalid;
    return {cp, at + length};
}

enum class Break : uint8_t {
    Other, Control, CR, Extend, L, LF, LV, LVT, T, V, SpacingMark, Prepend, RegionalIndicator, ZWJ
};

enum class Indic : uint8_t { None, Consonant, Extend, Linker };

struct Range {
    char32_t first;
    uint16_t span;
    uint8_t value;

    template<class Property>
    constexpr Range(char32_t start, char32_t end, Property property)
        : first(start), span(static_cast<uint16_t>(end - start)), value(static_cast<uint8_t>(property)) {}
};

// Unicode 17.0 Character Database properties, merged into ranges.
// Copyright Unicode, Inc. https://www.unicode.org/license.txt
// https://www.unicode.org/Public/17.0.0/ucd/
constexpr Range break_ranges[]{
    {0x0, 0x9, Break::Control}, {0xA, 0xA, Break::LF}, {0xB, 0xC, Break::Control},
    {0xD, 0xD, Break::CR}, {0xE, 0x1F, Break::Control}, {0x7F, 0x9F, Break::Control},
    {0xAD, 0xAD, Break::Control}, {0x300, 0x36F, Break::Extend}, {0x483, 0x489, Break::Extend},
    {0x591, 0x5BD, Break::Extend}, {0x5BF, 0x5BF, Break::Extend}, {0x5C1, 0x5C2, Break::Extend},
    {0x5C4, 0x5C5, Break::Extend}, {0x5C7, 0x5C7, Break::Extend}, {0x600, 0x605, Break::Prepend},
    {0x610, 0x61A, Break::Extend}, {0x61C, 0x61C, Break::Control}, {0x64B, 0x65F, Break::Extend},
    {0x670, 0x670, Break::Extend}, {0x6D6, 0x6DC, Break::Extend}, {0x6DD, 0x6DD, Break::Prepend},
    {0x6DF, 0x6E4, Break::Extend}, {0x6E7, 0x6E8, Break::Extend}, {0x6EA, 0x6ED, Break::Extend},
    {0x70F, 0x70F, Break::Prepend}, {0x711, 0x711, Break::Extend}, {0x730, 0x74A, Break::Extend},
    {0x7A6, 0x7B0, Break::Extend}, {0x7EB, 0x7F3, Break::Extend}, {0x7FD, 0x7FD, Break::Extend},
    {0x816, 0x819, Break::Extend}, {0x81B, 0x823, Break::Extend}, {0x825, 0x827, Break::Extend},
    {0x829, 0x82D, Break::Extend}, {0x859, 0x85B, Break::Extend}, {0x890, 0x891, Break::Prepend},
    {0x897, 0x89F, Break::Extend}, {0x8CA, 0x8E1, Break::Extend}, {0x8E2, 0x8E2, Break::Prepend},
    {0x8E3, 0x902, Break::Extend}, {0x903, 0x903, Break::SpacingMark}, {0x93A, 0x93A, Break::Extend},
    {0x93B, 0x93B, Break::SpacingMark}, {0x93C, 0x93C, Break::Extend}, {0x93E, 0x940, Break::SpacingMark},
    {0x941, 0x948, Break::Extend}, {0x949, 0x94C, Break::SpacingMark}, {0x94D, 0x94D, Break::Extend},
    {0x94E, 0x94F, Break::SpacingMark}, {0x951, 0x957, Break::Extend}, {0x962, 0x963, Break::Extend},
    {0x981, 0x981, Break::Extend}, {0x982, 0x983, Break::SpacingMark}, {0x9BC, 0x9BC, Break::Extend},
    {0x9BE, 0x9BE, Break::Extend}, {0x9BF, 0x9C0, Break::SpacingMark}, {0x9C1, 0x9C4, Break::Extend},
    {0x9C7, 0x9C8, Break::SpacingMark}, {0x9CB, 0x9CC, Break::SpacingMark}, {0x9CD, 0x9CD, Break::Extend},
    {0x9D7, 0x9D7, Break::Extend}, {0x9E2, 0x9E3, Break::Extend}, {0x9FE, 0x9FE, Break::Extend},
    {0xA01, 0xA02, Break::Extend}, {0xA03, 0xA03, Break::SpacingMark}, {0xA3C, 0xA3C, Break::Extend},
    {0xA3E, 0xA40, Break::SpacingMark}, {0xA41, 0xA42, Break::Extend}, {0xA47, 0xA48, Break::Extend},
    {0xA4B, 0xA4D, Break::Extend}, {0xA51, 0xA51, Break::Extend}, {0xA70, 0xA71, Break::Extend},
    {0xA75, 0xA75, Break::Extend}, {0xA81, 0xA82, Break::Extend}, {0xA83, 0xA83, Break::SpacingMark},
    {0xABC, 0xABC, Break::Extend}, {0xABE, 0xAC0, Break::SpacingMark}, {0xAC1, 0xAC5, Break::Extend},
    {0xAC7, 0xAC8, Break::Extend}, {0xAC9, 0xAC9, Break::SpacingMark}, {0xACB, 0xACC, Break::SpacingMark},
    {0xACD, 0xACD, Break::Extend}, {0xAE2, 0xAE3, Break::Extend}, {0xAFA, 0xAFF, Break::Extend},
    {0xB01, 0xB01, Break::Extend}, {0xB02, 0xB03, Break::SpacingMark}, {0xB3C, 0xB3C, Break::Extend},
    {0xB3E, 0xB3F, Break::Extend}, {0xB40, 0xB40, Break::SpacingMark}, {0xB41, 0xB44, Break::Extend},
    {0xB47, 0xB48, Break::SpacingMark}, {0xB4B, 0xB4C, Break::SpacingMark}, {0xB4D, 0xB4D, Break::Extend},
    {0xB55, 0xB57, Break::Extend}, {0xB62, 0xB63, Break::Extend}, {0xB82, 0xB82, Break::Extend},
    {0xBBE, 0xBBE, Break::Extend}, {0xBBF, 0xBBF, Break::SpacingMark}, {0xBC0, 0xBC0, Break::Extend},
    {0xBC1, 0xBC2, Break::SpacingMark}, {0xBC6, 0xBC8, Break::SpacingMark}, {0xBCA, 0xBCC, Break::SpacingMark},
    {0xBCD, 0xBCD, Break::Extend}, {0xBD7, 0xBD7, Break::Extend}, {0xC00, 0xC00, Break::Extend},
    {0xC01, 0xC03, Break::SpacingMark}, {0xC04, 0xC04, Break::Extend}, {0xC3C, 0xC3C, Break::Extend},
    {0xC3E, 0xC40, Break::Extend}, {0xC41, 0xC44, Break::SpacingMark}, {0xC46, 0xC48, Break::Extend},
    {0xC4A, 0xC4D, Break::Extend}, {0xC55, 0xC56, Break::Extend}, {0xC62, 0xC63, Break::Extend},
    {0xC81, 0xC81, Break::Extend}, {0xC82, 0xC83, Break::SpacingMark}, {0xCBC, 0xCBC, Break::Extend},
    {0xCBE, 0xCBE, Break::SpacingMark}, {0xCBF, 0xCC0, Break::Extend}, {0xCC1, 0xCC1, Break::SpacingMark},
    {0xCC2, 0xCC2, Break::Extend}, {0xCC3, 0xCC4, Break::SpacingMark}, {0xCC6, 0xCC8, Break::Extend},
    {0xCCA, 0xCCD, Break::Extend}, {0xCD5, 0xCD6, Break::Extend}, {0xCE2, 0xCE3, Break::Extend},
    {0xCF3, 0xCF3, Break::SpacingMark}, {0xD00, 0xD01, Break::Extend}, {0xD02, 0xD03, Break::SpacingMark},
    {0xD3B, 0xD3C, Break::Extend}, {0xD3E, 0xD3E, Break::Extend}, {0xD3F, 0xD40, Break::SpacingMark},
    {0xD41, 0xD44, Break::Extend}, {0xD46, 0xD48, Break::SpacingMark}, {0xD4A, 0xD4C, Break::SpacingMark},
    {0xD4D, 0xD4D, Break::Extend}, {0xD4E, 0xD4E, Break::Prepend}, {0xD57, 0xD57, Break::Extend},
    {0xD62, 0xD63, Break::Extend}, {0xD81, 0xD81, Break::Extend}, {0xD82, 0xD83, Break::SpacingMark},
    {0xDCA, 0xDCA, Break::Extend}, {0xDCF, 0xDCF, Break::Extend}, {0xDD0, 0xDD1, Break::SpacingMark},
    {0xDD2, 0xDD4, Break::Extend}, {0xDD6, 0xDD6, Break::Extend}, {0xDD8, 0xDDE, Break::SpacingMark},
    {0xDDF, 0xDDF, Break::Extend}, {0xDF2, 0xDF3, Break::SpacingMark}, {0xE31, 0xE31, Break::Extend},
    {0xE33, 0xE33, Break::SpacingMark}, {0xE34, 0xE3A, Break::Extend}, {0xE47, 0xE4E, Break::Extend},
    {0xEB1, 0xEB1, Break::Extend}, {0xEB3, 0xEB3, Break::SpacingMark}, {0xEB4, 0xEBC, Break::Extend},
    {0xEC8, 0xECE, Break::Extend}, {0xF18, 0xF19, Break::Extend}, {0xF35, 0xF35, Break::Extend},
    {0xF37, 0xF37, Break::Extend}, {0xF39, 0xF39, Break::Extend}, {0xF3E, 0xF3F, Break::SpacingMark},
    {0xF71, 0xF7E, Break::Extend}, {0xF7F, 0xF7F, Break::SpacingMark}, {0xF80, 0xF84, Break::Extend},
    {0xF86, 0xF87, Break::Extend}, {0xF8D, 0xF97, Break::Extend}, {0xF99, 0xFBC, Break::Extend},
    {0xFC6, 0xFC6, Break::Extend}, {0x102D, 0x1030, Break::Extend}, {0x1031, 0x1031, Break::SpacingMark},
    {0x1032, 0x1037, Break::Extend}, {0x1039, 0x103A, Break::Extend}, {0x103B, 0x103C, Break::SpacingMark},
    {0x103D, 0x103E, Break::Extend}, {0x1056, 0x1057, Break::SpacingMark}, {0x1058, 0x1059, Break::Extend},
    {0x105E, 0x1060, Break::Extend}, {0x1071, 0x1074, Break::Extend}, {0x1082, 0x1082, Break::Extend},
    {0x1084, 0x1084, Break::SpacingMark}, {0x1085, 0x1086, Break::Extend}, {0x108D, 0x108D, Break::Extend},
    {0x109D, 0x109D, Break::Extend}, {0x1100, 0x115F, Break::L}, {0x1160, 0x11A7, Break::V},
    {0x11A8, 0x11FF, Break::T}, {0x135D, 0x135F, Break::Extend}, {0x1712, 0x1715, Break::Extend},
    {0x1732, 0x1734, Break::Extend}, {0x1752, 0x1753, Break::Extend}, {0x1772, 0x1773, Break::Extend},
    {0x17B4, 0x17B5, Break::Extend}, {0x17B6, 0x17B6, Break::SpacingMark}, {0x17B7, 0x17BD, Break::Extend},
    {0x17BE, 0x17C5, Break::SpacingMark}, {0x17C6, 0x17C6, Break::Extend}, {0x17C7, 0x17C8, Break::SpacingMark},
    {0x17C9, 0x17D3, Break::Extend}, {0x17DD, 0x17DD, Break::Extend}, {0x180B, 0x180D, Break::Extend},
    {0x180E, 0x180E, Break::Control}, {0x180F, 0x180F, Break::Extend}, {0x1885, 0x1886, Break::Extend},
    {0x18A9, 0x18A9, Break::Extend}, {0x1920, 0x1922, Break::Extend}, {0x1923, 0x1926, Break::SpacingMark},
    {0x1927, 0x1928, Break::Extend}, {0x1929, 0x192B, Break::SpacingMark}, {0x1930, 0x1931, Break::SpacingMark},
    {0x1932, 0x1932, Break::Extend}, {0x1933, 0x1938, Break::SpacingMark}, {0x1939, 0x193B, Break::Extend},
    {0x1A17, 0x1A18, Break::Extend}, {0x1A19, 0x1A1A, Break::SpacingMark}, {0x1A1B, 0x1A1B, Break::Extend},
    {0x1A55, 0x1A55, Break::SpacingMark}, {0x1A56, 0x1A56, Break::Extend}, {0x1A57, 0x1A57, Break::SpacingMark},
    {0x1A58, 0x1A5E, Break::Extend}, {0x1A60, 0x1A60, Break::Extend}, {0x1A62, 0x1A62, Break::Extend},
    {0x1A65, 0x1A6C, Break::Extend}, {0x1A6D, 0x1A72, Break::SpacingMark}, {0x1A73, 0x1A7C, Break::Extend},
    {0x1A7F, 0x1A7F, Break::Extend}, {0x1AB0, 0x1ADD, Break::Extend}, {0x1AE0, 0x1AEB, Break::Extend},
    {0x1B00, 0x1B03, Break::Extend}, {0x1B04, 0x1B04, Break::SpacingMark}, {0x1B34, 0x1B3D, Break::Extend},
    {0x1B3E, 0x1B41, Break::SpacingMark}, {0x1B42, 0x1B44, Break::Extend}, {0x1B6B, 0x1B73, Break::Extend},
    {0x1B80, 0x1B81, Break::Extend}, {0x1B82, 0x1B82, Break::SpacingMark}, {0x1BA1, 0x1BA1, Break::SpacingMark},
    {0x1BA2, 0x1BA5, Break::Extend}, {0x1BA6, 0x1BA7, Break::SpacingMark}, {0x1BA8, 0x1BAD, Break::Extend},
    {0x1BE6, 0x1BE6, Break::Extend}, {0x1BE7, 0x1BE7, Break::SpacingMark}, {0x1BE8, 0x1BE9, Break::Extend},
    {0x1BEA, 0x1BEC, Break::SpacingMark}, {0x1BED, 0x1BED, Break::Extend}, {0x1BEE, 0x1BEE, Break::SpacingMark},
    {0x1BEF, 0x1BF3, Break::Extend}, {0x1C24, 0x1C2B, Break::SpacingMark}, {0x1C2C, 0x1C33, Break::Extend},
    {0x1C34, 0x1C35, Break::SpacingMark}, {0x1C36, 0x1C37, Break::Extend}, {0x1CD0, 0x1CD2, Break::Extend},
    {0x1CD4, 0x1CE0, Break::Extend}, {0x1CE1, 0x1CE1, Break::SpacingMark}, {0x1CE2, 0x1CE8, Break::Extend},
    {0x1CED, 0x1CED, Break::Extend}, {0x1CF4, 0x1CF4, Break::Extend}, {0x1CF7, 0x1CF7, Break::SpacingMark},
    {0x1CF8, 0x1CF9, Break::Extend}, {0x1DC0, 0x1DFF, Break::Extend}, {0x200B, 0x200B, Break::Control},
    {0x200C, 0x200C, Break::Extend}, {0x200D, 0x200D, Break::ZWJ}, {0x200E, 0x200F, Break::Control},
    {0x2028, 0x202E, Break::Control}, {0x2060, 0x206F, Break::Control}, {0x20D0, 0x20F0, Break::Extend},
    {0x2CEF, 0x2CF1, Break::Extend}, {0x2D7F, 0x2D7F, Break::Extend}, {0x2DE0, 0x2DFF, Break::Extend},
    {0x302A, 0x302F, Break::Extend}, {0x3099, 0x309A, Break::Extend}, {0xA66F, 0xA672, Break::Extend},
    {0xA674, 0xA67D, Break::Extend}, {0xA69E, 0xA69F, Break::Extend}, {0xA6F0, 0xA6F1, Break::Extend},
    {0xA802, 0xA802, Break::Extend}, {0xA806, 0xA806, Break::Extend}, {0xA80B, 0xA80B, Break::Extend},
    {0xA823, 0xA824, Break::SpacingMark}, {0xA825, 0xA826, Break::Extend}, {0xA827, 0xA827, Break::SpacingMark},
    {0xA82C, 0xA82C, Break::Extend}, {0xA880, 0xA881, Break::SpacingMark}, {0xA8B4, 0xA8C3, Break::SpacingMark},
    {0xA8C4, 0xA8C5, Break::Extend}, {0xA8E0, 0xA8F1, Break::Extend}, {0xA8FF, 0xA8FF, Break::Extend},
    {0xA926, 0xA92D, Break::Extend}, {0xA947, 0xA951, Break::Extend}, {0xA952, 0xA952, Break::SpacingMark},
    {0xA953, 0xA953, Break::Extend}, {0xA960, 0xA97C, Break::L}, {0xA980, 0xA982, Break::Extend},
    {0xA983, 0xA983, Break::SpacingMark}, {0xA9B3, 0xA9B3, Break::Extend}, {0xA9B4, 0xA9B5, Break::SpacingMark},
    {0xA9B6, 0xA9B9, Break::Extend}, {0xA9BA, 0xA9BB, Break::SpacingMark}, {0xA9BC, 0xA9BD, Break::Extend},
    {0xA9BE, 0xA9BF, Break::SpacingMark}, {0xA9C0, 0xA9C0, Break::Extend}, {0xA9E5, 0xA9E5, Break::Extend},
    {0xAA29, 0xAA2E, Break::Extend}, {0xAA2F, 0xAA30, Break::SpacingMark}, {0xAA31, 0xAA32, Break::Extend},
    {0xAA33, 0xAA34, Break::SpacingMark}, {0xAA35, 0xAA36, Break::Extend}, {0xAA43, 0xAA43, Break::Extend},
    {0xAA4C, 0xAA4C, Break::Extend}, {0xAA4D, 0xAA4D, Break::SpacingMark}, {0xAA7C, 0xAA7C, Break::Extend},
    {0xAAB0, 0xAAB0, Break::Extend}, {0xAAB2, 0xAAB4, Break::Extend}, {0xAAB7, 0xAAB8, Break::Extend},
    {0xAABE, 0xAABF, Break::Extend}, {0xAAC1, 0xAAC1, Break::Extend}, {0xAAEB, 0xAAEB, Break::SpacingMark},
    {0xAAEC, 0xAAED, Break::Extend}, {0xAAEE, 0xAAEF, Break::SpacingMark}, {0xAAF5, 0xAAF5, Break::SpacingMark},
    {0xAAF6, 0xAAF6, Break::Extend}, {0xABE3, 0xABE4, Break::SpacingMark}, {0xABE5, 0xABE5, Break::Extend},
    {0xABE6, 0xABE7, Break::SpacingMark}, {0xABE8, 0xABE8, Break::Extend}, {0xABE9, 0xABEA, Break::SpacingMark},
    {0xABEC, 0xABEC, Break::SpacingMark}, {0xABED, 0xABED, Break::Extend}, {0xD7B0, 0xD7C6, Break::V},
    {0xD7CB, 0xD7FB, Break::T}, {0xFB1E, 0xFB1E, Break::Extend}, {0xFE00, 0xFE0F, Break::Extend},
    {0xFE20, 0xFE2F, Break::Extend}, {0xFEFF, 0xFEFF, Break::Control}, {0xFF9E, 0xFF9F, Break::Extend},
    {0xFFF0, 0xFFFB, Break::Control}, {0x101FD, 0x101FD, Break::Extend}, {0x102E0, 0x102E0, Break::Extend},
    {0x10376, 0x1037A, Break::Extend}, {0x10A01, 0x10A03, Break::Extend}, {0x10A05, 0x10A06, Break::Extend},
    {0x10A0C, 0x10A0F, Break::Extend}, {0x10A38, 0x10A3A, Break::Extend}, {0x10A3F, 0x10A3F, Break::Extend},
    {0x10AE5, 0x10AE6, Break::Extend}, {0x10D24, 0x10D27, Break::Extend}, {0x10D69, 0x10D6D, Break::Extend},
    {0x10EAB, 0x10EAC, Break::Extend}, {0x10EFA, 0x10EFF, Break::Extend}, {0x10F46, 0x10F50, Break::Extend},
    {0x10F82, 0x10F85, Break::Extend}, {0x11000, 0x11000, Break::SpacingMark}, {0x11001, 0x11001, Break::Extend},
    {0x11002, 0x11002, Break::SpacingMark}, {0x11038, 0x11046, Break::Extend}, {0x11070, 0x11070, Break::Extend},
    {0x11073, 0x11074, Break::Extend}, {0x1107F, 0x11081, Break::Extend}, {0x11082, 0x11082, Break::SpacingMark},
    {0x110B0, 0x110B2, Break::SpacingMark}, {0x110B3, 0x110B6, Break::Extend}, {0x110B7, 0x110B8, Break::SpacingMark},
    {0x110B9, 0x110BA, Break::Extend}, {0x110BD, 0x110BD, Break::Prepend}, {0x110C2, 0x110C2, Break::Extend},
    {0x110CD, 0x110CD, Break::Prepend}, {0x11100, 0x11102, Break::Extend}, {0x11127, 0x1112B, Break::Extend},
    {0x1112C, 0x1112C, Break::SpacingMark}, {0x1112D, 0x11134, Break::Extend}, {0x11145, 0x11146, Break::SpacingMark},
    {0x11173, 0x11173, Break::Extend}, {0x11180, 0x11181, Break::Extend}, {0x11182, 0x11182, Break::SpacingMark},
    {0x111B3, 0x111B5, Break::SpacingMark}, {0x111B6, 0x111BE, Break::Extend}, {0x111BF, 0x111BF, Break::SpacingMark},
    {0x111C0, 0x111C0, Break::Extend}, {0x111C2, 0x111C3, Break::Prepend}, {0x111C9, 0x111CC, Break::Extend},
    {0x111CE, 0x111CE, Break::SpacingMark}, {0x111CF, 0x111CF, Break::Extend}, {0x1122C, 0x1122E, Break::SpacingMark},
    {0x1122F, 0x11231, Break::Extend}, {0x11232, 0x11233, Break::SpacingMark}, {0x11234, 0x11237, Break::Extend},
    {0x1123E, 0x1123E, Break::Extend}, {0x11241, 0x11241, Break::Extend}, {0x112DF, 0x112DF, Break::Extend},
    {0x112E0, 0x112E2, Break::SpacingMark}, {0x112E3, 0x112EA, Break::Extend}, {0x11300, 0x11301, Break::Extend},
    {0x11302, 0x11303, Break::SpacingMark}, {0x1133B, 0x1133C, Break::Extend}, {0x1133E, 0x1133E, Break::Extend},
    {0x1133F, 0x1133F, Break::SpacingMark}, {0x11340, 0x11340, Break::Extend}, {0x11341, 0x11344, Break::SpacingMark},
    {0x11347, 0x11348, Break::SpacingMark}, {0x1134B, 0x1134C, Break::SpacingMark}, {0x1134D, 0x1134D, Break::Extend},
    {0x11357, 0x11357, Break::Extend}, {0x11362, 0x11363, Break::SpacingMark}, {0x11366, 0x1136C, Break::Extend},
    {0x11370, 0x11374, Break::Extend}, {0x113B8, 0x113B8, Break::Extend}, {0x113B9, 0x113BA, Break::SpacingMark},
    {0x113BB, 0x113C0, Break::Extend}, {0x113C2, 0x113C2, Break::Extend}, {0x113C5, 0x113C5, Break::Extend},
    {0x113C7, 0x113C9, Break::Extend}, {0x113CA, 0x113CA, Break::SpacingMark}, {0x113CC, 0x113CD, Break::SpacingMark},
    {0x113CE, 0x113D0, Break::Extend}, {0x113D1, 0x113D1, Break::Prepend}, {0x113D2, 0x113D2, Break::Extend},
    {0x113E1, 0x113E2, Break::Extend}, {0x11435, 0x11437, Break::SpacingMark}, {0x11438, 0x1143F, Break::Extend},
    {0x11440, 0x11441, Break::SpacingMark}, {0x11442, 0x11444, Break::Extend}, {0x11445, 0x11445, Break::SpacingMark},
    {0x11446, 0x11446, Break::Extend}, {0x1145E, 0x1145E, Break::Extend}, {0x114B0, 0x114B0, Break::Extend},
    {0x114B1, 0x114B2, Break::SpacingMark}, {0x114B3, 0x114B8, Break::Extend}, {0x114B9, 0x114B9, Break::SpacingMark},
    {0x114BA, 0x114BA, Break::Extend}, {0x114BB, 0x114BC, Break::SpacingMark}, {0x114BD, 0x114BD, Break::Extend},
    {0x114BE, 0x114BE, Break::SpacingMark}, {0x114BF, 0x114C0, Break::Extend}, {0x114C1, 0x114C1, Break::SpacingMark},
    {0x114C2, 0x114C3, Break::Extend}, {0x115AF, 0x115AF, Break::Extend}, {0x115B0, 0x115B1, Break::SpacingMark},
    {0x115B2, 0x115B5, Break::Extend}, {0x115B8, 0x115BB, Break::SpacingMark}, {0x115BC, 0x115BD, Break::Extend},
    {0x115BE, 0x115BE, Break::SpacingMark}, {0x115BF, 0x115C0, Break::Extend}, {0x115DC, 0x115DD, Break::Extend},
    {0x11630, 0x11632, Break::SpacingMark}, {0x11633, 0x1163A, Break::Extend}, {0x1163B, 0x1163C, Break::SpacingMark},
    {0x1163D, 0x1163D, Break::Extend}, {0x1163E, 0x1163E, Break::SpacingMark}, {0x1163F, 0x11640, Break::Extend},
    {0x116AB, 0x116AB, Break::Extend}, {0x116AC, 0x116AC, Break::SpacingMark}, {0x116AD, 0x116AD, Break::Extend},
    {0x116AE, 0x116AF, Break::SpacingMark}, {0x116B0, 0x116B7, Break::Extend}, {0x1171D, 0x1171D, Break::Extend},
    {0x1171E, 0x1171E, Break::SpacingMark}, {0x1171F, 0x1171F, Break::Extend}, {0x11722, 0x11725, Break::Extend},
    {0x11726, 0x11726, Break::SpacingMark}, {0x11727, 0x1172B, Break::Extend}, {0x1182C, 0x1182E, Break::SpacingMark},
    {0x1182F, 0x11837, Break::Extend}, {0x11838, 0x11838, Break::SpacingMark}, {0x11839, 0x1183A, Break::Extend},
    {0x11930, 0x11930, Break::Extend}, {0x11931, 0x11935, Break::SpacingMark}, {0x11937, 0x11938, Break::SpacingMark},
    {0x1193B, 0x1193E, Break::Extend}, {0x1193F, 0x1193F, Break::Prepend}, {0x11940, 0x11940, Break::SpacingMark},
    {0x11941, 0x11941, Break::Prepend}, {0x11942, 0x11942, Break::SpacingMark}, {0x11943, 0x11943, Break::Extend},
    {0x119D1, 0x119D3, Break::SpacingMark}, {0x119D4, 0x119D7, Break::Extend}, {0x119DA, 0x119DB, Break::Extend},
    {0x119DC, 0x119DF, Break::SpacingMark}, {0x119E0, 0x119E0, Break::Extend}, {0x119E4, 0x119E4, Break::SpacingMark},
    {0x11A01, 0x11A0A, Break::Extend}, {0x11A33, 0x11A38, Break::Extend}, {0x11A39, 0x11A39, Break::SpacingMark},
    {0x11A3B, 0x11A3E, Break::Extend}, {0x11A47, 0x11A47, Break::Extend}, {0x11A51, 0x11A56, Break::Extend},
    {0x11A57, 0x11A58, Break::SpacingMark}, {0x11A59, 0x11A5B, Break::Extend}, {0x11A84, 0x11A89, Break::Prepend},
    {0x11A8A, 0x11A96, Break::Extend}, {0x11A97, 0x11A97, Break::SpacingMark}, {0x11A98, 0x11A99, Break::Extend},
    {0x11B60, 0x11B60, Break::Extend}, {0x11B61, 0x11B61, Break::SpacingMark}, {0x11B62, 0x11B64, Break::Extend},
    {0x11B65, 0x11B65, Break::SpacingMark}, {0x11B66, 0x11B66, Break::Extend}, {0x11B67, 0x11B67, Break::SpacingMark},
    {0x11C2F, 0x11C2F, Break::SpacingMark}, {0x11C30, 0x11C36, Break::Extend}, {0x11C38, 0x11C3D, Break::Extend},
    {0x11C3E, 0x11C3E, Break::SpacingMark}, {0x11C3F, 0x11C3F, Break::Extend}, {0x11C92, 0x11CA7, Break::Extend},
    {0x11CA9, 0x11CA9, Break::SpacingMark}, {0x11CAA, 0x11CB0, Break::Extend}, {0x11CB1, 0x11CB1, Break::SpacingMark},
    {0x11CB2, 0x11CB3, Break::Extend}, {0x11CB4, 0x11CB4, Break::SpacingMark}, {0x11CB5, 0x11CB6, Break::Extend},
    {0x11D31, 0x11D36, Break::Extend}, {0x11D3A, 0x11D3A, Break::Extend}, {0x11D3C, 0x11D3D, Break::Extend},
    {0x11D3F, 0x11D45, Break::Extend}, {0x11D46, 0x11D46, Break::Prepend}, {0x11D47, 0x11D47, Break::Extend},
    {0x11D8A, 0x11D8E, Break::SpacingMark}, {0x11D90, 0x11D91, Break::Extend}, {0x11D93, 0x11D94, Break::SpacingMark},
    {0x11D95, 0x11D95, Break::Extend}, {0x11D96, 0x11D96, Break::SpacingMark}, {0x11D97, 0x11D97, Break::Extend},
    {0x11EF3, 0x11EF4, Break::Extend}, {0x11EF5, 0x11EF6, Break::SpacingMark}, {0x11F00, 0x11F01, Break::Extend},
    {0x11F02, 0x11F02, Break::Prepend}, {0x11F03, 0x11F03, Break::SpacingMark}, {0x11F34, 0x11F35, Break::SpacingMark},
    {0x11F36, 0x11F3A, Break::Extend}, {0x11F3E, 0x11F3F, Break::SpacingMark}, {0x11F40, 0x11F42, Break::Extend},
    {0x11F5A, 0x11F5A, Break::Extend}, {0x13430, 0x1343F, Break::Control}, {0x13440, 0x13440, Break::Extend},
    {0x13447, 0x13455, Break::Extend}, {0x1611E, 0x16129, Break::Extend}, {0x1612A, 0x1612C, Break::SpacingMark},
    {0x1612D, 0x1612F, Break::Extend}, {0x16AF0, 0x16AF4, Break::Extend}, {0x16B30, 0x16B36, Break::Extend},
    {0x16D63, 0x16D63, Break::V}, {0x16D67, 0x16D6A, Break::V}, {0x16F4F, 0x16F4F, Break::Extend},
    {0x16F51, 0x16F87, Break::SpacingMark}, {0x16F8F, 0x16F92, Break::Extend}, {0x16FE4, 0x16FE4, Break::Extend},
    {0x16FF0, 0x16FF1, Break::Extend}, {0x1BC9D, 0x1BC9E, Break::Extend}, {0x1BCA0, 0x1BCA3, Break::Control},
    {0x1CF00, 0x1CF2D, Break::Extend}, {0x1CF30, 0x1CF46, Break::Extend}, {0x1D165, 0x1D169, Break::Extend},
    {0x1D16D, 0x1D172, Break::Extend}, {0x1D173, 0x1D17A, Break::Control}, {0x1D17B, 0x1D182, Break::Extend},
    {0x1D185, 0x1D18B, Break::Extend}, {0x1D1AA, 0x1D1AD, Break::Extend}, {0x1D242, 0x1D244, Break::Extend},
    {0x1DA00, 0x1DA36, Break::Extend}, {0x1DA3B, 0x1DA6C, Break::Extend}, {0x1DA75, 0x1DA75, Break::Extend},
    {0x1DA84, 0x1DA84, Break::Extend}, {0x1DA9B, 0x1DA9F, Break::Extend}, {0x1DAA1, 0x1DAAF, Break::Extend},
    {0x1E000, 0x1E006, Break::Extend}, {0x1E008, 0x1E018, Break::Extend}, {0x1E01B, 0x1E021, Break::Extend},
    {0x1E023, 0x1E024, Break::Extend}, {0x1E026, 0x1E02A, Break::Extend}, {0x1E08F, 0x1E08F, Break::Extend},
    {0x1E130, 0x1E136, Break::Extend}, {0x1E2AE, 0x1E2AE, Break::Extend}, {0x1E2EC, 0x1E2EF, Break::Extend},
    {0x1E4EC, 0x1E4EF, Break::Extend}, {0x1E5EE, 0x1E5EF, Break::Extend}, {0x1E6E3, 0x1E6E3, Break::Extend},
    {0x1E6E6, 0x1E6E6, Break::Extend}, {0x1E6EE, 0x1E6EF, Break::Extend}, {0x1E6F5, 0x1E6F5, Break::Extend},
    {0x1E8D0, 0x1E8D6, Break::Extend}, {0x1E944, 0x1E94A, Break::Extend}, {0x1F1E6, 0x1F1FF, Break::RegionalIndicator},
    {0x1F3FB, 0x1F3FF, Break::Extend}, {0xE0000, 0xE001F, Break::Control}, {0xE0020, 0xE007F, Break::Extend},
    {0xE0080, 0xE00FF, Break::Control}, {0xE0100, 0xE01EF, Break::Extend}, {0xE01F0, 0xE0FFF, Break::Control},
};

constexpr Range indic_ranges[]{
    {0x300, 0x36F, Indic::Extend}, {0x483, 0x489, Indic::Extend}, {0x591, 0x5BD, Indic::Extend},
    {0x5BF, 0x5BF, Indic::Extend}, {0x5C1, 0x5C2, Indic::Extend}, {0x5C4, 0x5C5, Indic::Extend},
    {0x5C7, 0x5C7, Indic::Extend}, {0x610, 0x61A, Indic::Extend}, {0x64B, 0x65F, Indic::Extend},
    {0x670, 0x670, Indic::Extend}, {0x6D6, 0x6DC, Indic::Extend}, {0x6DF, 0x6E4, Indic::Extend},
    {0x6E7, 0x6E8, Indic::Extend}, {0x6EA, 0x6ED, Indic::Extend}, {0x711, 0x711, Indic::Extend},
    {0x730, 0x74A, Indic::Extend}, {0x7A6, 0x7B0, Indic::Extend}, {0x7EB, 0x7F3, Indic::Extend},
    {0x7FD, 0x7FD, Indic::Extend}, {0x816, 0x819, Indic::Extend}, {0x81B, 0x823, Indic::Extend},
    {0x825, 0x827, Indic::Extend}, {0x829, 0x82D, Indic::Extend}, {0x859, 0x85B, Indic::Extend},
    {0x897, 0x89F, Indic::Extend}, {0x8CA, 0x8E1, Indic::Extend}, {0x8E3, 0x902, Indic::Extend},
    {0x915, 0x939, Indic::Consonant}, {0x93A, 0x93A, Indic::Extend}, {0x93C, 0x93C, Indic::Extend},
    {0x941, 0x948, Indic::Extend}, {0x94D, 0x94D, Indic::Linker}, {0x951, 0x957, Indic::Extend},
    {0x958, 0x95F, Indic::Consonant}, {0x962, 0x963, Indic::Extend}, {0x978, 0x97F, Indic::Consonant},
    {0x981, 0x981, Indic::Extend}, {0x995, 0x9A8, Indic::Consonant}, {0x9AA, 0x9B0, Indic::Consonant},
    {0x9B2, 0x9B2, Indic::Consonant}, {0x9B6, 0x9B9, Indic::Consonant}, {0x9BC, 0x9BC, Indic::Extend},
    {0x9BE, 0x9BE, Indic::Extend}, {0x9C1, 0x9C4, Indic::Extend}, {0x9CD, 0x9CD, Indic::Linker},
    {0x9D7, 0x9D7, Indic::Extend}, {0x9DC, 0x9DD, Indic::Consonant}, {0x9DF, 0x9DF, Indic::Consonant},
    {0x9E2, 0x9E3, Indic::Extend}, {0x9F0, 0x9F1, Indic::Consonant}, {0x9FE, 0x9FE, Indic::Extend},
    {0xA01, 0xA02, Indic::Extend}, {0xA3C, 0xA3C, Indic::Extend}, {0xA41, 0xA42, Indic::Extend},
    {0xA47, 0xA48, Indic::Extend}, {0xA4B, 0xA4D, Indic::Extend}, {0xA51, 0xA51, Indic::Extend},
    {0xA70, 0xA71, Indic::Extend}, {0xA75, 0xA75, Indic::Extend}, {0xA81, 0xA82, Indic::Extend},
    {0xA95, 0xAA8, Indic::Consonant}, {0xAAA, 0xAB0, Indic::Consonant}, {0xAB2, 0xAB3, Indic::Consonant},
    {0xAB5, 0xAB9, Indic::Consonant}, {0xABC, 0xABC, Indic::Extend}, {0xAC1, 0xAC5, Indic::Extend},
    {0xAC7, 0xAC8, Indic::Extend}, {0xACD, 0xACD, Indic::Linker}, {0xAE2, 0xAE3, Indic::Extend},
    {0xAF9, 0xAF9, Indic::Consonant}, {0xAFA, 0xAFF, Indic::Extend}, {0xB01, 0xB01, Indic::Extend},
    {0xB15, 0xB28, Indic::Consonant}, {0xB2A, 0xB30, Indic::Consonant}, {0xB32, 0xB33, Indic::Consonant},
    {0xB35, 0xB39, Indic::Consonant}, {0xB3C, 0xB3C, Indic::Extend}, {0xB3E, 0xB3F, Indic::Extend},
    {0xB41, 0xB44, Indic::Extend}, {0xB4D, 0xB4D, Indic::Linker}, {0xB55, 0xB57, Indic::Extend},
    {0xB5C, 0xB5D, Indic::Consonant}, {0xB5F, 0xB5F, Indic::Consonant}, {0xB62, 0xB63, Indic::Extend},
    {0xB71, 0xB71, Indic::Consonant}, {0xB82, 0xB82, Indic::Extend}, {0xBBE, 0xBBE, Indic::Extend},
    {0xBC0, 0xBC0, Indic::Extend}, {0xBCD, 0xBCD, Indic::Extend}, {0xBD7, 0xBD7, Indic::Extend},
    {0xC00, 0xC00, Indic::Extend}, {0xC04, 0xC04, Indic::Extend}, {0xC15, 0xC28, Indic::Consonant},
    {0xC2A, 0xC39, Indic::Consonant}, {0xC3C, 0xC3C, Indic::Extend}, {0xC3E, 0xC40, Indic::Extend},
    {0xC46, 0xC48, Indic::Extend}, {0xC4A, 0xC4C, Indic::Extend}, {0xC4D, 0xC4D, Indic::Linker},
    {0xC55, 0xC56, Indic::Extend}, {0xC58, 0xC5A, Indic::Consonant}, {0xC62, 0xC63, Indic::Extend},
    {0xC81, 0xC81, Indic::Extend}, {0xCBC, 0xCBC, Indic::Extend}, {0xCBF, 0xCC0, Indic::Extend},
    {0xCC2, 0xCC2, Indic::Extend}, {0xCC6, 0xCC8, Indic::Extend}, {0xCCA, 0xCCD, Indic::Extend},
    {0xCD5, 0xCD6, Indic::Extend}, {0xCE2, 0xCE3, Indic::Extend}, {0xD00, 0xD01, Indic::Extend},
    {0xD15, 0xD3A, Indic::Consonant}, {0xD3B, 0xD3C, Indic::Extend}, {0xD3E, 0xD3E, Indic::Extend},
    {0xD41, 0xD44, Indic::Extend}, {0xD4D, 0xD4D, Indic::Linker}, {0xD57, 0xD57, Indic::Extend},
    {0xD62, 0xD63, Indic::Extend}, {0xD81, 0xD81, Indic::Extend}, {0xDCA, 0xDCA, Indic::Extend},
    {0xDCF, 0xDCF, Indic::Extend}, {0xDD2, 0xDD4, Indic::Extend}, {0xDD6, 0xDD6, Indic::Extend},
    {0xDDF, 0xDDF, Indic::Extend}, {0xE31, 0xE31, Indic::Extend}, {0xE34, 0xE3A, Indic::Extend},
    {0xE47, 0xE4E, Indic::Extend}, {0xEB1, 0xEB1, Indic::Extend}, {0xEB4, 0xEBC, Indic::Extend},
    {0xEC8, 0xECE, Indic::Extend}, {0xF18, 0xF19, Indic::Extend}, {0xF35, 0xF35, Indic::Extend},
    {0xF37, 0xF37, Indic::Extend}, {0xF39, 0xF39, Indic::Extend}, {0xF71, 0xF7E, Indic::Extend},
    {0xF80, 0xF84, Indic::Extend}, {0xF86, 0xF87, Indic::Extend}, {0xF8D, 0xF97, Indic::Extend},
    {0xF99, 0xFBC, Indic::Extend}, {0xFC6, 0xFC6, Indic::Extend}, {0x1000, 0x102A, Indic::Consonant},
    {0x102D, 0x1030, Indic::Extend}, {0x1032, 0x1037, Indic::Extend}, {0x1039, 0x1039, Indic::Linker},
    {0x103A, 0x103A, Indic::Extend}, {0x103D, 0x103E, Indic::Extend}, {0x103F, 0x103F, Indic::Consonant},
    {0x1050, 0x1055, Indic::Consonant}, {0x1058, 0x1059, Indic::Extend}, {0x105A, 0x105D, Indic::Consonant},
    {0x105E, 0x1060, Indic::Extend}, {0x1061, 0x1061, Indic::Consonant}, {0x1065, 0x1066, Indic::Consonant},
    {0x106E, 0x1070, Indic::Consonant}, {0x1071, 0x1074, Indic::Extend}, {0x1075, 0x1081, Indic::Consonant},
    {0x1082, 0x1082, Indic::Extend}, {0x1085, 0x1086, Indic::Extend}, {0x108D, 0x108D, Indic::Extend},
    {0x108E, 0x108E, Indic::Consonant}, {0x109D, 0x109D, Indic::Extend}, {0x135D, 0x135F, Indic::Extend},
    {0x1712, 0x1715, Indic::Extend}, {0x1732, 0x1734, Indic::Extend}, {0x1752, 0x1753, Indic::Extend},
    {0x1772, 0x1773, Indic::Extend}, {0x1780, 0x17B3, Indic::Consonant}, {0x17B4, 0x17B5, Indic::Extend},
    {0x17B7, 0x17BD, Indic::Extend}, {0x17C6, 0x17C6, Indic::Extend}, {0x17C9, 0x17D1, Indic::Extend},
    {0x17D2, 0x17D2, Indic::Linker}, {0x17D3, 0x17D3, Indic::Extend}, {0x17DD, 0x17DD, Indic::Extend},
    {0x180B, 0x180D, Indic::Extend}, {0x180F, 0x180F, Indic::Extend}, {0x1885, 0x1886, Indic::Extend},
    {0x18A9, 0x18A9, Indic::Extend}, {0x1920, 0x1922, Indic::Extend}, {0x1927, 0x1928, Indic::Extend},
    {0x1932, 0x1932, Indic::Extend}, {0x1939, 0x193B, Indic::Extend}, {0x1A17, 0x1A18, Indic::Extend},
    {0x1A1B, 0x1A1B, Indic::Extend}, {0x1A20, 0x1A54, Indic::Consonant}, {0x1A56, 0x1A56, Indic::Extend},
    {0x1A58, 0x1A5E, Indic::Extend}, {0x1A60, 0x1A60, Indic::Linker}, {0x1A62, 0x1A62, Indic::Extend},
    {0x1A65, 0x1A6C, Indic::Extend}, {0x1A73, 0x1A7C, Indic::Extend}, {0x1A7F, 0x1A7F, Indic::Extend},
    {0x1AB0, 0x1ADD, Indic::Extend}, {0x1AE0, 0x1AEB, Indic::Extend}, {0x1B00, 0x1B03, Indic::Extend},
    {0x1B0B, 0x1B0C, Indic::Consonant}, {0x1B13, 0x1B33, Indic::Consonant}, {0x1B34, 0x1B3D, Indic::Extend},
    {0x1B42, 0x1B43, Indic::Extend}, {0x1B44, 0x1B44, Indic::Linker}, {0x1B45, 0x1B4C, Indic::Consonant},
    {0x1B6B, 0x1B73, Indic::Extend}, {0x1B80, 0x1B81, Indic::Extend}, {0x1B83, 0x1BA0, Indic::Consonant},
    {0x1BA2, 0x1BA5, Indic::Extend}, {0x1BA8, 0x1BAA, Indic::Extend}, {0x1BAB, 0x1BAB, Indic::Linker},
    {0x1BAC, 0x1BAD, Indic::Extend}, {0x1BAE, 0x1BAF, Indic::Consonant}, {0x1BBB, 0x1BBD, Indic::Consonant},
    {0x1BE6, 0x1BE6, Indic::Extend}, {0x1BE8, 0x1BE9, Indic::Extend}, {0x1BED, 0x1BED, Indic::Extend},
    {0x1BEF, 0x1BF3, Indic::Extend}, {0x1C2C, 0x1C33, Indic::Extend}, {0x1C36, 0x1C37, Indic::Extend},
    {0x1CD0, 0x1CD2, Indic::Extend}, {0x1CD4, 0x1CE0, Indic::Extend}, {0x1CE2, 0x1CE8, Indic::Extend},
    {0x1CED, 0x1CED, Indic::Extend}, {0x1CF4, 0x1CF4, Indic::Extend}, {0x1CF8, 0x1CF9, Indic::Extend},
    {0x1DC0, 0x1DFF, Indic::Extend}, {0x200D, 0x200D, Indic::Extend}, {0x20D0, 0x20F0, Indic::Extend},
    {0x2CEF, 0x2CF1, Indic::Extend}, {0x2D7F, 0x2D7F, Indic::Extend}, {0x2DE0, 0x2DFF, Indic::Extend},
    {0x302A, 0x302F, Indic::Extend}, {0x3099, 0x309A, Indic::Extend}, {0xA66F, 0xA672, Indic::Extend},
    {0xA674, 0xA67D, Indic::Extend}, {0xA69E, 0xA69F, Indic::Extend}, {0xA6F0, 0xA6F1, Indic::Extend},
    {0xA802, 0xA802, Indic::Extend}, {0xA806, 0xA806, Indic::Extend}, {0xA80B, 0xA80B, Indic::Extend},
    {0xA825, 0xA826, Indic::Extend}, {0xA82C, 0xA82C, Indic::Extend}, {0xA8C4, 0xA8C5, Indic::Extend},
    {0xA8E0, 0xA8F1, Indic::Extend}, {0xA8FF, 0xA8FF, Indic::Extend}, {0xA926, 0xA92D, Indic::Extend},
    {0xA947, 0xA951, Indic::Extend}, {0xA953, 0xA953, Indic::Extend}, {0xA980, 0xA982, Indic::Extend},
    {0xA989, 0xA98B, Indic::Consonant}, {0xA98F, 0xA9B2, Indic::Consonant}, {0xA9B3, 0xA9B3, Indic::Extend},
    {0xA9B6, 0xA9B9, Indic::Extend}, {0xA9BC, 0xA9BD, Indic::Extend}, {0xA9C0, 0xA9C0, Indic::Linker},
    {0xA9E0, 0xA9E4, Indic::Consonant}, {0xA9E5, 0xA9E5, Indic::Extend}, {0xA9E7, 0xA9EF, Indic::Consonant},
    {0xA9FA, 0xA9FE, Indic::Consonant}, {0xAA29, 0xAA2E, Indic::Extend}, {0xAA31, 0xAA32, Indic::Extend},
    {0xAA35, 0xAA36, Indic::Extend}, {0xAA43, 0xAA43, Indic::Extend}, {0xAA4C, 0xAA4C, Indic::Extend},
    {0xAA60, 0xAA6F, Indic::Consonant}, {0xAA71, 0xAA73, Indic::Consonant}, {0xAA7A, 0xAA7A, Indic::Consonant},
    {0xAA7C, 0xAA7C, Indic::Extend}, {0xAA7E, 0xAA7F, Indic::Consonant}, {0xAAB0, 0xAAB0, Indic::Extend},
    {0xAAB2, 0xAAB4, Indic::Extend}, {0xAAB7, 0xAAB8, Indic::Extend}, {0xAABE, 0xAABF, Indic::Extend},
    {0xAAC1, 0xAAC1, Indic::Extend}, {0xAAE0, 0xAAEA, Indic::Consonant}, {0xAAEC, 0xAAED, Indic::Extend},
    {0xAAF6, 0xAAF6, Indic::Linker}, {0xABC0, 0xABDA, Indic::Consonant}, {0xABE5, 0xABE5, Indic::Extend},
    {0xABE8, 0xABE8, Indic::Extend}, {0xABED, 0xABED, Indic::Extend}, {0xFB1E, 0xFB1E, Indic::Extend},
    {0xFE00, 0xFE0F, Indic::Extend}, {0xFE20, 0xFE2F, Indic::Extend}, {0xFF9E, 0xFF9F, Indic::Extend},
    {0x101FD, 0x101FD, Indic::Extend}, {0x102E0, 0x102E0, Indic::Extend}, {0x10376, 0x1037A, Indic::Extend},
    {0x10A00, 0x10A00, Indic::Consonant}, {0x10A01, 0x10A03, Indic::Extend}, {0x10A05, 0x10A06, Indic::Extend},
    {0x10A0C, 0x10A0F, Indic::Extend}, {0x10A10, 0x10A13, Indic::Consonant}, {0x10A15, 0x10A17, Indic::Consonant},
    {0x10A19, 0x10A35, Indic::Consonant}, {0x10A38, 0x10A3A, Indic::Extend}, {0x10A3F, 0x10A3F, Indic::Linker},
    {0x10AE5, 0x10AE6, Indic::Extend}, {0x10D24, 0x10D27, Indic::Extend}, {0x10D69, 0x10D6D, Indic::Extend},
    {0x10EAB, 0x10EAC, Indic::Extend}, {0x10EFA, 0x10EFF, Indic::Extend}, {0x10F46, 0x10F50, Indic::Extend},
    {0x10F82, 0x10F85, Indic::Extend}, {0x11001, 0x11001, Indic::Extend}, {0x11038, 0x11046, Indic::Extend},
    {0x11070, 0x11070, Indic::Extend}, {0x11073, 0x11074, Indic::Extend}, {0x1107F, 0x11081, Indic::Extend},
    {0x110B3, 0x110B6, Indic::Extend}, {0x110B9, 0x110BA, Indic::Extend}, {0x110C2, 0x110C2, Indic::Extend},
    {0x11100, 0x11102, Indic::Extend}, {0x11103, 0x11126, Indic::Consonant}, {0x11127, 0x1112B, Indic::Extend},
    {0x1112D, 0x11132, Indic::Extend}, {0x11133, 0x11133, Indic::Linker}, {0x11134, 0x11134, Indic::Extend},
    {0x11144, 0x11144, Indic::Consonant}, {0x11147, 0x11147, Indic::Consonant}, {0x11173, 0x11173, Indic::Extend},
    {0x11180, 0x11181, Indic::Extend}, {0x111B6, 0x111BE, Indic::Extend}, {0x111C0, 0x111C0, Indic::Extend},
    {0x111C9, 0x111CC, Indic::Extend}, {0x111CF, 0x111CF, Indic::Extend}, {0x1122F, 0x11231, Indic::Extend},
    {0x11234, 0x11237, Indic::Extend}, {0x1123E, 0x1123E, Indic::Extend}, {0x11241, 0x11241, Indic::Extend},
    {0x112DF, 0x112DF, Indic::Extend}, {0x112E3, 0x112EA, Indic::Extend}, {0x11300, 0x11301, Indic::Extend},
    {0x1133B, 0x1133C, Indic::Extend}, {0x1133E, 0x1133E, Indic::Extend}, {0x11340, 0x11340, Indic::Extend},
    {0x1134D, 0x1134D, Indic::Extend}, {0x11357, 0x11357, Indic::Extend}, {0x11366, 0x1136C, Indic::Extend},
    {0x11370, 0x11374, Indic::Extend}, {0x11380, 0x11389, Indic::Consonant}, {0x1138B, 0x1138B, Indic::Consonant},
    {0x1138E, 0x1138E, Indic::Consonant}, {0x11390, 0x113B5, Indic::Consonant}, {0x113B8, 0x113B8, Indic::Extend},
    {0x113BB, 0x113C0, Indic::Extend}, {0x113C2, 0x113C2, Indic::Extend}, {0x113C5, 0x113C5, Indic::Extend},
    {0x113C7, 0x113C9, Indic::Extend}, {0x113CE, 0x113CF, Indic::Extend}, {0x113D0, 0x113D0, Indic::Linker},
    {0x113D2, 0x113D2, Indic::Extend}, {0x113E1, 0x113E2, Indic::Extend}, {0x11438, 0x1143F, Indic::Extend},
    {0x11442, 0x11444, Indic::Extend}, {0x11446, 0x11446, Indic::Extend}, {0x1145E, 0x1145E, Indic::Extend},
    {0x114B0, 0x114B0, Indic::Extend}, {0x114B3, 0x114B8, Indic::Extend}, {0x114BA, 0x114BA, Indic::Extend},
    {0x114BD, 0x114BD, Indic::Extend}, {0x114BF, 0x114C0, Indic::Extend}, {0x114C2, 0x114C3, Indic::Extend},
    {0x115AF, 0x115AF, Indic::Extend}, {0x115B2, 0x115B5, Indic::Extend}, {0x115BC, 0x115BD, Indic::Extend},
    {0x115BF, 0x115C0, Indic::Extend}, {0x115DC, 0x115DD, Indic::Extend}, {0x11633, 0x1163A, Indic::Extend},
    {0x1163D, 0x1163D, Indic::Extend}, {0x1163F, 0x11640, Indic::Extend}, {0x116AB, 0x116AB, Indic::Extend},
    {0x116AD, 0x116AD, Indic::Extend}, {0x116B0, 0x116B7, Indic::Extend}, {0x1171D, 0x1171D, Indic::Extend},
    {0x1171F, 0x1171F, Indic::Extend}, {0x11722, 0x11725, Indic::Extend}, {0x11727, 0x1172B, Indic::Extend},
    {0x1182F, 0x11837, Indic::Extend}, {0x11839, 0x1183A, Indic::Extend}, {0x11900, 0x11906, Indic::Consonant},
    {0x11909, 0x11909, Indic::Consonant}, {0x1190C, 0x11913, Indic::Consonant}, {0x11915, 0x11916, Indic::Consonant},
    {0x11918, 0x1192F, Indic::Consonant}, {0x11930, 0x11930, Indic::Extend}, {0x1193B, 0x1193D, Indic::Extend},
    {0x1193E, 0x1193E, Indic::Linker}, {0x11943, 0x11943, Indic::Extend}, {0x119D4, 0x119D7, Indic::Extend},
    {0x119DA, 0x119DB, Indic::Extend}, {0x119E0, 0x119E0, Indic::Extend}, {0x11A00, 0x11A00, Indic::Consonant},
    {0x11A01, 0x11A0A, Indic::Extend}, {0x11A0B, 0x11A32, Indic::Consonant}, {0x11A33, 0x11A38, Indic::Extend},
    {0x11A3B, 0x11A3E, Indic::Extend}, {0x11A47, 0x11A47, Indic::Linker}, {0x11A50, 0x11A50, Indic::Consonant},
    {0x11A51, 0x11A56, Indic::Extend}, {0x11A59, 0x11A5B, Indic::Extend}, {0x11A5C, 0x11A83, Indic::Consonant},
    {0x11A8A, 0x11A96, Indic::Extend}, {0x11A98, 0x11A98, Indic::Extend}, {0x11A99, 0x11A99, Indic::Linker},
    {0x11B60, 0x11B60, Indic::Extend}, {0x11B62, 0x11B64, Indic::Extend}, {0x11B66, 0x11B66, Indic::Extend},
    {0x11C30, 0x11C36, Indic::Extend}, {0x11C38, 0x11C3D, Indic::Extend}, {0x11C3F, 0x11C3F, Indic::Extend},
    {0x11C92, 0x11CA7, Indic::Extend}, {0x11CAA, 0x11CB0, Indic::Extend}, {0x11CB2, 0x11CB3, Indic::Extend},
    {0x11CB5, 0x11CB6, Indic::Extend}, {0x11D31, 0x11D36, Indic::Extend}, {0x11D3A, 0x11D3A, Indic::Extend},
    {0x11D3C, 0x11D3D, Indic::Extend}, {0x11D3F, 0x11D45, Indic::Extend}, {0x11D47, 0x11D47, Indic::Extend},
    {0x11D90, 0x11D91, Indic::Extend}, {0x11D95, 0x11D95, Indic::Extend}, {0x11D97, 0x11D97, Indic::Extend},
    {0x11EF3, 0x11EF4, Indic::Extend}, {0x11F00, 0x11F01, Indic::Extend}, {0x11F04, 0x11F10, Indic::Consonant},
    {0x11F12, 0x11F33, Indic::Consonant}, {0x11F36, 0x11F3A, Indic::Extend}, {0x11F40, 0x11F41, Indic::Extend},
    {0x11F42, 0x11F42, Indic::Linker}, {0x11F5A, 0x11F5A, Indic::Extend}, {0x13440, 0x13440, Indic::Extend},
    {0x13447, 0x13455, Indic::Extend}, {0x1611E, 0x16129, Indic::Extend}, {0x1612D, 0x1612F, Indic::Extend},
    {0x16AF0, 0x16AF4, Indic::Extend}, {0x16B30, 0x16B36, Indic::Extend}, {0x16F4F, 0x16F4F, Indic::Extend},
    {0x16F8F, 0x16F92, Indic::Extend}, {0x16FE4, 0x16FE4, Indic::Extend}, {0x16FF0, 0x16FF1, Indic::Extend},
    {0x1BC9D, 0x1BC9E, Indic::Extend}, {0x1CF00, 0x1CF2D, Indic::Extend}, {0x1CF30, 0x1CF46, Indic::Extend},
    {0x1D165, 0x1D169, Indic::Extend}, {0x1D16D, 0x1D172, Indic::Extend}, {0x1D17B, 0x1D182, Indic::Extend},
    {0x1D185, 0x1D18B, Indic::Extend}, {0x1D1AA, 0x1D1AD, Indic::Extend}, {0x1D242, 0x1D244, Indic::Extend},
    {0x1DA00, 0x1DA36, Indic::Extend}, {0x1DA3B, 0x1DA6C, Indic::Extend}, {0x1DA75, 0x1DA75, Indic::Extend},
    {0x1DA84, 0x1DA84, Indic::Extend}, {0x1DA9B, 0x1DA9F, Indic::Extend}, {0x1DAA1, 0x1DAAF, Indic::Extend},
    {0x1E000, 0x1E006, Indic::Extend}, {0x1E008, 0x1E018, Indic::Extend}, {0x1E01B, 0x1E021, Indic::Extend},
    {0x1E023, 0x1E024, Indic::Extend}, {0x1E026, 0x1E02A, Indic::Extend}, {0x1E08F, 0x1E08F, Indic::Extend},
    {0x1E130, 0x1E136, Indic::Extend}, {0x1E2AE, 0x1E2AE, Indic::Extend}, {0x1E2EC, 0x1E2EF, Indic::Extend},
    {0x1E4EC, 0x1E4EF, Indic::Extend}, {0x1E5EE, 0x1E5EF, Indic::Extend}, {0x1E6E3, 0x1E6E3, Indic::Extend},
    {0x1E6E6, 0x1E6E6, Indic::Extend}, {0x1E6EE, 0x1E6EF, Indic::Extend}, {0x1E6F5, 0x1E6F5, Indic::Extend},
    {0x1E8D0, 0x1E8D6, Indic::Extend}, {0x1E944, 0x1E94A, Indic::Extend}, {0x1F3FB, 0x1F3FF, Indic::Extend},
    {0xE0020, 0xE007F, Indic::Extend}, {0xE0100, 0xE01EF, Indic::Extend},
};

constexpr Range pictograph_ranges[]{
    {0xA9, 0xA9, true}, {0xAE, 0xAE, true}, {0x203C, 0x203C, true},
    {0x2049, 0x2049, true}, {0x2122, 0x2122, true}, {0x2139, 0x2139, true},
    {0x2194, 0x2199, true}, {0x21A9, 0x21AA, true}, {0x231A, 0x231B, true},
    {0x2328, 0x2328, true}, {0x23CF, 0x23CF, true}, {0x23E9, 0x23F3, true},
    {0x23F8, 0x23FA, true}, {0x24C2, 0x24C2, true}, {0x25AA, 0x25AB, true},
    {0x25B6, 0x25B6, true}, {0x25C0, 0x25C0, true}, {0x25FB, 0x25FE, true},
    {0x2600, 0x2604, true}, {0x260E, 0x260E, true}, {0x2611, 0x2611, true},
    {0x2614, 0x2615, true}, {0x2618, 0x2618, true}, {0x261D, 0x261D, true},
    {0x2620, 0x2620, true}, {0x2622, 0x2623, true}, {0x2626, 0x2626, true},
    {0x262A, 0x262A, true}, {0x262E, 0x262F, true}, {0x2638, 0x263A, true},
    {0x2640, 0x2640, true}, {0x2642, 0x2642, true}, {0x2648, 0x2653, true},
    {0x265F, 0x2660, true}, {0x2663, 0x2663, true}, {0x2665, 0x2666, true},
    {0x2668, 0x2668, true}, {0x267B, 0x267B, true}, {0x267E, 0x267F, true},
    {0x2692, 0x2697, true}, {0x2699, 0x2699, true}, {0x269B, 0x269C, true},
    {0x26A0, 0x26A1, true}, {0x26A7, 0x26A7, true}, {0x26AA, 0x26AB, true},
    {0x26B0, 0x26B1, true}, {0x26BD, 0x26BE, true}, {0x26C4, 0x26C5, true},
    {0x26C8, 0x26C8, true}, {0x26CE, 0x26CF, true}, {0x26D1, 0x26D1, true},
    {0x26D3, 0x26D4, true}, {0x26E9, 0x26EA, true}, {0x26F0, 0x26F5, true},
    {0x26F7, 0x26FA, true}, {0x26FD, 0x26FD, true}, {0x2702, 0x2702, true},
    {0x2705, 0x2705, true}, {0x2708, 0x270D, true}, {0x270F, 0x270F, true},
    {0x2712, 0x2712, true}, {0x2714, 0x2714, true}, {0x2716, 0x2716, true},
    {0x271D, 0x271D, true}, {0x2721, 0x2721, true}, {0x2728, 0x2728, true},
    {0x2733, 0x2734, true}, {0x2744, 0x2744, true}, {0x2747, 0x2747, true},
    {0x274C, 0x274C, true}, {0x274E, 0x274E, true}, {0x2753, 0x2755, true},
    {0x2757, 0x2757, true}, {0x2763, 0x2764, true}, {0x2795, 0x2797, true},
    {0x27A1, 0x27A1, true}, {0x27B0, 0x27B0, true}, {0x27BF, 0x27BF, true},
    {0x2934, 0x2935, true}, {0x2B05, 0x2B07, true}, {0x2B1B, 0x2B1C, true},
    {0x2B50, 0x2B50, true}, {0x2B55, 0x2B55, true}, {0x3030, 0x3030, true},
    {0x303D, 0x303D, true}, {0x3297, 0x3297, true}, {0x3299, 0x3299, true},
    {0x1F004, 0x1F004, true}, {0x1F02C, 0x1F02F, true}, {0x1F094, 0x1F09F, true},
    {0x1F0AF, 0x1F0B0, true}, {0x1F0C0, 0x1F0C0, true}, {0x1F0CF, 0x1F0D0, true},
    {0x1F0F6, 0x1F0FF, true}, {0x1F170, 0x1F171, true}, {0x1F17E, 0x1F17F, true},
    {0x1F18E, 0x1F18E, true}, {0x1F191, 0x1F19A, true}, {0x1F1AE, 0x1F1E5, true},
    {0x1F201, 0x1F20F, true}, {0x1F21A, 0x1F21A, true}, {0x1F22F, 0x1F22F, true},
    {0x1F232, 0x1F23A, true}, {0x1F23C, 0x1F23F, true}, {0x1F249, 0x1F25F, true},
    {0x1F266, 0x1F321, true}, {0x1F324, 0x1F393, true}, {0x1F396, 0x1F397, true},
    {0x1F399, 0x1F39B, true}, {0x1F39E, 0x1F3F0, true}, {0x1F3F3, 0x1F3F5, true},
    {0x1F3F7, 0x1F3FA, true}, {0x1F400, 0x1F4FD, true}, {0x1F4FF, 0x1F53D, true},
    {0x1F549, 0x1F54E, true}, {0x1F550, 0x1F567, true}, {0x1F56F, 0x1F570, true},
    {0x1F573, 0x1F57A, true}, {0x1F587, 0x1F587, true}, {0x1F58A, 0x1F58D, true},
    {0x1F590, 0x1F590, true}, {0x1F595, 0x1F596, true}, {0x1F5A4, 0x1F5A5, true},
    {0x1F5A8, 0x1F5A8, true}, {0x1F5B1, 0x1F5B2, true}, {0x1F5BC, 0x1F5BC, true},
    {0x1F5C2, 0x1F5C4, true}, {0x1F5D1, 0x1F5D3, true}, {0x1F5DC, 0x1F5DE, true},
    {0x1F5E1, 0x1F5E1, true}, {0x1F5E3, 0x1F5E3, true}, {0x1F5E8, 0x1F5E8, true},
    {0x1F5EF, 0x1F5EF, true}, {0x1F5F3, 0x1F5F3, true}, {0x1F5FA, 0x1F64F, true},
    {0x1F680, 0x1F6C5, true}, {0x1F6CB, 0x1F6D2, true}, {0x1F6D5, 0x1F6E5, true},
    {0x1F6E9, 0x1F6E9, true}, {0x1F6EB, 0x1F6F0, true}, {0x1F6F3, 0x1F6FF, true},
    {0x1F7DA, 0x1F7FF, true}, {0x1F80C, 0x1F80F, true}, {0x1F848, 0x1F84F, true},
    {0x1F85A, 0x1F85F, true}, {0x1F888, 0x1F88F, true}, {0x1F8AE, 0x1F8AF, true},
    {0x1F8BC, 0x1F8BF, true}, {0x1F8C2, 0x1F8CF, true}, {0x1F8D9, 0x1F8FF, true},
    {0x1F90C, 0x1F93A, true}, {0x1F93C, 0x1F945, true}, {0x1F947, 0x1F9FF, true},
    {0x1FA58, 0x1FA5F, true}, {0x1FA6E, 0x1FAFF, true}, {0x1FC00, 0x1FFFD, true},
};

template<class Property, size_t Count>
Property property(char32_t cp, const Range (&ranges)[Count]) {
    auto it = std::upper_bound(std::begin(ranges), std::end(ranges), cp,
                               [](auto value, const Range& range) { return value < range.first; });
    if (it == std::begin(ranges)) return {};
    --it;
    if (cp - it->first > it->span) return {};
    return static_cast<Property>(it->value);
}

Break breakProperty(char32_t cp) {
    if (cp >= 0xac00 && cp <= 0xd7a3) return (cp - 0xac00) % 28 ? Break::LVT : Break::LV;
    return property<Break>(cp, break_ranges);
}

bool control(Break p) { return p == Break::Control || p == Break::CR || p == Break::LF; }

bool hangulJoin(Break a, Break b) {
    constexpr auto l = Break::L, v = Break::V, t = Break::T, lv = Break::LV, lvt = Break::LVT;
    if (a == l) return b == l || b == v || b == lv || b == lvt;
    if (a == lv || a == v) return b == v || b == t;
    return (a == lvt || a == t) && b == t;
}

// Locates the scalar immediately before a boundary, or containing an interior offset.
size_t scalarBefore(std::string_view text, size_t offset) {
    size_t start = offset - 1;
    while (start && offset - start < 4 && continuation(byteAt(text, start))) --start;
    if (decodeUtf8(text, start).next_byte >= offset) return start;
    return offset - 1;
}

bool indicJoin(std::string_view text, size_t right, size_t floor) {
    bool linker = false;
    while (right > floor) {
        right = scalarBefore(text, right);
        auto p = property<Indic>(decodeUtf8(text, right).codepoint, indic_ranges);
        if (p == Indic::Linker) linker = true;
        else if (p != Indic::Extend) return p == Indic::Consonant && linker;
    }
    return false;
}

bool emojiJoin(std::string_view text, size_t zwj, size_t floor) {
    while (zwj > floor) {
        zwj = scalarBefore(text, zwj);
        auto cp = decodeUtf8(text, zwj).codepoint;
        if (breakProperty(cp) != Break::Extend) return property<bool>(cp, pictograph_ranges);
    }
    return false;
}

bool regionalJoin(std::string_view text, size_t left, size_t floor) {
    bool odd = true;
    while (left > floor) {
        left = scalarBefore(text, left);
        if (breakProperty(decodeUtf8(text, left).codepoint) != Break::RegionalIndicator) break;
        odd = !odd;
    }
    return odd;
}

// UAX #29 GB3–GB9b, then the context-sensitive GB9c, GB11, GB12 and GB13.
std::optional<bool> adjacentBoundary(Break a, Break b) {
    if (a == Break::CR && b == Break::LF) return false;
    if (control(a) || control(b)) return true;
    if (hangulJoin(a, b)) return false;
    if (b == Break::Extend || b == Break::ZWJ || b == Break::SpacingMark || a == Break::Prepend) return false;
    return std::nullopt;
}

bool boundary(std::string_view text, size_t left, size_t right, size_t floor) {
    auto a = breakProperty(decodeUtf8(text, left).codepoint);
    auto cp = decodeUtf8(text, right).codepoint;
    auto b = breakProperty(cp);
    if (auto adjacent = adjacentBoundary(a, b)) return *adjacent;
    if (property<Indic>(cp, indic_ranges) == Indic::Consonant && indicJoin(text, right, floor)) return false;
    if (a == Break::ZWJ && property<bool>(cp, pictograph_ranges)) return !emojiJoin(text, left, floor);
    if (a == Break::RegionalIndicator && b == a) return !regionalJoin(text, left, floor);
    return true;
}

size_t seekNext(std::string_view text, size_t left, size_t floor) {
    while (left < text.size()) {
        auto right = decodeUtf8(text, left).next_byte;
        if (right == text.size() || boundary(text, left, right, floor)) return right;
        left = right;
    }
    return text.size();
}

bool lineBreak(char32_t cp) {
    return cp == U'\n' || cp == U'\r' || cp == 0x85 || cp == 0x2028 || cp == 0x2029;
}

std::string_view firstLine(std::string_view text) {
    for (size_t at = 0; at < text.size();) {
        auto scalar = decodeUtf8(text, at);
        if (lineBreak(scalar.codepoint)) return text.substr(0, at);
        at = scalar.next_byte;
    }
    return text;
}

bool invisible(char32_t cp) {
    return cp == 0x200c || cp == 0x200d || (cp >= 0xfe00 && cp <= 0xfe0f) ||
           (cp >= 0xe0020 && cp <= 0xe007f) || (cp >= 0xe0100 && cp <= 0xe01ef);
}

double pixelsPerUnit(const FontFace& font, double size, double scale) {
    auto pixels = size * scale;
    if (!(size > 0 && scale > 0 && std::isfinite(pixels))) return 0;
    return pixels / font.metrics().units_per_em;
}

int32_t narrow(int64_t fixed) {
    return static_cast<int32_t>(std::clamp(fixed, int64_t(std::numeric_limits<int32_t>::min()),
                                         int64_t(std::numeric_limits<int32_t>::max())));
}

int64_t fixed(double scaled) {
    return static_cast<int64_t>(std::round(std::clamp(scaled * 64, double(std::numeric_limits<int32_t>::min()),
                                                     double(std::numeric_limits<int32_t>::max()))));
}

struct DraftGlyph {
    uint16_t id;
    size_t cluster;
    int64_t advance{}, x{}, y{};
};

struct DraftRun {
    std::vector<DraftGlyph> glyphs;
    std::vector<size_t> boundaries;
};

void appendGlyph(DraftRun& run, const FontFace& font, DraftGlyph glyph, double scale) {
    if (!run.glyphs.empty()) {
        auto& left = run.glyphs.back();
        auto pair = font.pairAdjustment(left.id, glyph.id);
        left.advance += fixed(scale * pair.first_advance);
        left.x += fixed(scale * pair.first_x);
        left.y += fixed(scale * pair.first_y);
        glyph.advance += fixed(scale * pair.second_advance);
        glyph.x += fixed(scale * pair.second_x);
        glyph.y += fixed(scale * pair.second_y);
    }
    run.glyphs.push_back(glyph);
}

void appendCluster(DraftRun& run, std::string_view text, size_t start, size_t end,
                   const FontFace& font, double scale) {
    for (size_t at = start; at < end;) {
        auto scalar = decodeUtf8(text, at);
        at = scalar.next_byte;
        if (invisible(scalar.codepoint)) continue;
        auto glyph = font.glyphId(scalar.codepoint);
        auto mark = breakProperty(scalar.codepoint) == Break::Extend;
        if (mark && !glyph) continue;
        int advance = mark ? 0 : font.glyphMetrics(glyph).advance;
        appendGlyph(run, font, {glyph, start, fixed(scale * advance)}, scale);
    }
}

DraftRun draft(std::string_view text, const FontFace& font, double scale) {
    DraftRun run;
    for (size_t at = 0; at < text.size();) {
        run.boundaries.push_back(at);
        auto end = seekNext(text, at, at);
        appendCluster(run, text, at, end, font, scale);
        at = end;
    }
    run.boundaries.push_back(text.size());
    return run;
}

int64_t width(std::span<const DraftGlyph> glyphs) {
    int64_t sum = 0;
    for (const auto& glyph : glyphs) sum += narrow(glyph.advance);
    return sum;
}

int64_t decorationAdjustment(const DraftRun& prefix, const DraftRun& suffix, size_t count,
                             const FontFace& font, double scale) {
    if (!count || suffix.glyphs.empty()) return 0;
    const auto& left = prefix.glyphs[count - 1];
    const auto& right = suffix.glyphs.front();
    auto join = font.pairAdjustment(left.id, right.id);
    auto previous = count == prefix.glyphs.size() ? 0 : font.pairAdjustment(left.id, prefix.glyphs[count].id).first_advance;
    auto new_left = left.advance - fixed(scale * previous) + fixed(scale * join.first_advance);
    auto new_right = right.advance + fixed(scale * join.second_advance);
    return int64_t(narrow(new_left)) - narrow(left.advance) + narrow(new_right) - narrow(right.advance);
}

size_t ellipsisBoundary(const DraftRun& prefix, const DraftRun& suffix, const FontFace& font,
                        double scale, double max_width) {
    int64_t suffix_width = width(suffix.glyphs);
    int64_t prefix_width = 0;
    size_t best = 0, count = 0;
    for (auto byte : prefix.boundaries) {
        while (count < prefix.glyphs.size() && prefix.glyphs[count].cluster < byte)
            prefix_width += narrow(prefix.glyphs[count++].advance);
        auto total = prefix_width + suffix_width + decorationAdjustment(prefix, suffix, count, font, scale);
        if (total / 64.0 <= max_width) best = byte;
    }
    return best;
}

} // namespace

Utf8Scalar decodeUtf8(std::string_view utf8, size_t offset) {
    if (offset >= utf8.size()) return {0, utf8.size()};
    auto byte = byteAt(utf8, offset);
    auto length = utf8Length(byte);
    if (length == 1) return {byte, offset + 1};
    return multibyte(utf8, offset, length);
}

size_t nextGrapheme(std::string_view utf8, size_t offset) {
    if (offset >= utf8.size()) return utf8.size();
    if (offset) {
        auto before = scalarBefore(utf8, offset);
        if (decodeUtf8(utf8, before).next_byte > offset) offset = before;
    }
    return seekNext(utf8, offset, 0);
}

size_t prevGrapheme(std::string_view utf8, size_t offset) {
    offset = std::min(offset, utf8.size());
    if (!offset) return 0;
    auto right = scalarBefore(utf8, offset);
    while (right) {
        auto left = scalarBefore(utf8, right);
        if (boundary(utf8, left, right, 0)) return right;
        right = left;
    }
    return 0;
}

double ShapedRun::width() const noexcept { return width_26_6 / 64.0; }

size_t ShapedRun::hitTest(double x) const noexcept {
    if (carets.empty()) return 0;
    if (x == std::numeric_limits<double>::infinity()) return carets.back().byte;
    if (!std::isfinite(x)) return carets.front().byte;
    size_t closest = carets.front().byte;
    double best = std::abs(x - carets.front().x_26_6 / 64.0);
    for (const auto& caret : carets) {
        auto distance = std::abs(x - caret.x_26_6 / 64.0);
        if (distance <= best) {
            closest = caret.byte;
            best = distance;
        }
    }
    return closest;
}

ShapedRun TextLayout::shape(std::string_view utf8, const FontFace& font, double pxSize,
                            double scale, uint32_t face_id) {
    auto source = draft(firstLine(utf8), font, pixelsPerUnit(font, pxSize, scale));
    ShapedRun run;
    run.glyphs.reserve(source.glyphs.size());
    size_t index = 0;
    for (auto byte : source.boundaries) {
        while (index < source.glyphs.size() && source.glyphs[index].cluster < byte) {
            const auto& glyph = source.glyphs[index++];
            auto advance = narrow(glyph.advance);
            run.glyphs.push_back({glyph.id, face_id, glyph.cluster, advance, narrow(glyph.x), narrow(glyph.y)});
            run.width_26_6 += advance;
        }
        run.carets.push_back({byte, run.width_26_6});
    }
    return run;
}

LineMetrics TextLayout::measure(std::string_view utf8, const FontFace& font, double pxSize, double scale) {
    auto factor = pixelsPerUnit(font, pxSize, scale);
    auto metrics = font.metrics();
    auto run = draft(firstLine(utf8), font, factor);
    return {width(run.glyphs) / 64.0, metrics.ascent * factor, -metrics.descent * factor, metrics.line_gap * factor};
}

std::string TextLayout::ellipsize(std::string_view utf8, const FontFace& font, double pxSize,
                                  double max_width, double scale) {
    if (!(max_width >= 0)) return {};
    auto text = firstLine(utf8);
    auto factor = pixelsPerUnit(font, pxSize, scale);
    auto prefix = draft(text, font, factor);
    if (width(prefix.glyphs) / 64.0 <= max_width + 0.5) return std::string(text);
    std::string_view symbol = font.glyphId(0x2026) ? "\xe2\x80\xa6" : "...";
    auto suffix = draft(symbol, font, factor);
    if (width(suffix.glyphs) / 64.0 > max_width) return {};
    auto cut = ellipsisBoundary(prefix, suffix, font, factor, max_width);
    if (cut >= text.size()) return std::string(text);
    return std::string(text.substr(0, cut)).append(symbol);
}

} // namespace nuski::gfx
