// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/gfx/ot_shaper.h>
#include <nuski/gfx/text_layout.h>

#include <algorithm>
#include <utility>

namespace nuski::gfx {
namespace {
using namespace font_detail;

constexpr size_t maxGlyphs = 65536, maxDepth = 12;
constexpr auto subTag = otTag("GSUB"), posTag = otTag("GPOS");
constexpr auto dflt = otTag("DFLT");

Bytes child(Bytes parent, size_t at) {
    auto offset = parent.u16(at);
    if (!offset) throw InvalidFont{};
    return parent.tail(offset);
}

Bytes indexed(Bytes t, size_t at, size_t i) {
    if (i >= t.u16(at)) throw InvalidFont{};
    return child(t, at + 2 + i * 2);
}

Bytes tagged(Bytes t, size_t at, uint32_t key) {
    if (!key) return {};
    for (size_t i = 0; i < t.u16(at); ++i) {
        size_t p = at + 2 + 6 * i;
        if (t.u32(p) == key) return child(t, p + 4);
    }
    return {};
}

struct IndicScript {
    char32_t block;
    uint32_t modern, legacy;
    std::u32string_view prebase;
    bool reph;
};
constexpr IndicScript scripts[]{
    {0x900, otTag("dev2"), otTag("deva"), U"ि", true},
    {0x980, otTag("bng2"), otTag("beng"), U"িেৈ", true},
    {0xa00, otTag("gur2"), otTag("guru"), U"ਿ", false},
    {0xa80, otTag("gjr2"), otTag("gujr"), U"િ", true},
    {0xb00, otTag("ory2"), otTag("orya"), U"େ", true},
    {0xb80, otTag("tml2"), otTag("taml"), U"ெேை", false},
    {0xc00, otTag("tel2"), otTag("telu"), U"", false},
    {0xc80, otTag("knd2"), otTag("knda"), U"", true},
    {0xd00, otTag("mlm2"), otTag("mlym"), U"െേൈ", false}
};

const IndicScript* indic(uint32_t script) {
    for (auto& s : scripts)
        if (script == s.modern || script == s.legacy) return &s;
    return nullptr;
}

bool between(char32_t cp, char32_t a, char32_t b) { return cp >= a && cp <= b; }

uint32_t detectNonIndic(char32_t cp) {
    if (between(cp, 0x700, 0x74f) || between(cp, 0x860, 0x86f)) return otTag("syrc");
    if (between(cp, 0x7c0, 0x7ff)) return otTag("nko ");
    if (between(cp, 0x600, 0x6ff) || between(cp, 0x750, 0x8ff)) return otTag("arab");
    if (between(cp, 0xe00, 0xe7f)) return otTag("thai");
    if (between(cp, U'A', U'z')) return otTag("latn");
    return dflt;
}

uint32_t detect(char32_t cp) {
    for (auto& s : scripts)
        if (between(cp, s.block, s.block + 127)) return s.modern;
    return detectNonIndic(cp);
}

bool joining(uint32_t script) {
    return script == otTag("arab") || script == otTag("syrc") || script == otTag("nko ");
}

Bytes languageSystem(Bytes table, uint32_t script, uint32_t language) {
    auto list = child(table, 4);
    auto s = tagged(list, 0, script);
    auto entry = indic(script);
    if (!s.size() && entry) s = tagged(list, 0, entry->legacy);
    if (!s.size()) s = tagged(list, 0, dflt);
    if (!s.size()) return {};
    auto lang = tagged(s, 2, language);
    if (!lang.size() && s.u16(0)) return child(s, 0);
    return lang;
}

struct Step {
    uint16_t index, value;
    uint32_t feature;
    int phase;
};

constexpr uint32_t common[]{
    otTag("ccmp"), otTag("locl"), otTag("rlig"), otTag("calt"), otTag("liga"), otTag("clig"),
    otTag("kern"), otTag("mark"), otTag("mkmk"), otTag("curs"), otTag("dist"), otTag("rclt")
};
constexpr uint32_t forms[]{otTag("isol"), otTag("fina"), otTag("fin2"), otTag("fin3"),
                           otTag("medi"), otTag("med2"), otTag("init")};
constexpr uint32_t indicPhases[]{
    otTag("nukt"), otTag("akhn"), otTag("rphf"), otTag("rkrf"), otTag("pref"),
    otTag("blwf"), otTag("half"), otTag("abvf"), otTag("pstf"), otTag("vatu"),
    otTag("cjct"), otTag("init"), otTag("pres"), otTag("abvs"), otTag("blws"),
    otTag("psts"), otTag("haln"), otTag("abvm"), otTag("blwm")
};

int phase(uint32_t tag, uint32_t script) {
    if (tag == otTag("ccmp") || tag == otTag("locl")) return 0;
    if (indic(script)) {
        auto i = std::ranges::find(indicPhases, tag);
        if (i != std::end(indicPhases)) return int(i - indicPhases) + 1;
    } else if (joining(script)) {
        auto i = std::ranges::find(forms, tag);
        if (i != std::end(forms)) return int(i - forms) + 1;
    }
    if (tag == otTag("rlig")) return 30;
    return 31;
}

struct PlanBuilder {
    Bytes features, lookups;
    uint32_t script;
    const ShapingOptions& options;
    std::vector<Step> steps;

