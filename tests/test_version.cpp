// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/core/version.h>

#include <compare>
#include <iostream>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>

#if !defined(NUSKI_VERSION_MAJOR) || !defined(NUSKI_VERSION_MINOR) || !defined(NUSKI_VERSION_PATCH)
#error "Missing NUSKI_VERSION component macros"
#endif

#if !defined(NUSKI_VERSION) || !defined(NUSKI_VERSION_STRING)
#error "Missing NUSKI_VERSION or NUSKI_VERSION_STRING"
#endif

#if !NUSKI_VERSION_AT_LEAST(0, 7, 0) || !NUSKI_VERSION_AT_LEAST(0, 8, 0) || !NUSKI_VERSION_AT_LEAST(0, 9, 0) || !NUSKI_VERSION_AT_LEAST(1, 0, 0) || !NUSKI_VERSION_AT_LEAST(1, 1, 0) || !NUSKI_VERSION_AT_LEAST(1, 2, 0) || !NUSKI_VERSION_AT_LEAST(1, 3, 0) || !NUSKI_VERSION_AT_LEAST(1, 4, 0) || !NUSKI_VERSION_AT_LEAST(1, 4, 1)
#error "NUSKI_VERSION_AT_LEAST failed for current or earlier version"
#endif

#if NUSKI_VERSION_AT_LEAST(1, 4, 2) || NUSKI_VERSION_AT_LEAST(1, 5, 0) || NUSKI_VERSION_AT_LEAST(2, 0, 0)
#error "NUSKI_VERSION_AT_LEAST unexpectedly matched future version"
#endif

#define NUSKI_TEST_STR_IMPL(x) #x
#define NUSKI_TEST_STR(x) NUSKI_TEST_STR_IMPL(x)

namespace nuski_version_test {
NUSKI_DEPRECATED("use newer API") inline constexpr int legacyFreeValue() noexcept { return 7; }
} // namespace nuski_version_test

