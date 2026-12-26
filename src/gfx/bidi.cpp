// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/gfx/bidi.h>
#include <nuski/gfx/text_layout.h>

#include <algorithm>
#include <array>
#include <limits>
#include <utility>

namespace nuski::gfx {
namespace {

constexpr uint8_t kMaxDepth = 125;
constexpr size_t kMaxBracketStack = 63;
constexpr size_t kNoRun = std::numeric_limits<size_t>::max();

constexpr uint8_t kFlagRemovedX9 = 1u << 0;
constexpr uint8_t kFlagIsolateInit = 1u << 1;
constexpr uint8_t kFlagNeutralIsolate = 1u << 2;
constexpr uint8_t kFlagL1Reset = 1u << 3;
constexpr uint8_t kFlagStrongRtl = 1u << 4;
constexpr uint8_t kFlagExplicitEmbed = 1u << 5;

// Indexed by static_cast<size_t>(BidiClass)
constexpr std::array<uint8_t, 23> kClassFlags{{
    0,                                                                  // L
    kFlagStrongRtl,                                                     // R
    kFlagStrongRtl,                                                     // AL
    0,                                                                  // EN
    0,                                                                  // ES
    0,                                                                  // ET
    0,                                                                  // AN
    0,                                                                  // CS
    0,                                                                  // NSM
    kFlagRemovedX9 | kFlagL1Reset,                                      // BN
    kFlagNeutralIsolate,                                                // B
    kFlagNeutralIsolate,                                                // S
    kFlagNeutralIsolate | kFlagL1Reset,                                 // WS
    kFlagNeutralIsolate,                                                // ON
    kFlagRemovedX9 | kFlagExplicitEmbed | kFlagL1Reset,                 // LRE
    kFlagRemovedX9 | kFlagExplicitEmbed | kFlagL1Reset,                 // LRO
    kFlagRemovedX9 | kFlagExplicitEmbed | kFlagL1Reset,                 // RLE
    kFlagRemovedX9 | kFlagExplicitEmbed | kFlagL1Reset,                 // RLO
    kFlagRemovedX9 | kFlagExplicitEmbed | kFlagL1Reset,                 // PDF
    kFlagIsolateInit | kFlagNeutralIsolate | kFlagL1Reset,              // LRI
    kFlagIsolateInit | kFlagNeutralIsolate | kFlagL1Reset,              // RLI
    kFlagIsolateInit | kFlagNeutralIsolate | kFlagL1Reset,              // FSI
    kFlagNeutralIsolate | kFlagL1Reset,                                 // PDI
}};

// I1 (row 0 = even level) and I2 (row 1 = odd level) level increments indexed by BidiClass.
constexpr std::array<std::array<uint8_t, 23>, 2> kImplicitDelta{{
    // Even: R->+1, EN->+2, AN->+2
    {{0, 1, 0, 2, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}},
    // Odd:  L->+1, EN->+1, AN->+1
    {{1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}},
}};

uint8_t classFlags(BidiClass c) noexcept {
    return kClassFlags[static_cast<size_t>(c)];
}

bool isRemovedByX9(BidiClass c) noexcept { return (classFlags(c) & kFlagRemovedX9) != 0; }
bool isIsolateInitiator(BidiClass c) noexcept { return (classFlags(c) & kFlagIsolateInit) != 0; }
bool isNeutralOrIsolate(BidiClass c) noexcept { return (classFlags(c) & kFlagNeutralIsolate) != 0; }
bool isL1Resettable(BidiClass c) noexcept { return (classFlags(c) & kFlagL1Reset) != 0; }
bool isStrongRtl(BidiClass c) noexcept { return (classFlags(c) & kFlagStrongRtl) != 0; }
bool isExplicitEmbed(BidiClass c) noexcept { return (classFlags(c) & kFlagExplicitEmbed) != 0; }

BidiClass embeddingDir(uint8_t level) noexcept {
    return (level & 1u) != 0 ? BidiClass::R : BidiClass::L;
}

BidiClass oppositeDir(BidiClass dir) noexcept {
    return dir == BidiClass::L ? BidiClass::R : BidiClass::L;
}

BidiClass strongDirForNeutrals(BidiClass c) noexcept {
    if (c == BidiClass::L) return BidiClass::L;
    if (c == BidiClass::R || c == BidiClass::EN || c == BidiClass::AN) return BidiClass::R;
    return BidiClass::ON;
}

uint8_t nextOddLevel(uint8_t level) noexcept { return static_cast<uint8_t>((level + 1u) | 1u); }
uint8_t nextEvenLevel(uint8_t level) noexcept { return static_cast<uint8_t>((level + 2u) & ~1u); }

int stepFirstStrong(BidiClass c, size_t& depth, bool stop_at_pdi) noexcept {
    if (isIsolateInitiator(c)) {
        ++depth;
        return -1;
    }
    if (c == BidiClass::PDI) {
        if (depth > 0) {
            --depth;
            return -1;
        }
        return stop_at_pdi ? 0 : -1;
    }
    if (depth != 0) return -1;
    if (c == BidiClass::L) return 0;
    return isStrongRtl(c) ? 1 : -1;
}

uint8_t detectFirstStrong(std::span<const BidiCodepoint> chars, size_t start,
                          bool stop_at_pdi) noexcept {
    size_t depth = 0;
    for (size_t i = start; i < chars.size(); ++i) {
        const int r = stepFirstStrong(chars[i].orig_class, depth, stop_at_pdi);
        if (r >= 0) return static_cast<uint8_t>(r);
    }
    return 0;
}

struct FsiScanFrame {
    size_t index{};
    bool fsi{};
    bool resolved{};
};

void noteFsiStrong(std::vector<uint8_t>& directions, std::vector<FsiScanFrame>& isolates,
                   BidiClass c) {
    if (isolates.empty() || !isolates.back().fsi || isolates.back().resolved) return;
    if (c != BidiClass::L && !isStrongRtl(c)) return;
    directions[isolates.back().index] = isStrongRtl(c) ? 1 : 0;
    isolates.back().resolved = true;
}

// Resolve every FSI in one forward scan. Only a strong type in the innermost
// isolate can resolve that isolate; strong types inside nested isolates cannot.
std::vector<uint8_t> precomputeFsiDirections(std::span<const BidiCodepoint> chars) {
    std::vector<uint8_t> directions(chars.size(), 0);
    std::vector<FsiScanFrame> isolates;
    for (size_t i = 0; i < chars.size(); ++i) {
        const auto c = chars[i].orig_class;
        if (isIsolateInitiator(c)) {
            isolates.push_back({i, c == BidiClass::FSI, false});
            continue;
        }
        if (c == BidiClass::PDI) {
            if (!isolates.empty()) isolates.pop_back();
            continue;
        }
        noteFsiStrong(directions, isolates, c);
    }
    return directions;
}

struct StatusEntry {
    uint8_t level{};
    BidiClass override_status{BidiClass::ON};
    bool isolate_status{false};
};

struct ExplicitState {
    std::array<StatusEntry, kMaxDepth + 1> stack{};
    size_t stack_size{1};
    size_t overflow_isolate{0};
    size_t overflow_embedding{0};
    size_t valid_isolate{0};

