// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "../src/window/platform_logic.h"
#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
#include "../src/window/xkb_helper.h"
#endif

#include <cstdlib>
#include <iostream>

namespace {
using namespace nuski::window;

void require(bool condition, const char* message) {
    if (condition) return;
    std::cerr << message << '\n';
    std::abort();
}

ClipboardMimeData sample() {
    return {{{"text/plain", {'a'}}, {"text/html", {'<', 'b', '>'}},
             {"application/x-test", {0, 255, 0}}}};
}

void roundTrip() {
    auto window = Window::createHeadless({});
    auto data = sample();
    const nuski::gfx::Image image{1, 1, {0, 1, 2, 3}};
    data.entries.push_back({"image/png", nuski::gfx::encodePng(image)});
    data.entries.push_back({"text/uri-list", {'x'}});
    require(window->setClipboardData(data), "rich write");
    auto token = window->clipboardChangeToken();
    require(window->ownsClipboard(token), "rich ownership");
    for (const auto& entry : data.entries) {
        const std::string_view types[]{"missing/type", entry.mimeType, "text/plain"};
        require(window->clipboardData(types) == ClipboardMimeData{{entry}}, "preferred format");
    }
    const std::string_view missing[]{"missing/type"};
    require(window->clipboardData(missing).entries.empty(), "no match");
    require(window->clipboardText() == "a", "plain compatibility");
    auto decoded = window->clipboardImage();
    require(decoded && decoded->pixels == image.pixels, "PNG compatibility");
    window->setClipboardText("new");
    require(!window->clearClipboard(token) && !window->clipboardImage(), "stale rich owner");
    window->setClipboardImage(image);
    const std::string_view png[]{"image/png"};
    require(!window->clipboardData(png).entries.empty(), "legacy PNG write");
    require(window->clearClipboard(window->clipboardChangeToken()), "clear rich");
    require(window->clipboardData(png).entries.empty(), "no residue");
}

void limits() {
    auto window = Window::createHeadless({});
    auto data = sample();
    data.entries[2].bytes.resize(ClipboardMimeData::kMaxBytes - 4);
    require(window->setClipboardData(data), "exact aggregate limit");
    const auto token = window->clipboardChangeToken();
    data.entries[0].bytes.push_back(1);
    require(!window->setClipboardData(std::move(data)), "aggregate overflow");
    require(!window->setClipboardData({}), "no formats");
    require(!window->setClipboardData({{{std::string("a/b\0c", 5), {}}}}), "embedded NUL");
    require(!window->setClipboardData({{{"text/plain", {}}, {"text/plain", {}}}}), "duplicate");
    require(window->ownsClipboard(token) && window->clipboardText() == "a", "atomic rejection");
    require(window->setClipboardData({{{"text/html", {}}}}), "empty representation");
}

void lifecycle() {
    nuski::HeadlessEventLoop loop;
    auto window = Window::createHeadless({}, loop);
    window->setClipboardText("unchanged");
    unsigned step = 0;
    window->setPlatformEventCallback([&](const PlatformEvent& event) {
        if (auto* enter = std::get_if<DragEnterEvent>(&event)) {
            require(++step == 1 && enter->mimeTypes.size() == 3, "enter");
            *enter->chosenMime = "application/x-test";
            *enter->chosenAction = DragAction::Move;
        } else if (auto* move = std::get_if<DragMoveEvent>(&event)) {
            require(++step == 2 && move->x == 5 && *move->chosenAction == DragAction::Move, "motion");
        } else if (auto* drop = std::get_if<DragDropEvent>(&event)) {
            require(++step == 3 && drop->y == 8 && *drop->chosenAction == DragAction::Move, "drop");
            require(drop->payload == ClipboardMimeData{{sample().entries.back()}}, "binary drop");
        }
    });
    require(window->startDrag(sample(), DragAction::Copy | DragAction::Move), "start");
    require(!window->startDrag(sample(), DragAction::Move), "nested start");
    window->injectEvent(PointerMoveEvent{5, 6});
    window->injectEvent(PointerButtonEvent{7, 8});
    loop.run();
    require(step == 3 && window->clipboardText() == "unchanged", "synchronous and isolated");
}

void cancellation() {
    auto window = Window::createHeadless({});
    int leaves = 0;
    window->setPlatformEventCallback([&](const PlatformEvent& event) {
        if (auto* enter = std::get_if<DragEnterEvent>(&event)) *enter->chosenAction = DragAction::Link;
        if (std::holds_alternative<DragLeaveEvent>(event)) ++leaves;
        require(!std::holds_alternative<DragDropEvent>(event), "rejected drag");
    });
    require(!window->startDrag(sample(), DragAction::None), "empty action mask");
    require(!window->startDrag({}, DragAction::Move), "empty drag");
    require(window->startDrag(sample(), DragAction::Copy), "unsupported choice");
    window->injectEvent(PointerButtonEvent{});
    require(window->startDrag(sample(), DragAction::Link), "after rejection");
    window->injectEvent(FocusEvent{false});
    require(window->startDrag(sample(), DragAction::Link), "after blur");
    window->hide();
    require(leaves == 3, "one leave per cancellation");
    window->close();
    require(!window->startDrag(sample(), DragAction::Copy), "closed");
}

void rejectionAndRecovery() {
    auto window = Window::createHeadless({});
    int leaves = 0;
    window->setPlatformEventCallback([&](const PlatformEvent& event) {
        if (auto* enter = std::get_if<DragEnterEvent>(&event)) *enter->chosenMime = "invalid/type";
        if (std::holds_alternative<DragMoveEvent>(event)) throw 1;
        if (std::holds_alternative<DragLeaveEvent>(event)) ++leaves;
        require(!std::holds_alternative<DragDropEvent>(event), "rejection suppresses drop");
    });
    window->startDrag(sample(), DragAction::Copy);
    window->injectEvent(PointerButtonEvent{});
    window->startDrag(sample(), DragAction::Copy);
    window->injectPlatformEvent(DragLeaveEvent{});
    require(window->startDrag(sample(), DragAction::Copy), "restart after injected leave");
    window->injectEvent(PointerMoveEvent{});
    window->injectEvent(PointerButtonEvent{});
    require(leaves == 3, "cancellation feedback");
}

void filesAndReentrancy() {
    auto window = Window::createHeadless({});
    int files = 0;
    window->setPlatformEventCallback([&](const PlatformEvent& event) {
        if (auto* drop = std::get_if<FileDropEvent>(&event)) files += int(drop->paths.size());
    });
    auto data = detail::singleMime("text/uri-list", "file:///tmp/test%20file\r\n");
    window->startDrag(data, DragAction::Copy);
    window->injectEvent(PointerButtonEvent{});
    require(files == 1, "legacy file event");
    window->setPlatformEventCallback([&](const PlatformEvent& event) {
        if (std::holds_alternative<DragDropEvent>(event)) window.reset();
    });
    window->startDrag(data, DragAction::Copy);
    window->injectEvent(PointerButtonEvent{});
    require(!window, "destroy during feedback");
}

void x11Handle() {
    struct Parent : detail::WindowBase {
        Parent() : WindowBase({}) {
            handle_.kind = SurfaceKind::Xcb;
            handle_.windowId = 0xfedcba98;
        }
    } parent;
    std::string result;
    parent.exportPortalParentHandle([&](auto handle) { result = handle; });
    require(result == "x11:fedcba98", "full unsigned X11 id");
    parent.close();
    parent.exportPortalParentHandle([&](auto handle) { result = handle; });
    require(result.empty(), "closed parent");
}

void protocols() {
    detail::XdndStateMachine state({1, 2, {3}});
    state.onEnter({4, 5u << 24, 9});
    state.choose(9, 8);
    auto position = state.onPosition({4, 0, 0, 123, 8});
    require(position && position->action == 8, "XDND move");
    auto drop = state.onDrop({4, 0, 123});
    require(drop && drop->targetAtom == 9, "XDND MIME");
    state.choose(1, 2);
    auto fin = state.onSelectionComplete(true);
    require(fin && fin->action == 8 && !state.active(), "frozen action");
    state.onEnter({4, 5u << 24, 1});
    state.choose(1, 0);
    auto rejected = state.onDrop({4, 0, 124});
    require(rejected && rejected->immediateFinished, "rejected drop");
    detail::OutgoingIncrManager transfers;
    transfers.begin(1, 2, 3, "clip", 4, 10, 7);
    transfers.begin(1, 4, 3, "drag", 4, 10, 8);
    require(transfers.cancelSelection(7).empty(), "preserve other subscription");
    require(transfers.activeCount() == 1 && transfers.wipedBytes() == 4, "wipe only clipboard");
    require(transfers.cancelSelection(8).size() == 1, "last subscription");
    require(detail::waylandActions(DragAction::Link | DragAction::Move) == DragAction::Move, "ASK");
    require(detail::waylandParent("abc") == "wayland:abc" && detail::waylandParent(nullptr).empty(),
            "Wayland handle");
    auto window = Window::createHeadless({});
    bool called = false;
    window->exportPortalParentHandle([&](std::string parent) { called = parent.empty(); });
    require(called, "headless portal");
}

void xdndOffer() {
    std::vector<std::uint32_t> atoms(80, 1);
    for (std::uint32_t i = 2; i < 80; ++i) atoms.push_back(i);
    detail::XdndOffer offer;
    offer.readTypes(atoms, [](std::uint32_t id) -> std::string {
        if (id == 1) return "invalid";
        if (id == 2 || id == 3) return std::string(detail::utf8Mime);
        if (id == 4) return std::string(detail::uriMime);
        return "application/x-" + std::to_string(id);
    });
    require(offer.formats.size() == ClipboardMimeData::kMaxFormats, "truncate after valid names");
    require(offer.formats.contains(2) && !offer.formats.contains(3), "deduplicate UTF-8 aliases");
    require(offer.formats.contains(66) && !offer.formats.contains(67), "keep first unique formats");
    detail::DragChoice choice;
    offer.updateActions(DragAction::None, choice, 4);
    require(offer.allowed == DragAction::None, "no assumed copy on enter");
    offer.updateActions(DragAction::Copy, choice, 4);
    require(choice.action == DragAction::Copy && choice.mime == detail::uriMime, "late URI copy");
    offer.updateActions(DragAction::Move, choice, 4);
    require(offer.allowed == DragAction::Move && choice.action == DragAction::None, "replace proposal");
    offer.updateActions(DragAction::None, choice, 4);
    require(offer.allowed == DragAction::None, "unknown proposal clears action");
    offer.listedActions = DragAction::Link;
    offer.updateActions(DragAction::Copy, choice, 4);
    require(offer.allowed == DragAction::Link, "position cannot extend explicit actions");
    offer.listedActions = DragAction::None;
    offer.updateActions(DragAction::Move, choice, 4);
    require(offer.allowed == DragAction::None, "explicit empty action list");
}

void xdndTimestamps() {
    require(detail::isTimestampBefore(99, 100), "stale drag selection");
    require(!detail::isTimestampBefore(0, 100), "CurrentTime drag selection");
    require(!detail::isTimestampBefore(1, 0xfffffffeu), "wrapped drag selection");
    detail::XdndStateMachine state({1, 2, {3}});
    state.onEnter({4, 5u << 24, 1});
    require(state.needsDropTimestamp({4, 0, 0}), "missing timestamp needs fallback");
    auto fin = state.abortActiveSession(4);
    require(fin && fin->sourceWindow == 4 && !fin->accepted && !fin->action, "timestamp failure reply");
    require(!state.active() && !state.abortActiveSession(4), "one failure reply");
}

void receiveCleanup() {
    detail::IncrBuffer buffer(32);
    buffer.begin();
    buffer.append("first sensitive chunk");
    buffer.begin();
    require(!buffer.size() && buffer.active(), "restart abandons previous transfer");
    buffer.append("partial");
    buffer.reset();
    require(!buffer.size() && !buffer.active(), "abort clears transfer");
    buffer.begin();
    buffer.append("partial");
    buffer.append(std::string(32, 'x'));
    require(!buffer.size() && buffer.overflowed(), "overflow discards accumulated bytes");
    buffer.begin();
    buffer.append("new");
    require(buffer.take() == "new", "restart after overflow");
    buffer.begin();
    buffer.append("unfinished at teardown");
    std::optional<std::string> bytes = "private";
    {
        detail::ReceivedBytesWipe wipe{bytes};
    }
    require(bytes->empty(), "wipe property on early return");
    auto data = sample();
    {
        detail::PayloadWipe wipe{data};
    }
    require(data.entries.empty(), "release drop payload");
    std::string latin(1, char(0xe9));
    {
        detail::ClipboardWipe wipe{latin};
        require(detail::latin1ToUtf8(latin) == "\xc3\xa9", "Latin-1 conversion");
    }
    require(latin[0] == 0, "wipe conversion input");
}

void waylandOffers() {
    std::map<int, detail::WaylandOffer> offers;
    offers.try_emplace(1);
    require(!detail::updateWaylandActions(offers, 2, 2, DragAction::Copy) && offers.size() == 1,
            "ignore discarded offer");
    require(!detail::updateWaylandActions(offers, 1, 0, DragAction::Copy), "actions before enter");
    require(detail::updateWaylandActions(offers, 1, 1, DragAction::Move | DragAction::Link),
            "renegotiate active offer");
    require(offers.at(1).allowed == DragAction::Move, "late actions replace default copy");
    const std::string_view preferred[]{"text/html", "text/plain"};
    unsigned attempts = 0;
    auto data = detail::receivePreferred(preferred, {"text/plain", "text/html"},
        [&](std::string_view mime) -> std::optional<std::string> {
            ++attempts;
            if (mime == "text/html") return {};
            return "fallback";
        });
    require(attempts == 2 && data == detail::singleMime("text/plain", "fallback"), "retry failed MIME");
}

#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
void waylandRead() {
    using namespace std::chrono;
    int fds[2];
    require(detail::createNonBlockingReadPipe(fds), "selection pipe");
    require((fcntl(fds[0], F_GETFL) & O_NONBLOCK) != 0, "nonblocking read end");
    require(write(fds[1], "part", 4) == 4, "partial write");
    require(!detail::readSelection(fds[0], steady_clock::now() + milliseconds(20)), "partial timeout");
    require(write(fds[1], "ok", 2) == 2, "complete write");
    close(fds[1]);
    require(detail::readSelection(fds[0], steady_clock::now() + seconds(1)) == "ok", "clean retry");
    close(fds[0]);
    require(!detail::readSelection(fds[0], steady_clock::now() + milliseconds(20)), "read abort");
}

void waylandWait() {
    struct Display {
        int pumps{};
        bool writable{};
        bool pumpEvents() { return ++pumps < 4; }
    } display;
    auto queued = [&] { return display.pumps == 0; };
    auto timeout = [](auto, short) { return 0; };
    require(detail::waitWayland(display, queued, timeout), "pump queued handle before poll");
    display.writable = true;
    int polls = 0;
    auto interrupted = [&](auto, short events) {
        require(events == (POLLIN | POLLOUT), "wait for pending flush");
        errno = EINTR;
        return ++polls == 1 ? -1 : 1;
    };
    display.pumps = 0;
    require(detail::waitWayland(display, [&] { return display.pumps < 3; }, interrupted),
            "retry interrupted poll and flush");
    require(polls == 2, "stop polling immediately after handle");
    auto pending = [] { return true; };
    require(!detail::waitWayland(display, pending, timeout), "display error");
    display.pumps = 0;
    require(!detail::waitWayland(display, pending, timeout), "handle timeout");
}
#endif

void cursorsAndCompose() {
    constexpr unsigned shapes[]{14, 12, 13, 6, 8, 28, 29};
    constexpr unsigned glyphs[]{88, 90, 52, 150, 34, 136, 134};
    for (std::size_t i = 0; i < std::size(shapes); ++i) {
        const auto index = std::size_t(CursorShape::NoDrop) + i;
        require(detail::waylandShapes[index] == shapes[i], "cursor shape");
        require(detail::xcbGlyphs[index] == glyphs[i], "cursor glyph");
    }
#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
    detail::XkbHelper keys;
    if (!keys.keymapFromNames("evdev", "pc105", "us", "intl", "")) return;
    require(keys.key(40, true).text.empty(), "dead acute");
    require(keys.key(18, true).text == "\xc3\xa9", "compose e acute");
    keys.key(40, true);
    keys.resetCompose();
    require(keys.key(18, true).text == "e", "reset compose");
    keys.key(40, true);
    keys.mods = ModCtrl;
    keys.key(30, true);
    keys.mods = 0;
    require(keys.key(18, true).text == "e", "shortcut cancels compose");
#endif
}
} // namespace

int main() {
    roundTrip();
    limits();
    lifecycle();
    cancellation();
    rejectionAndRecovery();
    filesAndReentrancy();
    x11Handle();
    protocols();
    xdndOffer();
    xdndTimestamps();
    receiveCleanup();
    waylandOffers();
#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
    waylandRead();
    waylandWait();
#endif
    cursorsAndCompose();
}
