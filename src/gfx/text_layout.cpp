// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "text_wrap.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <limits>
#include <optional>
#include <utility>

namespace nuski::gfx {
namespace {

uint8_t byteAt(std::string_view text, size_t at) noexcept {
    return static_cast<uint8_t>(text[at]);
}

bool isContinuation(uint8_t byte) noexcept {
    return (byte & 0xc0u) == 0x80u;
}

unsigned utf8Length(uint8_t byte) noexcept {
    if (byte < 0x80u) return 1;
    if (byte >= 0xc2u && byte <= 0xdfu) return 2;
    if (byte >= 0xe0u && byte <= 0xefu) return 3;
    return byte >= 0xf0u && byte <= 0xf4u ? 4 : 0;
}

Utf8Scalar decodeMultibyte(std::string_view text, size_t at, unsigned length) noexcept {
    constexpr std::array<char32_t, 5> minimum{0, 0, 0x80, 0x800, 0x10000};
    constexpr std::array<uint8_t, 5> mask{0, 0, 0x1fu, 0x0fu, 0x07u};
    const Utf8Scalar invalid{0xfffd, at + 1};
    if (length == 0 || length > text.size() - at) return invalid;
    char32_t cp = static_cast<char32_t>(byteAt(text, at) & mask[length]);
    for (unsigned i = 1; i < length; ++i) {
        const auto byte = byteAt(text, at + i);
        if (!isContinuation(byte)) return invalid;
        cp = (cp << 6) | static_cast<char32_t>(byte & 0x3fu);
    }
    if (cp < minimum[length] || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) return invalid;
    return {cp, at + length};
}

bool isHardBreak(char32_t cp) noexcept {
    if (cp == U'\n' || cp == U'\r' || cp == 0x0b || cp == 0x0c) return true;
    if (cp == 0x85 || cp == 0x2028 || cp == 0x2029) return true;
    return bidiClass(cp) == BidiClass::B;
}

std::string_view firstLine(std::string_view text) noexcept {
    for (size_t at = 0; at < text.size();) {
        const auto scalar = decodeUtf8(text, at);
        if (isHardBreak(scalar.codepoint)) return text.substr(0, at);
        at = scalar.next_byte;
    }
    return text;
}

bool isFormatControl(char32_t cp) noexcept {
    if (cp == 0x061c || cp == 0x200b || cp == 0x200e || cp == 0x200f) return true;
    if (cp >= 0x202a && cp <= 0x202e) return true;
    return cp >= 0x2066 && cp <= 0x2069;
}

bool isVariationOrTag(char32_t cp) noexcept {
    if (cp >= 0xfe00 && cp <= 0xfe0f) return true;
    if (cp >= 0xe0020 && cp <= 0xe007f) return true;
    return cp >= 0xe0100 && cp <= 0xe01ef;
}

bool isJoinControl(char32_t cp) noexcept {
    return cp == 0x200c || cp == 0x200d;
}

bool isIgnoredForCoverage(char32_t cp, bool skipSoftHyphen) noexcept {
    if (isJoinControl(cp) || isVariationOrTag(cp) || isFormatControl(cp)) return true;
    return skipSoftHyphen && cp == 0x00ad;
}

bool isStrippedBeforeShaping(char32_t cp, bool skipSoftHyphen) noexcept {
    if (isFormatControl(cp)) return true;
    return skipSoftHyphen && cp == 0x00ad;
}

bool isBreakSpace(char32_t cp) noexcept {
    return cp == U' ' || cp == U'\t' || (cp >= 0x2000 && cp <= 0x200a && cp != 0x2007) ||
           cp == 0x3000;
}

double pixelsPerUnit(const FontFace& font, double size, double scale) noexcept {
    const double pixels = size * scale;
    if (!(size > 0 && scale > 0 && std::isfinite(pixels))) return 0;
    return pixels / font.metrics().units_per_em;
}

int32_t narrowFixed(int64_t val) noexcept {
    return static_cast<int32_t>(
        std::clamp(val, int64_t(std::numeric_limits<int32_t>::min()),
                   int64_t(std::numeric_limits<int32_t>::max())));
}

int64_t toFixed(double scaled) noexcept {
    return static_cast<int64_t>(
        std::round(std::clamp(scaled * 64.0, double(std::numeric_limits<int32_t>::min()),
                              double(std::numeric_limits<int32_t>::max()))));
}

uint16_t readU16Be(std::span<const uint8_t> bytes, size_t at) noexcept {
    return static_cast<uint16_t>((uint16_t(bytes[at]) << 8) | bytes[at + 1]);
}

uint32_t readU32Be(std::span<const uint8_t> bytes, size_t at) noexcept {
    return (uint32_t(bytes[at]) << 24) | (uint32_t(bytes[at + 1]) << 16) |
           (uint32_t(bytes[at + 2]) << 8) | uint32_t(bytes[at + 3]);
}

bool hasGposScriptList(const FontFace& face) noexcept {
    const auto gpos = face.layoutTable(otTag("GPOS"));
    return gpos.size() >= 10 && readU16Be(gpos, 4) != 0;
}

bool gposHasFeature(const FontFace& face, uint32_t tag) noexcept {
    const auto gpos = face.layoutTable(otTag("GPOS"));
    if (gpos.size() < 10) return false;
    const size_t featOff = readU16Be(gpos, 6);
    if (!featOff || featOff + 2 > gpos.size()) return false;
    const size_t count = readU16Be(gpos, featOff);
    if (featOff + 2 + count * 6 > gpos.size()) return false;
    for (size_t i = 0; i < count; ++i) {
        if (readU32Be(gpos, featOff + 2 + i * 6) == tag) return true;
    }
    return false;
}

bool isFeatureDisabled(const TextShapeParams& params, uint32_t tag) noexcept {
    for (const auto& f : params.features) {
        if (f.tag == tag && f.value == 0) return true;
    }
    return false;
}

uint32_t scriptToOpenTypeTag(Script s) noexcept {
    struct Entry {
        Script script;
        uint32_t tag;
    };
    static constexpr std::array<Entry, 24> kMap{{
        {Script::Latin, otTag("latn")},      {Script::Greek, otTag("grek")},
        {Script::Cyrillic, otTag("cyrl")},   {Script::Armenian, otTag("armn")},
        {Script::Georgian, otTag("geor")},   {Script::Arabic, otTag("arab")},
        {Script::Hebrew, otTag("hebr")},     {Script::Syriac, otTag("syrc")},
        {Script::Thaana, otTag("thaa")},     {Script::NKo, otTag("nko ")},
        {Script::Devanagari, otTag("dev2")}, {Script::Bengali, otTag("bng2")},
        {Script::Gurmukhi, otTag("gur2")},   {Script::Gujarati, otTag("gjr2")},
        {Script::Oriya, otTag("ory2")},      {Script::Tamil, otTag("tml2")},
        {Script::Telugu, otTag("tel2")},     {Script::Kannada, otTag("knd2")},
        {Script::Malayalam, otTag("mlm2")},  {Script::Thai, otTag("thai")},
        {Script::Han, otTag("hani")},        {Script::Hiragana, otTag("kana")},
        {Script::Katakana, otTag("kana")},   {Script::Hangul, otTag("hang")},
    }};
    for (const auto& entry : kMap) {
        if (entry.script == s) return entry.tag;
    }
    return otTag("DFLT");
}

bool isWeakScript(Script s) noexcept {
    return s == Script::Common || s == Script::Inherited || s == Script::Unknown;
}

// ---------------------------------------------------------------------------
// FontSource: unified single-face and collection resolver
// ---------------------------------------------------------------------------

bool faceCoversCluster(std::string_view text, size_t start, size_t end, const FontFace& face,
                       bool skipSoftHyphen) {
    for (size_t at = start; at < end;) {
        const auto sc = decodeUtf8(text, at);
        at = sc.next_byte;
        if (!isIgnoredForCoverage(sc.codepoint, skipSoftHyphen) && face.glyphId(sc.codepoint) == 0)
            return false;
    }
    return true;
}

int faceStylePenalty(const FontNames& names, uint16_t weight, bool italic) noexcept {
    return (names.italic != italic ? 10000 : 0) + std::abs(int(names.weight) - int(weight));
}

uint32_t findClusterFace(std::string_view text, size_t start, size_t end,
                         const FontCollection& fonts, uint16_t weight, bool italic,
                         uint32_t fallback, bool skipSoftHyphen) {
    uint32_t best = fallback;
    int bestPenalty = std::numeric_limits<int>::max();
    for (uint32_t i = 0; i < fonts.faceCount(); ++i) {
        const int p = faceStylePenalty(fonts.face(i).names(), weight, italic);
        if (p >= bestPenalty) continue;
        if (!faceCoversCluster(text, start, end, fonts.face(i), skipSoftHyphen)) continue;
        best = i;
        bestPenalty = p;
    }
    return best;
}

uint32_t resolveClusterFace(std::string_view text, size_t start, size_t end,
                            const FontCollection& fonts, uint16_t weight, bool italic,
                            bool skipSoftHyphen) {
    char32_t first = 0;
    unsigned visibleCount = 0;
    for (size_t at = start; at < end;) {
        const auto sc = decodeUtf8(text, at);
        at = sc.next_byte;
        if (isIgnoredForCoverage(sc.codepoint, skipSoftHyphen)) continue;
        if (!visibleCount++) first = sc.codepoint;
    }
    if (!visibleCount) return 0;
    const uint32_t baseFace = fonts.resolve(first, weight, italic);
    if (visibleCount == 1 ||
        faceCoversCluster(text, start, end, fonts.face(baseFace), skipSoftHyphen)) {
        return baseFace;
    }
    return findClusterFace(text, start, end, fonts, weight, italic, baseFace, skipSoftHyphen);
}

struct FontSource {
    const FontFace* single_face{};
    const FontCollection* collection{};
    uint32_t single_face_id{};
    uint16_t weight{400};
    bool italic{false};