    uint16_t enabled(uint32_t tag) const {
        for (auto f : options.features) if (tag == f.tag) return f.value;
        return phase(tag, script) < 31 || std::ranges::find(common, tag) != std::end(common);
    }

    void add(size_t index, bool required) {
        if (index >= features.u16(0)) throw InvalidFont{};
        size_t at = 2 + 6 * index;
        auto tag = features.u32(at);
        uint16_t value = required ? 1 : enabled(tag);
        if (!value) return;
        auto feature = child(features, at + 4);
        if (steps.size() + feature.u16(2) > 16384) throw InvalidFont{};
        for (size_t i = 0; i < feature.u16(2); ++i) {
            auto id = feature.u16(4 + 2 * i);
            if (id >= lookups.u16(0)) throw InvalidFont{};
            steps.push_back({id, value, tag, phase(tag, script)});
        }
    }

    std::vector<Step> build(Bytes lang) {
        if (!lang.size()) return {};
        if (lang.u16(2) != 0xffff) add(lang.u16(2), true);
        if (lang.u16(4) > 4096) throw InvalidFont{};
        for (size_t i = 0; i < lang.u16(4); ++i) add(lang.u16(6 + i * 2), false);
        std::stable_sort(steps.begin(), steps.end(), [](auto a, auto b) {
            return std::pair(a.phase, a.index) < std::pair(b.phase, b.index);
        });
        auto last = std::unique(steps.begin(), steps.end(), [](auto a, auto b) {
            return a.index == b.index && a.phase == b.phase;
        });
        steps.erase(last, steps.end());
        return std::move(steps);
    }
};

struct ShapingPlan {
    uint64_t revision{};
    uint32_t script{}, language{};
    std::vector<OpenTypeFeature> features;
    std::vector<Step> sub, pos;
};

std::vector<Step> resolve(Bytes table, uint32_t script, const ShapingOptions& options) {
    if (!table.size()) return {};
    PlanBuilder builder{child(table, 6), child(table, 8), script, options, {}};
    return builder.build(languageSystem(table, script, options.language));
}

const ShapingPlan& plan(const FontFace& face, uint32_t script, const ShapingOptions& options) {
    // Cache indices only, so dropping a face releases all its storage.
    thread_local std::array<ShapingPlan, 8> cache;
    thread_local size_t slot = 0;
    for (auto& p : cache)
        if (p.revision == face.revision() && p.script == script &&
            p.language == options.language && p.features == options.features) return p;
    if (options.features.size() > 256) throw InvalidFont{};
    auto& p = cache[slot++ % cache.size()];
    p = {face.revision(), script, options.language, options.features,
         resolve(Bytes(face.layoutTable(subTag)), script, options),
         resolve(Bytes(face.layoutTable(posTag)), script, options)};
    return p;
}

struct Glyph : OpenTypeGlyph {
    char32_t cp{};
    uint32_t form{};
    size_t component{}, ligature{};
    bool reph{}, half{};
    size_t parent{maxGlyphs};
    bool attached_mark{}, resolving{};
};

using Buffer = std::vector<Glyph>;
enum Join { None, Right, Dual, Transparent, Causing, Alaph, Dalath };
struct Range { char32_t a, b; Join type; };
// Exceptions precede the wider letter ranges. Marks leave the joining state unchanged.
constexpr Range joins[]{
    {0x200d,0x200d,Causing},{0x640,0x640,Causing},{0x7fa,0x7fa,Causing},
    {0x610,0x61a,Transparent},{0x64b,0x65f,Transparent},{0x670,0x670,Transparent},
    {0x6d6,0x6ed,Transparent},{0x70f,0x70f,Transparent},{0x711,0x711,Transparent},
    {0x730,0x74a,Transparent},{0x7eb,0x7f3,Transparent},{0x7fd,0x7fd,Transparent},
    {0x897,0x89f,Transparent},{0x8ca,0x8ff,Transparent},{0x300,0x36f,Transparent},
    {0x710,0x710,Alaph},{0x715,0x716,Dalath},{0x72a,0x72a,Dalath},{0x72f,0x72f,Dalath},
    {0x622,0x625,Right},{0x627,0x627,Right},{0x629,0x629,Right},{0x62f,0x632,Right},
    {0x648,0x648,Right},{0x671,0x673,Right},{0x675,0x677,Right},{0x688,0x699,Right},
    {0x6c0,0x6c0,Right},{0x6c3,0x6cb,Right},{0x6cd,0x6cd,Right},{0x6cf,0x6cf,Right},
    {0x6d2,0x6d3,Right},{0x6d5,0x6d5,Right},{0x6ee,0x6ef,Right},
    {0x717,0x717,Right},{0x719,0x719,Right},{0x71e,0x71e,Right},{0x728,0x728,Right},
    {0x72c,0x72c,Right},{0x74d,0x74d,Right},{0x759,0x75b,Right},{0x76b,0x76c,Right},
    {0x771,0x771,Right},{0x773,0x774,Right},{0x778,0x779,Right},{0x870,0x882,Right},
    {0x8aa,0x8ac,Right},{0x8ae,0x8ae,Right},{0x8b1,0x8b2,Right},{0x8b9,0x8b9,Right},
    {0x620,0x620,Dual},{0x622,0x64a,Dual},{0x66e,0x66f,Dual},{0x678,0x6d3,Dual},
    {0x6fa,0x6fc,Dual},{0x6ff,0x6ff,Dual},{0x712,0x72f,Dual},{0x74e,0x77f,Dual},
    {0x7ca,0x7ea,Dual},{0x860,0x86a,Dual},{0x8a0,0x8c8,Dual}
};

Join joinType(char32_t cp) {
    for (auto r : joins) if (between(cp, r.a, r.b)) return r.type;
    return None;
}

void joinAlaph(Glyph& current, Join state) {
    if (state == Right) current.form = otTag("fin2");
    if (state == Dalath) current.form = otTag("fin3");
}

void joinPair(Glyph& prev, Glyph& current, Join state, Join type) {
    if (type == None) return;
    if (state == Alaph && prev.form == otTag("fin2")) prev.form = otTag("med2");
    current.form = otTag("isol");
    if (state == Dual || state == Causing) {
        prev.form = prev.form == otTag("fina") ? otTag("medi") : otTag("init");
        current.form = otTag("fina");
    } else if (type == Alaph) {
        joinAlaph(current, state);
    }
}

void setForms(Buffer& b) {
    size_t prev = 0;
    Join state = None;
    for (size_t i = 0; i < b.size(); ++i) {
        auto type = joinType(b[i].cp);
        if (type == Transparent) continue;
        joinPair(b[prev], b[i], state, type);
        prev = i;
        state = type;
    }
}

bool consonant(char32_t cp, char32_t block) {
    return between(cp - block, 0x15, 0x39) || between(cp - block, 0x58, 0x5f);
}

size_t syllable(const Buffer& b, size_t first, char32_t block) {
    bool linker = false;
    size_t i = first + 1;
    for (; i < b.size(); ++i) {
        char32_t cp = b[i].cp, offset = cp - block;
        if (cp == 0x200d) continue;
        if (consonant(cp, block)) {
            if (!linker) break;
            linker = false;
        } else if (offset == 0x4d) linker = true;
        else if (!between(offset, 0x3a, 0x57) && offset > 3) break;
    }
    return i;
}

bool hasReph(const IndicScript& s, const Buffer& b, size_t i, size_t base) {
    return s.reph && base >= i + 2 && b[i].cp == s.block + 0x30 &&
           b[i + 1].cp == s.block + 0x4d && b[i + 2].cp != 0x200d;
}

size_t rephEnd(const Buffer& b, size_t base, size_t end, char32_t block) {
    size_t at = base + 1;
    while (at < end) {
        auto offset = b[at].cp - block;
        if (!between(offset, 0x3a, 0x4c) && !between(offset, 0x4e, 0x4f) &&
            !between(offset, 0x55, 0x57)) break;
        ++at;
    }
    return at;
}

bool wordSeparator(char32_t cp) {
    constexpr std::u32string_view punctuation = U",.;:!?-/()";
    return cp <= U' ' || cp == 0xa0 || between(cp, 0x964, 0x965) ||
           between(cp, 0x2000, 0x200b) || between(cp, 0x2010, 0x2029) ||
           cp == 0x202f || cp == 0x3000 || punctuation.find(cp) != punctuation.npos;
}

void reorder(Buffer& b, const IndicScript& s) {
    for (size_t i = 0; i < b.size();) {
        if (!consonant(b[i].cp, s.block)) { ++i; continue; }
        size_t end = syllable(b, i, s.block);
        size_t base = i;
        for (size_t j = i + 1; j < end; ++j)
            if (consonant(b[j].cp, s.block)) base = j;
        for (size_t j = i; j < base; ++j) b[j].half = true;
        if (hasReph(s, b, i, base)) {
            b[i].reph = true;
            std::rotate(b.begin() + i, b.begin() + i + 2, b.begin() + rephEnd(b, base, end, s.block));
        }
        std::stable_partition(b.begin() + i, b.begin() + end, [&](const Glyph& g) {
            return s.prebase.find(g.cp) != s.prebase.npos;
        });
        i = end;
    }
}

void addGlyph(Buffer& b, const FontFace& face, char32_t cp, size_t cluster) {
    if (b.size() >= maxGlyphs) throw InvalidFont{};
    auto& g = b.emplace_back();
    g.cp = cp;
    g.glyph_id = face.glyphId(cp);
    g.cluster = cluster;
}

bool canSplitThaiSaraAm(const FontFace& face, char32_t cp) {
    return cp == 0xe33 && face.glyphId(0xe4d) && face.glyphId(0xe32);
}

void append(Buffer& b, const FontFace& face, char32_t cp, size_t cluster) {
    // Canonically split two-part vowels before classifying matras.
    struct Split { char32_t cp, left, right; };
    static constexpr Split split[]{
        {0x9cb,0x9c7,0x9be}, {0x9cc,0x9c7,0x9d7},
        {0xb48,0xb47,0xb56}, {0xb4b,0xb47,0xb3e}, {0xb4c,0xb47,0xb57},
        {0xbca,0xbc6,0xbbe}, {0xbcb,0xbc7,0xbbe}, {0xbcc,0xbc6,0xbd7},
        {0xd4a,0xd46,0xd3e}, {0xd4b,0xd47,0xd3e}, {0xd4c,0xd46,0xd57}
    };
    for (auto part : split) {
        if (cp != part.cp || !face.glyphId(part.left) || !face.glyphId(part.right)) continue;
        addGlyph(b, face, part.left, cluster);
        cp = part.right;
        break;
    }
    if (canSplitThaiSaraAm(face, cp)) {
        addGlyph(b, face, 0xe4d, cluster);
        size_t i = b.size() - 1;
        while (i && between(b[i - 1].cp, 0xe48, 0xe4b)) {
            std::swap(b[i], b[i - 1]);
            --i;
        }
        cp = 0xe32;
    }
    addGlyph(b, face, cp, cluster);
}

struct Filter {
    uint16_t flags{}, set{};
    explicit Filter(Bytes lookup) : flags(lookup.u16(2)) {
        if (flags & 16) set = lookup.u16(6 + 2u * lookup.u16(4));
    }
    bool ignores(const FontFace& face, const Glyph& g) const {
        auto cls = face.glyphClass(g.glyph_id);
        if (cls == GlyphClass::Base) return flags & 2;
        if (cls == GlyphClass::Ligature) return flags & 4;
        if (cls != GlyphClass::Mark) return false;
        if (flags & 8) return true;
        if (flags & 16) return !face.inMarkSet(g.glyph_id, set);
        return (flags >> 8) && face.markAttachmentClass(g.glyph_id) != (flags >> 8);
    }
};

using Positions = std::vector<size_t>;
struct Call {
    Bytes t;
    size_t at;
    Filter filter;
    uint16_t type;
    unsigned depth;
    size_t index{};
    size_t resume{};
};

struct Engine {
    const FontFace& face;
    Buffer& b;
    uint32_t script;
    bool rtl;
    size_t limit, budget;
    Bytes list{};
    bool pos{};
    Step step{};
    size_t serial{};
    std::array<Positions*, maxDepth> contexts{};

