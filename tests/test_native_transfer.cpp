// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#ifdef _WIN32
#define NOMINMAX
#endif
#include "../src/window/native_transfer.h"
#ifdef _WIN32
#include <windows.h>
#endif
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>

#ifdef __APPLE__
namespace nuski::window::detail {
void selectTestPasteboard(Window&, std::string_view, bool);
}
#endif

namespace {
using namespace nuski::window;

ClipboardMimeData sample() {
    auto data = detail::singleMime(detail::plainMime, "first\ncafé");
    data.entries.push_back(detail::singleMime(detail::htmlMime, "<b>日本</b>").entries.front());
    data.entries.push_back(detail::singleMime(detail::richMime, R"({"version":1})").entries.front());
    data.entries.push_back({"image/png", nuski::gfx::encodePng({1, 1, {55, 128, 90, 175}})});
#ifdef _WIN32
    auto files = detail::fileList({R"(C:\Sample #1.txt)", R"(C:\café.txt)"});
#else
    auto files = detail::fileList({"/tmp/Sample #1.txt", "/tmp/café.txt"});
#endif
    data.entries.push_back(files.entries.front());
    return data;
}

bool read(Window& window) {
    auto expected = sample();
    for (const auto& entry : expected.entries) {
        const std::string_view preference[]{"application/x-none", entry.mimeType, "text/plain"};
        const auto actual = window.clipboardData(preference);
        if (actual != ClipboardMimeData{{entry}}) {
            if (!actual.entries.empty() && entry.mimeType == detail::uriMime)
                std::cerr << "Returned " << detail::byteView(actual.entries.front()) << '\n';
            std::cerr << "Transfer failed for " << entry.mimeType << '\n';
            return false;
        }
    }
    window.setClipboardText("replacement");
    return window.clipboardText() == "replacement";
}

bool failed(const char* stage) {
    std::cerr << "Native transfer failed during " << stage << '\n';
    return false;
}

bool write(Window& window, nuski::EventLoop& loop) {
    if (!window.setClipboardData(sample())) return failed("multi-format publication");
    const auto token = window.clipboardChangeToken();
    if (!window.ownsClipboard(token)) return failed("initial ownership check");
    if (window.setClipboardData({})) return failed("empty payload rejection");
    if (!window.ownsClipboard(token)) return failed("retaining the previous offer");
    std::ofstream("ready") << "ready";
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!std::filesystem::exists("done")) {
        if (std::chrono::steady_clock::now() > deadline) return false;
        loop.runOnce(10);
    }
    return !window.ownsClipboard(token) && !window.clearClipboard(token);
}

#ifdef _WIN32
// One station owns one clipboard. Both test processes join the same fresh,
// noninteractive station before creating any windows. Never switch the user's desktop.
struct TestStation {
    HWINSTA original = GetProcessWindowStation();
    HDESK originalDesktop = GetThreadDesktop(GetCurrentThreadId());
    HWINSTA station{};
    HDESK desktop{};

    bool connect(const char* name, bool writer) {
        station = writer ? CreateWindowStationA(name, CWF_CREATE_ONLY, GENERIC_ALL, nullptr)
                         : OpenWindowStationA(name, FALSE, GENERIC_ALL);
        if (!station || !SetProcessWindowStation(station)) return false;
        USEROBJECTFLAGS flags{};
        if (!GetUserObjectInformationA(GetProcessWindowStation(), UOI_FLAGS, &flags, sizeof flags, nullptr))
            return false;
        if (flags.dwFlags & WSF_VISIBLE) return false;
        desktop = writer ? CreateDesktopA("Test", nullptr, nullptr, 0, GENERIC_ALL, nullptr)
                         : OpenDesktopA("Test", 0, FALSE, GENERIC_ALL);
        return desktop && SetThreadDesktop(desktop);
    }
    ~TestStation() {
        if (station) SetProcessWindowStation(original);
        if (desktop) {
            SetThreadDesktop(originalDesktop);
            CloseDesktop(desktop);
        }
        if (station) CloseWindowStation(station);
    }
};
#endif

bool isolated([[maybe_unused]] const char* name, [[maybe_unused]] bool writer) {
#if defined(_WIN32)
    char allowed[16]{};
    std::size_t length{};
    if (getenv_s(&length, allowed, sizeof allowed, "NUSKI_ISOLATED_CLIPBOARD")) return false;
    if (std::string_view(allowed) == "1") return true; // Disposable CI session only.
    if (std::string_view(allowed) != "private") return false;
    static TestStation test;
    return test.connect(name, writer);
#elif defined(__APPLE__)
    return true;
#else
    auto* allowed = std::getenv("NUSKI_ISOLATED_CLIPBOARD");
    return allowed && std::string_view(allowed) == "1";
#endif
}

bool useBoard(Window& window, const char* name, bool release) {
#ifdef __APPLE__
    if (!window.accessibilityHost() || window.accessibilityHost() == window.surfaceHandle().surface) return false;
    detail::selectTestPasteboard(window, name, release);
#else
    (void)window;
    (void)name;
    (void)release;
#endif
    return true;
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 3 || !std::string_view(argv[2]).starts_with("nuski-test-")) return 2;
    const bool writer = std::string_view(argv[1]) == "write";
    if (!isolated(argv[2], writer)) {
        std::cerr << "Could not isolate the test clipboard\n";
        return 2;
    }
    nuski::EventLoop loop;
    WindowConfig config;
    config.visible = false;
    auto win = Window::createNative(config, loop);
    if (!win || !win->transferCapabilities().multiFormatClipboard) {
        std::cerr << "No native window with multi-format transfer support\n";
        return 1;
    }
    if (!useBoard(*win, argv[2], false)) return 1;
    const bool ok = writer ? write(*win, loop) : read(*win);
    if (writer) useBoard(*win, argv[2], true);
    return ok ? 0 : 1;
}
