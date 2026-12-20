// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/agent/test_harness.h>
#include <nuski/agent/trace_runner.h>
#include <nuski/core/fs.h>
#include <nuski/ui/dsl.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace nuski;
using namespace nuski::agent;
using namespace nuski::ui;
using Json = core::JsonValue;
using Object = Json::Object;
using Array = Json::Array;
namespace fs = std::filesystem;

void check(bool passed, const char* expression, int line) {
    if (!passed) throw std::runtime_error(std::string(expression) + " at " + std::to_string(line));
}
#define CHECK(expr) check((expr), #expr, __LINE__)

template<class T>
const T& as(const Json& value) {
    if (auto* data = value.getIf<T>()) return *data;
    throw std::runtime_error("Unexpected JSON type in " + value.serialize());
}

const Json& get(const Json& value, const char* key) {
    return as<Object>(value).at(key);
}

std::unique_ptr<OverlayStack> fixtureRoot(int& clicks) {
    auto root = std::make_unique<OverlayStack>();
    root->semanticId = "app/root";
    root->add(dsl::col(dsl::label("Dashboard", 20.0f).id("app/title"),
                       dsl::button("Increment", ButtonVariant::Primary)
                           .id("app/inc")
                           .onClick([&clicks] { ++clicks; }))
                  .id("app/body")
                  .gap(10.0f)
                  .padding(16.0f)
                  .build());
    return root;
}

void harnessLifecycle(gfx::FontFace font) {
    int clicks = 0;
    AgentHarness harness(fixtureRoot(clicks), font, 800, 600);
    CHECK(harness.context().theme.window == themeTokens(Theme::Daylight).window);
    CHECK(harness.context().loop == &harness.loop());
    CHECK(harness.root().semanticId == "app/root");
    CHECK(harness.settle());

    auto snap = harness.snapshot({{"format", "json"}, {"geometry", true}});
    CHECK(get(snap, "format") == Json("json"));
    CHECK(snap.serialize().find("app/inc") != std::string::npos);

    auto acted = harness.act({{"semanticId", "app/inc"}}, "click");
    CHECK(get(acted, "applied") == Json(true));
    CHECK(get(acted, "action") == Json("click"));
    CHECK(clicks == 1);

    auto diff = harness.diff(as<std::int64_t>(get(snap, "snapshotRevision")));
    CHECK(as<Object>(diff).contains("resync"));

    bool timerFired = false;
    harness.loop().addTimer(10, false, [&] { timerFired = true; });
    auto advanced = harness.advanceClock(25);
    CHECK(get(advanced, "advancedMs") == Json(std::int64_t(25)));
    CHECK(timerFired);

    auto rpc = harness.call("session.hello");
    CHECK(get(rpc, "jsonrpc") == Json("2.0"));
    CHECK(as<Object>(get(rpc, "result")).contains("capabilities"));

    auto active = harness.audit();
    auto passive = harness.auditPassive();
    CHECK(!active.incomplete);
    CHECK(!passive.incomplete);
}

