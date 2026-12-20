// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/a11y/uia_bridge.h>

namespace nuski::a11y {
// Own on the loop thread. Pass the host NSView on macOS. On Windows forward
// WM_GETOBJECT through getObject. Linux starts the session status monitor.
class PlatformA11y final : public ui::SemanticSnapshotObserver {
  public:
    PlatformA11y(EventLoop&, ui::SemanticActionDispatcher, void* nativeView = nullptr);
    ~PlatformA11y() override;
    void onSnapshot(const Snapshot&, const ui::SemanticDelta*) override;
#ifdef _WIN32
    std::intptr_t getObject(void* window, std::uintptr_t wParam, std::intptr_t lParam);
#endif
  private:
    std::unique_ptr<ui::SemanticSnapshotObserver> bridge_;
};
} // namespace nuski::a11y