    void spend(size_t n = 1) {
        if (n > budget) throw InvalidFont{};
        budget -= n;
    }
    size_t next(size_t i, Filter f, bool back = false) {
        while (true) {
            spend();
            i = back ? i - 1 : i + 1;
            if (i >= b.size()) return b.size();
            if (!f.ignores(face, b[i])) return i;
        }
    }
    uint16_t checked(uint16_t glyph) const {
        if (glyph >= face.metrics().glyph_count) throw InvalidFont{};
        return glyph;
    }
    bool allowed(size_t i) const {
        const auto& g = b[i];
        auto tag = step.feature;
        if (joining(script) && std::ranges::find(forms, tag) != std::end(forms)) return g.form == tag;
        if (!indic(script)) return true;
        if (tag == otTag("init")) return !i || wordSeparator(b[i - 1].cp);
        if (tag == otTag("rphf")) return g.reph;
        if (tag == otTag("half")) return g.half && !g.reph;
        return true;
    }
    void changed(size_t at, size_t replacement) {
        for (auto match : contexts) {
            if (!match) continue;
            spend(match->size());
            // The last entry is an exclusive boundary, never a matched glyph.
            for (auto& p : std::span(*match).first(match->size() - 1)) {
                if (p == maxGlyphs) continue;
                if (p == at && !replacement) p = maxGlyphs;
                else if (p > at) p = p - 1 + replacement;
            }
            auto& end = match->back();
            if (end > at) end = end - 1 + replacement;
        }
    }

