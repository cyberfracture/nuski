#pragma once

#include <nuski/agent/audits.h>
#include <nuski/core/ipc.h>
#include <nuski/gfx/software_backend.h>

#include <iosfwd>

namespace nuski::agent {

// All methods run on the UI thread. The root, context and any supplied event
// loop must outlive the bridge. No listener or background thread is started.
class AgentBridge {
public:
    AgentBridge(ui::Widget& root, ui::UiContext& context, unsigned width, unsigned height,
                bool redactValues = true);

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
    std::int64_t layoutRevision() const { return revision_; }
    std::uint64_t frameDigest() const { return pixels_.frameDigest(); }

private:
    core::JsonValue execute(std::string_view method, const core::JsonValue::Object& params);
    core::JsonValue single(const core::JsonValue& request);
    std::string line(std::string_view input);
    void refresh(bool acted = false);

    ui::Widget& root_;
    ui::UiContext& context_;
    bool redact_;
    gfx::DrawList frame_;
    gfx::SoftwareBackend pixels_;
    core::LocalServer server_;
    std::int64_t revision_{};
    std::uint64_t lastLayout_{};
    std::string lastState_;
};

} // namespace nuski::agent
