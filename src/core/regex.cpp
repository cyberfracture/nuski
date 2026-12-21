// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/core/regex.h"

#include <algorithm>
#include <bitset>
#include <list>
#include <utility>
#include <vector>

namespace nuski::core {
namespace {

using Bytes = std::bitset<256>;
using Index = std::size_t;
constexpr Index none = static_cast<Index>(-1);

enum class Op { Bytes, Split, Jump, Start, End, Accept };

struct State {
    Op op;
    Bytes bytes{};
    Index next = none;
    Index other = none;
};

struct Patch {
    Index state;
    bool other = false;
};

struct Fragment {
    Index first;
    std::list<Patch> out;
};

unsigned char fold(unsigned char byte) {
    return byte >= 'A' && byte <= 'Z' ? static_cast<unsigned char>(byte + ('a' - 'A')) : byte;
}

Bytes range(unsigned low, unsigned high) {
    Bytes bytes;
    for (unsigned i = low; i <= high; ++i) bytes.set(i);
    return bytes;
}

Bytes asciiCasePairs(Bytes bytes) {
    for (unsigned c = 'A'; c <= 'Z'; ++c) {
        if (bytes[c] || bytes[fold(static_cast<unsigned char>(c))]) {
            bytes.set(c);
            bytes.set(fold(static_cast<unsigned char>(c)));
        }
    }
    return bytes;
}

struct ClassItem {
    Bytes bytes;
    std::optional<unsigned> single;
};

ClassItem literal(unsigned byte) { return {Bytes{}.set(byte), byte}; }

ClassItem escape(unsigned char byte) {
    switch (byte) {
    case 'd': return {range('0', '9'), std::nullopt};
    case 'w': return {range('0', '9') | range('a', 'z') | range('A', 'Z') | Bytes{}.set('_'),
                      std::nullopt};
    case 's': return {range('\t', '\r') | Bytes{}.set(' '), std::nullopt};
    case 'n': return literal('\n');
    case 'r': return literal('\r');
    case 't': return literal('\t');
    default: return literal(byte);
    }
}

class Compiler {
public:
    Compiler(std::string_view pattern, bool insensitive) : pattern_(pattern), insensitive_(insensitive) {}

    Fragment compile() {
        auto program = alternatives(0);
        if (!pattern_.empty()) throw "Unexpected ')' in regex";
        patch(program.out, add({Op::Accept}));
        return program;
    }

    std::vector<State> states;

private:
    Index add(State state) {
        states.push_back(std::move(state));
        return states.size() - 1;
    }

    void patch(const std::list<Patch>& jumps, Index target) {
        for (const auto& jump : jumps) {
            auto& state = states[jump.state];
            (jump.other ? state.other : state.next) = target;
        }
    }

    Fragment single(State state) {
        const auto index = add(std::move(state));
        return {index, {{index}}};
    }

    char peek() const { return pattern_.empty() ? '\0' : pattern_.front(); }

    unsigned char read() {
        if (pattern_.empty()) throw "Unexpected end of regex";
        const auto byte = static_cast<unsigned char>(pattern_.front());
        pattern_.remove_prefix(1);
        return byte;
    }

    bool take(char token) {
        if (pattern_.empty() || peek() != token) return false;
        pattern_.remove_prefix(1);
        return true;
    }

    Fragment alternatives(unsigned depth) {
        auto left = sequence(depth);
        while (take('|')) {
            auto right = sequence(depth);
            left.first = add({Op::Split, {}, left.first, right.first});
            left.out.splice(left.out.end(), right.out);
        }
        return left;
    }

    bool sequenceEnd() const { return pattern_.empty() || peek() == '|' || peek() == ')'; }

    Fragment sequence(unsigned depth) {
        if (sequenceEnd()) return single({Op::Jump});
        auto first = repeat(depth);
        while (!sequenceEnd()) {
            auto next = repeat(depth);
            patch(first.out, next.first);
            first.out = std::move(next.out);
        }
        return first;
    }

    Fragment repeat(unsigned depth) {
        auto item = atom(depth);
        const char quantifier = peek();
        if (quantifier != '*' && quantifier != '+' && quantifier != '?') return item;
        read();
        const auto split = add({Op::Split, {}, item.first});
        if (quantifier == '?') {
            item.out.push_back({split, true});
            item.first = split;
            return item;
        }
        patch(item.out, split);
        return {quantifier == '*' ? split : item.first, {{split, true}}};
    }

    Fragment group(unsigned depth) {
        if (depth == 128) throw "Maximum regex group nesting exceeded";
        auto inner = alternatives(depth + 1);
        if (!take(')')) throw "Unterminated regex group";
        return inner;
    }

    ClassItem classItem() {
        const auto byte = read();
        return byte == '\\' ? escape(read()) : literal(byte);
    }