    const FontFace& primary() const noexcept {
        return collection ? collection->primary() : *single_face;
    }
    const FontFace& face(uint32_t id) const noexcept {
        return collection ? collection->face(id) : *single_face;
    }
    uint32_t resolveCluster(std::string_view text, size_t start, size_t end,
                            bool skipSoftHyphen) const {
        if (!collection) return single_face_id;
        return resolveClusterFace(text, start, end, *collection, weight, italic, skipSoftHyphen);
    }
    uint32_t resolveChar(char32_t cp) const {
        return collection ? collection->resolve(cp, weight, italic) : single_face_id;
    }
    bool hasGlyph(char32_t cp) const {
        return collection ? collection->hasGlyph(cp) : single_face->glyphId(cp) != 0;
    }
};

// ---------------------------------------------------------------------------
// Paragraph clusters & script/face itemization
// ---------------------------------------------------------------------------

struct ClusterInfo {
    size_t start_byte{};
    size_t end_byte{};
    size_t char_start{};
    size_t char_end{};
    uint32_t face_id{};
    Script script{Script::Common};
    bool is_space{};
    bool is_soft_hyphen{};
    bool all_ignored{};
};

Script clusterStrongScript(const BidiParagraph& bidi, size_t charStart, size_t charEnd) noexcept {
    for (size_t i = charStart; i < charEnd; ++i) {
        const Script sc = unicodeScript(bidi.chars[i].codepoint);
        if (!isWeakScript(sc)) return sc;
    }
    return Script::Common;
}

void classifyClusterFlags(const BidiParagraph& bidi, ClusterInfo& cl, bool skipSoftHyphen) noexcept {
    bool allSpace = cl.char_start < cl.char_end;
    bool allIgnored = true;
    for (size_t i = cl.char_start; i < cl.char_end; ++i) {
        const char32_t cp = bidi.chars[i].codepoint;
        if (!isBreakSpace(cp)) allSpace = false;
        if (cp == 0x00ad) cl.is_soft_hyphen = true;
        if (!isIgnoredForCoverage(cp, skipSoftHyphen)) allIgnored = false;
    }
    cl.is_space = allSpace;
    cl.all_ignored = allIgnored;
}

std::vector<ClusterInfo> buildParagraphClusters(std::string_view para, const BidiParagraph& bidi,
                                                const FontSource& fonts, bool skipSoftHyphen) {
    const auto offsets = graphemeBreakOffsets(para);
    std::vector<ClusterInfo> clusters;
    if (offsets.size() < 2) return clusters;
    clusters.reserve(offsets.size() - 1);
    size_t charIdx = 0;
    for (size_t i = 1; i < offsets.size(); ++i) {
        ClusterInfo cl{};
        cl.start_byte = offsets[i - 1];
        cl.end_byte = offsets[i];
        cl.char_start = charIdx;
        while (charIdx < bidi.chars.size() && bidi.chars[charIdx].byte_offset < cl.end_byte) {
            ++charIdx;
        }
        cl.char_end = charIdx;
        cl.face_id = fonts.resolveCluster(para, cl.start_byte, cl.end_byte, skipSoftHyphen);
        cl.script = clusterStrongScript(bidi, cl.char_start, cl.char_end);
        classifyClusterFlags(bidi, cl, skipSoftHyphen);
        clusters.push_back(cl);
    }
    return clusters;
}

// ---------------------------------------------------------------------------
// Stage 4: Itemized OpenType shaping + L4 mirroring + legacy fallback
// ---------------------------------------------------------------------------

struct ItemRun {
    size_t cluster_begin{};
    size_t cluster_end{};
    uint32_t face_id{};
    uint32_t script_tag{};
    uint8_t level{};
};

void resolveScriptsInRange(std::span<const ClusterInfo> clusters, size_t begin, size_t end,
                           std::vector<uint32_t>& outTags) {
    outTags.resize(end - begin);
    Script firstStrong = Script::Common;
    for (size_t i = begin; i < end; ++i) {
        if (!isWeakScript(clusters[i].script)) {
            firstStrong = clusters[i].script;
            break;
        }
    }
    Script current = firstStrong;
    for (size_t i = begin; i < end; ++i) {
        if (!isWeakScript(clusters[i].script)) current = clusters[i].script;
        outTags[i - begin] = scriptToOpenTypeTag(current);
    }
}

std::vector<ItemRun> itemizeRunSlice(std::span<const ClusterInfo> clusters, size_t clBegin,
                                     size_t clEnd, uint8_t level) {
    std::vector<ItemRun> items;
    if (clBegin >= clEnd) return items;
    std::vector<uint32_t> scriptTags;
    resolveScriptsInRange(clusters, clBegin, clEnd, scriptTags);
    size_t start = clBegin;
    while (start < clEnd) {
        const uint32_t faceId = clusters[start].face_id;
        const uint32_t tag = scriptTags[start - clBegin];
        size_t end = start + 1;
        while (end < clEnd && (end - start) < 4096 && clusters[end].face_id == faceId &&
               scriptTags[end - clBegin] == tag) {
            ++end;
        }
        items.push_back({start, end, faceId, tag, level});
        start = end;
    }
    return items;
}

struct PreparedInput {
    std::u32string cps;
    std::vector<size_t> cluster_indices;
    std::vector<bool> is_extend;
};

char32_t mirroredCodepoint(const FontFace& face, char32_t cp, uint8_t level) noexcept {
    const char32_t mirrored = applyBidiMirror(cp, level);
    if (mirrored == cp) return cp;
    if (face.glyphId(mirrored) != 0 || face.glyphId(cp) == 0) return mirrored;
    return cp;
}

PreparedInput prepareItemInput(const BidiParagraph& bidi, std::span<const ClusterInfo> clusters,
                               const ItemRun& item, const FontFace& face, bool skipSoftHyphen) {
    PreparedInput out;
    const auto count = item.cluster_end - item.cluster_begin;
    out.cps.reserve(count);
    out.cluster_indices.reserve(count);
    out.is_extend.reserve(count);
    for (size_t ci = item.cluster_begin; ci < item.cluster_end; ++ci) {
        for (size_t idx = clusters[ci].char_start; idx < clusters[ci].char_end; ++idx) {
            const char32_t rawCp = bidi.chars[idx].codepoint;
            if (isStrippedBeforeShaping(rawCp, skipSoftHyphen)) continue;
            const char32_t cp = mirroredCodepoint(face, rawCp, item.level);
            const bool extend = (!isJoinControl(cp) &&
                                 graphemeBreakClass(cp) == GraphemeBreakClass::Extend) ||
                                isVariationOrTag(cp);
            if (extend && face.glyphId(cp) == 0) continue;
            out.cps.push_back(cp);
            out.cluster_indices.push_back(ci);
            out.is_extend.push_back(extend);
        }
    }
    return out;
}

bool isMarkGlyph(const FontFace& face, const OpenTypeGlyph& g, const PreparedInput& in) noexcept {
    if (face.glyphClass(g.glyph_id) == GlyphClass::Mark) return true;
    if (g.cluster < in.is_extend.size() && in.is_extend[g.cluster] && g.components.size() <= 1) {
        return face.glyphClass(g.glyph_id) != GlyphClass::Base &&
               face.glyphClass(g.glyph_id) != GlyphClass::Ligature;
    }
    return false;
}

int64_t advanceSpanUnits(std::span<const OpenTypeGlyph> glyphs, size_t from, size_t to) noexcept {
    int64_t sum = 0;
    for (size_t k = from; k < to; ++k) sum += glyphs[k].advance;
    return sum;
}

struct LegacyPosState {
    static constexpr size_t none = std::numeric_limits<size_t>::max();
    size_t prev_non_mark{none};
    size_t cluster_base{none};
    size_t cluster_mark{none};
    size_t last_cluster{none};
};

bool tryLegacyMarkAttach(const FontFace& face, std::vector<OpenTypeGlyph>& glyphs,
                         size_t targetIdx, size_t markIdx, bool markToMark,
                         bool rtl) noexcept {
    if (targetIdx == LegacyPosState::none) return false;
    const auto& target = glyphs[targetIdx];
    auto& mark = glyphs[markIdx];
    const auto adj = face.markAdjustment(target.glyph_id, mark.glyph_id, markToMark);
    if (!adj.matched) return false;
    const int64_t delta = rtl ? advanceSpanUnits(glyphs, targetIdx + 1, markIdx + 1)
                              : -advanceSpanUnits(glyphs, targetIdx, markIdx);
    mark.offset_x = target.offset_x + delta + adj.dx;
    mark.offset_y = target.offset_y + adj.dy;
    return true;
}

void stepLegacyGlyphPos(const FontFace& face, std::vector<OpenTypeGlyph>& glyphs, size_t k,
                        const PreparedInput& in, bool applyMarks, bool applyKern, bool rtl,
                        LegacyPosState& st) noexcept {
    const size_t cl = glyphs[k].cluster < in.cluster_indices.size()
                          ? in.cluster_indices[glyphs[k].cluster]
                          : 0;
    if (cl != st.last_cluster) {
        st.cluster_base = st.cluster_mark = LegacyPosState::none;
        st.last_cluster = cl;
    }
    if (isMarkGlyph(face, glyphs[k], in)) {
        glyphs[k].advance = 0;
        if (applyMarks) {
            if (!tryLegacyMarkAttach(face, glyphs, st.cluster_mark, k, true, rtl)) {
                tryLegacyMarkAttach(face, glyphs, st.cluster_base, k, false, rtl);
            }
        }
        st.cluster_mark = k;
        return;
    }
    if (applyKern && st.prev_non_mark != LegacyPosState::none) {
        auto& previous = glyphs[st.prev_non_mark];
        const auto pair = face.pairAdjustment(previous.glyph_id, glyphs[k].glyph_id);
        previous.advance += pair.first_advance;
        previous.offset_x += pair.first_x;
        previous.offset_y += pair.first_y;
        glyphs[k].advance += pair.second_advance;
        glyphs[k].offset_x += pair.second_x;
        glyphs[k].offset_y += pair.second_y;
    }
    st.prev_non_mark = k;
    st.cluster_base = k;
    st.cluster_mark = LegacyPosState::none;
}

void finalizeOpenTypeGlyphs(const FontFace& face, std::vector<OpenTypeGlyph>& glyphs,
                            const PreparedInput& in, const TextShapeParams& params,
                            bool rtl) noexcept {
    for (auto& g : glyphs) {
        if (isMarkGlyph(face, g, in)) g.advance = 0;
    }
    const bool hasScriptList = hasGposScriptList(face);
    const bool applyMarks = !hasScriptList;
    const bool applyKern = (!hasScriptList || !gposHasFeature(face, otTag("kern"))) &&
                           !isFeatureDisabled(params, otTag("kern"));
    if (!applyMarks && !applyKern) return;
    LegacyPosState st;
    for (size_t k = 0; k < glyphs.size(); ++k) {
        stepLegacyGlyphPos(face, glyphs, k, in, applyMarks, applyKern, rtl, st);
    }
}

struct ShapedItemGlyph {
    uint16_t glyph_id{};
    uint32_t face_id{};
    size_t cluster_idx{};
    int32_t advance_26_6{};
    int32_t offset_x{};
    int32_t offset_y{};
    std::vector<size_t> comp_clusters;
};

ShapingOptions makeShapingOptions(const FontFace& face, const ItemRun& item,
                                  const TextShapeParams& params) {
    ShapingOptions opts;
    opts.script = item.script_tag;
    opts.language = params.language;
    opts.features = params.features;
    if (params.instance.face_revision == face.revision()) opts.instance = params.instance;
    opts.right_to_left = (item.level & 1u) != 0;
    return opts;
}

std::vector<size_t> mapComponents(const OpenTypeGlyph& og, const PreparedInput& in) {
    std::vector<size_t> comps;
    for (size_t c : og.components) {
        if (c >= in.cluster_indices.size()) continue;
        const size_t ci = in.cluster_indices[c];
        if (comps.empty() || comps.back() != ci) comps.push_back(ci);
    }
    return comps;
}

std::vector<ShapedItemGlyph> shapeItemRun(const BidiParagraph& bidi,
                                          std::span<const ClusterInfo> clusters,
                                          const ItemRun& item, const FontSource& fonts,
                                          double pxSize, double scale,
                                          const TextShapeParams& params, bool skipSoftHyphen) {
    const auto& face = fonts.face(item.face_id);
    const PreparedInput in = prepareItemInput(bidi, clusters, item, face, skipSoftHyphen);
    if (in.cps.empty()) return {};
    const bool rtl = (item.level & 1u) != 0;
    auto otGlyphs = shapeOpenType(face, in.cps, makeShapingOptions(face, item, params));
    finalizeOpenTypeGlyphs(face, otGlyphs, in, params, rtl);

    const double factor = pixelsPerUnit(face, pxSize, scale);
    std::vector<ShapedItemGlyph> out;
    out.reserve(otGlyphs.size());
    for (const auto& og : otGlyphs) {
        const size_t ci = og.cluster < in.cluster_indices.size()
                              ? in.cluster_indices[og.cluster]
                              : item.cluster_begin;
        out.push_back({og.glyph_id, item.face_id, ci,
                       narrowFixed(toFixed(factor * double(og.advance))),
                       narrowFixed(toFixed(factor * double(og.offset_x))),
                       narrowFixed(toFixed(factor * double(og.offset_y))),
                       mapComponents(og, in)});
    }
    return out;
}

// ---------------------------------------------------------------------------
// Stage 6 & 7: Per-line visual assembly, CaretStops, VisualClusters, Carets
// ---------------------------------------------------------------------------

void distributeLigatureAdvance(const ShapedItemGlyph& g, size_t clBegin,
                               std::vector<int64_t>& clusterAdv) noexcept {
    const size_t n = g.comp_clusters.size();
    const int64_t base = g.advance_26_6 / static_cast<int64_t>(n);
    int64_t rem = g.advance_26_6 - base * static_cast<int64_t>(n);
    for (size_t ci : g.comp_clusters) {
        if (ci < clBegin || ci - clBegin >= clusterAdv.size()) continue;
        const int64_t extra = rem > 0 ? 1 : (rem < 0 ? -1 : 0);
        rem -= extra;
        clusterAdv[ci - clBegin] += base + extra;
    }
}

void distributeGlyphAdvances(std::span<const ShapedItemGlyph> glyphs, size_t clBegin,
                             std::vector<int64_t>& clusterAdv) noexcept {
    for (const auto& g : glyphs) {
        if (g.comp_clusters.size() > 1) {
            distributeLigatureAdvance(g, clBegin, clusterAdv);
        } else if (g.cluster_idx >= clBegin && g.cluster_idx - clBegin < clusterAdv.size()) {
            clusterAdv[g.cluster_idx - clBegin] += g.advance_26_6;
        }
    }
}

void shiftRunRight(ShapedRun& out, int64_t delta, std::span<int64_t> logicalCarets) noexcept {
    for (auto& cl : out.clusters) {
        cl.x0_26_6 += delta;
        cl.x1_26_6 += delta;
    }
    for (auto& st : out.stops) st.x_26_6 += delta;
    for (auto& x : logicalCarets) x += delta;
}

void shiftTrailingEdge(ShapedRun& out, int64_t oldWidth, int64_t delta,
                       std::span<int64_t> logicalCarets) noexcept {
    if (delta == 0) return;
    for (auto& cl : out.clusters) {
        if (cl.x0_26_6 == oldWidth) cl.x0_26_6 += delta;
        if (cl.x1_26_6 == oldWidth) cl.x1_26_6 += delta;
    }
    for (auto& st : out.stops) {
        if (st.x_26_6 == oldWidth) st.x_26_6 += delta;
    }
    for (auto& x : logicalCarets) {
        if (x == oldWidth) x += delta;
    }
}

bool matchesZeroWidthCluster(const VisualCluster& cl, size_t startByte, size_t endByte,
                             int64_t x) noexcept {
    return cl.start_byte == startByte && cl.end_byte == endByte && cl.x0_26_6 == x &&
           cl.x1_26_6 == x;
}

bool matchesEdgeStop(const CaretStop& st, size_t byte, int64_t x) noexcept {
    return st.byte == byte && st.x_26_6 == x;
}

void insertHyphenLeft(ShapedRun& out, const ShapedGlyph& hyp, size_t lineByteLen,
                      std::span<int64_t> logicalCarets) {
    const int64_t adv = hyp.advance_26_6;
    out.glyphs.insert(out.glyphs.begin(), hyp);
    out.width_26_6 += adv;
    shiftRunRight(out, adv, logicalCarets);
    if (!out.clusters.empty() &&
        matchesZeroWidthCluster(out.clusters.front(), hyp.cluster_byte, lineByteLen, adv)) {
        out.clusters.front().x0_26_6 = 0;
    } else {
        out.clusters.insert(out.clusters.begin(),
                            {hyp.cluster_byte, lineByteLen, 0, adv, 0, out.base_level});
    }
    if (!out.stops.empty() && matchesEdgeStop(out.stops.front(), lineByteLen, adv)) {
        out.stops.front().x_26_6 = 0;
    } else {
        out.stops.insert(out.stops.begin(),
                         {lineByteLen, 0, 0, out.base_level, CaretAffinity::Upstream});
    }
    logicalCarets.back() = 0;
}

void insertHyphenRight(ShapedRun& out, const ShapedGlyph& hyp, size_t lineByteLen,
                       std::span<int64_t> logicalCarets) {
    const int64_t x0 = out.width_26_6;
    const int64_t adv = hyp.advance_26_6;
    out.glyphs.push_back(hyp);
    out.width_26_6 += adv;
    if (!out.clusters.empty() &&
        matchesZeroWidthCluster(out.clusters.back(), hyp.cluster_byte, lineByteLen, x0)) {
        out.clusters.back().x1_26_6 = x0 + adv;
    } else {
        const uint32_t runId = out.clusters.empty() ? 0 : out.clusters.back().run;
        out.clusters.push_back({hyp.cluster_byte, lineByteLen, x0, x0 + adv, runId, out.base_level});
    }
    if (!out.stops.empty() && matchesEdgeStop(out.stops.back(), lineByteLen, x0)) {
        out.stops.back().x_26_6 = x0 + adv;
    } else {
        const uint32_t runId = out.clusters.empty() ? 0 : out.clusters.back().run;
        out.stops.push_back({lineByteLen, x0 + adv, runId, out.base_level, CaretAffinity::Upstream});
    }
    logicalCarets.back() = x0 + adv;
}

void appendHyphenToRun(ShapedRun& out, const FontSource& fonts, double pxSize, double scale,
                       const TextShapeParams& params, size_t clusterByte, size_t lineByteLen,
                       std::span<int64_t> logicalCarets) {
    const uint32_t faceId = fonts.resolveChar(U'-');
    const auto& face = fonts.face(faceId);
    const uint16_t glyph = face.glyphId(U'-');
    const double factor = pixelsPerUnit(face, pxSize, scale);
    const FontInstanceKey key = params.instance.face_revision == face.revision()
                                    ? params.instance
                                    : FontInstanceKey{};
    int64_t advUnits = face.glyphMetrics(glyph, key).advance;
    int64_t offX = 0;
    int64_t offY = 0;
    if (!out.isRtl() && !out.glyphs.empty() && out.glyphs.back().face_id == faceId &&
        !isFeatureDisabled(params, otTag("kern"))) {
        const auto pair = face.pairAdjustment(out.glyphs.back().glyph_id, glyph);
        const int32_t prevAdv = out.glyphs.back().advance_26_6;
        const int32_t newPrev = narrowFixed(int64_t(prevAdv) + toFixed(factor * pair.first_advance));
        const int64_t delta = int64_t(newPrev) - int64_t(prevAdv);
        out.glyphs.back().advance_26_6 = newPrev;
        out.glyphs.back().offset_x = narrowFixed(int64_t(out.glyphs.back().offset_x) +
                                                 toFixed(factor * pair.first_x));
        out.glyphs.back().offset_y = narrowFixed(int64_t(out.glyphs.back().offset_y) +
                                                 toFixed(factor * pair.first_y));
        shiftTrailingEdge(out, out.width_26_6, delta, logicalCarets);
        out.width_26_6 += delta;
        advUnits += pair.second_advance;
        offX += pair.second_x;
        offY += pair.second_y;
    }
    const ShapedGlyph hyp{glyph, faceId, clusterByte,
                          narrowFixed(toFixed(factor * double(advUnits))),
                          narrowFixed(toFixed(factor * double(offX))),
                          narrowFixed(toFixed(factor * double(offY)))};
    if (out.isRtl()) {
        insertHyphenLeft(out, hyp, lineByteLen, logicalCarets);
    } else {
        insertHyphenRight(out, hyp, lineByteLen, logicalCarets);
    }
}

void emitVisualClustersAndStops(ShapedRun& out, std::span<const ClusterInfo> clusters,
                                size_t clBegin, size_t clEnd, size_t lineBaseByte,
                                std::span<const int64_t> clusterAdv, uint32_t runIdx,
                                uint8_t level, int64_t& penX, std::span<int64_t> logicalCarets,
                                size_t lineClBegin, size_t lineClEnd) {
    const bool rtl = (level & 1u) != 0;
    const size_t count = clEnd - clBegin;
    const size_t endCaret = lineClEnd - lineClBegin;
    if (count == 0) return;
    if (!rtl) {
        for (size_t k = 0; k < count; ++k) {
            const size_t clusterIdx = clBegin + k;
            const auto& cl = clusters[clusterIdx];
            const size_t sByte = cl.start_byte - lineBaseByte;
            const size_t eByte = cl.end_byte - lineBaseByte;
            const int64_t x0 = penX;
            const int64_t x1 = penX + clusterAdv[k];
            out.clusters.push_back({sByte, eByte, x0, x1, runIdx, level});
            out.stops.push_back({sByte, x0, runIdx, level, CaretAffinity::Downstream});
            logicalCarets[clusterIdx - lineClBegin] = x0;
            if (clusterIdx + 1 == lineClEnd) logicalCarets[endCaret] = x1;
            penX = x1;
        }
        const size_t endByte = clusters[clEnd - 1].end_byte - lineBaseByte;
        out.stops.push_back({endByte, penX, runIdx, level, CaretAffinity::Upstream});
        return;
    }
    const size_t firstVisualEnd = clusters[clEnd - 1].end_byte - lineBaseByte;
    out.stops.push_back({firstVisualEnd, penX, runIdx, level, CaretAffinity::Upstream});
    for (size_t rev = count; rev-- > 0;) {
        const size_t clusterIdx = clBegin + rev;
        const auto& cl = clusters[clusterIdx];
        const size_t sByte = cl.start_byte - lineBaseByte;
        const size_t eByte = cl.end_byte - lineBaseByte;
        const int64_t x0 = penX;
        const int64_t x1 = penX + clusterAdv[rev];
        out.clusters.push_back({sByte, eByte, x0, x1, runIdx, level});
        logicalCarets[clusterIdx - lineClBegin] = x1;
        if (clusterIdx + 1 == lineClEnd) logicalCarets[endCaret] = x0;
        penX = x1;
        out.stops.push_back({sByte, x1, runIdx, level, CaretAffinity::Downstream});
    }
}

void buildLogicalCarets(ShapedRun& out, std::span<const ClusterInfo> clusters, size_t clBegin,
                        size_t clEnd, size_t lineBaseByte, size_t lineByteLen,
                        std::span<const int64_t> logicalCarets) {
    out.carets.clear();
    out.carets.reserve((clEnd - clBegin) + 1);
    out.monotonic_carets = true;
    for (size_t ci = clBegin; ci < clEnd; ++ci) {
        const size_t relByte = clusters[ci].start_byte - lineBaseByte;
        const int64_t x = logicalCarets[ci - clBegin];
        if (!out.carets.empty() && x < out.carets.back().x_26_6) out.monotonic_carets = false;
        out.carets.push_back({relByte, x});
    }
    const int64_t endX = logicalCarets[clEnd - clBegin];
    if (!out.carets.empty() && endX < out.carets.back().x_26_6) out.monotonic_carets = false;
    out.carets.push_back({lineByteLen, endX});
}

size_t clusterForCharStart(std::span<const ClusterInfo> clusters, size_t clBegin, size_t clEnd,
                           size_t charIdx) noexcept {
    auto it = std::lower_bound(clusters.begin() + static_cast<std::ptrdiff_t>(clBegin),
                               clusters.begin() + static_cast<std::ptrdiff_t>(clEnd), charIdx,
                               [](const ClusterInfo& cl, size_t idx) { return cl.char_start < idx; });
    return static_cast<size_t>(it - clusters.begin());
}

void emitVisualBidiRun(ShapedRun& out, const BidiParagraph& bidi,
                       std::span<const ClusterInfo> clusters, size_t lineClBegin,
                       size_t lineClEnd, size_t lineBaseByte, const BidiRun& visRun,
                       uint32_t runIdx, const FontSource& fonts, double pxSize, double scale,
                       const TextShapeParams& params, bool skipSoftHyphen, int64_t& penX,
                       std::span<int64_t> logicalCarets) {
    const size_t runClBegin = clusterForCharStart(clusters, lineClBegin, lineClEnd, visRun.start_index);
    const size_t runClEnd = clusterForCharStart(clusters, runClBegin, lineClEnd, visRun.end_index);
    if (runClBegin >= runClEnd) return;

    auto items = itemizeRunSlice(clusters, runClBegin, runClEnd, visRun.level);
    const bool rtl = visRun.isRtl();
    if (rtl) std::reverse(items.begin(), items.end());

    std::vector<int64_t> clusterAdv(runClEnd - runClBegin, 0);
    for (const auto& item : items) {
        auto shaped = shapeItemRun(bidi, clusters, item, fonts, pxSize, scale, params, skipSoftHyphen);
        distributeGlyphAdvances(shaped, runClBegin, clusterAdv);
        if (rtl) std::reverse(shaped.begin(), shaped.end());
        for (const auto& g : shaped) {
            const size_t relByte = clusters[g.cluster_idx].start_byte - lineBaseByte;
            out.glyphs.push_back({g.glyph_id, g.face_id, relByte, g.advance_26_6,
                                  g.offset_x, g.offset_y});
            out.width_26_6 += g.advance_26_6;
        }
    }
    emitVisualClustersAndStops(out, clusters, runClBegin, runClEnd, lineBaseByte, clusterAdv,
                               runIdx, visRun.level, penX, logicalCarets, lineClBegin, lineClEnd);
}

ShapedRun shapeLineSlice(const BidiParagraph& bidi, std::span<const ClusterInfo> clusters,
                         size_t clBegin, size_t clEnd, const FontSource& fonts, double pxSize,
                         double scale, const TextShapeParams& params, bool skipSoftHyphen,
                         bool addHyphen = false) {
    ShapedRun out;
    out.base_level = bidi.base_level;
    if (clBegin >= clEnd) {
        out.carets.push_back({0, 0});
        out.stops.push_back({0, 0, 0, bidi.base_level, CaretAffinity::Downstream});
        out.monotonic_carets = true;
        return out;
    }
    const size_t lineBaseByte = clusters[clBegin].start_byte;
    const size_t lineByteLen = clusters[clEnd - 1].end_byte - lineBaseByte;
    const size_t charStart = clusters[clBegin].char_start;
    const size_t charEnd = clusters[clEnd - 1].char_end;
    const auto visualLine = reorderBidiLine(bidi, charStart, charEnd);
    out.glyphs.reserve(charEnd - charStart);
    out.clusters.reserve(clEnd - clBegin);
    out.stops.reserve(clEnd - clBegin + visualLine.visual_runs.size());

    std::vector<int64_t> logicalCarets(clEnd - clBegin + 1, 0);
    int64_t penX = 0;
    for (size_t r = 0; r < visualLine.visual_runs.size(); ++r) {
        emitVisualBidiRun(out, bidi, clusters, clBegin, clEnd, lineBaseByte,
                          visualLine.visual_runs[r], static_cast<uint32_t>(r), fonts, pxSize,
                          scale, params, skipSoftHyphen, penX, logicalCarets);
    }
    if (addHyphen) {
        const size_t lastClusterRel = clusters[clEnd - 1].start_byte - lineBaseByte;
        appendHyphenToRun(out, fonts, pxSize, scale, params, lastClusterRel, lineByteLen,
                          logicalCarets);
    }
    buildLogicalCarets(out, clusters, clBegin, clEnd, lineBaseByte, lineByteLen, logicalCarets);
    return out;
}

ShapedRun shapeSingleLine(std::string_view line, const FontSource& fonts, double pxSize,
                          double scale, const TextShapeParams& params, bool skipSoftHyphen = false) {
    const auto bidi = resolveBidiParagraph(line, params.direction);
    const auto clusters = buildParagraphClusters(line, bidi, fonts, skipSoftHyphen);
    return shapeLineSlice(bidi, clusters, 0, clusters.size(), fonts, pxSize, scale, params,
                          skipSoftHyphen);
}

// ---------------------------------------------------------------------------
// Stage 5: UAX #14 Line Breaking & Paragraph Wrapping
// ---------------------------------------------------------------------------

struct WrapClusterMetrics {
    int64_t adv_26_6{};
    int64_t end_adv_26_6{};
    uint16_t last_glyph{};
    uint32_t last_face{};
    bool has_glyph{};
    LineBreakOpportunity break_after{LineBreakOpportunity::Prohibited};
};

void fillClusterBreakOpps(const BidiParagraph& bidi, std::span<const ClusterInfo> clusters,
                          std::vector<WrapClusterMetrics>& metrics) {
    std::vector<char32_t> cps;
    cps.reserve(bidi.chars.size());
    for (const auto& ch : bidi.chars) cps.push_back(ch.codepoint);
    const auto opps = findLineBreaks(cps);
    for (size_t i = 0; i < clusters.size(); ++i) {
        if (clusters[i].char_end > 0 && clusters[i].char_end - 1 < opps.size()) {
            metrics[i].break_after = opps[clusters[i].char_end - 1];
        }
    }
}

void measureParagraphClusters(const BidiParagraph& bidi, std::span<const ClusterInfo> clusters,
                              const FontSource& fonts, double pxSize, double scale,
                              const TextShapeParams& params,
                              std::vector<WrapClusterMetrics>& metrics) {
    metrics.assign(clusters.size(), {});
    fillClusterBreakOpps(bidi, clusters, metrics);
    for (const auto& logicalRun : bidi.logical_runs) {
        const size_t runBegin = clusterForCharStart(clusters, 0, clusters.size(), logicalRun.start_index);
        const size_t runEnd = clusterForCharStart(clusters, runBegin, clusters.size(), logicalRun.end_index);
        for (const auto& item : itemizeRunSlice(clusters, runBegin, runEnd, logicalRun.level)) {
            const auto shaped = shapeItemRun(bidi, clusters, item, fonts, pxSize, scale, params, true);
            std::vector<int64_t> advs(item.cluster_end - item.cluster_begin, 0);
            distributeGlyphAdvances(shaped, item.cluster_begin, advs);
            const auto& face = fonts.face(item.face_id);
            const double factor = pixelsPerUnit(face, pxSize, scale);
            const FontInstanceKey key = params.instance.face_revision == face.revision()
                                            ? params.instance
                                            : FontInstanceKey{};
            for (size_t k = 0; k < advs.size(); ++k) {
                metrics[item.cluster_begin + k].adv_26_6 = advs[k];
                metrics[item.cluster_begin + k].end_adv_26_6 = advs[k];
            }
            for (const auto& g : shaped) {
                auto& m = metrics[g.cluster_idx];
                m.has_glyph = true;
                m.last_glyph = g.glyph_id;
                m.last_face = g.face_id;
                if (g.advance_26_6 != 0 && g.comp_clusters.size() <= 1) {
                    const int64_t nom = toFixed(factor * double(face.glyphMetrics(g.glyph_id, key).advance));
                    m.end_adv_26_6 += (nom - g.advance_26_6);
                }
            }
        }
    }
}

struct WrapConfig {
    const FontSource& fonts;
    double pxSize{};
    double maxWidth{};
    double scale{1};
    const TextShapeParams& params;
};

double widthWithSoftHyphen(int64_t curVisibleW, std::optional<size_t> lastVisibleIdx,
                           std::span<const WrapClusterMetrics> metrics, const WrapConfig& cfg) {
    const uint32_t hypFace = cfg.fonts.resolveChar(U'-');
    const auto& face = cfg.fonts.face(hypFace);
    const uint16_t hypGlyph = face.glyphId(U'-');
    const double factor = pixelsPerUnit(face, cfg.pxSize, cfg.scale);
    const FontInstanceKey key = cfg.params.instance.face_revision == face.revision()
                                    ? cfg.params.instance
                                    : FontInstanceKey{};
    int64_t hypAdv = toFixed(factor * double(face.glyphMetrics(hypGlyph, key).advance));
    int64_t total = curVisibleW;
    if (lastVisibleIdx) {
        const auto& lm = metrics[*lastVisibleIdx];
        total += lm.end_adv_26_6 - lm.adv_26_6;
        if (lm.last_face == hypFace && !isFeatureDisabled(cfg.params, otTag("kern"))) {
            const auto pair = face.pairAdjustment(lm.last_glyph, hypGlyph);
            total += toFixed(factor * double(pair.first_advance));
            hypAdv += toFixed(factor * double(pair.second_advance));
        }
    }
    return double(total + hypAdv) / 64.0;
}

struct LineBreakDecision {
    size_t vis_end{};
    size_t next_start{};
    bool add_hyphen{};
};

size_t skipSpaces(std::span<const ClusterInfo> clusters, size_t idx) noexcept {
    while (idx < clusters.size() && clusters[idx].is_space) ++idx;
    return idx;
}

bool hasVisibleAfter(std::span<const ClusterInfo> clusters, size_t idx) noexcept {
    for (size_t k = idx; k < clusters.size(); ++k) {
        if (!clusters[k].is_space && !clusters[k].all_ignored) return true;
    }
    return false;
}

bool hasOnlyIgnoredAfter(std::span<const ClusterInfo> clusters, size_t idx) noexcept {
    if (idx >= clusters.size()) return false;
    for (size_t k = idx; k < clusters.size(); ++k) {
        if (!clusters[k].all_ignored) return false;
    }
    return true;
}

size_t trimTrailingSpaces(std::span<const ClusterInfo> clusters, size_t start,
                          size_t end) noexcept {
    while (end > start && clusters[end - 1].is_space) --end;
    return end;
}

void considerBreakCandidate(std::span<const ClusterInfo> clusters,
                            std::span<const WrapClusterMetrics> metrics, size_t j,
                            size_t lineStart, int64_t visibleW,
                            std::optional<size_t> lastVisIdx, const WrapConfig& cfg,
                            std::optional<LineBreakDecision>& best) {
    if (metrics[j].break_after == LineBreakOpportunity::Prohibited) return;
    size_t visEnd = trimTrailingSpaces(clusters, lineStart, j + 1);
    if (visEnd == lineStart && clusters[j].is_space) visEnd = j + 1;
    const size_t nextStart = skipSpaces(clusters, j + 1);
    const bool softHyph = clusters[j].is_soft_hyphen && hasVisibleAfter(clusters, nextStart);
    if (softHyph && widthWithSoftHyphen(visibleW, lastVisIdx, metrics, cfg) > cfg.maxWidth) return;
    best = LineBreakDecision{visEnd, nextStart, softHyph};
}

bool clusterFitsWidth(int64_t totalW, const WrapClusterMetrics& m, double maxWidth) noexcept {
    const int64_t endW = totalW - m.adv_26_6 + m.end_adv_26_6;
    return double(endW) / 64.0 <= maxWidth;
}

struct LineScanState {
    int64_t total_w{};
    int64_t visible_w{};
    bool has_visible{};
    std::optional<size_t> last_vis_idx;
    std::optional<LineBreakDecision> best;
};

bool isMandatoryMidBreak(size_t j, size_t count, LineBreakOpportunity op) noexcept {
    return j + 1 < count && op == LineBreakOpportunity::Mandatory;
}

std::optional<LineBreakDecision> scanWrapCluster(std::span<const ClusterInfo> clusters,
                                                 std::span<const WrapClusterMetrics> metrics,
                                                 size_t start, size_t j, const WrapConfig& cfg,
                                                 LineScanState& st) {
    const auto& cl = clusters[j];
    const auto& m = metrics[j];
    st.total_w += m.adv_26_6;
    if (cl.is_space) {
        considerBreakCandidate(clusters, metrics, j, start, st.visible_w, st.last_vis_idx, cfg,
                               st.best);
        return std::nullopt;
    }
    if (!cl.all_ignored && !clusterFitsWidth(st.total_w, m, cfg.maxWidth)) {
        if (st.best) return st.best;
        const size_t cut = st.has_visible ? j : j + 1;
        return LineBreakDecision{cut, cut, false};
    }
    if (m.has_glyph) {
        st.has_visible = true;
        st.last_vis_idx = j;
        st.visible_w = st.total_w;
    }
    if (isMandatoryMidBreak(j, clusters.size(), m.break_after)) {
        const size_t visEnd = trimTrailingSpaces(clusters, start, j + 1);
        return LineBreakDecision{visEnd, j + 1, false};
    }
    if (st.has_visible) {
        considerBreakCandidate(clusters, metrics, j, start, st.visible_w, st.last_vis_idx, cfg,
                               st.best);
    }
    return std::nullopt;
}

LineBreakDecision chooseWrappedLine(std::span<const ClusterInfo> clusters,
                                    std::span<const WrapClusterMetrics> metrics, size_t start,
                                    const WrapConfig& cfg) {
    LineScanState st;
    for (size_t j = start; j < clusters.size(); ++j) {
        if (auto done = scanWrapCluster(clusters, metrics, start, j, cfg, st)) return *done;
    }
    size_t visEnd = clusters.size();
    if (double(st.total_w) / 64.0 > cfg.maxWidth) {
        visEnd = trimTrailingSpaces(clusters, start, visEnd);
    }
    return {visEnd, clusters.size(), false};
}

struct LineSlice {
    const BidiParagraph& bidi;
    std::span<const ClusterInfo> clusters;
    size_t offset, first, last;
    bool addHyphen;

