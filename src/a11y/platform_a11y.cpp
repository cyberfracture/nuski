// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/a11y/platform_a11y.h>
#ifdef __linux__
#include <nuski/a11y/atspi_bridge.h>
#elif defined(__APPLE__)
#include <nuski/a11y/ns_bridge.h>
#endif

namespace nuski::a11y {
PlatformA11y::PlatformA11y(EventLoop& loop, ui::SemanticActionDispatcher dispatch,
                           [[maybe_unused]] void* view) {
#ifdef __linux__
    auto bridge = std::make_unique<AtspiBridge>(loop, std::move(dispatch));
    bridge->start();
    bridge_ = std::move(bridge);
#elif defined(__APPLE__)
    bridge_ = std::make_unique<NsBridge>(loop, std::move(dispatch), view);
#else
    bridge_ = std::make_unique<UiaBridge>(loop, std::move(dispatch));
#endif
}
PlatformA11y::~PlatformA11y() {
    detachLifetime();
}
void PlatformA11y::onSnapshot(const Snapshot& s, const ui::SemanticDelta* delta) {
    bridge_->onSnapshot(s, delta);
}
#ifdef _WIN32
std::intptr_t PlatformA11y::getObject(void* hwnd, std::uintptr_t w, std::intptr_t l) {
    return static_cast<UiaBridge&>(*bridge_).getObject(hwnd, w, l);
}
#endif
} // namespace nuski::a11y