    Bytes classRange() {
        const auto low = classItem();
        if (peek() != '-' || pattern_.size() < 2 || pattern_[1] == ']') return low.bytes;
        read();
        const auto high = classItem();
        if (!low.single || !high.single || *low.single > *high.single)
            throw "Invalid regex character range";
        return range(*low.single, *high.single);
    }

    Bytes characterClass() {
        const bool negative = take('^');
        Bytes bytes;
        if (take(']')) bytes.set(']');
        while (!take(']')) bytes |= classRange();
        if (insensitive_) bytes = asciiCasePairs(bytes);
        if (negative) bytes.flip();
        return bytes;
    }

    Fragment characters(Bytes bytes) {
        return single({Op::Bytes, insensitive_ ? asciiCasePairs(bytes) : bytes});
    }

    Fragment atom(unsigned depth) {
        const auto byte = read();
        switch (byte) {
        case '(': return group(depth);
        case '[': return single({Op::Bytes, characterClass()});
        case '^': return single({Op::Start});
        case '$': return single({Op::End});
        case '.': return single({Op::Bytes, Bytes{}.set().reset('\n')});
        case '\\': return characters(escape(read()).bytes);
        default: return literalAtom(byte);
        }
    }

    Fragment literalAtom(unsigned char byte) {
        if (byte == '*' || byte == '+' || byte == '?') throw "Regex quantifier has no operand";
        return characters(literal(byte).bytes);
    }

    std::string_view pattern_;
    bool insensitive_;
};

class Simulation {
public:
    Simulation(const std::vector<State>& states, std::string_view text)
        : states_(states), seen_(states.size()), text_(text) {
        active_.reserve(states.size());
        next_.reserve(states.size());
    }

    bool run(Index first, bool search) {
        active_.push_back(first);
        for (Index position = 0;; ++position) {
            std::ranges::fill(seen_, static_cast<unsigned char>(0));
            if (search && position != 0) active_.push_back(first);
            if (step(position) && (search || position == text_.size())) return true;
            if (position == text_.size()) return false;
            active_.swap(next_);
            next_.clear();
        }
    }

private:
    bool step(Index position) {
        bool accepted = false;
        while (!active_.empty()) {
            const auto index = active_.back();
            active_.pop_back();
            if (seen_[index]) continue;
            seen_[index] = 1;
            const auto& state = states_[index];
            if (state.op == Op::Accept) accepted = true;
            else if (state.op == Op::Bytes) consume(state, position);
            else follow(state, position);
        }
        return accepted;
    }

    void consume(const State& state, Index position) {
        if (position < text_.size() && state.bytes[static_cast<unsigned char>(text_[position])])
            next_.push_back(state.next);
    }

    void follow(const State& state, Index position) {
        if (state.op == Op::Start && position != 0) return;
        if (state.op == Op::End && position != text_.size()) return;
        active_.push_back(state.next);
        if (state.op == Op::Split) active_.push_back(state.other);
    }

    const std::vector<State>& states_;
    std::vector<unsigned char> seen_;
    std::string_view text_;
    std::vector<Index> active_;
    std::vector<Index> next_;
};

bool same(unsigned char a, unsigned char b, bool insensitive) {
    return insensitive ? fold(a) == fold(b) : a == b;
}

bool globByte(std::string_view pattern, Index at, char byte, bool insensitive) {
    return at < pattern.size() && (pattern[at] == '?' || same(pattern[at], byte, insensitive));
}

} // namespace

struct Regex::Program {
    std::vector<State> states;
    Index first;
};

Regex::Regex(std::shared_ptr<const Program> program) : program_(std::move(program)) {}

std::optional<Regex> Regex::compile(std::string_view pattern, bool caseInsensitive,
                                    std::string* error) {
    if (error) error->clear();
    try {
        Compiler compiler(pattern, caseInsensitive);
        const auto first = compiler.compile().first;
        return Regex(std::make_shared<Program>(Program{std::move(compiler.states), first}));
    } catch (const char* message) {
        if (error) *error = message;
        return std::nullopt;
    }
}

bool Regex::match(std::string_view text) const {
    return program_ && Simulation(program_->states, text).run(program_->first, false);
}

bool Regex::search(std::string_view text) const {
    return program_ && Simulation(program_->states, text).run(program_->first, true);
}

bool Glob::match(std::string_view pattern, std::string_view text, bool caseInsensitive) {
    Index token = 0;
    Index input = 0;
    Index star = none;
    Index resume = 0;
    while (input < text.size()) {
        if (token < pattern.size() && pattern[token] == '*') {
            star = token++;
            resume = input;
        } else if (globByte(pattern, token, text[input], caseInsensitive)) {
            ++token;
            ++input;
        } else if (star != none) {
            token = star + 1;
            input = ++resume;
        } else {
            return false;
        }
    }
    return pattern.find_first_not_of('*', token) == std::string_view::npos;
}

} // namespace nuski::core
