// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/gfx/bidi.h>
#include <nuski/gfx/line_break.h>
#include <algorithm>
#include <array>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using namespace nuski::gfx;

template<class T>
std::vector<T> numbers(const std::string& text) {
    std::istringstream input(text);
    std::vector<T> values;
    for (T value; input >> value;) values.push_back(value);
    if (!input.eof()) throw std::runtime_error("malformed numbers");
    return values;
}

std::vector<std::size_t> visualOrder(const BidiVisualLine& line, const std::vector<int>& levels) {
    std::vector<std::size_t> result;
    for (auto& run : line.visual_runs) {
        auto start = result.size();
        for (auto i = run.start_index; i < run.end_index; ++i)
            if (levels[i] >= 0) result.push_back(i);
        if (run.level & 1) std::reverse(result.begin() + start, result.end());
    }
    return result;
}

bool bidi(const std::string& record) {
    std::istringstream input(record);
    std::array<std::string, 5> fields;
    for (auto& f : fields) std::getline(input, f, ';');
    std::vector<char32_t> text;
    std::istringstream scalars(fields[0]);
    for (unsigned cp; scalars >> std::hex >> cp;) text.push_back(char32_t(cp));
    const std::array directions{BidiDirection::Ltr, BidiDirection::Rtl, BidiDirection::Auto};
    auto paragraph = resolveBidiParagraph(text, directions.at(std::stoul(fields[1])));
    auto visual = reorderBidiLine(paragraph, 0, text.size());
    std::istringstream expected(fields[3]);
    std::vector<int> levels;
    for (std::string s; expected >> s;) levels.push_back(s == "x" ? -1 : std::stoi(s));
    if (visual.line_levels.size() != levels.size() || paragraph.base_level != std::stoi(fields[2])) return false;
    for (std::size_t i = 0; i < levels.size(); ++i)
        if (levels[i] >= 0 && levels[i] != visual.line_levels[i]) return false;
    return numbers<std::size_t>(fields[4]) == visualOrder(visual, levels);
}

bool breaks(const std::string& record, bool grapheme) {
    auto split = record.find(';');
    auto bytes = numbers<unsigned>(record.substr(0, split));
    std::string text;
    for (auto byte : bytes) text.push_back(static_cast<char>(byte));
    auto expected = numbers<std::size_t>(record.substr(split + 1));
    if (grapheme) return graphemeBreakOffsets(text) == expected;
    std::vector<std::size_t> actual;
    for (auto point : findLineBreakPoints(text)) actual.push_back(point.byte_offset);
    return actual == expected;
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const std::string suite(argv[1]);
    std::size_t index = 0;
    for (std::string line; std::getline(std::cin, line);) {
        ++index;
        bool ok = suite == "bidi" ? bidi(line) : breaks(line, suite == "grapheme");
        if (!ok) std::cout << index << '\n';
    }
    std::cout << "total " << index << '\n';
    return index ? 0 : 2;
}
