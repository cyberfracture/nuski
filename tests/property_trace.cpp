// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "property_cases.h"

#include <nuski/agent/test_harness.h>
#include <nuski/agent/trace_runner.h>
#include <nuski/ui/text_controls.h>
#include <nuski/ui/controls.h>

#include <sstream>

namespace properties {
namespace {
using namespace nuski;
using namespace nuski::ui;

std::string request(char op, bool narrow) {
    using Object = core::JsonValue::Object;
    Object params{{"id", "edit"}};
    std::string method = "input.key";
    switch (op) {
    case 't': method = "input.type"; params["text"] = "x"; break;
    case 'k': params["key"] = "Home"; break;
    case 'e': params["key"] = "End"; break;
    case 'b': params["key"] = "Backspace"; break;
    case 'h': method = "input.hover"; break;
    case 'c': method = "input.click"; params["id"] = "save"; break;
    case 'r':
        method = "view.configure";
        params = {{"width", narrow ? 186 : 320}, {"height", 100}, {"scale", 1}};
        break;
    }
    return core::JsonValue(Object{{"method", method}, {"params", params},
                                  {"expect", Object{{"ok", true}}}}).serialize() + "\n";
}

struct Editor {
    std::string text;
    std::size_t caret{};
    int clicks{};

    void step(char op) {
        switch (op) {
        case 't': text.insert(caret++, "x"); break;
        case 'k': caret = 0; break;
        case 'e': caret = text.size(); break;
        case 'b': if (caret) text.erase(--caret, 1); break;
        case 'c': ++clicks; break;
        }
    }
};

} // namespace

std::string ndjson(std::string_view tape) {
    std::string result;
    bool narrow = false;
    for (char op : tape) {
        if (op == 'r') narrow = !narrow;
        result += request(op, narrow);
    }
    return result;
}

void trace(const nuski::gfx::FontFace& font, std::string_view tape) {
    int clicks = 0;
    auto root = std::make_unique<FlexBox>(Direction::Column);
    auto& edit = root->emplace<LineEdit>();
    edit.semanticId = "edit";
    auto& save = root->emplace<Button>("Save");
    save.semanticId = "save";
    save.keep(save.clicked.connect([&] { ++clicks; }));
    agent::AgentHarness harness(std::move(root), font, 320, 100);
    require(harness.settle(), "initial frame");
    Editor model;
    std::istringstream lines(ndjson(tape));
    for (char op : tape) {
        std::string line;
        require(bool(std::getline(lines, line)), "missing request");
        std::istringstream input(line);
        const auto report = agent::replayTrace(harness.bridge(), input);
        if (!report.passed) throw std::runtime_error("trace " + report.steps.at(0).method + " " +
                                                     report.steps.at(0).failureReason);
        model.step(op);
        require(edit.text() == model.text, "text contents");
        require(edit.cursor() == model.caret, "caret");
        require(clicks == model.clicks, "button activation");
        require(!harness.context().captured(), "stale pointer capture");
    }
}

} // namespace properties
