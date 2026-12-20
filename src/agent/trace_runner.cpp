// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/agent/trace_runner.h>

#include <charconv>
#include <fstream>
#include <system_error>
#include <utility>

namespace nuski::agent {
namespace {
using Json = core::JsonValue;
using Object = Json::Object;
using Array = Json::Array;

bool skippable(const std::string& line) {
    const auto first = line.find_first_not_of(" \t\r");
    return first == std::string::npos || line[first] == '#';
}

std::string preview(const Json& value) {
    auto text = value.serialize();
    if (text.size() > 160) text = text.substr(0, 157) + "...";
    return text;
}

const Json* child(const Json& value, std::string_view key) {
    if (auto* object = value.getIf<Object>()) {
        const auto it = object->find(std::string(key));
        return it == object->end() ? nullptr : &it->second;
    }
    auto* array = value.getIf<Array>();
    if (!array || key.empty()) return nullptr;
    std::size_t index{};
    const auto* end = key.data() + key.size();
    const auto parsed = std::from_chars(key.data(), end, index);
    if (parsed.ec != std::errc{} || parsed.ptr != end || index >= array->size()) return nullptr;
    return &(*array)[index];
}

const Json* resolvePath(const Json& root, std::string_view path) {
    const Json* current = &root;
    std::size_t begin = 0;
    while (current && begin <= path.size()) {
        const auto dot = path.find('.', begin);
        current = child(*current, path.substr(begin, dot - begin));
        if (dot == std::string_view::npos) break;
        begin = dot + 1;
    }
    return current;
}

const Json* member(const Object& object, const char* key) {
    const auto it = object.find(key);
    return it == object.end() ? nullptr : &it->second;
}

bool hasMember(const Json& value, const char* key) {
    auto* object = value.getIf<Object>();
    return object && object->contains(key);
}

std::string malformedOk(const Object* expect) {
    if (!expect) return {};
    const auto* ok = member(*expect, "ok");
    if (ok && !ok->getIf<bool>()) return "expect.ok must be a boolean";
    return {};
}

bool expectedOk(const Object* expect) {
    if (!expect) return true;
    bool expected = !expect->contains("errorCode") && !expect->contains("errorMessage");
    if (const auto* ok = member(*expect, "ok"))
        if (const auto* value = ok->getIf<bool>()) expected = *value;
    return expected;
}

std::string checkOk(const Object* expect, const Json& response) {
    if (auto failure = malformedOk(expect); !failure.empty()) return failure;
    const bool error = hasMember(response, "error");
    const bool result = hasMember(response, "result");
    if (!expectedOk(expect)) {
        if (!error) {
            const auto* res = resolvePath(response, "result");
            return "expected an error, received " + preview(res ? *res : response);
        }
        return {};
    }
    if (error) return "expected a result, received error " + preview(*resolvePath(response, "error"));
    if (!result) return "expected a result, but the response has no result member";
    return {};
}

std::string comparePath(const Json& response, std::string_view path, const Json& expected) {
    const auto* actual = resolvePath(response, path);
    if (!actual) return "missing response path '" + std::string(path) + "'";
    if (*actual != expected)
        return "response path '" + std::string(path) + "' expected " + preview(expected) +
               ", received " + preview(*actual);
    return {};
}

std::string checkErrorFields(const Object& expect, const Json& response) {
    if (auto* code = member(expect, "errorCode")) {
        auto failure = comparePath(response, "error.code", *code);
        if (!failure.empty()) return failure;
    }
    if (auto* message = member(expect, "errorMessage"))
        return comparePath(response, "error.message", *message);
    return {};
}

std::string checkEquals(const Object& expect, const Json& response) {
    auto* equals = member(expect, "equals");
    if (!equals) return {};
    auto* assertions = equals->getIf<Object>();
    if (!assertions) return "expect.equals must be an object";
    for (const auto& [path, expected] : *assertions) {
        auto failure = comparePath(response, path, expected);
        if (!failure.empty()) return failure;
    }
    return {};
}

std::string checkContains(const Object& expect, const Json& response) {
    auto* contains = member(expect, "contains");
    if (!contains) return {};
    auto* assertions = contains->getIf<Object>();
    if (!assertions) return "expect.contains must be an object";
    for (const auto& [path, expected] : *assertions) {
        auto* needle = expected.getIf<std::string>();
        if (!needle) return "expect.contains value at '" + path + "' must be a string";
        const auto* actual = resolvePath(response, path);
        if (!actual) return "missing response path '" + path + "'";
        const auto* text = actual->getIf<std::string>();
        const std::string haystack = text ? *text : actual->serialize();
        if (haystack.find(*needle) == std::string::npos)
            return "response path '" + path + "' does not contain " + preview(expected);
    }
    return {};
}

std::string evaluateExpectations(const Json* expect, const Json& response) {
    const Object* object = nullptr;
    if (expect) {
        object = expect->getIf<Object>();
        if (!object) return "expect must be an object";
    }
    if (auto failure = checkOk(object, response); !failure.empty()) return failure;
    if (!object) return {};
    if (auto failure = checkErrorFields(*object, response); !failure.empty()) return failure;
    if (auto failure = checkEquals(*object, response); !failure.empty()) return failure;
    return checkContains(*object, response);
}

struct PreparedLine {
    bool valid{};
    std::string error;
    std::string method;
    Json request;
    Json expect;
    bool hasExpect{};
};

PreparedLine prepareLine(std::string_view text, std::size_t lineNumber) {
    PreparedLine prepared;
    core::ParseError parseError;
    auto parsed = Json::parse(text, &parseError);
    if (!parsed) {
        prepared.error = "parse error at column " + std::to_string(parseError.column) + ": " +
                         parseError.message;
        return prepared;
    }
    auto* object = parsed->getIf<Object>();
    if (!object) {
        prepared.error = "trace line must be a JSON object";
        return prepared;
    }
    Object request = *object;
    if (auto it = request.find("expect"); it != request.end()) {
        prepared.expect = it->second;
        prepared.hasExpect = true;
        request.erase(it);
    }
    if (!request.contains("jsonrpc")) request["jsonrpc"] = "2.0";
    if (!request.contains("id")) request["id"] = static_cast<std::int64_t>(lineNumber);
    if (auto* method = request["method"].getIf<std::string>()) prepared.method = *method;
    prepared.request = Json(std::move(request));
    prepared.valid = true;
    return prepared;
}

TraceStepResult traceFailure(std::size_t lineNumber, std::string method, std::string reason) {
    TraceStepResult step;
    step.lineNumber = lineNumber;
    step.method = std::move(method);
    step.passed = false;
    step.failureReason = std::move(reason);
    return step;
}

// Input failures are reported at the offending line without counting an extra RPC.
void inputFailure(TraceReport& report, std::size_t lineNumber, std::string reason) {
    ++report.stepsFailed;
    report.steps.push_back(traceFailure(lineNumber, {}, std::move(reason)));
}

bool readTraceLine(std::istream& input, std::string& line, TraceReport& report, std::size_t number) {
    try {
        if (std::getline(input, line)) return true;
    } catch (const std::ios_base::failure&) {
        // An exception mask can also signal EOF after an unterminated final line.
        if (input.eof() && !input.fail()) return true;
    } catch (...) {
        // With badbit exceptions enabled, getline can rethrow a streambuf exception.
        if (!input.bad()) throw;
    }
    if (input.bad() || !input.eof()) inputFailure(report, number, "trace read error");
    return false;
}

TraceStepResult runTraceLine(AgentBridge& bridge, const std::string& line, std::size_t lineNumber) {
    auto prepared = prepareLine(line, lineNumber);
    if (!prepared.valid)
        return traceFailure(lineNumber, std::move(prepared.method), std::move(prepared.error));
    TraceStepResult step;
    step.lineNumber = lineNumber;
    step.method = prepared.method;
    try {
        step.response = bridge.handleRequest(prepared.request);
    } catch (const std::exception& error) {
        return traceFailure(lineNumber, std::move(prepared.method),
                            std::string("bridge exception: ") + error.what());
    }
    const Json* expect = prepared.hasExpect ? &prepared.expect : nullptr;
    step.failureReason = evaluateExpectations(expect, step.response);
    step.passed = step.failureReason.empty();
    return step;
}
} // namespace

core::JsonValue TraceReport::toJson() const {
    Array jsonSteps;
    for (const auto& step : steps) {
        Object item{{"lineNumber", static_cast<std::int64_t>(step.lineNumber)},
                    {"method", step.method},
                    {"passed", step.passed},
                    {"response", step.response}};
        if (!step.failureReason.empty()) item["failureReason"] = step.failureReason;
        jsonSteps.emplace_back(std::move(item));
    }
    return Object{{"passed", passed},
                  {"stepsExecuted", static_cast<std::int64_t>(stepsExecuted)},
                  {"stepsPassed", static_cast<std::int64_t>(stepsPassed)},
                  {"stepsFailed", static_cast<std::int64_t>(stepsFailed)},
                  {"steps", std::move(jsonSteps)}};
}

TraceReport replayTrace(AgentBridge& bridge, std::istream& ndjsonInput, const TraceOptions& options) {
    TraceReport report;
    std::string line;
    std::size_t lineNumber = 0;
    while (readTraceLine(ndjsonInput, line, report, lineNumber + 1)) {
        ++lineNumber;
        if (skippable(line)) continue;
        if (report.stepsExecuted >= options.maxSteps) {
            inputFailure(report, lineNumber, "trace truncated: maxSteps exceeded");
            break;
        }
        auto step = runTraceLine(bridge, line, lineNumber);
        ++report.stepsExecuted;
        if (step.passed) ++report.stepsPassed;
        else ++report.stepsFailed;
        const bool stop = !step.passed && options.stopOnFailure;
        report.steps.push_back(std::move(step));
        if (stop) break;
    }
    report.passed = report.stepsFailed == 0;
    return report;
}

TraceReport replayTraceFile(AgentBridge& bridge, const std::filesystem::path& path,
                            const TraceOptions& options) {
    std::ifstream input(path);
    if (!input) {
        TraceReport report;
        inputFailure(report, 1, "could not open trace file");
        report.passed = false;
        return report;
    }
    return replayTrace(bridge, input, options);
}

TraceRecorder::TraceRecorder(AgentBridge& bridge, std::ostream& output)
    : bridge_(&bridge), output_(&output) {}

TraceRecorder::TraceRecorder(AgentBridge& bridge, std::vector<std::string>& lines)
    : bridge_(&bridge), lines_(&lines) {}

core::JsonValue TraceRecorder::normalizeOne(const core::JsonValue& request) {
    auto* object = request.getIf<Object>();
    if (!object) return request;
    Object normalized{{"jsonrpc", "2.0"}, {"params", Object{}}};
    if (auto it = object->find("jsonrpc"); it != object->end()) normalized["jsonrpc"] = it->second;
    if (auto it = object->find("id"); it != object->end()) normalized["id"] = it->second;
    else normalized["id"] = nextId_++;
    if (auto it = object->find("method"); it != object->end()) normalized["method"] = it->second;
    if (auto it = object->find("params"); it != object->end()) normalized["params"] = it->second;
    return Json(std::move(normalized));
}

core::JsonValue TraceRecorder::normalize(const core::JsonValue& request) {
    auto* batch = request.getIf<Array>();
    if (!batch) return normalizeOne(request);
    Array normalized;
    for (const auto& item : *batch) normalized.push_back(normalizeOne(item));
    return Json(std::move(normalized));
}

void TraceRecorder::writeLine(const core::JsonValue& request) {
    auto line = request.serialize();
    if (lines_) lines_->push_back(std::move(line));
    else if (output_) *output_ << line << '\n';
}

void TraceRecorder::record(const core::JsonValue& request) {
    if (request.getIf<Object>()) return writeLine(request);
    if (auto* batch = request.getIf<Array>())
        for (const auto& item : *batch)
            if (item.getIf<Object>()) writeLine(item);
}

core::JsonValue TraceRecorder::handleRequest(const core::JsonValue& request) {
    auto normalized = normalize(request);
    record(normalized);
    return bridge_->handleRequest(normalized);
}

core::JsonValue TraceRecorder::call(std::string_view method, core::JsonValue::Object params) {
    return handleRequest(Object{{"jsonrpc", "2.0"},
                                {"method", std::string(method)},
                                {"params", std::move(params)}});
}

} // namespace nuski::agent