    size_t beginByte() const {
        return offset + (first < clusters.size() ? clusters[first].start_byte : bidi.end_byte);
    }
    size_t endByte() const {
        return last > first ? offset + clusters[last - 1].end_byte : beginByte();
    }
};

WrappedLine makeWrappedLine(const LineSlice& line, const WrapConfig& cfg) {
    ShapedRun run = shapeLineSlice(line.bidi, line.clusters, line.first, line.last, cfg.fonts,
                                   cfg.pxSize, cfg.scale, cfg.params, true, line.addHyphen);
    const auto& primary = cfg.fonts.primary();
    const double pf = pixelsPerUnit(primary, cfg.pxSize, cfg.scale);
    double asc = primary.metrics().ascent * pf;
    double desc = -primary.metrics().descent * pf;
    double gap = primary.metrics().line_gap * pf;
    for (const auto& g : run.glyphs) {
        if (g.face_id == 0) continue;
        const auto& face = cfg.fonts.face(g.face_id);
        const double ff = pixelsPerUnit(face, cfg.pxSize, cfg.scale);
        asc = std::max(asc, face.metrics().ascent * ff);
        desc = std::max(desc, -face.metrics().descent * ff);
        gap = std::max(gap, face.metrics().line_gap * ff);
    }
    return {line.beginByte(), line.endByte(), std::move(run), asc, desc, gap, line.bidi.base_level};
}

bool isUnconstrained(double maxWidth) noexcept {
    return std::isinf(maxWidth) && maxWidth > 0.0;
}

double normalizedWrapWidth(double maxWidth) noexcept {
    if (isUnconstrained(maxWidth)) return maxWidth;
    return (maxWidth > 0.0 && std::isfinite(maxWidth)) ? maxWidth : 0.0;
}

std::vector<std::pair<size_t, size_t>> splitHardParagraphs(std::string_view utf8) {
    std::vector<std::pair<size_t, size_t>> result;
    size_t start = 0;
    for (size_t at = 0; at < utf8.size();) {
        const auto sc = decodeUtf8(utf8, at);
        if (isHardBreak(sc.codepoint)) {
            result.emplace_back(start, at);
            at = sc.next_byte;
            if (sc.codepoint == U'\r' && at < utf8.size() && utf8[at] == '\n') ++at;
            start = at;
            continue;
        }
        at = sc.next_byte;
    }
    result.emplace_back(start, utf8.size());
    return result;
}

template<class Emit>
void wrapParagraph(std::string_view para, size_t offset, const WrapConfig& cfg, Emit& emit) {
    const auto bidi = resolveBidiParagraph(para, cfg.params.direction);
    const auto clusters = buildParagraphClusters(para, bidi, cfg.fonts, true);
    if (clusters.empty() || isUnconstrained(cfg.maxWidth)) {
        emit(LineSlice{bidi, clusters, offset, 0, clusters.size(), false});
        return;
    }
    std::vector<WrapClusterMetrics> metrics;
    measureParagraphClusters(bidi, clusters, cfg.fonts, cfg.pxSize, cfg.scale, cfg.params, metrics);
    for (size_t pos = 0; pos < clusters.size();) {
        const auto decision = chooseWrappedLine(clusters, metrics, pos, cfg);
        size_t visEnd = decision.vis_end;
        size_t nextStart = std::max(decision.next_start, pos + 1);
        if (nextStart < clusters.size() && !hasVisibleAfter(clusters, nextStart)) {
            if (hasOnlyIgnoredAfter(clusters, nextStart)) visEnd = clusters.size();
            nextStart = clusters.size();
        }
        emit(LineSlice{bidi, clusters, offset, pos, visEnd, decision.add_hyphen});
        pos = nextStart;
    }
}

// ---------------------------------------------------------------------------
// Hit testing, caret queries, selection rects, visual stepping
// ---------------------------------------------------------------------------

size_t linearHitTestCarets(std::span<const ShapedCluster> carets, double x) noexcept {
    size_t best = carets.front().byte;
    double bestDist = std::abs(x - double(carets.front().x_26_6) / 64.0);
    for (size_t i = 1; i < carets.size(); ++i) {
        const double dist = std::abs(x - double(carets[i].x_26_6) / 64.0);
        if (dist <= bestDist) {
            best = carets[i].byte;
            bestDist = dist;
        }
    }
    return best;
}

size_t binaryHitTestCarets(std::span<const ShapedCluster> carets, double x) noexcept {
    auto it = std::lower_bound(carets.begin(), carets.end(), x,
                               [](const ShapedCluster& c, double pos) {
                                   return double(c.x_26_6) / 64.0 < pos;
                               });
    if (it == carets.end()) return carets.back().byte;
    if (it != carets.begin()) {
        const auto prev = std::prev(it);
        if (double(it->x_26_6) / 64.0 - x > x - double(prev->x_26_6) / 64.0) return prev->byte;
    }
    auto end = std::upper_bound(it, carets.end(), it->x_26_6,
                                [](int64_t val, const ShapedCluster& c) { return val < c.x_26_6; });
    return std::prev(end)->byte;
}

CaretStop hitTestClusterSpan(const VisualCluster& vc, double x) noexcept {
    const double x0 = double(vc.x0_26_6) / 64.0;
    const double x1 = double(vc.x1_26_6) / 64.0;
    const bool rightHalf = (x - x0) >= (x1 - x);
    const bool rtl = (vc.level & 1u) != 0;
    if (!rtl) {
        return rightHalf ? CaretStop{vc.end_byte, vc.x1_26_6, vc.run, vc.level, CaretAffinity::Upstream}
                         : CaretStop{vc.start_byte, vc.x0_26_6, vc.run, vc.level, CaretAffinity::Downstream};
    }
    return rightHalf ? CaretStop{vc.start_byte, vc.x1_26_6, vc.run, vc.level, CaretAffinity::Downstream}
                     : CaretStop{vc.end_byte, vc.x0_26_6, vc.run, vc.level, CaretAffinity::Upstream};
}

bool visualEndpointsMonotonic(std::span<const VisualCluster> clusters) noexcept {
    for (size_t i = 0; i < clusters.size(); ++i) {
        const auto& cl = clusters[i];
        if (cl.x1_26_6 < cl.x0_26_6) return false;
        if (i == 0) continue;
        if (cl.x0_26_6 < clusters[i - 1].x0_26_6) return false;
        if (cl.x1_26_6 < clusters[i - 1].x1_26_6) return false;
    }
    return true;
}

CaretStop visualEdgeStop(const VisualCluster& vc, bool highEdge) noexcept {
    const int64_t x = highEdge ? vc.x1_26_6 : vc.x0_26_6;
    const bool rtl = (vc.level & 1u) != 0;
    if (!rtl) {
        if (highEdge) return {vc.end_byte, x, vc.run, vc.level, CaretAffinity::Upstream};
        return {vc.start_byte, x, vc.run, vc.level, CaretAffinity::Downstream};
    }
    if (highEdge) return {vc.start_byte, x, vc.run, vc.level, CaretAffinity::Downstream};
    return {vc.end_byte, x, vc.run, vc.level, CaretAffinity::Upstream};
}

CaretStop nearestVisualClusterEdge(std::span<const VisualCluster> clusters, double x) noexcept {
    CaretStop best = visualEdgeStop(clusters.front(), false);
    double bestDist = std::numeric_limits<double>::infinity();
    for (const auto& cl : clusters) {
        for (size_t edge = 0; edge < 2; ++edge) {
            const auto stop = visualEdgeStop(cl, edge != 0);
            const double dist = std::abs(x - double(stop.x_26_6) / 64.0);
            if (dist <= bestDist) {
                best = stop;
                bestDist = dist;
            }
        }
    }
    return best;
}

std::optional<size_t> findExactStopIndex(std::span<const CaretStop> stops, size_t byte,
                                         const CaretAffinity* affinity) noexcept {
    if (affinity) {
        for (size_t i = 0; i < stops.size(); ++i) {
            if (stops[i].byte == byte && stops[i].affinity == *affinity) return i;
        }
    }
    std::optional<size_t> fallback;
    for (size_t i = 0; i < stops.size(); ++i) {
        if (stops[i].byte != byte) continue;
        if (stops[i].affinity == CaretAffinity::Downstream) return i;
        if (!fallback) fallback = i;
    }
    return fallback;
}

size_t findNearestStopIndex(std::span<const CaretStop> stops, size_t byte) noexcept {
    size_t best = 0;
    size_t bestDiff = std::numeric_limits<size_t>::max();
    for (size_t i = 0; i < stops.size(); ++i) {
        const size_t diff = stops[i].byte > byte ? stops[i].byte - byte : byte - stops[i].byte;
        if (diff < bestDiff) {
            bestDiff = diff;
            best = i;
        }
    }
    return best;
}

size_t findCurrentStopIndex(std::span<const CaretStop> stops, size_t byte,
                            const CaretAffinity* affinity) noexcept {
    if (auto exact = findExactStopIndex(stops, byte, affinity)) return *exact;
    return findNearestStopIndex(stops, byte);
}

size_t stepStopOnce(std::span<const CaretStop> stops, size_t cur, int dir) noexcept {
    const int64_t curX = stops[cur].x_26_6;
    if (dir > 0) {
        size_t next = cur + 1;
        while (next < stops.size() && stops[next].x_26_6 == curX) ++next;
        return next < stops.size() ? next : cur;
    }
    size_t prev = cur;
    while (prev > 0 && stops[prev - 1].x_26_6 == curX) --prev;
    return prev > 0 ? prev - 1 : cur;
}

uint64_t absInt(int value) noexcept {
    return value >= 0 ? static_cast<uint64_t>(value) : static_cast<uint64_t>(-(value + 1)) + 1u;
}

double lineTotalHeight(const WrappedLine& line) noexcept {
    return line.ascent + line.descent + std::max(0.0, line.lineGap);
}

std::string ellipsizeImpl(std::string_view utf8, const FontSource& fonts, double pxSize,
                          double maxWidth, double scale, const TextShapeParams& params) {
    if (!(maxWidth >= 0)) return {};
    const auto text = firstLine(utf8);
    if (shapeSingleLine(text, fonts, pxSize, scale, params).width() <= maxWidth + 0.5) {
        return std::string(text);
    }
    const std::string_view symbol = fonts.hasGlyph(0x2026) ? "\xe2\x80\xa6" : "...";
    if (shapeSingleLine(symbol, fonts, pxSize, scale, params).width() > maxWidth) return {};

    const auto bounds = graphemeBreakOffsets(text);
    if (bounds.size() < 2) return std::string(symbol);
    size_t lo = 0;
    size_t hi = bounds.size() - 1;
    while (lo + 1 < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        std::string cand(text.substr(0, bounds[mid]));
        cand.append(symbol);
        if (shapeSingleLine(cand, fonts, pxSize, scale, params).width() <= maxWidth) lo = mid;
        else hi = mid;
    }
    if (bounds[lo] >= text.size()) return std::string(text);
    return std::string(text.substr(0, bounds[lo])).append(symbol);
}

template<class Emit>
void forEachWrappedLine(std::string_view text, const WrapConfig& cfg, Emit emit) {
    for (auto [start, end] : splitHardParagraphs(text))
        wrapParagraph(text.substr(start, end - start), start, cfg, emit);
}

ParagraphLayout wrapImpl(std::string_view utf8, const FontSource& fonts, double pxSize,
                         double maxWidth, double scale, const TextShapeParams& params) {
    const WrapConfig cfg{fonts, pxSize, normalizedWrapWidth(maxWidth), scale, params};
    ParagraphLayout layout;
    const auto& primary = fonts.primary();
    const double pf = pixelsPerUnit(primary, pxSize, scale);
    layout.lineHeight = (primary.metrics().ascent - primary.metrics().descent) * pf +
                        std::max(0.0, primary.metrics().line_gap * pf);
    forEachWrappedLine(utf8, cfg, [&](const LineSlice& slice) {
        if (layout.lines.empty()) layout.baseLevel = slice.bidi.base_level;
        const auto& line = layout.lines.emplace_back(makeWrappedLine(slice, cfg));
        layout.width = std::max(layout.width, line.run.width());
        layout.height += lineTotalHeight(line);
    });
    return layout;
}

} // namespace

std::vector<size_t> detail::wrappedLineStarts(std::string_view text, const FontCollection& fonts,
                                               double pxSize, double maxWidth,
                                               const TextShapeParams& params, double scale) {
    const FontSource src{nullptr, &fonts};
    const WrapConfig cfg{src, pxSize, normalizedWrapWidth(maxWidth), scale, params};
    std::vector<size_t> starts;
    forEachWrappedLine(text, cfg, [&](const LineSlice& line) { starts.push_back(line.beginByte()); });
    return starts;
}

Utf8Scalar decodeUtf8(std::string_view utf8, size_t offset) {
    if (offset >= utf8.size()) return {0, utf8.size()};
    const auto byte = byteAt(utf8, offset);
    const auto length = utf8Length(byte);
    if (length == 1) return {byte, offset + 1};
    return decodeMultibyte(utf8, offset, length);
}

size_t nextGrapheme(std::string_view utf8, size_t offset) {
    return nextGraphemeCluster(utf8, offset);
}

size_t prevGrapheme(std::string_view utf8, size_t offset) {
    return prevGraphemeCluster(utf8, offset);
}

double ShapedRun::width() const noexcept { return double(width_26_6) / 64.0; }

CaretStop ShapedRun::hitTestStop(double x) const noexcept {
    if (stops.empty()) {
        const size_t b = hitTest(x);
        return {b, caretX26_6(b), 0, base_level, CaretAffinity::Downstream};
    }
    if (x == std::numeric_limits<double>::infinity()) return stops.back();
    if (!std::isfinite(x)) return stops.front();
    if (clusters.empty()) return stops.front();
    if (!visualEndpointsMonotonic(clusters)) return nearestVisualClusterEdge(clusters, x);
    if (x <= double(clusters.front().x0_26_6) / 64.0) return stops.front();
    if (x >= double(clusters.back().x1_26_6) / 64.0) return stops.back();

    auto it = std::upper_bound(clusters.begin(), clusters.end(), x,
                               [](double pos, const VisualCluster& vc) {
                                   return pos < double(vc.x1_26_6) / 64.0;
                               });
    if (it == clusters.end()) return stops.back();
    return hitTestClusterSpan(*it, x);
}

size_t ShapedRun::hitTest(double x) const noexcept {
    if (!stops.empty() && !monotonic_carets) return hitTestStop(x).byte;
    if (carets.empty()) return 0;
    if (x == std::numeric_limits<double>::infinity()) return carets.back().byte;
    if (!std::isfinite(x)) return carets.front().byte;
    if (!monotonic_carets) return linearHitTestCarets(carets, x);
    return binaryHitTestCarets(carets, x);
}

int64_t ShapedRun::caretX26_6(size_t byte, CaretAffinity affinity) const noexcept {
    if (!stops.empty()) {
        const CaretStop* fallback = nullptr;
        for (const auto& st : stops) {
            if (st.byte != byte) continue;
            if (st.affinity == affinity) return st.x_26_6;
            if (!fallback) fallback = &st;
        }
        if (fallback) return fallback->x_26_6;
    }
    if (carets.empty()) return 0;
    auto it = std::lower_bound(carets.begin(), carets.end(), byte,
                               [](const ShapedCluster& cl, size_t pos) { return cl.byte < pos; });
    return it == carets.end() ? carets.back().x_26_6 : it->x_26_6;
}

std::vector<SelectionRect> ShapedRun::selectionRects(size_t startByte, size_t endByte) const {
    if (startByte > endByte) std::swap(startByte, endByte);
    std::vector<SelectionRect> rects;
    if (startByte == endByte) return rects;
    if (clusters.empty()) {
        const double x0 = double(caretX26_6(startByte)) / 64.0;
        const double x1 = double(caretX26_6(endByte)) / 64.0;
        rects.push_back({std::min(x0, x1), std::max(x0, x1)});
        return rects;
    }
    for (const auto& vc : clusters) {
        if (vc.end_byte <= startByte || vc.start_byte >= endByte) continue;
        const double x0 = double(vc.x0_26_6) / 64.0;
        const double x1 = double(vc.x1_26_6) / 64.0;
        if (!rects.empty() && std::abs(rects.back().x1 - x0) <= 1e-4) {
            rects.back().x1 = std::max(rects.back().x1, x1);
        } else {
            rects.push_back({x0, x1});
        }
    }
    return rects;
}

size_t ShapedRun::visualStepCaret(size_t byte, int visualDelta,
                                  CaretAffinity* affinity) const noexcept {
    if (stops.empty() || visualDelta == 0) return byte;
    size_t cur = findCurrentStopIndex(stops, byte, affinity);
    const size_t start = cur;
    const int dir = visualDelta > 0 ? 1 : -1;
    const size_t steps = static_cast<size_t>(std::min<uint64_t>(absInt(visualDelta), stops.size()));
    for (size_t s = 0; s < steps; ++s) {
        const size_t next = stepStopOnce(stops, cur, dir);
        if (next == cur) break;
        cur = next;
    }
    if (cur == start) return byte;
    if (affinity) *affinity = stops[cur].affinity;
    return stops[cur].byte;
}

std::size_t ParagraphLayout::hitTest(double x, double y) const noexcept {
    if (lines.empty()) return 0;
    if (!std::isfinite(y)) {
        const auto& target = y == std::numeric_limits<double>::infinity() ? lines.back() : lines.front();
        return target.beginByte + std::min(target.run.hitTest(x), target.endByte - target.beginByte);
    }
    double top = 0;
    for (size_t i = 0; i < lines.size(); ++i) {
        const auto& line = lines[i];
        const double h = lineTotalHeight(line);
        if (y < top + h || i + 1 == lines.size()) {
            return line.beginByte + std::min(line.run.hitTest(x), line.endByte - line.beginByte);
        }
        top += h;
    }
    return lines.back().endByte;
}

ShapedRun TextLayout::shape(std::string_view utf8, const FontFace& font, double pxSize,
                            double scale, uint32_t face_id) {
    return shape(utf8, font, pxSize, TextShapeParams{}, scale, face_id);
}

ShapedRun TextLayout::shape(std::string_view utf8, const FontCollection& fonts, double pxSize,
                            double scale, std::uint16_t weight, bool italic) {
    return shape(utf8, fonts, pxSize, TextShapeParams{}, scale, weight, italic);
}

ShapedRun TextLayout::shape(std::string_view utf8, const FontFace& font, double pxSize,
                            const TextShapeParams& params, double scale, uint32_t face_id) {
    const FontSource src{&font, nullptr, face_id, font.names().weight, font.names().italic};
    return shapeSingleLine(firstLine(utf8), src, pxSize, scale, params);
}

ShapedRun TextLayout::shape(std::string_view utf8, const FontCollection& fonts, double pxSize,
                            const TextShapeParams& params, double scale, std::uint16_t weight,
                            bool italic) {
    const FontSource src{nullptr, &fonts, 0, weight, italic};
    return shapeSingleLine(firstLine(utf8), src, pxSize, scale, params);
}

LineMetrics TextLayout::measure(std::string_view utf8, const FontFace& font, double pxSize,
                                double scale) {
    return measure(utf8, font, pxSize, TextShapeParams{}, scale);
}

LineMetrics TextLayout::measure(std::string_view utf8, const FontCollection& fonts, double pxSize,
                                double scale, std::uint16_t weight, bool italic) {
    return measure(utf8, fonts, pxSize, TextShapeParams{}, scale, weight, italic);
}

LineMetrics TextLayout::measure(std::string_view utf8, const FontFace& font, double pxSize,
                                const TextShapeParams& params, double scale) {
    const double factor = pixelsPerUnit(font, pxSize, scale);
    const auto metrics = font.metrics();
    const auto run = shape(utf8, font, pxSize, params, scale);
    return {run.width(), metrics.ascent * factor, -metrics.descent * factor,
            metrics.line_gap * factor};
}

LineMetrics TextLayout::measure(std::string_view utf8, const FontCollection& fonts, double pxSize,
                                const TextShapeParams& params, double scale, std::uint16_t weight,
                                bool italic) {
    const auto& primary = fonts.primary();
    const double factor = pixelsPerUnit(primary, pxSize, scale);
    const auto metrics = primary.metrics();
    const auto run = shape(utf8, fonts, pxSize, params, scale, weight, italic);
    return {run.width(), metrics.ascent * factor, -metrics.descent * factor,
            metrics.line_gap * factor};
}

std::string TextLayout::ellipsize(std::string_view utf8, const FontFace& font, double pxSize,
                                  double max_width, double scale) {
    return ellipsize(utf8, font, pxSize, max_width, TextShapeParams{}, scale);
}

std::string TextLayout::ellipsize(std::string_view utf8, const FontCollection& fonts, double pxSize,
                                  double max_width, double scale, std::uint16_t weight,
                                  bool italic) {
    return ellipsize(utf8, fonts, pxSize, max_width, TextShapeParams{}, scale, weight, italic);
}

std::string TextLayout::ellipsize(std::string_view utf8, const FontFace& font, double pxSize,
                                  double max_width, const TextShapeParams& params, double scale) {
    const FontSource src{&font, nullptr, 0, font.names().weight, font.names().italic};
    return ellipsizeImpl(utf8, src, pxSize, max_width, scale, params);
}

std::string TextLayout::ellipsize(std::string_view utf8, const FontCollection& fonts, double pxSize,
                                  double max_width, const TextShapeParams& params, double scale,
                                  std::uint16_t weight, bool italic) {
    const FontSource src{nullptr, &fonts, 0, weight, italic};
    return ellipsizeImpl(utf8, src, pxSize, max_width, scale, params);
}

ParagraphLayout TextLayout::wrap(std::string_view utf8, const FontCollection& fonts, double pxSize,
                                 double maxWidth, double scale, std::uint16_t weight, bool italic) {
    return wrap(utf8, fonts, pxSize, maxWidth, TextShapeParams{}, scale, weight, italic);
}

ParagraphLayout TextLayout::wrap(std::string_view utf8, const FontFace& font, double pxSize,
                                 double maxWidth, double scale) {
    return wrap(utf8, font, pxSize, maxWidth, TextShapeParams{}, scale);
}

ParagraphLayout TextLayout::wrap(std::string_view utf8, const FontCollection& fonts, double pxSize,
                                 double maxWidth, const TextShapeParams& params, double scale,
                                 std::uint16_t weight, bool italic) {
    const FontSource src{nullptr, &fonts, 0, weight, italic};
    return wrapImpl(utf8, src, pxSize, maxWidth, scale, params);
}

ParagraphLayout TextLayout::wrap(std::string_view utf8, const FontFace& font, double pxSize,
                                 double maxWidth, const TextShapeParams& params, double scale) {
    const FontSource src{&font, nullptr, 0, font.names().weight, font.names().italic};
    return wrapImpl(utf8, src, pxSize, maxWidth, scale, params);
}

} // namespace nuski::gfx
