// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/agent/agent_bridge.h>
#include <nuski/core/json.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <string>
#include <string_view>
#include <vector>

namespace nuski::agent {

struct TraceStepResult {
    std::size_t lineNumber{};
    std::string method;
    bool passed{true};
    std::string failureReason;
    core::JsonValue response;
};

struct TraceReport {
    bool passed{true};
    std::size_t stepsExecuted{};
    std::size_t stepsPassed{};
    std::size_t stepsFailed{};
    std::vector<TraceStepResult> steps;
    core::JsonValue toJson() const;
};

struct TraceOptions {
    bool stopOnFailure{false};
    std::size_t maxSteps{1024};
};

TraceReport replayTrace(AgentBridge& bridge, std::istream& ndjsonInput,
                        const TraceOptions& options = {});
TraceReport replayTraceFile(AgentBridge& bridge, const std::filesystem::path& path,
                            const TraceOptions& options = {});

class TraceRecorder {
public:
    TraceRecorder(AgentBridge& bridge, std::ostream& output);
    TraceRecorder(AgentBridge& bridge, std::vector<std::string>& lines);

    core::JsonValue handleRequest(const core::JsonValue& request);
    core::JsonValue call(std::string_view method, core::JsonValue::Object params = {});

private:
    core::JsonValue normalize(const core::JsonValue& request);
    core::JsonValue normalizeOne(const core::JsonValue& request);
    void record(const core::JsonValue& request);
    void writeLine(const core::JsonValue& request);

    AgentBridge* bridge_;
    std::ostream* output_{};
    std::vector<std::string>* lines_{};
    std::int64_t nextId_{1};
};

} // namespace nuski::agent
