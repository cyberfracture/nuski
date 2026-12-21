// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "../src/window/platform_logic.h"
#include <nuski/window/window.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace nuski;
using namespace nuski::window;

namespace {
void require(bool value, const char* reason) {
    if (value) return;
    std::fprintf(stderr, "FAIL: %s\n", reason);
    std::exit(1);
}

void windowIcons() {
    auto window = Window::createHeadless({});
    const gfx::Image icons[]{
        {16, 16, std::vector<std::uint8_t>(16 * 16 * 4, 255)},
        {32, 32, std::vector<std::uint8_t>(32 * 32 * 4, 127)}
    };
    for (const auto& icon : icons) require(window::detail::validIcon(icon), "valid RGBA icon");
    window->setIcon(icons);
    window->setIcon({});
    const gfx::Image invalid[]{
        {0, 16, {}}, {16, 0, {}}, {1, 1, {1, 2, 3}}, {1, 1, {1, 2, 3, 4, 5}},
        {1025, 1, std::vector<std::uint8_t>(1025 * 4)},
        {1, 1025, std::vector<std::uint8_t>(1025 * 4)},
        {UINT32_MAX, UINT32_MAX, {}}
    };
    for (const auto& icon : invalid) require(!window::detail::validIcon(icon), "reject invalid icon");
    const gfx::Image mixed[]{invalid[0], icons[0], invalid[2], icons[1]};
    window->setIcon(mixed);
    window->setIcon(invalid);
    require(!window->isClosed(), "icon updates preserve the window");
}

void textClipboardOwnership() {
    auto window = Window::createHeadless({});
    require(!window->ownsClipboard(0) && !window->clearClipboard(0), "zero never owns");
    window->setClipboardText("123456");
    const auto token = window->clipboardChangeToken();
    require(token != 0 && window->ownsClipboard(token), "text owned after copy");
    require(!window->clearClipboard(0) && window->clipboardText() == "123456", "reject zero");
    require(window->clearClipboard(token), "owner can clear");
    require(window->clipboardText().empty(), "empty after clear");
    require(!window->ownsClipboard(token) && !window->clearClipboard(token), "cannot clear twice");
    const auto cleared = window->clipboardChangeToken();
    require(cleared != token && !window->ownsClipboard(cleared), "clear advances without ownership");
}

void repeatedClipboardWrites() {
    auto window = Window::createHeadless({});
    window->setClipboardText("identical");
    const auto first = window->clipboardChangeToken();
    window->setClipboardText("identical");
    const auto second = window->clipboardChangeToken();
    require(second != first && window->ownsClipboard(second), "identical copy renews ownership");
    require(!window->ownsClipboard(first) && !window->clearClipboard(first), "reject stale token");
    require(window->clipboardText() == "identical", "stale clear preserves new copy");
    require(window->clearClipboard(second), "new token still works");
}

void wipeHelpers() {
    std::array<std::uint8_t, 8> raw{1, 2, 3, 4, 5, 6, 7, 8};
    window::detail::wipeBytes(raw.data(), raw.size());
    for (std::uint8_t byte : raw) require(byte == 0u, "wipeBytes zeroes buffer");
    std::string secret = "sensitive-token";
    window::detail::wipeString(secret);
    require(secret.empty(), "wipeString clears string");
}

void outgoingIncrWipeOnCompletion() {
    window::detail::OutgoingIncrManager mgr(64);
    require(mgr.begin(1u, 10u, 20u, "secret-1234", 6u, 100), "begin completion transfer");
    require(mgr.wipedBytes() == 0u, "no wipe before completion");
    const auto first = mgr.nextChunk(1u, 10u, 105);
    require(first.has_value(), "first chunk present");
    require(first->data == "secret", "first chunk data");
    require(!first->finished, "first chunk not finished");
    require(mgr.wipedBytes() == 0u, "still active after first chunk");
    const auto second = mgr.nextChunk(1u, 10u, 110);
    require(second.has_value(), "second chunk present");
    require(second->data == "-1234", "second chunk data");
    require(!second->finished, "second chunk not finished");
    const auto done = mgr.nextChunk(1u, 10u, 115);
    require(done.has_value(), "terminal chunk present");
    require(done->data.empty(), "terminal chunk empty");
    require(done->finished, "terminal chunk finished");
    require(done->unsubscribeRequestor, "terminal chunk unsubscribes requestor");
    require(mgr.activeCount() == 0u, "no active transfer after completion");
    require(mgr.wipedBytes() == 11u, "completion wipes payload");
    require(!mgr.nextChunk(1u, 10u, 120).has_value(), "no extra chunk after completion");
}

void outgoingIncrWipeOnCancelAndOverwrite() {
    window::detail::OutgoingIncrManager mgr(64);
    require(mgr.begin(2u, 11u, 20u, "first-secret", 4u, 100), "begin initial transfer");
    require(mgr.begin(2u, 11u, 20u, "second-secret!", 4u, 101), "overwrite existing transfer");
    require(mgr.wipedBytes() == 12u, "overwrite wipes replaced payload");
    require(mgr.cancel(2u, 11u), "cancel unsubscribes last transfer");
    require(mgr.activeCount() == 0u, "no active transfer after cancel");
    require(mgr.wipedBytes() == 26u, "cancel wipes payload");
    require(!mgr.nextChunk(2u, 11u, 105).has_value(), "no chunk after cancel");
}

void outgoingIncrWipeOnExpireAndClear() {
    window::detail::OutgoingIncrManager mgr(64);
    require(mgr.begin(3u, 12u, 20u, "expiring-1", 4u, 100), "begin stale transfer");
    require(mgr.begin(4u, 13u, 20u, "fresh-data", 4u, 4500), "begin fresh transfer");
    const auto expired = mgr.expire(100 + window::detail::OutgoingIncrManager::kExpiryMs);
    require(expired.size() == 1u, "one requestor expired");
    require(expired[0] == 3u, "stale requestor returned");
    require(mgr.activeCount() == 1u, "fresh transfer preserved");
    require(mgr.wipedBytes() == 10u, "expire wipes stale payload");
    mgr.clear();
    require(mgr.activeCount() == 0u, "clear empties active transfers");
    require(mgr.wipedBytes() == 20u, "clear wipes remaining payload");
}

void outgoingIncrCancelAllAndDestructor() {
    window::detail::OutgoingIncrManager mgr(64);
    require(mgr.begin(5u, 14u, 20u, "alpha", 4u, 100), "begin first cancelAll transfer");
    require(mgr.begin(5u, 15u, 20u, "beta", 4u, 100), "begin second cancelAll transfer");
    require(mgr.begin(6u, 16u, 20u, "gamma", 4u, 100), "begin third cancelAll transfer");
    const auto reqs = mgr.cancelAll();
    require(reqs.size() == 2u, "cancelAll deduplicates requestors");
    require(mgr.activeCount() == 0u, "cancelAll clears transfers");
    require(mgr.wipedBytes() == 14u, "cancelAll wipes all payloads");
    {
        window::detail::OutgoingIncrManager scoped(64);
        require(scoped.begin(7u, 17u, 20u, "scoped-secret", 4u, 100), "begin scoped transfer");
    }
}
} // namespace

int main() {
    windowIcons();
    textClipboardOwnership();
    repeatedClipboardWrites();
    wipeHelpers();
    outgoingIncrWipeOnCompletion();
    outgoingIncrWipeOnCancelAndOverwrite();
    outgoingIncrWipeOnExpireAndClear();
    outgoingIncrCancelAllAndDestructor();
}