void harnessFontPath() {
    AgentHarness harness(std::make_unique<Label>("Path font"), NUSKI_TEST_FONT, 160, 80);
    CHECK(harness.settle());

    bool threw = false;
    try {
        AgentHarness missing(std::make_unique<Label>("missing"), "definitely-missing-font.ttf");
        CHECK(!missing.settle());
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

std::string joinLines(const std::vector<std::string>& lines) {
    std::ostringstream output;
    for (const auto& line : lines) output << line << '\n';
    return output.str();
}

void recorderRoundTrip(gfx::FontFace font) {
    int clicks = 0;
    AgentHarness harness(fixtureRoot(clicks), font, 800, 600);
    std::vector<std::string> lines;
    TraceRecorder recorder(harness.bridge(), lines);

    auto snap = recorder.call("tree.snapshot", {{"format", "json"}});
    CHECK(as<Object>(snap).contains("result"));
    auto click = recorder.call("agent.act", {{"target", Object{{"semanticId", "app/inc"}}},
                                             {"action", "click"}});
    CHECK(as<Object>(click).contains("result"));
    recorder.call("clock.advance", {{"ms", 16}});

    CHECK(lines.size() == 3);
    CHECK(lines[0].find("\"id\":1") != std::string::npos);
    CHECK(lines[0].find("tree.snapshot") != std::string::npos);
    CHECK(clicks == 1);

    std::istringstream tape(joinLines(lines));
    auto report = replayTrace(harness.bridge(), tape);
    CHECK(report.passed);
    CHECK(report.stepsExecuted == 3);
    CHECK(report.stepsPassed == 3);
    CHECK(report.stepsFailed == 0);
    CHECK(clicks == 2);
    CHECK(report.steps[1].method == "agent.act");
    CHECK(get(get(report.steps[1].response, "result"), "applied") == Json(true));

    std::ostringstream streamTape;
    TraceRecorder streamRecorder(harness.bridge(), streamTape);
    streamRecorder.call("frame.settle");
    CHECK(streamTape.str().find("frame.settle") != std::string::npos);
}

void expectationAssertions(gfx::FontFace font) {
    int clicks = 0;
    AgentHarness harness(fixtureRoot(clicks), font, 800, 600);
    std::istringstream input(
        "# a recorded session comment\n"
        "\n"
        R"({"method":"session.hello","expect":{"ok":true,"equals":{"result.protocolVersion":2},"contains":{"result.capabilities":"agent.act"}}})"
        "\n"
        R"({"jsonrpc":"2.0","id":7,"method":"no.such","expect":{"errorCode":-32601,"errorMessage":"Method not found","equals":{"error.code":-32601},"contains":{"error.message":"not found"}}})"
        "\n");
    auto report = replayTrace(harness.bridge(), input);
    CHECK(report.passed);
    CHECK(report.stepsExecuted == 2);
    CHECK(report.stepsPassed == 2);
    CHECK(report.steps[0].lineNumber == 3);
    CHECK(report.steps[1].lineNumber == 4);

    const auto json = report.toJson();
    CHECK(get(json, "passed") == Json(true));
    CHECK(get(json, "stepsExecuted") == Json(std::int64_t(2)));
    CHECK(as<Array>(get(json, "steps")).size() == 2);
}

void failureControls(gfx::FontFace font) {
    int clicks = 0;
    AgentHarness harness(fixtureRoot(clicks), font, 800, 600);
    const std::string failures =
        R"({"method":"session.hello","expect":{"equals":{"result.protocolVersion":3}}})"
        "\n"
        "{broken json\n"
        R"({"method":"session.hello"})"
        "\n";

    std::istringstream all(failures);
    auto report = replayTrace(harness.bridge(), all);
    CHECK(!report.passed);
    CHECK(report.stepsExecuted == 3);
    CHECK(report.stepsPassed == 1);
    CHECK(report.stepsFailed == 2);
    CHECK(report.steps[0].failureReason.find("result.protocolVersion") != std::string::npos);
    CHECK(report.steps[1].failureReason.find("parse error") != std::string::npos);

    std::istringstream stopping(failures);
    auto stopped = replayTrace(harness.bridge(), stopping, {.stopOnFailure = true});
    CHECK(stopped.stepsExecuted == 1);
    CHECK(stopped.stepsFailed == 1);

    std::istringstream limited(
        R"({"method":"session.hello"})"
        "\n"
        R"({"method":"session.hello"})"
        "\n"
        R"({"method":"session.hello"})"
        "\n");
    auto capped = replayTrace(harness.bridge(), limited, {.maxSteps = 2});
    CHECK(!capped.passed);
    CHECK(capped.stepsExecuted == 2);
    CHECK(capped.stepsFailed == 1);
    CHECK(capped.steps.back().failureReason.find("truncated") != std::string::npos);
}

struct Scratch {
    fs::path path = fs::temp_directory_path() / ("nuski-trace-" + core::uuidV4().substr(0, 12));
    ~Scratch() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

void traceFile(gfx::FontFace font) {
    int clicks = 0;
    AgentHarness harness(fixtureRoot(clicks), font, 800, 600);
    Scratch scratch;
    const auto path = scratch.path / "session.ndjson";
    CHECK(fs::create_directories(scratch.path));
    {
        std::ofstream output(path);
        output << R"({"method":"session.hello","expect":{"equals":{"result.protocolVersion":2}}})" << '\n';
    }
    auto report = replayTraceFile(harness.bridge(), path);
    CHECK(report.passed);
    CHECK(report.stepsExecuted == 1);

    auto missing = replayTraceFile(harness.bridge(), scratch.path / "missing.ndjson");
    CHECK(!missing.passed);
}
} // namespace

int main() {
    try {
        auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
        CHECK(font.has_value());
        harnessLifecycle(*font);
        harnessFontPath();
        recorderRoundTrip(*font);
        expectationAssertions(*font);
        failureControls(*font);
        traceFile(*font);
    } catch (const std::exception& error) {
        std::cerr << "test_agent_harness_trace failed: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
