#pragma once

#include <nuski/agent/audits.h>
#include <nuski/core/ipc.h>
#include <nuski/gfx/software_backend.h>
#include <nuski/ui/a11y_observer.h>

#include <cstdint>
#include <iosfwd>
#include <memory>

namespace nuski::agent {

struct FrameStats {
    double layoutUs{};
    double paintUs{};
    double presentUs{};
    std::uint32_t primCount{};
    std::uint64_t retainedHits{};
    std::uint32_t dirtyTiles{};
};

// All methods run on the UI thread. The root, context and any supplied event
// loop must outlive the bridge. No listener or background thread is started.
class AgentBridge {
public:
    AgentBridge(ui::Widget& root, ui::UiContext& context, unsigned width, unsigned height,
                bool redactValues = true);
    ~AgentBridge();

    // JSON-RPC 2.0, one message per line. Notifications return null (no wire response).
    // Target by params.id or semanticId. x/y override the visible center.
    // Actions accept expectRevision from any prior result.layoutRevision.
    core::JsonValue handleRequest(const core::JsonValue& request);
    void serveStdio(std::istream& input, std::ostream& output);
    bool startSocket(const std::filesystem::path& endpoint, std::string* error = nullptr);
    bool listening() const { return server_.isListening(); }
    // Accept and serve one persistent NDJSON connection through EOF.
    bool serveConnection(int timeoutMs = -1);
    void stopSocket() { server_.close(); }

    bool settle();
    bool screenshot(const std::filesystem::path& path);
    AuditReport audit();
    AuditReport auditPassive() const;
    FrameStats frameStats() const noexcept { return frameStats_; }
    std::int64_t layoutRevision() const { return revision_; }
    std::uint64_t frameDigest() const { return pixels_.frameDigest(); }

private:
    core::JsonValue execute(std::string_view method, const core::JsonValue::Object& params);
    core::JsonValue::Object executeAction(std::string_view method, const core::JsonValue::Object& params);
    core::JsonValue::Object executeCommand(std::string_view method, const core::JsonValue::Object& params);
    core::JsonValue::Object cmdTreeQuery(const core::JsonValue::Object& params);
    core::JsonValue::Object cmdFrameSettle(const core::JsonValue::Object& params);
    core::JsonValue::Object cmdFrameScreenshot(const core::JsonValue::Object& params);
    core::JsonValue::Object cmdAuditRun(const core::JsonValue::Object& params);
    core::JsonValue::Object cmdAuditPassive(const core::JsonValue::Object& params);
    core::JsonValue::Object cmdViewConfigure(const core::JsonValue::Object& params);
    core::JsonValue::Object cmdClockAdvance(const core::JsonValue::Object& params);
    core::JsonValue::Object cmdWaitFor(const core::JsonValue::Object& params);
    core::JsonValue::Object cmdPerfCounters(const core::JsonValue::Object& params);
    core::JsonValue::Object cmdA11yPollUpdates(const core::JsonValue::Object& params);
    core::JsonValue single(const core::JsonValue& request);
    std::string line(std::string_view input);
    bool configureViewport(unsigned width, unsigned height, float scale);
    void refresh(bool acted = false);
    void presentFrame();

    ui::Widget& root_;
    ui::UiContext& context_;
    bool redact_;
    unsigned width_{}, height_{};
    float scale_{1.0f};
    gfx::DrawList frame_;
    gfx::SoftwareBackend pixels_;
    core::LocalServer server_;
    std::int64_t revision_{};
    std::uint64_t lastLayout_{};
    std::uint64_t lastState_{};
    bool hasState_{};
    FrameStats frameStats_{};
    std::unique_ptr<ui::BufferedA11yObserver> a11yObserver_;
};

} // namespace nuski::agent
