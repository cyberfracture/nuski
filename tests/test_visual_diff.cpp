// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/agent/visual_diff.h>
#include <nuski/core/fs.h>
#include <nuski/ui/controls.h>
#include <nuski/ui/text_controls.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace nuski;
using namespace nuski::agent;
using namespace nuski::ui;
namespace fs = std::filesystem;
using Json = core::JsonValue;
using Object = Json::Object;
using Array = Json::Array;

void check(bool passed, const char* expression, int line) {
    if (!passed) throw std::runtime_error(std::string(expression) + " at " + std::to_string(line));
}
#define CHECK(expr) check(bool(expr), #expr, __LINE__)

template<class T>
const T& as(const Json& value) {
    if (auto* p = value.getIf<T>()) return *p;
    throw std::runtime_error(value.serialize());
}

const Json& get(const Json& value, const char* key) {
    return as<Object>(value).at(key);
}

Json call(AgentBridge& bridge, std::string_view method, Object params = {}, bool reject = false) {
    auto result = bridge.handleRequest(Object{{"jsonrpc", "2.0"}, {"id", 1}, {"method", method},
                                              {"params", std::move(params)}});
    const char* key = reject ? "error" : "result";
    if (!as<Object>(result).contains(key)) throw std::runtime_error(result.serialize());
    return get(result, key);
}

struct Artifacts {
    fs::path dir = fs::temp_directory_path() / core::uuidV4();
    Artifacts() { CHECK(fs::create_directory(dir)); }
    ~Artifacts() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    gfx::Image read(const char* name) const {
        std::ifstream file(dir / name, std::ios::binary);
        std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(file), {}};
        return gfx::decodePng(bytes).value();
    }
};

bool masked(const gfx::Image& image, RectF box) {
    auto crop = cropRgba(image, box).value();
    constexpr std::uint8_t mask[]{17, 24, 39, 255};
    for (std::size_t i = 0; i < crop.pixels.size(); ++i)
        if (crop.pixels[i] != mask[i % 4]) return false;
    return true;
}

void privacy(gfx::FontFace font) {
    UiContext ctx(font);
    FlexBox root(Direction::Column);
    auto& pwd = root.emplace<LineEdit>("secret");
    pwd.passwordMode = true;
    auto& note = root.emplace<Button>("private");
    note.sensitiveData = true;
    note.semanticId = "sensitive-id";
    AgentBridge bridge(root, ctx, 180, 100, false);
    Artifacts tmp;
    bridge.setArtifactRoot(tmp.dir);
    CHECK(bridge.settle());
    const auto digest = bridge.frameDigest();
    auto result = call(bridge, "frame.capture", {{"path", "masked.png"}});
    CHECK(get(result, "maskedRegions") == Json(2));
    CHECK(!as<Object>(result).contains("pngBase64"));
    auto image = tmp.read("masked.png");
    CHECK(masked(image, pwd.clippedBounds));
    CHECK(masked(image, note.clippedBounds));
    result = call(bridge, "frame.capture", {{"maskSensitive", false}, {"path", "floor.png"}});
    CHECK(get(result, "maskedRegions") == Json(1));
    image = tmp.read("floor.png");
    CHECK(masked(image, pwd.clippedBounds));
    CHECK(!masked(image, note.clippedBounds));
    result = call(bridge, "frame.capture", {{"som", true}, {"auditOverlay", true}});
    CHECK(get(result, "marks").serialize().find("sensitive-id") == std::string::npos);
    CHECK(as<std::string>(get(result, "pngBase64")).starts_with("iVBOR"));
    CHECK(bridge.frameDigest() == digest);
    call(bridge, "frame.capture", {{"path", "../escape.png"}}, true);
}