namespace {

using nuski::core::Version;

void check(bool condition, std::string_view message,
           std::source_location location = std::source_location::current()) {
    if (!condition) {
        throw std::runtime_error(std::string(location.file_name()) + ":" +
                                 std::to_string(location.line()) + ": " + std::string(message));
    }
}

struct DeprecatedProbe {
    NUSKI_DEPRECATED("use newer API") static constexpr int legacyValue() noexcept { return 42; }
};

static_assert(NUSKI_VERSION_MAJOR == 1);
static_assert(NUSKI_VERSION_MINOR == 4);
static_assert(NUSKI_VERSION_PATCH == 1);
static_assert(NUSKI_VERSION_ENCODE(0, 0, 0) == 0);
static_assert(NUSKI_VERSION_ENCODE(0, 8, 0) == 800);
static_assert(NUSKI_VERSION_ENCODE(0, 9, 0) == 900);
static_assert(NUSKI_VERSION_ENCODE(1, 0, 0) == 10000);
static_assert(NUSKI_VERSION_ENCODE(1, 1, 0) == 10100);
static_assert(NUSKI_VERSION_ENCODE(1, 2, 0) == 10200);
static_assert(NUSKI_VERSION_ENCODE(1, 2, 3) == 10203);
static_assert(NUSKI_VERSION_ENCODE(1, 3, 0) == 10300);
static_assert(NUSKI_VERSION_ENCODE(1, 4, 0) == 10400);
static_assert(NUSKI_VERSION_ENCODE(1, 4, 1) == 10401);
static_assert(NUSKI_VERSION_ENCODE(1 + 1, 2 + 1, 3 + 1) == 20304);
static_assert(NUSKI_VERSION == NUSKI_VERSION_ENCODE(1, 4, 1));
static_assert(NUSKI_VERSION_AT_LEAST(0, 0, 0));
static_assert(NUSKI_VERSION_AT_LEAST(0, 7, 99));
static_assert(NUSKI_VERSION_AT_LEAST(0, 8, 0));
static_assert(NUSKI_VERSION_AT_LEAST(0, 9, 0));
static_assert(NUSKI_VERSION_AT_LEAST(1, 0, 0));
static_assert(NUSKI_VERSION_AT_LEAST(1, 1, 0));
static_assert(NUSKI_VERSION_AT_LEAST(1, 2, 0));
static_assert(NUSKI_VERSION_AT_LEAST(1, 3, 0));
static_assert(NUSKI_VERSION_AT_LEAST(1, 4, 0));
static_assert(NUSKI_VERSION_AT_LEAST(1, 4, 1));
static_assert(!NUSKI_VERSION_AT_LEAST(1, 4, 2));
static_assert(!NUSKI_VERSION_AT_LEAST(1, 5, 0));
static_assert(!NUSKI_VERSION_AT_LEAST(2, 0, 0));

static_assert(nuski::core::version() == Version{1, 4, 1});
static_assert(nuski::core::version().major == NUSKI_VERSION_MAJOR);
static_assert(nuski::core::version().minor == NUSKI_VERSION_MINOR);
static_assert(nuski::core::version().patch == NUSKI_VERSION_PATCH);
static_assert(nuski::core::versionString() == "1.4.1");
static_assert(nuski::core::versionString() == std::string_view(NUSKI_VERSION_STRING));
static_assert(noexcept(nuski::core::version()));
static_assert(noexcept(nuski::core::versionString()));
static_assert(noexcept(nuski::core::runtimeVersion()));
static_assert(noexcept(nuski::core::runtimeVersionString()));
static_assert(std::is_same_v<decltype(Version{} <=> Version{}), std::strong_ordering>);
static_assert(noexcept(Version{} == Version{}));
static_assert(noexcept(Version{} <=> Version{}));
static_assert(Version{} == Version{0, 0, 0});
static_assert(Version{0, 7, 99} < Version{0, 8, 0});
static_assert(Version{0, 8, 0} < Version{0, 8, 1});
static_assert(Version{0, 99, 99} < Version{1, 0, 0});
static_assert((Version{0, 8, 0} <=> Version{0, 8, 0}) == std::strong_ordering::equal);

void testMacrosAndConstexpr() {
    constexpr Version current = nuski::core::version();
    check(current.major == 1, "major matches 1");
    check(current.minor == 4, "minor matches 4");
    check(current.patch == 1, "patch matches 1");
    check(NUSKI_VERSION == 10401, "NUSKI_VERSION encodes 1.4.1");
    check(NUSKI_VERSION_AT_LEAST(1, 0, 0), "at least 1.0.0");
    check(NUSKI_VERSION_AT_LEAST(1, 1, 0), "at least 1.1.0");
    check(NUSKI_VERSION_AT_LEAST(1, 2, 0), "at least 1.2.0");
    check(NUSKI_VERSION_AT_LEAST(1, 3, 0), "at least 1.3.0");
    check(NUSKI_VERSION_AT_LEAST(1, 4, 0), "at least 1.4.0");
    check(NUSKI_VERSION_AT_LEAST(1, 4, 1), "at least 1.4.1");
    check(!NUSKI_VERSION_AT_LEAST(1, 4, 2), "not at least 1.4.2");
    check(!NUSKI_VERSION_AT_LEAST(1, 5, 0), "not at least 1.5.0");
    check(nuski::core::versionString() == "1.4.1", "constexpr versionString matches 1.4.1");
}

void testOrdering() {
    const Version v070{0, 7, 0};
    const Version v080{0, 8, 0};
    const Version v081{0, 8, 1};
    const Version v100{1, 0, 0};
    check(v080 == Version{0, 8, 0}, "equal versions match");
    check(v070 != v080, "distinct versions differ");
    check(v070 < v080, "minor ordering");
    check(v080 < v081, "patch ordering");
    check(v081 < v100, "major ordering");
    check(v100 > v081, "greater ordering");
    check(v080 <= Version{0, 8, 0}, "less-equal equality");
    check(v080 >= Version{0, 8, 0}, "greater-equal equality");
    check((v070 <=> v080) == std::strong_ordering::less, "spaceship less");
    check((v080 <=> v080) == std::strong_ordering::equal, "spaceship equal");
    check((v100 <=> v080) == std::strong_ordering::greater, "spaceship greater");
}

void testRuntimeParity() {
    const Version runtime = nuski::core::runtimeVersion();
    const std::string_view runtimeText = nuski::core::runtimeVersionString();
    check(runtime == nuski::core::version(), "runtimeVersion matches constexpr version");
    check(runtime.major == NUSKI_VERSION_MAJOR, "runtime major matches macro");
    check(runtime.minor == NUSKI_VERSION_MINOR, "runtime minor matches macro");
    check(runtime.patch == NUSKI_VERSION_PATCH, "runtime patch matches macro");
    check(runtimeText == nuski::core::versionString(), "runtimeVersionString matches constexpr");
    check(runtimeText == "1.4.1", "runtimeVersionString matches 1.4.1");
}

void testDeprecatedMacro() {
#if defined(NUSKI_NO_DEPRECATED_WARNINGS)
    const int suppressedExpr = NUSKI_DEPRECATED("use newer API") 42;
    check(suppressedExpr == 42, "NUSKI_DEPRECATED expands empty when warnings are suppressed");
    check(DeprecatedProbe::legacyValue() == 42, "calling deprecated API compiles cleanly when suppressed");
    check(nuski_version_test::legacyFreeValue() == 7, "calling deprecated free function compiles cleanly when suppressed");
#else
    const std::string_view expanded = NUSKI_TEST_STR(NUSKI_DEPRECATED("use newer API"));
    check(expanded == "[[deprecated(\"use newer API\")]]", "NUSKI_DEPRECATED expands to [[deprecated(msg)]]");
    static_assert(sizeof(DeprecatedProbe) >= 1, "deprecated declaration compiles cleanly");
#endif
}

} // namespace

int main() {
    try {
        testMacrosAndConstexpr();
        testOrdering();
        testRuntimeParity();
        testDeprecatedMacro();
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}
