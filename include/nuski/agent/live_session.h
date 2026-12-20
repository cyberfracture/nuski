// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/core/weak_ref.h>

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace nuski {
class EventLoop;
namespace ui {
class Widget;
class UiContext;
}
namespace window {
class Window;
}
} // namespace nuski

namespace nuski::agent {

struct LiveSessionOptions {
    std::filesystem::path socketPath;
    // Keep this directory private from concurrent untrusted writers.
    std::optional<std::filesystem::path> artifactRoot;
    bool redactValues{true};
    std::size_t maxReadOnlyPeers{3};
    int partialLineTimeoutMs{2000};
    int requestTimeoutMs{10000};
};

std::filesystem::path defaultAgentSocketPath(std::string_view appName);

// Construct, start, stop and destroy on the loop thread. The loop, root,
// context and optional window must outlive the session.
class LiveAgentSession : public WeakAnchor {
public:
    LiveAgentSession(EventLoop&, ui::Widget&, ui::UiContext&, window::Window* = nullptr,
                     LiveSessionOptions = {});
    ~LiveAgentSession();

    bool start(std::string* error = nullptr);
    void stop();
    bool running() const noexcept;
    const std::filesystem::path& socketPath() const noexcept;
    std::size_t activePeerCount() const noexcept;

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

} // namespace nuski::agent
