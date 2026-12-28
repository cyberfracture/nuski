// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/gfx/line_break.h>
#include <nuski/gfx/text_layout.h>
#include "break_category.h"

#include <algorithm>
#include <array>

namespace nuski::gfx {
namespace {

// ---------------------------------------------------------------------------
// UAX #29 Extended Grapheme Cluster state machine
// ---------------------------------------------------------------------------

constexpr std::array<uint8_t, 14> kHangulGbBit{{
    0, 0, 0, 0, 0, 0, 0, 0, 0,
    1u << 0, // L
    1u << 1, // V
    1u << 2, // T
    1u << 3, // LV
    1u << 4, // LVT
}};

constexpr std::array<uint8_t, 14> kHangulGbFollow{{
    0, 0, 0, 0, 0, 0, 0, 0, 0,
    (1u << 0) | (1u << 1) | (1u << 3) | (1u << 4), // GB6: L x (L|V|LV|LVT)
    (1u << 1) | (1u << 2),                         // GB7: V x (V|T)
    (1u << 2),                                     // GB8: T x T
    (1u << 1) | (1u << 2),                         // GB7: LV x (V|T)
    (1u << 2),                                     // GB8: LVT x T
}};

struct GraphemeState {
    GraphemeBreakClass prev{GraphemeBreakClass::Other};
    uint8_t ri_odd{0};
    uint8_t emoji_state{0}; // 0=none, 1=ExtPict Extend*, 2=ExtPict Extend* ZWJ
    uint8_t indic_state{0}; // 0=none, 1=Consonant Extend*, 2=Consonant .. Linker ..
    bool started{false};
};

bool isControlGb(GraphemeBreakClass gb) noexcept {
    return gb == GraphemeBreakClass::Control ||
           gb == GraphemeBreakClass::CR ||
           gb == GraphemeBreakClass::LF;
}

bool isExtendOrMarkGb(GraphemeBreakClass gb) noexcept {
    return gb == GraphemeBreakClass::Extend ||
           gb == GraphemeBreakClass::ZWJ ||
           gb == GraphemeBreakClass::SpacingMark;
}

bool hangulGbJoin(GraphemeBreakClass a, GraphemeBreakClass b) noexcept {
    return (kHangulGbFollow[static_cast<size_t>(a)] & kHangulGbBit[static_cast<size_t>(b)]) != 0;
}

bool isSimpleClusterJoin(GraphemeBreakClass prev, GraphemeBreakClass curr) noexcept {
    return hangulGbJoin(prev, curr) || isExtendOrMarkGb(curr) ||
           prev == GraphemeBreakClass::Prepend;
}

bool isExtendedClusterJoin(const GraphemeState& st, GraphemeBreakClass gb,
                           IndicConjunctBreak incb, bool ext_pict) noexcept {
    if (st.indic_state == 2 && incb == IndicConjunctBreak::Consonant) return true;
    if (st.emoji_state == 2 && ext_pict) return true;
    return gb == GraphemeBreakClass::RegionalIndicator && st.ri_odd != 0;
}

bool shouldBreakGrapheme(const GraphemeState& st, GraphemeBreakClass gb,
                         IndicConjunctBreak incb, bool ext_pict) noexcept {
    if (st.prev == GraphemeBreakClass::CR && gb == GraphemeBreakClass::LF) return false;
    if (isControlGb(st.prev) || isControlGb(gb)) return true;
    return !(isSimpleClusterJoin(st.prev, gb) || isExtendedClusterJoin(st, gb, incb, ext_pict));
}

void advanceEmojiState(uint8_t& emoji_state, GraphemeBreakClass gb, bool ext_pict) noexcept {
    if (ext_pict) emoji_state = 1;
    else if (emoji_state == 1 && gb == GraphemeBreakClass::Extend) emoji_state = 1;
    else if (emoji_state == 1 && gb == GraphemeBreakClass::ZWJ) emoji_state = 2;
    else emoji_state = 0;
}

void advanceIndicState(uint8_t& indic_state, IndicConjunctBreak incb) noexcept {
    if (incb == IndicConjunctBreak::Consonant) indic_state = 1;
    else if (incb == IndicConjunctBreak::Linker) indic_state = indic_state >= 1 ? 2 : 0;
    else if (incb != IndicConjunctBreak::Extend) indic_state = 0;
}

void advanceGraphemeState(GraphemeState& st, GraphemeBreakClass gb,
                          IndicConjunctBreak incb, bool ext_pict) noexcept {
    st.started = true;
    st.prev = gb;
    st.ri_odd = (gb == GraphemeBreakClass::RegionalIndicator)
                    ? static_cast<uint8_t>(st.ri_odd ^ 1u)
                    : 0;
    advanceEmojiState(st.emoji_state, gb, ext_pict);
    advanceIndicState(st.indic_state, incb);
}

struct GraphemeProps {
    GraphemeBreakClass gb{GraphemeBreakClass::Other};
    IndicConjunctBreak incb{IndicConjunctBreak::None};
    bool ext_pict{false};
};

GraphemeProps graphemeProps(char32_t cp) noexcept {
    return {graphemeBreakClass(cp), indicConjunctBreak(cp), isExtendedPictographic(cp)};
}

bool isAsciiByte(char ch) noexcept {
    return static_cast<uint8_t>(ch) < 0x80u;
}

bool isUtf8Continuation(uint8_t byte) noexcept {
    return (byte & 0xc0u) == 0x80u;
}

size_t utf8BoundaryBefore(std::string_view utf8, size_t at) noexcept {
    if (at == 0) return 0;
    size_t back = at - 1;
    for (int step = 0; step < 3 && back > 0 &&
                       isUtf8Continuation(static_cast<uint8_t>(utf8[back]));
         ++step) {
        --back;
    }
    size_t cur = back;
    while (cur < at) {
        const auto sc = decodeUtf8(utf8, cur);
        if (sc.next_byte >= at) return cur;
        cur = sc.next_byte;
    }
    return cur;
}

bool possibleContextJoin(const GraphemeProps& prev, const GraphemeProps& curr) noexcept {
    if (prev.gb == GraphemeBreakClass::RegionalIndicator &&
        curr.gb == GraphemeBreakClass::RegionalIndicator) {
        return true;
    }
    if (curr.ext_pict && prev.gb == GraphemeBreakClass::ZWJ) return true;
    if (curr.incb != IndicConjunctBreak::Consonant) return false;
    return prev.incb == IndicConjunctBreak::Linker || prev.incb == IndicConjunctBreak::Extend;
}

bool guaranteedGraphemeBreak(const GraphemeProps& prev, const GraphemeProps& curr) noexcept {
    if (prev.gb == GraphemeBreakClass::CR && curr.gb == GraphemeBreakClass::LF) return false;
    if (isControlGb(prev.gb) || isControlGb(curr.gb)) return true;
    if (isSimpleClusterJoin(prev.gb, curr.gb)) return false;
    return !possibleContextJoin(prev, curr);
}

size_t findGraphemeSync(std::string_view utf8, size_t pos) noexcept {
    size_t boundaryPos = std::min(pos, utf8.size());
    while (boundaryPos > 0) {
        const size_t prevStart = utf8BoundaryBefore(utf8, boundaryPos);
        if (boundaryPos < utf8.size()) {
            const auto prev = graphemeProps(decodeUtf8(utf8, prevStart).codepoint);
            const auto curr = graphemeProps(decodeUtf8(utf8, boundaryPos).codepoint);
            if (guaranteedGraphemeBreak(prev, curr)) return boundaryPos;
        }
        boundaryPos = prevStart;
    }
    return 0;
}

bool tryAsciiNextGrapheme(std::string_view utf8, size_t byte_offset, size_t& out) noexcept {
    if (!isAsciiByte(utf8[byte_offset])) return false;
    const size_t next = byte_offset + 1;
    if (next == utf8.size()) {
        out = next;
        return true;
    }
    if (!isAsciiByte(utf8[next])) return false;
    out = (utf8[byte_offset] == '\r' && utf8[next] == '\n') ? next + 1 : next;
    return true;
}

bool tryAsciiPrevGrapheme(std::string_view utf8, size_t byte_offset, size_t& out) noexcept {
    if (!isAsciiByte(utf8[byte_offset - 1])) return false;
    if (byte_offset == 1) {
        out = 0;
        return true;
    }
    if (!isAsciiByte(utf8[byte_offset - 2])) return false;
    out = (utf8[byte_offset - 2] == '\r' && utf8[byte_offset - 1] == '\n')
              ? byte_offset - 2
              : byte_offset - 1;
    return true;
}

// ---------------------------------------------------------------------------
// UAX #14 Line Breaking engine
// ---------------------------------------------------------------------------

using LB = LineBreakClass;
using detail::BreakCategory;
using detail::breakCategory;

constexpr uint16_t kLbHardBreak = 1u << 0;       // BK, CR, LF, NL
constexpr uint16_t kLb9BreakBase = 1u << 1;      // BK, CR, LF, NL, SP, ZW
constexpr uint16_t kLbNoBreakBefore13 = 1u << 2; // CL, CP, EX, SY
constexpr uint16_t kLbAlpha = 1u << 3;           // AL, HL
constexpr uint16_t kLbPrePost = 1u << 4;         // PR, PO
constexpr uint16_t kLbIdEmoji = 1u << 5;         // ID, EB, EM
constexpr uint16_t kLbHangul = 1u << 6;          // JL, JV, JT, H2, H3
constexpr uint16_t kLbWordStart = 1u << 7;       // BK, CR, LF, NL, SP, ZW, CB, GL, XX (sot)
constexpr uint16_t kLb21NoBefore = 1u << 8;      // BA, HY, NS
constexpr uint16_t kLbCloseParen = 1u << 9;      // CL, CP
constexpr uint16_t kLbGlAllowBefore = 1u << 10;  // SP, BA, HY
constexpr uint16_t kLbNumPrefix25 = 1u << 11;    // HY, IS
constexpr uint16_t kLbAlphaNum = 1u << 12;       // AL, HL, NU
constexpr uint16_t kLbHyphen = 1u << 13;       // HY, HH
constexpr uint16_t kLbSyIs = 1u << 14;           // SY, IS

constexpr size_t kLbCount = static_cast<size_t>(LB::HH) + 1;

constexpr std::array<uint16_t, kLbCount> makeLbFlags() {
    std::array<uint16_t, kLbCount> f{};
    auto set = [&](LB c, uint16_t bits) { f[static_cast<size_t>(c)] |= bits; };
    set(LB::XX, kLbWordStart);
    set(LB::BK, kLbHardBreak | kLb9BreakBase | kLbWordStart);
    set(LB::CR, kLbHardBreak | kLb9BreakBase | kLbWordStart);
    set(LB::LF, kLbHardBreak | kLb9BreakBase | kLbWordStart);
    set(LB::NL, kLbHardBreak | kLb9BreakBase | kLbWordStart);
    set(LB::SP, kLb9BreakBase | kLbWordStart | kLbGlAllowBefore);
    set(LB::ZW, kLb9BreakBase | kLbWordStart);
    set(LB::CB, kLbWordStart);
    set(LB::GL, kLbWordStart);
    set(LB::CL, kLbNoBreakBefore13 | kLbCloseParen);
    set(LB::CP, kLbNoBreakBefore13 | kLbCloseParen);
    set(LB::EX, kLbNoBreakBefore13);
    set(LB::IS, kLbNumPrefix25 | kLbSyIs);
    set(LB::SY, kLbNoBreakBefore13 | kLbSyIs);
    set(LB::AL, kLbAlpha | kLbAlphaNum);
    set(LB::HL, kLbAlpha | kLbAlphaNum);
    set(LB::NU, kLbAlphaNum);
    set(LB::PR, kLbPrePost);
    set(LB::PO, kLbPrePost);
    set(LB::ID, kLbIdEmoji);
    set(LB::EB, kLbIdEmoji);
    set(LB::EM, kLbIdEmoji);
    set(LB::JL, kLbHangul);
    set(LB::JV, kLbHangul);
    set(LB::JT, kLbHangul);
    set(LB::H2, kLbHangul);
    set(LB::H3, kLbHangul);
    set(LB::BA, kLb21NoBefore | kLbGlAllowBefore);
    set(LB::HY, kLb21NoBefore | kLbGlAllowBefore | kLbNumPrefix25 | kLbHyphen);
    set(LB::HH, kLb21NoBefore | kLbGlAllowBefore | kLbHyphen);
    set(LB::NS, kLb21NoBefore);
    return f;
}

constexpr auto kLbFlags = makeLbFlags();

constexpr std::array<uint8_t, kLbCount> makeHangulLbBits() {
    std::array<uint8_t, kLbCount> b{};
    b[static_cast<size_t>(LB::JL)] = 1u << 0;
    b[static_cast<size_t>(LB::JV)] = 1u << 1;
    b[static_cast<size_t>(LB::JT)] = 1u << 2;
    b[static_cast<size_t>(LB::H2)] = 1u << 3;
    b[static_cast<size_t>(LB::H3)] = 1u << 4;
    return b;
}

constexpr std::array<uint8_t, kLbCount> makeHangulLbFollow() {
    std::array<uint8_t, kLbCount> m{};
    m[static_cast<size_t>(LB::JL)] = (1u << 0) | (1u << 1) | (1u << 3) | (1u << 4);
    m[static_cast<size_t>(LB::JV)] = (1u << 1) | (1u << 2);
    m[static_cast<size_t>(LB::H2)] = (1u << 1) | (1u << 2);
    m[static_cast<size_t>(LB::JT)] = (1u << 2);
    m[static_cast<size_t>(LB::H3)] = (1u << 2);
    return m;
}

constexpr auto kHangulLbBits = makeHangulLbBits();
constexpr auto kHangulLbFollow = makeHangulLbFollow();

bool hasLbFlag(LB c, uint16_t bit) noexcept {
    return (kLbFlags[static_cast<size_t>(c)] & bit) != 0;
}

LB resolveLb1(char32_t cp) noexcept {
    const auto c = lineBreakClass(cp);
    if (c == LB::SA && breakCategory(cp) == BreakCategory::Mark) return LB::CM;
    if (c == LB::AI || c == LB::SG || c == LB::XX || c == LB::SA) return LB::AL;
    return c == LB::CJ ? LB::NS : c;
}

bool isCmOrZwj(LB c) noexcept {
    return c == LB::CM || c == LB::ZWJ;
}

bool hangulLbJoin(LB a, LB b) noexcept {
    return (kHangulLbFollow[static_cast<size_t>(a)] & kHangulLbBits[static_cast<size_t>(b)]) != 0;
}

bool isEastAsianHalfwidth(char32_t cp) noexcept {
    if (cp >= 0xFF61 && cp <= 0xFFDC) return true;
    return (cp >= 0xFFE8 && cp <= 0xFFEE) || cp == 0x20A9;
}

bool isLb30EastAsian(char32_t cp) noexcept {
    return isEastAsianWide(cp) || isEastAsianHalfwidth(cp);
}

bool aksara(LB c, char32_t cp) noexcept {
    return c == LB::AK || c == LB::AS || cp == 0x25CC;
}

struct Boundary {
    char32_t cp;
    bool wide;
    LB next{LB::XX};
    bool nextWide{};
    LB second{LB::XX};
};

std::size_t skipMarks(std::span<const char32_t> cps, std::size_t i) noexcept {
    while (i < cps.size() && isCmOrZwj(resolveLb1(cps[i]))) ++i;
    return i;
}

// Only bases requiring context look ahead, so a long combining sequence
// is scanned at most twice regardless of its length.
Boundary boundary(std::span<const char32_t> cps, std::size_t i, LB c) noexcept {
    Boundary b{cps[i], isLb30EastAsian(cps[i])};
    if (c != LB::QU && c != LB::IS && c != LB::OP && !aksara(c, b.cp)) return b;
    auto j = skipMarks(cps, i + 1);
    if (j == cps.size()) return b;
    b.next = resolveLb1(cps[j]);
    b.nextWide = isLb30EastAsian(cps[j]);
    if (c == LB::OP && b.next == LB::IS) {
        j = skipMarks(cps, j + 1);
        if (j < cps.size()) b.second = resolveLb1(cps[j]);
    }
    return b;
}

struct LbState {
    LB raw_prev{LB::XX};
    LB eff_prev{LB::XX};
    LB non_sp_prev{LB::XX};
    LB before_eff_prev{LB::XX};
    bool eff_prev_wide{}, before_wide{}, openingQuote{};
    char32_t prevCp{}, beforeCp{};
    uint8_t num_state{0}; // 0=none, 1=NU(SY|IS)*, 2=NU(SY|IS)*(CL|CP)
    uint8_t ri_odd{0};
};

constexpr int kUndecided = -1;
constexpr int kProhibit = static_cast<int>(LineBreakOpportunity::Prohibited);
constexpr int kAllow = static_cast<int>(LineBreakOpportunity::Allowed);
constexpr int kMandatory = static_cast<int>(LineBreakOpportunity::Mandatory);

int checkLb4To6(LB raw_prev, LB raw_curr) noexcept {
    if (raw_prev == LB::BK) return kMandatory;
    if (raw_prev == LB::CR && raw_curr == LB::LF) return kProhibit;
    if (hasLbFlag(raw_prev, kLbHardBreak)) return kMandatory;
    return hasLbFlag(raw_curr, kLbHardBreak) ? kProhibit : kUndecided;
}

int checkLb7To9(const LbState& st, LB raw_curr) noexcept {
    if (raw_curr == LB::SP || raw_curr == LB::ZW) return kProhibit;
    if (st.non_sp_prev == LB::ZW) return kAllow;
    if (st.raw_prev == LB::ZWJ) return kProhibit;
    if (isCmOrZwj(raw_curr) && !hasLbFlag(st.raw_prev, kLb9BreakBase)) return kProhibit;
    return kUndecided;
}

int checkLb11To13(const LbState& st, LB eff_curr) noexcept {
    if (st.eff_prev == LB::WJ || eff_curr == LB::WJ || st.eff_prev == LB::GL) return kProhibit;
    if (eff_curr == LB::GL && !hasLbFlag(st.eff_prev, kLbGlAllowBefore)) return kProhibit;
    return hasLbFlag(eff_curr, kLbNoBreakBefore13) ? kProhibit : kUndecided;
}

bool endsQuote(LB next) noexcept {
    return hasLbFlag(next, kLbHardBreak | kLbNoBreakBefore13) || next == LB::SP ||
           next == LB::GL || next == LB::WJ || next == LB::QU || next == LB::IS ||
           next == LB::ZW || next == LB::XX;
}

bool startsQuote(LB prev, char32_t cp) noexcept {
    if (breakCategory(cp) != BreakCategory::Initial) return false;
    return hasLbFlag(prev, kLb9BreakBase) || prev == LB::XX || prev == LB::OP ||
           prev == LB::QU || prev == LB::GL;
}

int checkLb15(const LbState& st, LB curr, const Boundary& b) noexcept {
    if (st.openingQuote) return kProhibit;
    if (curr == LB::QU && breakCategory(b.cp) == BreakCategory::Final && endsQuote(b.next))
        return kProhibit;
    if (curr != LB::IS) return kUndecided;
    return st.eff_prev == LB::SP && b.next == LB::NU ? kAllow : kProhibit;
}

int checkLb14To18(const LbState& st, LB eff_curr, const Boundary& b) noexcept {
    if (st.non_sp_prev == LB::OP) return kProhibit;
    if (auto rule = checkLb15(st, eff_curr, b); rule >= 0) return rule;
    const bool close_ns = hasLbFlag(st.non_sp_prev, kLbCloseParen) && eff_curr == LB::NS;
    const bool pair_b2 = st.non_sp_prev == LB::B2 && eff_curr == LB::B2;
    if (close_ns || pair_b2) return kProhibit;
    return st.eff_prev == LB::SP ? kAllow : kUndecided;
}

bool quoteProhibits(const LbState& st, LB curr, const Boundary& b) noexcept {
    if (curr == LB::QU && (!st.eff_prev_wide || !b.nextWide ||
                           breakCategory(b.cp) != BreakCategory::Initial)) return true;
    return st.eff_prev == LB::QU && (!st.before_wide || !b.wide ||
                                     breakCategory(st.prevCp) != BreakCategory::Final);
}

int checkLb19To20a(const LbState& st, LB eff_curr, const Boundary& b) noexcept {
    if (quoteProhibits(st, eff_curr, b)) return kProhibit;
    if (st.eff_prev == LB::CB || eff_curr == LB::CB) return kAllow;
    if (hasLbFlag(st.eff_prev, kLbHyphen) && hasLbFlag(st.before_eff_prev, kLbWordStart) &&
        hasLbFlag(eff_curr, kLbAlpha)) {
        return kProhibit;
    }
    return kUndecided;
}

bool isLb21aHebrewHyphen(const LbState& st, LB eff_curr) noexcept {
    return st.before_eff_prev == LB::HL && hasLbFlag(st.eff_prev, kLbHyphen) && eff_curr != LB::HL;
}

int checkLb21To22(const LbState& st, LB eff_curr) noexcept {
    if (hasLbFlag(eff_curr, kLb21NoBefore) || st.eff_prev == LB::BB || eff_curr == LB::IN) {
        return kProhibit;
    }
    if (isLb21aHebrewHyphen(st, eff_curr)) return kProhibit;
    return (st.eff_prev == LB::SY && eff_curr == LB::HL) ? kProhibit : kUndecided;
}

bool isLb23Pair(LB prev, LB curr) noexcept {
    if (hasLbFlag(prev, kLbAlpha) && curr == LB::NU) return true;
    if (prev == LB::NU && hasLbFlag(curr, kLbAlpha)) return true;
    if (prev == LB::PR && hasLbFlag(curr, kLbIdEmoji)) return true;
    return hasLbFlag(prev, kLbIdEmoji) && curr == LB::PO;
}

bool isLb24Pair(LB prev, LB curr) noexcept {
    if (hasLbFlag(prev, kLbPrePost) && hasLbFlag(curr, kLbAlpha)) return true;
    return hasLbFlag(prev, kLbAlpha) && hasLbFlag(curr, kLbPrePost);
}

bool isLb25Context(const LbState& st, LB eff_curr) noexcept {
    if (st.num_state > 0 && hasLbFlag(eff_curr, kLbPrePost)) return true;
    if (st.num_state == 1 && eff_curr == LB::NU) return true;
    return hasLbFlag(st.eff_prev, kLbNumPrefix25) && eff_curr == LB::NU;
}

bool isLb25Prefix(LB prev, LB eff_curr, LB next_after_curr) noexcept {
    if (!hasLbFlag(prev, kLbPrePost)) return false;
    if (eff_curr == LB::NU) return true;
    return eff_curr == LB::OP && next_after_curr == LB::NU;
}

bool isLb26To27Pair(LB prev, LB curr) noexcept {
    if (hangulLbJoin(prev, curr)) return true;
    if (hasLbFlag(prev, kLbHangul) && curr == LB::PO) return true;
    return prev == LB::PR && hasLbFlag(curr, kLbHangul);
}

bool isLb28To29Pair(LB prev, LB curr) noexcept {
    if (hasLbFlag(prev, kLbAlpha) && hasLbFlag(curr, kLbAlpha)) return true;
    return prev == LB::IS && hasLbFlag(curr, kLbAlpha);
}

bool isLb30Parens(const LbState& st, LB eff_curr, bool curr_wide) noexcept {
    if (hasLbFlag(st.eff_prev, kLbAlphaNum) && eff_curr == LB::OP && !curr_wide) return true;
    return st.eff_prev == LB::CP && !st.eff_prev_wide && hasLbFlag(eff_curr, kLbAlphaNum);
}

bool isLb30aTo30b(const LbState& st, LB eff_curr) noexcept {
    if (eff_curr == LB::RI && st.ri_odd != 0) return true;
    if (eff_curr != LB::EM) return false;
    return st.eff_prev == LB::EB || breakCategory(st.prevCp) == BreakCategory::ReservedEmoji;
}

bool isLb23To25Prohibited(const LbState& st, LB eff_curr, LB next_after_curr) noexcept {
    return isLb23Pair(st.eff_prev, eff_curr) ||
           isLb24Pair(st.eff_prev, eff_curr) ||
           isLb25Context(st, eff_curr) ||
           isLb25Prefix(st.eff_prev, eff_curr, next_after_curr);
}

bool isLb26To30Prohibited(const LbState& st, LB eff_curr, bool curr_wide) noexcept {
    return isLb26To27Pair(st.eff_prev, eff_curr) ||
           isLb28To29Pair(st.eff_prev, eff_curr) ||
           isLb30Parens(st, eff_curr, curr_wide) ||
           isLb30aTo30b(st, eff_curr);
}

bool joinsBrahmic(const LbState& st, LB curr, const Boundary& b) noexcept {
    const bool base = aksara(curr, b.cp);
    if (st.eff_prev == LB::AP) return base;
    if (st.eff_prev == LB::VI)
        return aksara(st.before_eff_prev, st.beforeCp) && base && curr != LB::AS;
    if (!aksara(st.eff_prev, st.prevCp)) return false;
    return curr == LB::VF || curr == LB::VI || (base && b.next == LB::VF);
}

int checkEarlyLbRules(const LbState& st, LB raw_curr, LB& eff_curr, const Boundary& b) noexcept {
    if (int r = checkLb4To6(st.raw_prev, raw_curr); r >= 0) return r;
    if (int r = checkLb7To9(st, raw_curr); r >= 0) return r;
    eff_curr = isCmOrZwj(raw_curr) ? LB::AL : raw_curr;
    if (int r = checkLb11To13(st, eff_curr); r >= 0) return r;
    return checkLb14To18(st, eff_curr, b);
}

LineBreakOpportunity evaluateBreak(const LbState& st, LB raw_curr, const Boundary& b) noexcept {
    LB eff_curr = raw_curr;
    if (int r = checkEarlyLbRules(st, raw_curr, eff_curr, b); r >= 0) {
        return static_cast<LineBreakOpportunity>(r);
    }
    if (int r = checkLb19To20a(st, eff_curr, b); r >= 0) return static_cast<LineBreakOpportunity>(r);
    if (int r = checkLb21To22(st, eff_curr); r >= 0) return static_cast<LineBreakOpportunity>(r);
    if (joinsBrahmic(st, eff_curr, b)) return LineBreakOpportunity::Prohibited;
    const auto next = (b.next == LB::IS && b.second == LB::NU) ? LB::NU : b.next;
    if (isLb23To25Prohibited(st, eff_curr, next)) return LineBreakOpportunity::Prohibited;
    return isLb26To30Prohibited(st, eff_curr, b.wide) ? LineBreakOpportunity::Prohibited
                                                         : LineBreakOpportunity::Allowed;
}

void updateNumState(uint8_t& num_state, LB eff) noexcept {
    if (eff == LB::NU) num_state = 1;
    else if (num_state == 1 && hasLbFlag(eff, kLbSyIs)) num_state = 1;
    else if (num_state == 1 && hasLbFlag(eff, kLbCloseParen)) num_state = 2;
    else num_state = 0;
}

void advanceLbState(LbState& st, LB raw_curr, const Boundary& b, bool is_first) noexcept {
    if (!is_first && isCmOrZwj(raw_curr) && !hasLbFlag(st.raw_prev, kLb9BreakBase)) {
        st.raw_prev = raw_curr;
        return;
    }
    const LB eff = isCmOrZwj(raw_curr) ? LB::AL : raw_curr;
    st.before_eff_prev = is_first ? LB::XX : st.eff_prev;
    st.raw_prev = raw_curr;
    st.eff_prev = eff;
    st.before_wide = st.eff_prev_wide;
    st.eff_prev_wide = b.wide;
    st.beforeCp = st.prevCp;
    st.prevCp = b.cp;
    if (eff != LB::SP) {
        st.non_sp_prev = eff;
        st.openingQuote = eff == LB::QU && startsQuote(st.before_eff_prev, b.cp);
    }
    updateNumState(st.num_state, eff);
    st.ri_odd = (eff == LB::RI) ? static_cast<uint8_t>(st.ri_odd ^ 1u) : 0;
}

} // namespace

std::vector<size_t> graphemeBreakOffsets(std::string_view utf8) {
    std::vector<size_t> offsets;
    if (utf8.empty()) return offsets;
    offsets.reserve(1 + std::min<size_t>(utf8.size(), 4096));
    offsets.push_back(0);
    GraphemeState st;
    for (size_t at = 0; at < utf8.size();) {
        const auto sc = decodeUtf8(utf8, at);
        const auto gb = graphemeBreakClass(sc.codepoint);
        const auto incb = indicConjunctBreak(sc.codepoint);
        const bool ext_pict = isExtendedPictographic(sc.codepoint);
        if (st.started && shouldBreakGrapheme(st, gb, incb, ext_pict)) offsets.push_back(at);
        advanceGraphemeState(st, gb, incb, ext_pict);
        at = sc.next_byte;
    }
    offsets.push_back(utf8.size());
    return offsets;
}

std::vector<GraphemeCluster> segmentGraphemes(std::string_view utf8) {
    const auto offsets = graphemeBreakOffsets(utf8);
    std::vector<GraphemeCluster> clusters;
    if (offsets.size() < 2) return clusters;
    clusters.reserve(offsets.size() - 1);
    for (size_t i = 1; i < offsets.size(); ++i) {
        clusters.push_back({offsets[i - 1], offsets[i]});
    }
    return clusters;
}

size_t nextGraphemeCluster(std::string_view utf8, size_t byte_offset) {
    if (byte_offset >= utf8.size()) return utf8.size();
    size_t fast = 0;
    if (tryAsciiNextGrapheme(utf8, byte_offset, fast)) return fast;
    const size_t pos = utf8BoundaryBefore(utf8, byte_offset + 1);
    size_t at = findGraphemeSync(utf8, pos);
    GraphemeState st;
    while (at < utf8.size()) {
        const auto sc = decodeUtf8(utf8, at);
        const auto p = graphemeProps(sc.codepoint);
        if (at > byte_offset && st.started && shouldBreakGrapheme(st, p.gb, p.incb, p.ext_pict)) {
            return at;
        }
        advanceGraphemeState(st, p.gb, p.incb, p.ext_pict);
        at = sc.next_byte;
    }
    return utf8.size();
}

size_t prevGraphemeCluster(std::string_view utf8, size_t byte_offset) {
    byte_offset = std::min(byte_offset, utf8.size());
    if (byte_offset == 0) return 0;
    size_t fast = 0;
    if (tryAsciiPrevGrapheme(utf8, byte_offset, fast)) return fast;
    const size_t pos = utf8BoundaryBefore(utf8, byte_offset);
    size_t at = findGraphemeSync(utf8, pos);
    GraphemeState st;
    size_t lastBreak = at;
    while (at < byte_offset) {
        const auto sc = decodeUtf8(utf8, at);
        const auto p = graphemeProps(sc.codepoint);
        if (st.started && shouldBreakGrapheme(st, p.gb, p.incb, p.ext_pict)) lastBreak = at;
        advanceGraphemeState(st, p.gb, p.incb, p.ext_pict);
        at = sc.next_byte;
    }
    return lastBreak;
}

std::vector<LineBreakOpportunity> findLineBreaks(std::span<const char32_t> codepoints) {
    const size_t n = codepoints.size();
    if (n == 0) return {};
    std::vector<LineBreakOpportunity> result(n, LineBreakOpportunity::Prohibited);
    LbState st;
    for (size_t i = 0; i < n; ++i) {
        // Keep the desktop middle-dot separator in Latin labels. In East
        // Asian text use the default AI resolution, including a break before it.
        auto raw = resolveLb1(codepoints[i]);
        if (codepoints[i] == 0x00B7 && st.eff_prev_wide) raw = LB::AL;
        const auto b = boundary(codepoints, i, raw);
        if (i) result[i - 1] = evaluateBreak(st, raw, b);
        advanceLbState(st, raw, b, i == 0);
    }
    result[n - 1] = LineBreakOpportunity::Mandatory;
    return result;
}

std::vector<LineBreakScanEntry> scanLineBreaks(std::string_view utf8) {
    std::vector<char32_t> cps;
    std::vector<size_t> ends;
    for (size_t at = 0; at < utf8.size();) {
        const auto sc = decodeUtf8(utf8, at);
        cps.push_back(sc.codepoint);
        ends.push_back(sc.next_byte);
        at = sc.next_byte;
    }
    const auto opps = findLineBreaks(cps);
    std::vector<LineBreakScanEntry> entries;
    entries.reserve(opps.size());
    for (size_t i = 0; i < opps.size(); ++i) entries.push_back({ends[i], opps[i]});
    return entries;
}

std::vector<LineBreakPoint> findLineBreakPoints(std::string_view utf8) {
    std::vector<LineBreakPoint> points;
    for (const auto& entry : scanLineBreaks(utf8)) {
        if (entry.kind != LineBreakOpportunity::Prohibited) {
            points.push_back({entry.end_byte, entry.kind});
        }
    }
    return points;
}

} // namespace nuski::gfx