    const StatusEntry& top() const noexcept { return stack[stack_size - 1]; }

    void reset(uint8_t base_level) noexcept {
        stack[0] = {base_level, BidiClass::ON, false};
        stack_size = 1;
        overflow_isolate = 0;
        overflow_embedding = 0;
        valid_isolate = 0;
    }
};

void pushEmbedding(ExplicitState& state, uint8_t next_level, BidiClass override_status) noexcept {
    if (next_level <= kMaxDepth && state.overflow_isolate == 0 && state.overflow_embedding == 0) {
        state.stack[state.stack_size++] = {next_level, override_status, false};
    } else if (state.overflow_isolate == 0) {
        ++state.overflow_embedding;
    }
}

void pushIsolate(ExplicitState& state, uint8_t next_level) noexcept {
    if (next_level <= kMaxDepth && state.overflow_isolate == 0 && state.overflow_embedding == 0) {
        ++state.valid_isolate;
        state.stack[state.stack_size++] = {next_level, BidiClass::ON, true};
    } else {
        ++state.overflow_isolate;
    }
}

void popIsolate(ExplicitState& state) noexcept {
    if (state.overflow_isolate > 0) {
        --state.overflow_isolate;
        return;
    }
    if (state.valid_isolate == 0) return;
    state.overflow_embedding = 0;
    while (state.stack_size > 1 && !state.top().isolate_status) --state.stack_size;
    if (state.stack_size > 1) --state.stack_size;
    --state.valid_isolate;
}

void popEmbedding(ExplicitState& state) noexcept {
    if (state.overflow_isolate > 0) return;
    if (state.overflow_embedding > 0) {
        --state.overflow_embedding;
        return;
    }
    if (!state.top().isolate_status && state.stack_size >= 2) --state.stack_size;
}

void applyStatusOverride(const ExplicitState& state, uint8_t& level, BidiClass& type) noexcept {
    level = state.top().level;
    if (state.top().override_status != BidiClass::ON) type = state.top().override_status;
}

void stepExplicitEmbedding(ExplicitState& state, BidiClass orig, uint8_t& level) noexcept {
    if (orig == BidiClass::PDF) {
        popEmbedding(state);
    } else if (orig == BidiClass::RLE || orig == BidiClass::RLO) {
        pushEmbedding(state, nextOddLevel(state.top().level),
                      orig == BidiClass::RLO ? BidiClass::R : BidiClass::ON);
    } else {
        pushEmbedding(state, nextEvenLevel(state.top().level),
                      orig == BidiClass::LRO ? BidiClass::L : BidiClass::ON);
    }
    level = state.top().level;
}

void stepExplicitIsolate(ExplicitState& state, std::span<const BidiCodepoint> chars,
                         std::span<const uint8_t> fsi_directions, size_t idx,
                         uint8_t& level, BidiClass& type) noexcept {
    const auto orig = chars[idx].orig_class;
    if (orig == BidiClass::PDI) {
        popIsolate(state);
        applyStatusOverride(state, level, type);
        return;
    }
    applyStatusOverride(state, level, type);
    const bool rtl = (orig == BidiClass::RLI) ||
                     (orig == BidiClass::FSI && fsi_directions[idx] == 1);
    pushIsolate(state, rtl ? nextOddLevel(state.top().level) : nextEvenLevel(state.top().level));
}

void stepExplicitChar(ExplicitState& state, std::span<const BidiCodepoint> chars,
                      std::span<const uint8_t> fsi_directions, size_t idx,
                      uint8_t base_level, uint8_t& level, BidiClass& type) noexcept {
    const auto orig = chars[idx].orig_class;
    if (isExplicitEmbed(orig)) {
        stepExplicitEmbedding(state, orig, level);
    } else if (isIsolateInitiator(orig) || orig == BidiClass::PDI) {
        stepExplicitIsolate(state, chars, fsi_directions, idx, level, type);
    } else if (orig == BidiClass::B) {
        state.reset(base_level);
        level = base_level;
    } else if (orig == BidiClass::BN) {
        level = state.top().level;
    } else {
        applyStatusOverride(state, level, type);
    }
}

void resolveExplicitLevels(std::span<BidiCodepoint> chars, uint8_t base_level,
                           std::vector<BidiClass>& types,
                           std::span<const uint8_t> fsi_directions) noexcept {
    ExplicitState state;
    state.reset(base_level);
    for (size_t i = 0; i < chars.size(); ++i) {
        stepExplicitChar(state, chars, fsi_directions, i, base_level, chars[i].level, types[i]);
    }
}

struct LevelRun {
    uint8_t level{};
    std::vector<size_t> indices;
};

struct IsolatingRunSequence {
    uint8_t level{};
    BidiClass sos{BidiClass::L};
    BidiClass eos{BidiClass::L};
    std::vector<size_t> indices;
};

bool isActiveInX10(BidiClass orig) noexcept {
    return !isRemovedByX9(orig) && orig != BidiClass::B;
}

std::vector<LevelRun> buildLevelRuns(std::span<const BidiCodepoint> chars,
                                     std::vector<size_t>& char_to_run) {
    char_to_run.assign(chars.size(), kNoRun);
    std::vector<LevelRun> runs;
    for (size_t i = 0; i < chars.size(); ++i) {
        if (!isActiveInX10(chars[i].orig_class)) continue;
        if (runs.empty() || runs.back().level != chars[i].level) {
            runs.push_back({chars[i].level, {}});
        }
        char_to_run[i] = runs.size() - 1;
        runs.back().indices.push_back(i);
    }
    return runs;
}

size_t findMatchingPdi(std::span<const BidiCodepoint> chars, size_t start_after) noexcept {
    size_t depth = 0;
    for (size_t i = start_after; i < chars.size(); ++i) {
        const auto c = chars[i].orig_class;
        if (isIsolateInitiator(c)) ++depth;
        else if (c == BidiClass::PDI) {
            if (depth == 0) return i;
            --depth;
        }
    }
    return kNoRun;
}

uint8_t prevActiveLevel(std::span<const BidiCodepoint> chars, size_t idx, uint8_t base_level) noexcept {
    while (idx > 0) {
        --idx;
        if (isActiveInX10(chars[idx].orig_class)) return chars[idx].level;
    }
    return base_level;
}

uint8_t nextActiveLevel(std::span<const BidiCodepoint> chars, size_t idx, uint8_t base_level) noexcept {
    if (isIsolateInitiator(chars[idx].orig_class)) return base_level;
    for (size_t i = idx + 1; i < chars.size(); ++i) {
        if (chars[i].orig_class == BidiClass::B) return base_level;
        if (isActiveInX10(chars[i].orig_class)) return chars[i].level;
    }
    return base_level;
}

void linkIsolateRuns(std::span<const BidiCodepoint> chars, std::span<const LevelRun> runs,
                     std::span<const size_t> char_to_run, std::vector<size_t>& next_run,
                     std::vector<bool>& has_prev) noexcept {
    for (size_t r = 0; r < runs.size(); ++r) {
        const size_t last_idx = runs[r].indices.back();
        if (!isIsolateInitiator(chars[last_idx].orig_class)) continue;
        const size_t pdi_idx = findMatchingPdi(chars, last_idx + 1);
        if (pdi_idx == kNoRun) continue;
        const size_t target = char_to_run[pdi_idx];
        if (target != kNoRun && target != r && runs[target].indices.front() == pdi_idx) {
            next_run[r] = target;
            has_prev[target] = true;
        }
    }
}

std::vector<IsolatingRunSequence> buildIsolatingRunSequences(std::span<const BidiCodepoint> chars,
                                                             uint8_t base_level) {
    std::vector<size_t> char_to_run;
    auto runs = buildLevelRuns(chars, char_to_run);
    std::vector<size_t> next_run(runs.size(), kNoRun);
    std::vector<bool> has_prev(runs.size(), false);
    linkIsolateRuns(chars, runs, char_to_run, next_run, has_prev);

    std::vector<IsolatingRunSequence> sequences;
    for (size_t r = 0; r < runs.size(); ++r) {
        if (has_prev[r]) continue;
        IsolatingRunSequence seq;
        seq.level = runs[r].level;
        for (size_t cur = r; cur != kNoRun; cur = next_run[cur]) {
            seq.indices.insert(seq.indices.end(), runs[cur].indices.begin(), runs[cur].indices.end());
        }
        const uint8_t prev_lvl = prevActiveLevel(chars, seq.indices.front(), base_level);
        const uint8_t next_lvl = nextActiveLevel(chars, seq.indices.back(), base_level);
        seq.sos = embeddingDir(std::max(prev_lvl, seq.level));
        seq.eos = embeddingDir(std::max(seq.level, next_lvl));
        sequences.push_back(std::move(seq));
    }
    return sequences;
}

void applyW1(const IsolatingRunSequence& seq, std::vector<BidiClass>& types) noexcept {
    BidiClass prev = seq.sos;
    for (size_t idx : seq.indices) {
        if (types[idx] == BidiClass::NSM) {
            types[idx] = (isIsolateInitiator(prev) || prev == BidiClass::PDI) ? BidiClass::ON : prev;
        }
        prev = types[idx];
    }
}

void applyW2W3(const IsolatingRunSequence& seq, std::vector<BidiClass>& types) noexcept {
    BidiClass last_strong = seq.sos;
    for (size_t idx : seq.indices) {
        BidiClass& t = types[idx];
        if (t == BidiClass::L || isStrongRtl(t)) last_strong = t;
        else if (t == BidiClass::EN && last_strong == BidiClass::AL) t = BidiClass::AN;
        if (t == BidiClass::AL) t = BidiClass::R;
    }
}

bool isNumericType(BidiClass c) noexcept {
    return c == BidiClass::EN || c == BidiClass::AN;
}

void applyW4(const IsolatingRunSequence& seq, std::vector<BidiClass>& types) noexcept {
    const auto& idx = seq.indices;
    for (size_t k = 1; k + 1 < idx.size(); ++k) {
        const auto prev = types[idx[k - 1]];
        const auto curr = types[idx[k]];
        const auto next = types[idx[k + 1]];
        if (prev != next) continue;
        if ((curr == BidiClass::ES && prev == BidiClass::EN) ||
            (curr == BidiClass::CS && isNumericType(prev))) {
            types[idx[k]] = prev;
        }
    }
}

bool isAdjacentToEn(std::span<const size_t> idx, const std::vector<BidiClass>& types,
                    size_t start, size_t end) noexcept {
    if (start > 0 && types[idx[start - 1]] == BidiClass::EN) return true;
    return end < idx.size() && types[idx[end]] == BidiClass::EN;
}

void applyW5(const IsolatingRunSequence& seq, std::vector<BidiClass>& types) noexcept {
    const auto& idx = seq.indices;
    for (size_t k = 0; k < idx.size();) {
        if (types[idx[k]] != BidiClass::ET) {
            ++k;
            continue;
        }
        size_t end = k + 1;
        while (end < idx.size() && types[idx[end]] == BidiClass::ET) ++end;
        if (isAdjacentToEn(idx, types, k, end)) {
            for (size_t j = k; j < end; ++j) types[idx[j]] = BidiClass::EN;
        }
        k = end;
    }
}

void applyW6(const IsolatingRunSequence& seq, std::vector<BidiClass>& types) noexcept {
    for (size_t idx : seq.indices) {
        auto& t = types[idx];
        if (t == BidiClass::ES || t == BidiClass::ET || t == BidiClass::CS) t = BidiClass::ON;
    }
}

void applyW7(const IsolatingRunSequence& seq, std::vector<BidiClass>& types) noexcept {
    BidiClass last_strong = seq.sos;
    for (size_t idx : seq.indices) {
        BidiClass& t = types[idx];
        if (t == BidiClass::L || t == BidiClass::R) last_strong = t;
        else if (t == BidiClass::EN && last_strong == BidiClass::L) t = BidiClass::L;
    }
}

struct BracketPair {
    size_t open_pos{};
    size_t close_pos{};
};

struct BracketStackItem {
    size_t pos{};
    char32_t canonical_close{};
};

void matchClosingBracket(std::array<BracketStackItem, kMaxBracketStack>& stack,
                         size_t& stack_size, char32_t canonical_close, size_t close_pos,
                         std::vector<BracketPair>& pairs) {
    for (size_t k = stack_size; k > 0; --k) {
        if (stack[k - 1].canonical_close == canonical_close) {
            pairs.push_back({stack[k - 1].pos, close_pos});
            stack_size = k - 1;
            return;
        }
    }
}

// UAX #9 BD16: Collect paired brackets with a bounded 63-element stack.
// Encountering a 64th unmatched opening bracket terminates BD16 immediately
// and returns only the bracket pairs already matched before the overflow.
std::vector<BracketPair> collectBracketPairs(const IsolatingRunSequence& seq,
                                             std::span<const BidiCodepoint> chars,
                                             const std::vector<BidiClass>& types) {
    std::array<BracketStackItem, kMaxBracketStack> stack{};
    size_t stack_size = 0;
    std::vector<BracketPair> pairs;
    for (size_t pos = 0; pos < seq.indices.size(); ++pos) {
        const size_t char_idx = seq.indices[pos];
        if (types[char_idx] != BidiClass::ON) continue;
        const auto info = bidiBracket(chars[char_idx].codepoint);
        if (info.type == BidiBracketType::Open) {
            if (stack_size == kMaxBracketStack) break;
            stack[stack_size++] = {pos, info.canonical};
        } else if (info.type == BidiBracketType::Close) {
            matchClosingBracket(stack, stack_size, info.canonical, pos, pairs);
        }
    }
    std::sort(pairs.begin(), pairs.end(),
              [](const BracketPair& a, const BracketPair& b) { return a.open_pos < b.open_pos; });
    return pairs;
}

void assignBracketAndNsm(const IsolatingRunSequence& seq, std::span<const BidiCodepoint> chars,
                         std::vector<BidiClass>& types, size_t pos, BidiClass dir) noexcept {
    types[seq.indices[pos]] = dir;
    for (size_t k = pos + 1; k < seq.indices.size(); ++k) {
        if (chars[seq.indices[k]].orig_class != BidiClass::NSM) break;
        types[seq.indices[k]] = dir;
    }
}

BidiClass findPriorStrong(const IsolatingRunSequence& seq, const std::vector<BidiClass>& types,
                          size_t before_pos) noexcept {
    for (size_t k = before_pos; k > 0; --k) {
        const auto d = strongDirForNeutrals(types[seq.indices[k - 1]]);
        if (d != BidiClass::ON) return d;
    }
    return seq.sos;
}

void resolveBracketPair(const IsolatingRunSequence& seq, std::span<const BidiCodepoint> chars,
                        std::vector<BidiClass>& types, BracketPair pair) noexcept {
    const auto e = embeddingDir(seq.level);
    const auto opp = oppositeDir(e);
    bool found_e = false;
    bool found_opp = false;
    for (size_t k = pair.open_pos + 1; k < pair.close_pos; ++k) {
        const auto d = strongDirForNeutrals(types[seq.indices[k]]);
        if (d == e) {
            found_e = true;
            break;
        }
        if (d == opp) found_opp = true;
    }
    if (!found_e && !found_opp) return;
    const auto dir = found_e ? e : (findPriorStrong(seq, types, pair.open_pos) == e ? e : opp);
    assignBracketAndNsm(seq, chars, types, pair.open_pos, dir);
    assignBracketAndNsm(seq, chars, types, pair.close_pos, dir);
}

void applyN0(const IsolatingRunSequence& seq, std::span<const BidiCodepoint> chars,
             std::vector<BidiClass>& types) {
    for (const auto& pair : collectBracketPairs(seq, chars, types)) {
        resolveBracketPair(seq, chars, types, pair);
    }
}

void resolveNeutralSpan(const IsolatingRunSequence& seq, std::vector<BidiClass>& types,
                        size_t start, size_t end) noexcept {
    const auto& idx = seq.indices;
    const auto left = (start == 0) ? seq.sos : strongDirForNeutrals(types[idx[start - 1]]);
    const auto right = (end == idx.size()) ? seq.eos : strongDirForNeutrals(types[idx[end]]);
    const auto resolved = (left == right && left != BidiClass::ON) ? left : embeddingDir(seq.level);
    for (size_t j = start; j < end; ++j) types[idx[j]] = resolved;
}

void applyN1N2(const IsolatingRunSequence& seq, std::vector<BidiClass>& types) noexcept {
    const auto& idx = seq.indices;
    for (size_t k = 0; k < idx.size();) {
        if (!isNeutralOrIsolate(types[idx[k]])) {
            ++k;
            continue;
        }
        size_t end = k + 1;
        while (end < idx.size() && isNeutralOrIsolate(types[idx[end]])) ++end;
        resolveNeutralSpan(seq, types, k, end);
        k = end;
    }
}

void applyI1I2(const IsolatingRunSequence& seq, std::span<BidiCodepoint> chars,
               const std::vector<BidiClass>& types) noexcept {
    const size_t parity = seq.level & 1u;
    for (size_t idx : seq.indices) {
        const uint8_t delta = kImplicitDelta[parity][static_cast<size_t>(types[idx])];
        chars[idx].level = static_cast<uint8_t>(seq.level + delta);
    }
}

void fillRemovedLevels(std::span<BidiCodepoint> chars, uint8_t base_level) noexcept {
    uint8_t prev = base_level;
    for (auto& ch : chars) {
        if (isRemovedByX9(ch.orig_class)) ch.level = prev;
        else prev = ch.level;
    }
}

std::vector<BidiRun> buildLogicalRuns(std::span<const BidiCodepoint> chars, size_t start_idx,
                                      std::span<const uint8_t> levels) {
    std::vector<BidiRun> runs;
    for (size_t k = 0; k < levels.size(); ++k) {
        const auto& ch = chars[start_idx + k];
        if (!runs.empty() && runs.back().level == levels[k]) {
            runs.back().end_index = start_idx + k + 1;
            runs.back().end_byte = ch.byte_offset + ch.byte_length;
        } else {
            runs.push_back({start_idx + k, start_idx + k + 1, ch.byte_offset,
                            ch.byte_offset + ch.byte_length, levels[k]});
        }
    }
    return runs;
}

// With an even base, W7 resolves these numbers to L. All neutral spans
// are bounded by L or the paragraph edge, so every final level is zero.
bool simpleLtr(const BidiCodepoint& ch) noexcept {
    return ch.orig_class == BidiClass::L || ch.orig_class == BidiClass::EN ||
           ch.orig_class == BidiClass::WS || ch.orig_class == BidiClass::ON;
}

BidiParagraph resolveParagraphChars(std::vector<BidiCodepoint> chars, size_t start_byte,
                                    size_t end_byte, BidiDirection direction) {
    BidiParagraph para;
    para.start_byte = start_byte;
    para.end_byte = end_byte;
    if (direction == BidiDirection::Ltr) para.base_level = 0;
    else if (direction == BidiDirection::Rtl) para.base_level = 1;
    else para.base_level = detectFirstStrong(chars, 0, false);

    para.chars = std::move(chars);
    if (para.chars.empty()) return para;
    if (!para.base_level && std::all_of(para.chars.begin(), para.chars.end(), simpleLtr)) {
        para.logical_runs.push_back({0, para.chars.size(), start_byte, end_byte, 0});
        return para;
    }

    std::vector<BidiClass> types(para.chars.size());
    for (size_t i = 0; i < para.chars.size(); ++i) types[i] = para.chars[i].orig_class;

    const auto fsiDirections = precomputeFsiDirections(para.chars);
    resolveExplicitLevels(para.chars, para.base_level, types, fsiDirections);
    for (const auto& seq : buildIsolatingRunSequences(para.chars, para.base_level)) {
        applyW1(seq, types);
        applyW2W3(seq, types);
        applyW4(seq, types);
        applyW5(seq, types);
        applyW6(seq, types);
        applyW7(seq, types);
        applyN0(seq, para.chars, types);
        applyN1N2(seq, types);
        applyI1I2(seq, para.chars, types);
    }
    fillRemovedLevels(para.chars, para.base_level);

    std::vector<uint8_t> levels(para.chars.size());
    for (size_t i = 0; i < para.chars.size(); ++i) levels[i] = para.chars[i].level;
    para.logical_runs = buildLogicalRuns(para.chars, 0, levels);
    return para;
}

void resetTrailingResettable(std::span<const BidiCodepoint> chars, size_t start_idx,
                             size_t before_pos, uint8_t base_level,
                             std::vector<uint8_t>& line_levels) noexcept {
    while (before_pos > 0 && isL1Resettable(chars[start_idx + before_pos - 1].orig_class)) {
        --before_pos;
        line_levels[before_pos] = base_level;
    }
}

void applyL1(std::span<const BidiCodepoint> chars, size_t start_idx, uint8_t base_level,
             std::vector<uint8_t>& line_levels) noexcept {
    for (size_t k = 0; k < line_levels.size(); ++k) {
        const auto orig = chars[start_idx + k].orig_class;
        if (orig == BidiClass::B || orig == BidiClass::S) {
            line_levels[k] = base_level;
            resetTrailingResettable(chars, start_idx, k, base_level, line_levels);
        }
    }
    resetTrailingResettable(chars, start_idx, line_levels.size(), base_level, line_levels);
}

std::pair<uint8_t, uint8_t> levelExtents(std::span<const uint8_t> levels) noexcept {
    uint8_t max_lvl = 0;
    uint8_t min_odd = 255;
    for (uint8_t lvl : levels) {
        if (lvl > max_lvl) max_lvl = lvl;
        if ((lvl & 1u) != 0 && lvl < min_odd) min_odd = lvl;
    }
    return {min_odd, max_lvl};
}

template<class T, class LevelFn>
void applyL2(std::vector<T>& items, uint8_t min_odd, uint8_t max_lvl, LevelFn level_of) noexcept {
    if (min_odd > max_lvl) return;
    for (int lvl = max_lvl; lvl >= static_cast<int>(min_odd); --lvl) {
        for (size_t i = 0; i < items.size();) {
            if (level_of(items[i]) < lvl) {
                ++i;
                continue;
            }
            size_t j = i + 1;
            while (j < items.size() && level_of(items[j]) >= lvl) ++j;
            std::reverse(items.begin() + static_cast<std::ptrdiff_t>(i),
                         items.begin() + static_cast<std::ptrdiff_t>(j));
            i = j;
        }
    }
}

std::vector<BidiCodepoint> decodeUtf8Chars(std::string_view utf8, size_t base_offset) {
    std::vector<BidiCodepoint> chars;
    chars.reserve(std::min<size_t>(utf8.size(), 4096));
    for (size_t at = 0; at < utf8.size();) {
        const auto sc = decodeUtf8(utf8, at);
        chars.push_back({sc.codepoint, base_offset + at, sc.next_byte - at,
                         bidiClass(sc.codepoint), 0});
        at = sc.next_byte;
    }
    return chars;
}

} // namespace

uint8_t detectParagraphLevel(std::span<const char32_t> codepoints, BidiDirection direction) noexcept {
    if (direction == BidiDirection::Ltr) return 0;
    if (direction == BidiDirection::Rtl) return 1;
    size_t depth = 0;
    for (char32_t cp : codepoints) {
        const int r = stepFirstStrong(bidiClass(cp), depth, false);
        if (r >= 0) return static_cast<uint8_t>(r);
    }
    return 0;
}

uint8_t detectParagraphLevel(std::string_view utf8, BidiDirection direction) noexcept {
    if (direction == BidiDirection::Ltr) return 0;
    if (direction == BidiDirection::Rtl) return 1;
    size_t depth = 0;
    for (size_t at = 0; at < utf8.size();) {
        const auto sc = decodeUtf8(utf8, at);
        const int r = stepFirstStrong(bidiClass(sc.codepoint), depth, false);
        if (r >= 0) return static_cast<uint8_t>(r);
        at = sc.next_byte;
    }
    return 0;
}

BidiParagraph resolveBidiParagraph(std::string_view utf8, BidiDirection direction) {
    return resolveParagraphChars(decodeUtf8Chars(utf8, 0), 0, utf8.size(), direction);
}

BidiParagraph resolveBidiParagraph(std::span<const char32_t> codepoints, BidiDirection direction) {
    std::vector<BidiCodepoint> chars;
    chars.reserve(codepoints.size());
    for (size_t i = 0; i < codepoints.size(); ++i) {
        chars.push_back({codepoints[i], i, 1, bidiClass(codepoints[i]), 0});
    }
    return resolveParagraphChars(std::move(chars), 0, codepoints.size(), direction);
}

std::vector<BidiParagraph> resolveBidiText(std::string_view utf8, BidiDirection direction) {
    std::vector<BidiParagraph> result;
    size_t para_start = 0;
    for (size_t at = 0; at < utf8.size();) {
        const auto sc = decodeUtf8(utf8, at);
        at = sc.next_byte;
        if (bidiClass(sc.codepoint) == BidiClass::B) {
            if (sc.codepoint == U'\r' && at < utf8.size() && utf8[at] == '\n') ++at;
            auto slice = utf8.substr(para_start, at - para_start);
            result.push_back(resolveParagraphChars(decodeUtf8Chars(slice, para_start),
                                                   para_start, at, direction));
            para_start = at;
        }
    }
    if (para_start < utf8.size()) {
        auto slice = utf8.substr(para_start);
        result.push_back(resolveParagraphChars(decodeUtf8Chars(slice, para_start),
                                               para_start, utf8.size(), direction));
    }
    return result;
}

BidiVisualLine reorderBidiLine(const BidiParagraph& paragraph, size_t start_index, size_t end_index) {
    BidiVisualLine result;
    const size_t n = paragraph.chars.size();
    start_index = std::min(start_index, n);
    end_index = std::min(end_index, n);
    if (start_index >= end_index) return result;

    const size_t len = end_index - start_index;
    result.line_levels.resize(len);
    for (size_t k = 0; k < len; ++k) result.line_levels[k] = paragraph.chars[start_index + k].level;

    applyL1(paragraph.chars, start_index, paragraph.base_level, result.line_levels);
    result.visual_runs = buildLogicalRuns(paragraph.chars, start_index, result.line_levels);

    const auto [min_odd, max_lvl] = levelExtents(result.line_levels);
    applyL2(result.visual_runs, min_odd, max_lvl,
            [](const BidiRun& r) noexcept { return r.level; });
    return result;
}

BidiVisualLine reorderBidiLine(const BidiParagraph& paragraph) {
    return reorderBidiLine(paragraph, 0, paragraph.chars.size());
}

char32_t applyBidiMirror(char32_t cp, uint8_t level) noexcept {
    return (level & 1u) != 0 ? bidiMirror(cp) : cp;
}

void reorderVisualLevels(std::span<const uint8_t> levels, std::vector<size_t>& visual_order) {
    visual_order.resize(levels.size());
    for (size_t i = 0; i < levels.size(); ++i) visual_order[i] = i;
    const auto [min_odd, max_lvl] = levelExtents(levels);
    applyL2(visual_order, min_odd, max_lvl,
            [levels](size_t idx) noexcept { return levels[idx]; });
}

} // namespace nuski::gfx