void overlays(gfx::FontFace font) {
    UiContext ctx(font);
    FlexBox root(Direction::Column);
    root.emplace<Label>("normal");
    auto& overlay = root.emplace<Button>("tools");
    overlay.isDevToolsOverlay = true;
    AgentBridge bridge(root, ctx, 220, 90);
    CHECK(bridge.settle());
    auto digest = bridge.frameDigest();
    auto hello = call(bridge, "session.hello");
    for (auto method : {"frame.capture", "frame.checkpoint", "frame.diff", "frame.drawDiff", "audit.sweep"})
        CHECK(get(hello, "capabilities").serialize().find(method) != std::string::npos);
    auto hidden = call(bridge, "frame.capture");
    CHECK(overlay.visible);
    CHECK(bridge.frameDigest() == digest);
    auto shown = call(bridge, "frame.capture", {{"includeOverlays", true}});
    CHECK(get(shown, "pngBase64") != get(hidden, "pngBase64"));
    CHECK(get(shown, "frameDigest") == Json(std::to_string(digest)));
    auto cropped = call(bridge, "frame.capture",
                        {{"crop", Object{{"x", -2}, {"y", 10}, {"width", 70}, {"height", 100}}}});
    CHECK(get(cropped, "width") == Json(68));
    CHECK(get(cropped, "height") == Json(80));
    CHECK(bridge.frameDigest() == digest);
}

void focusedOverlay(gfx::FontFace font) {
    UiContext ctx(font);
    FlexBox root(Direction::Column);
    root.emplace<Button>("Apply").semanticId = "apply";
    auto& overlay = root.emplace<FlexBox>(Direction::Column);
    overlay.isDevToolsOverlay = true;
    auto& tool = overlay.emplace<Button>("Inspect");
    AgentBridge bridge(root, ctx, 220, 100);
    ctx.focus(&tool);
    CHECK(bridge.settle());
    CHECK(ctx.focused() == &tool);
    const auto digest = bridge.frameDigest();
    const auto revision = bridge.layoutRevision();
    const auto layout = ctx.layoutRevision;
    const auto prims = bridge.committedFrame().prims().size();
    auto capture = call(bridge, "frame.capture", {{"som", true}});
    CHECK(bridge.hasCoherentPixels());
    CHECK(bridge.frameDigest() == digest);
    CHECK(bridge.committedFrame().prims().size() == prims);
    CHECK(bridge.committedSnapshot() == ctx.semanticSnapshot());
    CHECK(ctx.layoutRevision == layout);
    CHECK(overlay.visible && ctx.focused() == &tool);
    CHECK(get(capture, "revision") == Json(revision));
    CHECK(get(capture, "frameDigest") != Json(std::to_string(digest)));
    const auto& mark = as<Array>(get(capture, "marks")).at(0);
    auto receipt = call(bridge, "agent.act", {{"target", Object{{"ref", get(mark, "ref")}}},
                                              {"action", "click"},
                                              {"expect", Object{{"revision", get(capture, "revision")}}}});
    CHECK(get(receipt, "applied") == Json(true));
}

void pixels() {
    gfx::Image a{3, 2, std::vector<std::uint8_t>(24, 255)};
    auto b = a;
    b.pixels[19] = 248;
    auto diff = compareImages(a, b, true);
    CHECK(diff.changedPixels == 1);
    CHECK(diff.maxChannelDelta == 7);
    CHECK(diff.diffBounds.x == 1 && diff.diffBounds.y == 1);
    CHECK(diff.diffImage->pixels[16] == 255 && diff.diffImage->pixels[17] == 0);
    CHECK(compareImages(a, b, false, 7).identical);
    auto cropped = cropRgba(b, {0.6f, -2, 4, 4}, 2).value();
    CHECK(cropped.width == 2 && cropped.height == 2);
    CHECK(cropped.pixels[11] == 248);
    CHECK(compareImages(a, cropped).dimensionMismatch);
    CHECK(!cropRgba(b, {-100, -5, 10, 10}));
    CHECK(!cropRgba(b, {0, 0, 0, 1}));
    CHECK(!cropRgba(b, {std::numeric_limits<float>::quiet_NaN(), 0, 1, 1}));
    CHECK(!cropRgba(b, {1e30f, 0, 100, 100}, 1e30f));
    CHECK(encodeBase64(std::vector<std::uint8_t>{1, 2, 3, 4}) == "AQIDBA==");
}