    void sweep(bool backwards);
    void run(uint32_t tag, const std::vector<Step>& steps);
    bool apply(size_t index, size_t at, unsigned depth, size_t& resume);
    bool dispatch(Call& c);
    bool unwrapExtendedCall(Call& c) const;
    bool prepareCoverage(Call& c, bool contextual) const;
    bool single(Call&);
    bool multiple(Call&);
    bool alternate(Call&);
    bool ligature(Call&);
    bool combine(Call&, Bytes);
    bool collectLigaturePositions(Call&, Bytes, size_t, Positions&);
    Positions ligatureProvenance(const Positions&);
    void eraseLigatureTail(const Positions&, size_t);
    bool reverse(Call&);
    bool context(Call&);
    bool chain(Call&);
    bool contextual(Call&, bool);
    bool rules(Call&, Bytes, bool);
    bool rule(Call&, Bytes, bool);
    bool matchRuleBody(Call&, Cursor&, bool, size_t&, Positions&, size_t&);
    bool records(Call&, Cursor&, Positions&, size_t);
    bool sequence(Call&, Cursor&, size_t, size_t&, size_t, Positions*);
    bool matches(Call&, size_t, size_t, uint16_t);
    bool position(Call&);
    bool pair(Call&);
    bool cursive(Call&);
    bool mark(Call&);
    size_t markParent(const Call&);
    void resolveAttachments();
    void propagate(size_t);
};

bool reverseLookup(Bytes lookup) {
    if (lookup.u16(0) == 8) return true;
    return lookup.u16(0) == 7 && lookup.u16(4) && child(lookup, 6).u16(2) == 8;
}

void Engine::run(uint32_t tag, const std::vector<Step>& steps) {
    if (steps.empty()) return;
    pos = tag == posTag;
    list = child(Bytes(face.layoutTable(tag)), 8);
    for (auto current : steps) {
        step = current;
        sweep(!pos && reverseLookup(indexed(list, 0, step.index)));
    }
}

void Engine::sweep(bool backwards) {
    size_t i = backwards ? b.size() : 0;
    while (backwards ? i > 0 : i < b.size()) {
        spend();
        if (backwards) --i;
        if (i >= b.size()) throw InvalidFont{};
        size_t resume = i + 1;
        if (allowed(i)) apply(step.index, i, 0, resume);
        if (!backwards) i = resume;
    }
}

bool Engine::apply(size_t index, size_t at, unsigned depth, size_t& resume) {
    if (depth >= maxDepth || at >= b.size()) return false;
    auto lookup = indexed(list, 0, index);
    Filter filter(lookup);
    if (filter.ignores(face, b[at])) return false;
    for (size_t i = 0; i < lookup.u16(4); ++i) {
        spend();
        Call c{child(lookup, 6 + 2 * i), at, filter, lookup.u16(0), depth, 0, at + 1};
        if (dispatch(c)) {
            resume = c.resume;
            return true;
        }
    }
    return false;
}

bool Engine::unwrapExtendedCall(Call& c) const {
    if (c.type != (pos ? 9 : 7)) return true;
    if (c.t.u16(0) != 1) return false;
    c.type = c.t.u16(2);
    c.t = c.t.tail(c.t.u32(4));
    return true;
}

bool Engine::prepareCoverage(Call& c, bool contextual) const {
    if (contextual) return true;
    auto index = coverage(child(c.t, 2), b[c.at].glyph_id);
    if (!index) return false;
    c.index = *index;
    return true;
}

bool Engine::dispatch(Call& c) {
    using Handler = bool (Engine::*)(Call&);
    static constexpr Handler sub[]{nullptr, &Engine::single, &Engine::multiple, &Engine::alternate,
        &Engine::ligature, &Engine::context, &Engine::chain, nullptr, &Engine::reverse};
    static constexpr Handler positioning[]{nullptr, &Engine::position, &Engine::pair, &Engine::cursive,
        &Engine::mark, &Engine::mark, &Engine::mark, &Engine::context, &Engine::chain, nullptr};
    if (!unwrapExtendedCall(c)) return false;
    auto handlers = pos ? std::span<const Handler>(positioning) : std::span<const Handler>(sub);
    if (c.type >= handlers.size() || !handlers[c.type]) return false;
    auto handler = handlers[c.type];
    const bool contextual = handler == &Engine::context || handler == &Engine::chain;
    if (!prepareCoverage(c, contextual)) return false;
    return (this->*handler)(c);
}

bool Engine::single(Call& c) {
    auto& id = b[c.at].glyph_id;
    if (c.t.u16(0) == 1) id = checked(uint16_t(id + c.t.s16(4)));
    else if (c.t.u16(0) == 2 && c.index < c.t.u16(4)) id = checked(c.t.u16(6 + 2 * c.index));
    else return false;
    return true;
}

bool Engine::multiple(Call& c) {
    if (c.t.u16(0) != 1) return false;
    auto seq = indexed(c.t, 4, c.index);
    size_t count = seq.u16(0);
    if (count + b.size() - 1 > limit) throw InvalidFont{};
    spend(count + b.size() - c.at);
    auto original = b[c.at];
    auto it = b.erase(b.begin() + c.at);
    original.components.clear();
    b.insert(it, count, original);
    for (size_t i = 0; i < count; ++i) b[c.at + i].glyph_id = checked(seq.u16(2 + 2 * i));
    changed(c.at, count);
    c.resume = c.at + count;
    return true;
}

bool Engine::alternate(Call& c) {
    if (c.t.u16(0) != 1) return false;
    auto choices = indexed(c.t, 4, c.index);
    if (!step.value || step.value > choices.u16(0)) return false;
    b[c.at].glyph_id = checked(choices.u16(2u * step.value));
    return true;
}

bool Engine::collectLigaturePositions(Call& c, Bytes lig, size_t count, Positions& p) {
    for (size_t j = 1; j < count; ++j) {
        size_t k = next(p.back(), c.filter);
        if (k == b.size() || b[k].glyph_id != lig.u16(2 + 2 * j)) return false;
        p.push_back(k);
    }
    return true;
}

Positions Engine::ligatureProvenance(const Positions& p) {
    Positions provenance;
    ++serial;
    for (size_t i = 0; i < p.size(); ++i) {
        auto& g = b[p[i]];
        spend(1 + g.components.size());
        if (g.components.empty()) provenance.push_back(g.cluster);
        else provenance.insert(provenance.end(), g.components.begin(), g.components.end());
        if (i + 1 == p.size()) break;
        for (size_t k = p[i] + 1; k < p[i + 1]; ++k) {
            b[k].component = provenance.size() - 1;
            b[k].ligature = serial;
        }
    }
    return provenance;
}

void Engine::eraseLigatureTail(const Positions& p, size_t count) {
    for (size_t j = count - 1; j; --j) {
        spend(b.size() - p[j]);
        b.erase(b.begin() + p[j]);
        changed(p[j], 0);
    }
}

bool Engine::combine(Call& c, Bytes lig) {
    size_t count = lig.u16(2);
    if (count < 2) return false;
    Positions p{c.at};
    if (!collectLigaturePositions(c, lig, count, p)) return false;
    auto provenance = ligatureProvenance(p);
    auto& first = b[c.at];
    first.glyph_id = checked(lig.u16(0));
    first.components = std::move(provenance);
    first.ligature = serial;
    c.resume = p.back() + 2 - count;
    eraseLigatureTail(p, count);
    return true;
}

bool Engine::ligature(Call& c) {
    if (c.t.u16(0) != 1) return false;
    auto set = indexed(c.t, 4, c.index);
    for (size_t i = 0; i < set.u16(0); ++i) {
        spend();
        if (combine(c, child(set, 2 + i * 2))) return true;
    }
    return false;
}

bool usesCoverageKey(const Call& c, bool pos) {
    return c.t.u16(0) == 3 || (!pos && c.type == 8);
}

bool classKeyMatches(const Call& c, bool pos, size_t group, uint16_t glyph, uint16_t key) {
    const bool chaining = c.type == (pos ? 8 : 6);
    const size_t field = chaining ? 4 + group * 2 : 4;
    if (group != 1 && !c.t.u16(field)) return key == 0;
    return glyphClassValue(child(c.t, field), glyph) == key;
}

// Groups 0, 1 and 2 denote backtrack (nearest first), input and lookahead.
bool Engine::matches(Call& c, size_t group, size_t at, uint16_t key) {
    auto glyph = b[at].glyph_id;
    if (usesCoverageKey(c, pos)) return key && coverage(c.t.tail(key), glyph).has_value();
    if (c.t.u16(0) == 1) return glyph == key;
    return classKeyMatches(c, pos, group, glyph, key);
}

bool Engine::sequence(Call& c, Cursor& r, size_t group, size_t& at, size_t count, Positions* input) {
    if (count > 4096) throw InvalidFont{};
    for (size_t i = 0; i < count; ++i) {
        at = next(at, c.filter, group == 0);
        if (at == b.size() || !matches(c, group, at, r.u16())) return false;
        if (input) input->push_back(at);
    }
    return true;
}

bool Engine::reverse(Call& c) {
    if (c.t.u16(0) != 1) return false;
    Cursor r(c.t.tail(4));
    size_t back = c.at, ahead = c.at;
    if (!sequence(c, r, 0, back, r.u16(), nullptr)) return false;
    if (!sequence(c, r, 2, ahead, r.u16(), nullptr)) return false;
    if (c.index >= r.u16()) return false;
    b[c.at].glyph_id = checked(r.take(2 * (c.index + 1)).u16(2 * c.index));
    return true;
}

bool Engine::records(Call& c, Cursor& r, Positions& input, size_t count) {
    // Track the exclusive end and all input positions through nested buffer edits.
    input.push_back(input.back() + 1);
    contexts[c.depth] = &input;
    for (size_t i = 0; i < count; ++i) {
        spend();
        size_t index = r.u16(), lookup = r.u16(), resume = 0;
        if (index >= input.size() - 1) throw InvalidFont{};
        if (input[index] < input.back()) apply(lookup, input[index], c.depth + 1, resume);
    }
    contexts[c.depth] = nullptr;
    c.resume = input.back();
    return true;
}

bool Engine::matchRuleBody(Call& c, Cursor& r, bool chaining, size_t& end, Positions& input,
                           size_t& actions) {
    const size_t count = r.u16();
    actions = chaining ? 0 : r.u16();
    if (!count) return false;
    if (c.t.u16(0) == 3 && !matches(c, 1, c.at, r.u16())) return false;
    input.push_back(c.at);
    if (!sequence(c, r, 1, end, count - 1, &input)) return false;
    if (!chaining) return true;
    if (!sequence(c, r, 2, end, r.u16(), nullptr)) return false;
    actions = r.u16();
    return true;
}

bool Engine::rule(Call& c, Bytes rule, bool chaining) {
    Cursor r(rule);
    size_t back = c.at, end = c.at;
    if (chaining && !sequence(c, r, 0, back, r.u16(), nullptr)) return false;
    Positions input;
    size_t actions = 0;
    if (!matchRuleBody(c, r, chaining, end, input, actions)) return false;
    return records(c, r, input, actions);
}

bool Engine::contextual(Call& c, bool chaining) {
    auto format = c.t.u16(0);
    if (format == 3) return rule(c, c.t.tail(2), chaining);
    auto id = b[c.at].glyph_id;
    auto index = coverage(child(c.t, 2), id);
    if (!index) return false;
    size_t sets = 4;
    if (format == 2) {
        index = glyphClassValue(child(c.t, chaining ? 6 : 4), id);
        sets = chaining ? 10 : 6;
    } else if (format != 1) return false;
    if (*index >= c.t.u16(sets) || !c.t.u16(sets + 2 + 2 * *index)) return false;
    return rules(c, indexed(c.t, sets, *index), chaining);
}

bool Engine::rules(Call& c, Bytes set, bool chaining) {
    for (size_t i = 0; i < set.u16(0); ++i) {
        spend();
        if (rule(c, child(set, 2 + i * 2), chaining)) return true;
    }
    return false;
}

bool Engine::context(Call& c) { return contextual(c, false); }
bool Engine::chain(Call& c) { return contextual(c, true); }

size_t valueSize(uint16_t format) {
    if (format & 0xff00) throw InvalidFont{};
    return 2 * std::popcount(format);
}

void adjust(Glyph& g, Bytes data, uint16_t format) {
    Cursor r(data.slice(0, valueSize(format)));
    if (format & 1) g.offset_x += r.s16();
    if (format & 2) g.offset_y += r.s16();
    if (format & 4) g.advance += r.s16();
    if (format & 8) g.advance_y += r.s16();
    // Device corrections depend on pixel size. This interface returns design units.
}

bool Engine::position(Call& c) {
    auto format = c.t.u16(4);
    size_t stride = valueSize(format);
    size_t at = 6;
    if (c.t.u16(0) == 2) {
        if (c.index >= c.t.u16(6)) return false;
        at = 8 + c.index * stride;
    } else if (c.t.u16(0) != 1) return false;
    adjust(b[c.at], c.t.tail(at), format);
    return true;
}

std::optional<Bytes> pairSetRecord(Bytes set, uint16_t right, size_t stride) {
    size_t lo = 0, hi = set.u16(0);
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        size_t at = 2 + (stride + 2) * mid;
        auto id = set.u16(at);
        if (id == right) return set.slice(at + 2, stride);
        if (id < right) lo = mid + 1;
        else hi = mid;
    }
    return {};
}

std::optional<Bytes> pairClassRecord(Call& c, uint16_t left, uint16_t right, size_t stride) {
    size_t row = glyphClassValue(child(c.t, 8), left), col = glyphClassValue(child(c.t, 10), right);
    size_t cols = c.t.u16(14);
    if (row >= c.t.u16(12) || col >= cols) return {};
    size_t index = row * cols + col;
    auto data = c.t.tail(16);
    if (stride && index >= data.size() / stride) throw InvalidFont{};
    return data.slice(index * stride, stride);
}

std::optional<Bytes> pairRecord(Call& c, uint16_t left, uint16_t right, size_t stride) {
    if (c.t.u16(0) == 1) return pairSetRecord(indexed(c.t, 8, c.index), right, stride);
    if (c.t.u16(0) != 2) return {};
    return pairClassRecord(c, left, right, stride);
}

bool Engine::pair(Call& c) {
    auto j = next(c.at, c.filter);
    if (j == b.size()) return false;
    auto f = c.t.u16(4), s = c.t.u16(6);
    auto record = pairRecord(c, b[c.at].glyph_id, b[j].glyph_id, valueSize(f) + valueSize(s));
    if (!record) return false;
    adjust(b[c.at], *record, f);
    adjust(b[j], record->tail(valueSize(f)), s);
    c.resume = j + (s != 0);
    return true;
}

FontPoint anchor(Bytes t, size_t field) {
    auto a = child(t, field);
    auto f = a.u16(0);
    if (!f || f > 3) throw InvalidFont{};
    a.slice(0, 4 + 2 * f);
    return {double(a.s16(2)), double(a.s16(4))};
}

void connectCursive(Buffer& b, Call& c, size_t j, FontPoint a, FontPoint z, bool rtl) {
    auto& left = b[c.at];
    auto& right = b[j];
    if (rtl) {
        right.advance = right.offset_x + int64_t(z.x);
        left.advance -= left.offset_x + int64_t(a.x);
        left.offset_x = -int64_t(a.x);
    } else {
        left.advance = left.offset_x + int64_t(a.x);
        right.advance -= right.offset_x + int64_t(z.x);
        right.offset_x = -int64_t(z.x);
    }
    auto& dependent = (c.filter.flags & 1) ? left : right;
    dependent.parent = (c.filter.flags & 1) ? j : c.at;
    dependent.attached_mark = false;
    dependent.offset_y = int64_t((c.filter.flags & 1) ? z.y - a.y : a.y - z.y);
}

bool Engine::cursive(Call& c) {
    if (c.t.u16(0) != 1 || c.index >= c.t.u16(4)) return false;
    auto j = next(c.at, c.filter);
    if (j == b.size()) return false;
    auto idx = coverage(child(c.t, 2), b[j].glyph_id);
    if (!idx || *idx >= c.t.u16(4)) return false;
    size_t exit = 8 + 4 * c.index, entry = 6 + 4 * *idx;
    if (!c.t.u16(exit) || !c.t.u16(entry)) return false;
    auto a = anchor(c.t, exit), z = anchor(c.t, entry);
    connectCursive(b, c, j, a, z, rtl);
    return true;
}

size_t Engine::markParent(const Call& c) {
    size_t i = next(c.at, c.filter, true);
    if (c.type == 6) return i;
    while (i < b.size() && face.glyphClass(b[i].glyph_id) == GlyphClass::Mark)
        i = next(i, c.filter, true);
    return i;
}

// Resolve after all GPOS passes so later advance changes and RTL cursive chains
// propagate to every dependent mark. Iteration keeps long chains off the stack.
void Engine::propagate(size_t index) {
    auto& g = b[index];
    auto base = g.parent;
    g.parent = maxGlyphs;
    g.resolving = false;
    g.offset_y += b[base].offset_y;
    if (!g.attached_mark) return;
    g.offset_x += b[base].offset_x;
    spend(index - base);
    for (size_t i = base; i < index; ++i) {
        g.offset_x += rtl ? b[i + 1].advance : -b[i].advance;
        g.offset_y -= b[i].advance_y;
    }
}

void Engine::resolveAttachments() {
    Positions path;
    for (size_t i = 0; i < b.size(); ++i) {
        for (size_t j = i; b[j].parent != maxGlyphs; j = b[j].parent) {
            if (b[j].resolving) throw InvalidFont{};
            b[j].resolving = true;
            path.push_back(j);
        }
        while (!path.empty()) {
            propagate(path.back());
            path.pop_back();
        }
    }
}

size_t componentRow(Bytes bases, const Glyph& g, const Glyph& parent) {
    if (!bases.u16(0)) throw InvalidFont{};
    size_t last = bases.u16(0) - 1;
    return g.ligature && g.ligature == parent.ligature ? std::min(last, g.component) : last;
}

struct MarkTarget {
    Bytes marks, bases;
    size_t parent{}, classes{}, cls{};
};

std::optional<MarkTarget> markTarget(const Call& c, const Buffer& b, size_t parentAt) {
    auto parent = coverage(child(c.t, 4), b[parentAt].glyph_id);
    if (!parent) return {};
    auto marks = child(c.t, 8), bases = child(c.t, 10);
    if (c.index >= marks.u16(0) || *parent >= bases.u16(0)) return {};
    const size_t classes = c.t.u16(6), cls = marks.u16(2 + 4 * c.index);
    if (cls >= classes || classes > 4096) return {};
    return MarkTarget{marks, bases, *parent, classes, cls};
}

void attachMark(Glyph& g, size_t parent, FontPoint target, FontPoint origin) {
    g.parent = parent;
    g.attached_mark = true;
    g.offset_x = int64_t(target.x - origin.x);
    g.offset_y = int64_t(target.y - origin.y);
}

bool Engine::mark(Call& c) {
    if (c.t.u16(0) != 1) return false;
    auto i = markParent(c);
    if (i == b.size()) return false;
    auto target = markTarget(c, b, i);
    if (!target) return false;
    size_t row = target->parent;
    auto bases = target->bases;
    if (c.type == 5) {
        bases = indexed(bases, 0, row);
        row = componentRow(bases, b[c.at], b[i]);
    }
    size_t field = 2 + 2 * (row * target->classes + target->cls);
    if (!bases.u16(field)) return false;
    auto point = anchor(bases, field), origin = anchor(target->marks, 4 + 4 * c.index);
    attachMark(b[c.at], i, point, origin);
    return true;
}

void metrics(Buffer& b, const FontFace& face, const FontInstanceKey& key) {
    for (auto& g : b) {
        if (g.cp == 0x200c || g.cp == 0x200d) continue;
        if (face.glyphClass(g.glyph_id) == GlyphClass::Mark) continue;
        g.advance = face.glyphMetrics(g.glyph_id, key).advance;
    }
}

uint32_t detectRun(const Buffer& b) {
    for (auto& g : b) {
        auto script = detect(g.cp);
        if (script != dflt) return script;
    }
    return dflt;
}

std::vector<OpenTypeGlyph> finish(const FontFace& face, Buffer b, const ShapingOptions& options) {
    uint32_t script = options.script ? options.script : detectRun(b);
    if (joining(script)) setForms(b);
    if (auto s = indic(script)) reorder(b, *s);
    auto original = b;
    try {
        auto& p = plan(face, script, options);
        Engine e{face, b, script, options.right_to_left || joining(script),
                 std::min(maxGlyphs, 64 + 16 * b.size()), 65536 + 512 * b.size()};
        e.run(subTag, p.sub);
        metrics(b, face, options.instance);
        e.run(posTag, p.pos);
        e.resolveAttachments();
    } catch (const InvalidFont&) {
        b = std::move(original);
        metrics(b, face, options.instance);
    }
    std::vector<OpenTypeGlyph> result;
    result.reserve(b.size());
    for (auto& g : b)
        if (g.cp != 0x200c && g.cp != 0x200d) result.push_back(std::move(g));
    return result;
}
} // namespace

std::vector<OpenTypeGlyph> shapeOpenType(const FontFace& face, std::u32string_view text,
                                        const ShapingOptions& options) {
    if (text.size() > maxGlyphs) return {};
    Buffer b;
    b.reserve(std::min<size_t>(text.size(), 4096));
    try {
        for (size_t i = 0; i < text.size(); ++i) append(b, face, text[i], i);
        return finish(face, std::move(b), options);
    } catch (const InvalidFont&) { return {}; }
}

std::vector<OpenTypeGlyph> shapeOpenType(const FontFace& face, std::string_view text,
                                        const ShapingOptions& options) {
    Buffer b;
    b.reserve(std::min<size_t>(text.size(), 4096));
    try {
        for (size_t i = 0; i < text.size();) {
            auto scalar = decodeUtf8(text, i);
            append(b, face, scalar.codepoint, i);
            i = scalar.next_byte;
        }
        return finish(face, std::move(b), options);
    } catch (const InvalidFont&) { return {}; }
}

} // namespace nuski::gfx
