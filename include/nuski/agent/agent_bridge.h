// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/agent/audits.h>
#include <nuski/core/ipc.h>
#include <nuski/gfx/software_backend.h>
#include <nuski/ui/a11y_observer.h>

#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace nuski::agent {

class CheckpointStore;

struct RefEntry {
    std::string ref;
    ui::NodeId nodeId{ui::kInvalidNodeId};
    ui::NodeId ownerNodeId{ui::kInvalidNodeId};
    std::string semanticId;
    std::string rowKey;
    std::string name;
    ui::SemanticRole role{ui::SemanticRole::Panel};
    std::uint64_t fingerprint{};
    gfx::RectF bounds{};
    gfx::RectF clippedBounds{};
    bool actionable{false};
    bool sensitive{false};
    bool password{false};
};

namespace detail::bridge {
struct Failure {
    int code;
    const char* message;
};
struct DetailedFailure {
    int code;
    const char* message;
    core::JsonValue::Object details;
};
inline constexpr Failure invalid{-32602, "Invalid params"};

using Json = core::JsonValue;
using Object = Json::Object;
using Array = Json::Array;
using Integer = std::int64_t;
using View = std::string_view;

// Shared protocol parsing and privacy rules from agent_bridge.cpp.
const Json& field(const Object&, const char*);
View stringParam(const Object&, const char*, View = {});
Integer intParam(const Object&, const char*, Integer, Integer, Integer);
bool boolParam(const Object&, const char*, bool = false);
float number(const Json&);
float coordinate(const Object&, const char*, float);
View roleName(ui::SemanticRole);
Object bounds(gfx::RectF);
Object states(ui::SemanticStates, bool);
void redactString(std::string&, bool, const std::vector<std::string>&);
std::string describeNodeName(View, View, bool, bool, const std::vector<std::string>&);
std::string describeNodeValue(View, bool, const std::vector<std::string>&);
window::InputEvent keyboard(View, const Object&);
window::MouseButton parseButton(const Object&);
std::uint8_t parseMods(const Object&);
} // namespace detail::bridge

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

    // Blocks absolute paths, NUL bytes, traversal and symlink escapes. The caller
    // must keep the directory private from concurrent untrusted writers.
    // Unset by default for in-process tests.
    void setArtifactRoot(std::filesystem::path root);
    bool hasArtifactRoot() const noexcept { return artifactRoot_.has_value(); }
    bool hasCoherentPixels() const noexcept {
        return drawRevision_ != 0 && pixelRevision_ == drawRevision_;
    }
    std::uint64_t drawRevision() const noexcept { return drawRevision_; }
    std::uint64_t pixelRevision() const noexcept { return pixelRevision_; }
    std::uint64_t snapshotRevision() const noexcept {
        return committedSnapshot_ ? committedSnapshot_->revision : 0;
    }

    // Refs identify the last published snapshot, even across intervening renders.
    std::vector<RefEntry> currentRefs() const;
    std::optional<RefEntry> findRef(std::string_view ref) const;
    const gfx::DrawList& committedFrame() const noexcept { return frame_; }
    const gfx::SoftwareBackend& pixels() const noexcept { return pixels_; }
    unsigned viewportWidth() const noexcept { return width_; }
    unsigned viewportHeight() const noexcept { return height_; }
    float viewportScale() const noexcept { return scale_; }
    bool redactsValues() const noexcept { return redact_; }
    std::shared_ptr<const ui::SemanticSnapshot> committedSnapshot() const noexcept {
        return committedSnapshot_;
    }

    bool settle();
    bool screenshot(const std::filesystem::path& path);
    AuditReport audit();
    AuditReport audit(const AuditOptions& options);
    AuditReport auditPassive() const;
    AuditReport auditPassive(const AuditOptions& options) const;
    FrameStats frameStats() const noexcept { return frameStats_; }
    std::int64_t layoutRevision() const { return revision_; }
    std::uint64_t frameDigest() const { return pixels_.frameDigest(); }

private:
    core::JsonValue execute(std::string_view method, const core::JsonValue::Object& params);
    core::JsonValue::Object executeAction(std::string_view method, const core::JsonValue::Object& params);
    core::JsonValue::Object executeCommand(std::string_view method, const core::JsonValue::Object& params);
    core::JsonValue::Object cmdSessionHello(const core::JsonValue::Object& params);
    core::JsonValue::Object cmdTreeSnapshot(const core::JsonValue::Object& params);
    core::JsonValue::Object cmdTreeDiff(const core::JsonValue::Object& params);
    core::JsonValue::Object cmdNodeInspect(const core::JsonValue::Object& params);
    core::JsonValue::Object cmdAgentAct(const core::JsonValue::Object& params);
    core::JsonValue::Object projectSnapshot(const core::JsonValue::Object& params);
    core::JsonValue::Object projectDiff(const core::JsonValue::Object& params);
    core::JsonValue::Object cmdTreeQuery(const core::JsonValue::Object& params);
    core::JsonValue::Object cmdFrameSettle(const core::JsonValue::Object& params);
    core::JsonValue::Object cmdFrameScreenshot(const core::JsonValue::Object& params);
    core::JsonValue::Object cmdFrameCapture(const core::JsonValue::Object& params);
    core::JsonValue::Object cmdFrameCheckpoint(const core::JsonValue::Object& params);
    core::JsonValue::Object cmdFrameDiff(const core::JsonValue::Object& params);
    core::JsonValue::Object cmdFrameDrawDiff(const core::JsonValue::Object& params);
    core::JsonValue::Object cmdAuditSweep(const core::JsonValue::Object& params);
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
    std::optional<std::filesystem::path> resolveArtifactPath(const std::filesystem::path& path) const;
    bool writeScreenshot(const std::filesystem::path& resolvedPath);
    std::vector<std::string> collectSecrets() const;
    void refresh(bool acted = false);
    struct Capture;
    Capture renderCapture(const core::JsonValue::Object& params, bool includeOverlays,
                          bool rasterize = true);
    std::filesystem::path visualPath(const core::JsonValue::Object& params, const char* key) const;
    void presentFrame();
    void publishRefs();

    ui::Widget& root_;
    ui::UiContext& context_;
    bool redact_;
    unsigned width_{}, height_{};
    float scale_{1.0f};
    gfx::DrawList frame_;
    gfx::SoftwareBackend pixels_;
    core::LocalServer server_;
    std::optional<std::filesystem::path> artifactRoot_;
    std::int64_t revision_{};
    std::uint64_t drawRevision_{};
    std::uint64_t pixelRevision_{};
    std::shared_ptr<const ui::SemanticSnapshot> committedSnapshot_;
    std::uint64_t lastLayout_{};
    std::uint64_t lastState_{};
    bool hasState_{};
    FrameStats frameStats_{};
    struct Journal;
    std::unique_ptr<Journal> journal_;
    std::unique_ptr<CheckpointStore> checkpoints_;
    std::vector<RefEntry> refs_;
    std::uint64_t refGeneration_{};
    std::unique_ptr<ui::BufferedA11yObserver> a11yObserver_;
    std::unordered_set<std::string> pendingPasswordIds_;
    // Copies can outlive the password widget in labels and queued announcements.
    mutable std::vector<std::string> observedPasswordSecrets_;
};

} // namespace nuski::agent
