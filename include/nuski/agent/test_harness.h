// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/agent/agent_bridge.h>
#include <nuski/core/event_loop.h>
#include <nuski/core/theme.h>
#include <nuski/ui/ui_context.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace nuski::agent {

class AgentHarness {
public:
    AgentHarness(std::unique_ptr<ui::Widget> root, gfx::FontFace font,
                 unsigned width = 800, unsigned height = 600, bool redactValues = true,
                 Theme theme = Theme::Daylight)
        : loop_(),
          context_(std::move(font), themeTokens(theme), &loop_),
          root_(requireRoot(std::move(root))),
          bridge_(*root_, context_, width, height, redactValues) {}

    AgentHarness(std::unique_ptr<ui::Widget> root, const std::filesystem::path& fontPath,
                 unsigned width = 800, unsigned height = 600, bool redactValues = true,
                 Theme theme = Theme::Daylight)
        : AgentHarness(std::move(root), loadFont(fontPath), width, height, redactValues, theme) {}

    AgentHarness(const AgentHarness&) = delete;
    AgentHarness& operator=(const AgentHarness&) = delete;

    bool settle() { return bridge_.settle(); }
    AuditReport audit(const AuditOptions& options = {}) { return bridge_.audit(options); }
    AuditReport auditPassive(const AuditOptions& options = {}) const {
        return bridge_.auditPassive(options);
    }

    core::JsonValue call(std::string_view method, core::JsonValue::Object params = {}) {
        core::JsonValue::Object request{{"jsonrpc", "2.0"},
                                        {"id", nextRequestId_++},
                                        {"method", std::string(method)},
                                        {"params", std::move(params)}};
        return bridge_.handleRequest(core::JsonValue(std::move(request)));
    }

    core::JsonValue snapshot(core::JsonValue::Object params = {}) {
        return result(call("tree.snapshot", std::move(params)));
    }

    core::JsonValue diff(std::int64_t sinceRevision) {
        return result(call("tree.diff", {{"sinceRevision", sinceRevision}}));
    }

    core::JsonValue act(core::JsonValue::Object target, std::string_view action,
                        core::JsonValue::Object extra = {}) {
        extra["target"] = std::move(target);
        extra["action"] = std::string(action);
        return result(call("agent.act", std::move(extra)));
    }

    core::JsonValue advanceClock(std::int64_t ms) {
        return result(call("clock.advance", {{"ms", ms}}));
    }

    ui::Widget& root() noexcept { return *root_; }
    const ui::Widget& root() const noexcept { return *root_; }
    ui::UiContext& context() noexcept { return context_; }
    const ui::UiContext& context() const noexcept { return context_; }
    HeadlessEventLoop& loop() noexcept { return loop_; }
    const HeadlessEventLoop& loop() const noexcept { return loop_; }
    AgentBridge& bridge() noexcept { return bridge_; }
    const AgentBridge& bridge() const noexcept { return bridge_; }

private:
    static std::unique_ptr<ui::Widget> requireRoot(std::unique_ptr<ui::Widget> root) {
        if (!root) throw std::invalid_argument("AgentHarness requires a root widget");
        return root;
    }

    static gfx::FontFace loadFont(const std::filesystem::path& path) {
        auto font = gfx::FontFace::loadFile(path);
        if (!font) throw std::runtime_error("Unable to load font: " + path.string());
        return std::move(*font);
    }

    static core::JsonValue result(core::JsonValue response) {
        auto* object = response.getIf<core::JsonValue::Object>();
        if (!object) throw std::runtime_error("Agent bridge returned a non-object response");
        if (auto error = object->find("error"); error != object->end())
            throw std::runtime_error("Agent bridge error: " + error->second.serialize());
        auto value = object->find("result");
        if (value == object->end()) throw std::runtime_error("Agent bridge response lacks result");
        return std::move(value->second);
    }

    HeadlessEventLoop loop_;
    ui::UiContext context_;
    std::unique_ptr<ui::Widget> root_;
    AgentBridge bridge_;
    std::int64_t nextRequestId_{1};
};

} // namespace nuski::agent