void copiedPixels(gfx::FontFace font) {
    UiContext ctx(font);
    gfx::SoftwareBackend backend;
    CHECK(backend.resize(2, 1, gfx::FramebufferFormat::RGBA8));
    gfx::DrawList list;
    backend.render(list, ctx.glyphs.atlas, ctx.sprites.atlas, {255, 0, 0, 128});
    auto digest = backend.frameDigest();
    auto image = copyUnpremultipliedRgba(backend);
    CHECK(image.pixels[0] == 255 && image.pixels[3] == 128);
    SemanticSnapshot snapshot;
    auto& node = snapshot.nodes.emplace_back();
    node.clippedBounds = {-1, 0, 1.5f, 2};
    node.text.emplace().password = true;
    CHECK(maskSensitivePixels(image, snapshot, 2, false) == 1);
    CHECK(masked(image, {0, 0, 1, 1}));
    CHECK(image.pixels[4] == 255 && image.pixels[7] == 128);
    CHECK(backend.frameDigest() == digest);
}

void marks(gfx::FontFace font) {
    UiContext ctx(font);
    FlexBox root(Direction::Column);
    for (int i = 0; i < 30; ++i)
        root.emplace<Button>("item").semanticId = "button/" + std::to_string(i);
    AgentBridge bridge(root, ctx, 180, 1300);
    auto result = call(bridge, "frame.capture", {{"som", true}, {"base64", false}});
    const auto& legend = as<Array>(get(result, "marks"));
    CHECK(legend.size() == 24);
    auto refs = bridge.currentRefs();
    CHECK(refs.size() == 31);
    auto image = copyUnpremultipliedRgba(bridge.pixels());
    auto original = image;
    auto drawn = renderSomOverlay(image, refs, ctx, 1, 100);
    CHECK(drawn.size() == legend.size());
    CHECK(!compareImages(original, image).identical);
    for (std::size_t i = 0; i < drawn.size(); ++i) {
        CHECK(get(legend[i], "ref") == Json(refs[i + 1].ref));
        CHECK(drawn[i].nodeId == refs[i + 1].nodeId);
        for (std::size_t j = 0; j < i; ++j)
            CHECK(drawn[i].badgeBounds.intersected(drawn[j].badgeBounds).empty());
    }
    for (auto& r : refs) r.clippedBounds = {0, 0, 150, 100};
    auto crowded = renderSomOverlay(image, refs, ctx, 1);
    CHECK(crowded.size() == 4);
    result = call(bridge, "frame.capture", {{"som", true}, {"maxMarks", 1}, {"base64", false}});
    CHECK(as<Array>(get(result, "marks")).size() == 1);
    call(bridge, "frame.capture", {{"maxMarks", 25}}, true);
}

void auditOverlay(gfx::FontFace font) {
    UiContext ctx(font);
    gfx::Image image{180, 100, std::vector<std::uint8_t>(180 * 100 * 4, 255)};
    auto before = image;
    AuditReport report;
    auto& issue = report.violations.emplace_back();
    issue.audit = "SiblingOverlap";
    issue.bounds = {5, 5, 50, 25};
    issue.relatedBounds = {15, 45, 50, 25};
    CHECK(renderAuditOverlay(image, report, ctx, 1) == 2);
    auto diff = compareImages(before, image);
    CHECK(diff.changedPixels > 0);
    CHECK(diff.diffBounds.bottom() >= 69);

    issue.bounds = {5, 5, 165, 80};
    issue.relatedBounds = issue.bounds;
    image = before;
    CHECK(renderAuditOverlay(image, report, ctx, 1) == 2);
    auto right = cropRgba(image, {150, 10, 12, 8}).value();
    CHECK(!compareImages(right, cropRgba(before, {150, 10, 12, 8}).value()).identical);
}

