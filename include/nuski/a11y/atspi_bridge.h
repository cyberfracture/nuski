// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/a11y/dbus_wire.h>
#include <nuski/a11y/uia_bridge.h>

namespace nuski::a11y {
// All methods, including destruction, belong to the owning event loop thread.
class AtspiBridge final : public ui::SemanticSnapshotObserver {
  public:
    AtspiBridge(EventLoop&, ui::SemanticActionDispatcher);
    ~AtspiBridge() override;
    bool start();
    // Takes ownership of both connected sockets. Each still needs SASL and Hello.
    bool start(int sessionFd, int accessibilityFd);
    void stop();
    bool active() const;
    // TableCell positions are zero-based. Text requests use Unicode code points
    // on the wire and UTF-8 byte offsets in snapshots and dispatched selections.
    void onSnapshot(const Snapshot&, const ui::SemanticDelta*) override;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace nuski::a11y
