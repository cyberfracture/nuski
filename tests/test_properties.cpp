// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "property_cases.h"

#include <iostream>

namespace properties {
namespace {

struct Suite {
    std::string_view name, alphabet;
    Run run;
};

constexpr Suite suites[]{
    {"frames", "abctphgwdsxrlvfujin", frames}, {"trace", "ttekbcrh", trace},
    {"overlays", "mdexn", overlays}, {"windows", "oocpf", windows},
    {"docking", "acmlrs", docking}, {"drag", "bbmrcx", drag},
};

std::string failure(const Suite& suite, const nuski::gfx::FontFace& font, std::string_view tape) {
    try {
        suite.run(font, tape);
        return {};
    } catch (const std::exception& ex) {
        return ex.what();
    }
}

void exercise(const Suite& suite, const nuski::gfx::FontFace& font, std::uint32_t seed) {
    const auto tape = generate(suite.alphabet, seed, 48);
    const auto reason = failure(suite, font, tape);
    if (reason.empty()) return;
    const auto reduced = minimize(tape, [&](std::string_view trial) {
        return failure(suite, font, trial) == reason;
    });
    std::cerr << "seed " << seed << " original " << tape << "\nReplay with test_properties "
              << suite.name << " \"" << reduced << "\"\n";
    if (suite.run == trace) std::cerr << ndjson(reduced);
    throw std::runtime_error(reason);
}

void testReducer() {
    auto result = minimize("ttbtxcx", [](const auto& s) {
        const auto b = s.find('b');
        return b != std::string::npos && s.find('c', b) != std::string::npos;
    });
    require(result == "bc", "multi-step reduction");
    require(minimize("abc", [](auto&) { return true; }).empty(), "empty reduction");
    require(generate("abc", 13, 8) == generate("abc", 13, 8), "seed replay");
}

void run(int argc, char** argv) {
    require(argc == 2 || argc == 3, "expected suite and optional action string");
    if (std::string_view(argv[1]) == "reducer") return testReducer();
    auto font = nuski::gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    require(font.has_value(), "test font");
    for (auto& suite : suites) {
        if (suite.name != argv[1]) continue;
        if (argc == 3) {
            const std::string_view tape(argv[2]);
            require(tape.find_first_not_of(suite.alphabet) == tape.npos, "invalid operation");
            return suite.run(*font, tape);
        }
        for (auto seed : {0x51d2u, 0x132fu, 0x741eu}) exercise(suite, *font, seed);
        return;
    }
    throw std::runtime_error("unknown suite");
}

} // namespace
} // namespace properties

int main(int argc, char** argv) {
    try { properties::run(argc, argv); }
    catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}