void eviction(gfx::FontFace font) {
    UiContext ctx(font);
    Label root("test");
    AgentBridge bridge(root, ctx, 80, 40);
    for (int i = 1; i <= 4; ++i) {
        auto cp = call(bridge, "frame.checkpoint");
        CHECK(get(cp, "checkpointId") == Json("cp-" + std::to_string(i)));
    }
    call(bridge, "frame.diff", {{"against", "cp-1"}});
    auto cp = call(bridge, "frame.checkpoint", {{"name", "last"}});
    CHECK(get(cp, "checkpointCount") == Json(4));
    call(bridge, "frame.diff", {{"against", "cp-2"}}, true);
    CHECK(get(call(bridge, "frame.diff", {{"against", "cp-1"}, {"from", "last"}}),
              "identical") == Json(true));
    CheckpointStore store;
    CheckpointStore::Entry big;
    big.pngBytes.resize(CheckpointStore::maxBytes);
    CHECK(store.put(std::move(big)));
    CheckpointStore::Entry small;
    small.pngBytes = {1};
    CHECK(store.put(std::move(small)));
    CHECK(store.size() == 1 && store.bytes() == 1);
    CHECK(!store.get("cp-1"));
}

void differences(gfx::FontFace font) {
    UiContext ctx(font);
    FlexBox root(Direction::Column);
    auto& first = root.emplace<Button>("A");
    first.semanticId = "first";
    AgentBridge bridge(root, ctx, 180, 90);
    Artifacts tmp;
    bridge.setArtifactRoot(tmp.dir);
    call(bridge, "frame.capture", {{"path", "before.png"}});
    call(bridge, "frame.checkpoint", {{"name", "start"}});
    auto baseline = call(bridge, "frame.diff", {{"baselinePath", "before.png"}});
    CHECK(get(baseline, "identical") == Json(true));
    call(bridge, "frame.diff", {{"baselinePath", "../before.png"}}, true);
    call(bridge, "frame.diff", {{"against", "start"}, {"diffPath", "../out.png"}}, true);
    first.accessibleName = "Changed";
    auto& second = root.emplace<Button>("Second");
    second.semanticId = "second";
    auto diff = call(bridge, "frame.diff", {{"against", "start"}, {"includeDiffImage", true},
                                            {"diffPath", "diff.png"}});
    CHECK(get(diff, "identical") == Json(false));
    CHECK(as<std::int64_t>(get(diff, "changedPixels")) > 0);
    auto tolerant = call(bridge, "frame.diff", {{"against", "start"}, {"tolerance", 255}});
    CHECK(get(tolerant, "identical") == Json(true));
    auto red = tmp.read("diff.png");
    CHECK(get(diff, "diffPngBase64") == Json(encodeBase64(gfx::encodePng(red))));
    std::int64_t count = 0;
    for (std::size_t i = 0; i < red.pixels.size(); i += 4)
        if (red.pixels[i] == 255 && !red.pixels[i + 1] && !red.pixels[i + 2]) ++count;
    CHECK(Json(count) == get(diff, "changedPixels"));
    auto draw = call(bridge, "frame.drawDiff", {{"against", "start"}});
    CHECK(get(draw, "identical") == Json(false));
    CHECK(get(as<Array>(get(draw, "added")).at(0), "nodeId") == Json(std::to_string(second.nodeId())));
    CHECK(get(as<Array>(get(draw, "changed")).at(0), "nodeId") == Json(std::to_string(first.nodeId())));
    first.visible = false;
    draw = call(bridge, "frame.drawDiff", {{"against", "start"}});
    CHECK(get(as<Array>(get(draw, "removed")).at(0), "semanticId") == Json("first"));
}

class SweepHost : public Widget {
public:
    SizeF measure(float width, float) override { return {width, 40}; }
    void arrange(RectF box) override {
        setBounds(box);
        for (auto& child : children()) child->arrange({box.x, box.y, box.width, 40});
    }
};

void sweep(gfx::FontFace font) {
    UiContext ctx(font);
    SweepHost root;
    auto& row = root.emplace<FlexBox>(Direction::Row, 342.f, 0.f);
    row.align = Align::Start;
    for (int i = 0; i < 2; ++i) {
        auto& item = row.emplace<Button>();
        item.preferred = item.minSize = {19, 34};
        item.flexShrink = 0;
        item.sensitiveData = i == 1;
        item.semanticId = i ? "private-id" : "first";
    }
    AgentBridge bridge(root, ctx, 640, 120);
    auto report = call(bridge, "audit.sweep", {{"widths", Array{640, 360}}, {"height", 120},
                                                {"themes", Array{"Daylight", "HighContrast"}},
                                                {"directions", Array{"ltr", "rtl"}}, {"scales", Array{1}},
                                                {"minTargetSizePx", 1}, {"maxConfigs", 2}});
    CHECK(get(report, "truncated") == Json(true));
    auto& failure = as<Array>(get(report, "failures")).at(0);
    CHECK(get(failure, "breakingWidth") == Json(379));
    CHECK(get(get(failure, "culprit"), "semanticId") == Json("[redacted]"));
    CHECK(report.serialize().find("private-id") == std::string::npos);
    CHECK(root.bounds.width == 640);
    call(bridge, "audit.sweep", {{"directions", Array{"bad"}}}, true);
}

void replaySweepSettings(gfx::FontFace font) {
    UiContext ctx(font);
    Button item("in");
    AgentBridge bridge(item, ctx, 160, 40);
    const Array themes{"System", "Midnight", "Graphite", "Nord", "SolarizedDark",
                       "Daylight", "Paper", "Sage", "Amber"};
    auto result = call(bridge, "audit.sweep", {{"widths", Array{160}}, {"height", 40},
                                               {"themes", themes}, {"directions", Array{"Rtl"}},
                                               {"minTargetSizePx", 64}, {"shrinkBreakingWidth", false}});
    const auto& failures = as<Array>(get(result, "failures"));
    CHECK(failures.size() == themes.size());
    for (std::size_t i = 0; i < failures.size(); ++i) {
        const auto& theme = get(failures[i], "theme");
        const auto& direction = get(failures[i], "direction");
        CHECK(theme == themes[i]);
        CHECK(direction == Json("Rtl"));
        auto view = call(bridge, "view.configure", {{"theme", theme}, {"direction", direction}});
        CHECK(get(view, "direction") == Json("rtl"));
    }
    call(bridge, "audit.sweep", {{"themes", Array{"unknown"}}}, true);
    call(bridge, "audit.sweep", {{"themes", Array{42}}}, true);
}

void sweepSchema(gfx::FontFace font) {
    UiContext ctx(font);
    Button item("in");
    item.semanticId = "id";
    item.value = "1";
    item.sensitiveData = true;
    AgentBridge bridge(item, ctx, 160, 40);
    auto result = call(bridge, "audit.sweep", {{"widths", Array{160}}, {"height", 40},
                                               {"themes", Array{"Midnight"}}, {"directions", Array{"ltr"}},
                                               {"minTargetSizePx", 64}, {"shrinkBreakingWidth", false}});
    const auto& failure = as<Array>(get(result, "failures")).at(0);
    CHECK(get(failure, "theme") == Json("Midnight"));
    CHECK(get(failure, "direction") == Json("Ltr"));
    const auto& issue = as<Array>(get(get(failure, "report"), "violations")).at(0);
    CHECK(get(issue, "audit") == Json("MinTargetSize"));
    CHECK(get(issue, "hintCode") == Json("TARGET_TOO_SMALL"));
    CHECK(get(issue, "nodeId") == Json(std::to_string(item.nodeId())));
    CHECK(get(issue, "semanticId") == Json("[redacted]"));
    CHECK(get(issue, "message") == Json("[redacted]"));
    CHECK(get(issue, "hint") == Json("[redacted]"));
}

} // namespace

int main() {
    try {
        auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT).value();
        pixels();
        copiedPixels(font);
        privacy(font);
        overlays(font);
        focusedOverlay(font);
        marks(font);
        auditOverlay(font);
        eviction(font);
        differences(font);
        sweep(font);
        sweepSchema(font);
        replaySweepSettings(font);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
