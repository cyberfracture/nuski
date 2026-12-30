// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC

// Direct -I builds expose GCC's constructor parameter warnings in the SDK.
// Keep shadow diagnostics enabled for the consumer itself.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wshadow"
#endif
#include <nuski/core/signal.h>
#include <nuski/ui/layout.h>
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include <nuski/a11y/uia_bridge.h>
#include <nuski/agent/audits.h>
#include <nuski/app/application.h>
#include <nuski/audio/audio.h>
#include <nuski/canvas/canvas2d.h>
#include <nuski/canvas/codecs.h>
#include <nuski/core/event_loop.h>
#include <nuski/core/json.h>
#include <nuski/core/reactive.h>
#include <nuski/core/theme.h>
#include <nuski/core/version.h>
#include <nuski/desktop/dbus_session.h>
#include <nuski/desktop/notification.h>
#include <nuski/devtools/inspector.h>
#include <nuski/dialogs/color_picker_dialog.h>
#include <nuski/dialogs/font_picker_dialog.h>
#include <nuski/dock/dock_workspace.h>
#include <nuski/editing/checkpoint.h>
#include <nuski/editing/pages.h>
#include <nuski/editing/text.h>
#include <nuski/gfx/draw_list.h>
#include <nuski/gfx/editor_row.h>
#include <nuski/gfx/font.h>
#include <nuski/gfx/image.h>
#include <nuski/gfx/painter.h>
#include <nuski/gfx/software_backend.h>
#include <nuski/gpu/gpu_presenter.h>
#include <nuski/holo/annotation.h>
#include <nuski/holo/drafting.h>
#include <nuski/holo/fb.h>
#include <nuski/holo/viewport.h>
#include <nuski/html/html_document.h>
#include <nuski/i18n/i18n.h>
#include <nuski/net/net.h>
#include <nuski/pdf/pdf_writer.h>
#include <nuski/richtext/block_viewport.h>
#include <nuski/richtext/document.h>
#include <nuski/richtext/layout.h>
#include <nuski/store/store.h>
#include <nuski/ui/dsl.h>
#include <nuski/ui/semantics.h>
#include <nuski/ui/ui_context.h>
#include <nuski/window/window.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {
using namespace nuski;
namespace fs = std::filesystem;

constexpr unsigned width = 480;
constexpr unsigned height = 260;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void checkCore() {
    static_assert(NUSKI_VERSION_AT_LEAST(0, 9, 0));
    require(core::version() == core::runtimeVersion(), "SDK version mismatch");
    require(core::versionString() == core::runtimeVersionString(), "SDK version string mismatch");

    Observable<int> count(1);
    auto doubled = makeComputed([&count] { return count.get() * 2; }, count);
    require(doubled.get() == 2, "Initial computed value");
    HeadlessEventLoop loop;
    require(loop.post([&count] { count.set(3); }), "Post update");
    loop.run();
    require(doubled.get() == 6, "Computed update");
    require(core::JsonValue::parse("6") == core::JsonValue(doubled.get()), "JSON integer");
}

void checkLocaleAndDesktop() {
    i18n::MessageCatalog catalog;
    require(catalog.loadLocaleJson("fr", R"({"save":"Enregistrer"})"), "Load catalog");
    require(catalog.format("fr", "save") == "Enregistrer", "Translate message");
    require(i18n::pluralCardinal("en", 1) == i18n::PluralCategory::One, "English singular");
    require(i18n::localeIsRtl("ar") && !i18n::localeIsRtl("fr"), "Locale direction");

    HeadlessEventLoop loop;
    // An explicit unsupported address bypasses discovery of the user's session bus.
    desktop::DbusSession bus(loop, "disabled:");
    desktop::DesktopNotification notification(bus);
    require(!bus.ready(), "Disconnected desktop session");
    require(!notification.close(1), "Reject unknown notification ID");
}

gfx::FontFace systemFace() {
    const auto system = gfx::defaultSystemFont();
    require(system.has_value(), "No system font found");
    auto face = gfx::FontFace::loadFile(system->path, system->face_index);
    require(face.has_value(), "Cannot load default system font");
    return std::move(*face);
}

void checkPresentation(ui::UiContext& ctx, const gfx::DrawList& frame) {
    HeadlessEventLoop loop;
    app::Application application(loop);
    auto config = app::defaultWindowConfig();
    require(&application.loop() == &loop && config.renderer == window::RendererPolicy::GpuFirst,
            "Application defaults");
    config.width = width;
    config.height = height;
    config.renderer = window::RendererPolicy::Software;
    auto win = window::Window::createHeadless(config, loop);
    require(win != nullptr, "Create headless window");
    require(!win->presentationClockIsMonotonic(), "Headless presentation clock");
    require(win->presentationRefreshNs() == 0, "Headless presentation refresh");

    const auto info = gpu::queryGpuInfo();
    std::cout << "GPU available: " << std::boolalpha << info.available << '\n';
    std::unique_ptr<gpu::HybridPresenter> presenter =
        gpu::createPresenter(win->surfaceHandle(), config.renderer);
    require(presenter && presenter->resize(width, height, 1.f), "Resize hybrid presenter");
    const auto result = presenter->present(frame, ctx.glyphs.atlas, ctx.sprites.atlas,
                                           ui::UiContext::rgba(ctx.theme.window));
    require(result.ok && !result.usedGpu, "Headless software presentation");
}

void checkSnapshot(const a11y::Snapshot& snapshot, const gfx::DrawList& frame) {
    HeadlessEventLoop loop;
    a11y::UiaBridge bridge(loop, {});
    bridge.onSnapshot(snapshot, nullptr);
    require(bridge.provider(snapshot->nodes.front().id).has_value(), "Accessibility provider");

    devtools::DevToolsInspector inspector;
    inspector.setSnapshot(snapshot);
    devtools::FrameSample sample;
    sample.primCount = static_cast<std::uint32_t>(frame.prims().size());
    inspector.recordFrameSample(sample);
    const devtools::FrameProfiler& profiler = inspector.profiler();
    require(profiler.size() == 1 && profiler.latest().primCount == sample.primCount,
            "Inspector frame sample");
}

void checkUi(ui::UiContext& ctx) {
    ui::OverlayStack root;
    root.role = ui::SemanticRole::Window;
    root.semanticId = "sdk/window";
    root.add(ui::dsl::col(ui::dsl::label("Document").id("sdk/title"),
                          ui::dsl::button("Save", ui::ButtonVariant::Primary).id("sdk/save"))
                 .id("sdk/body").gap(12.f).padding(16.f).build());

    gfx::DrawList frame;
    ctx.RenderFrame(root, frame, static_cast<float>(width), static_cast<float>(height), 1.f);
    const std::shared_ptr<const ui::SemanticSnapshot> snapshot = ctx.semanticSnapshot();
    require(snapshot && !snapshot->nodes.empty() && !frame.prims().empty(), "Render UI");
    gfx::SoftwareBackend backend;
    require(backend.resize(width, height, gfx::FramebufferFormat::RGBA8), "Resize UI framebuffer");
    backend.render(frame, ctx.glyphs.atlas, ctx.sprites.atlas, ui::UiContext::rgba(ctx.theme.window));
    const auto audit = agent::auditPassive(frame, *snapshot, backend.pixels(), width, height, &ctx);
    if (!audit.passed || !audit.violations.empty())
        throw std::runtime_error(audit.toJson().serialize());
    checkSnapshot(snapshot, frame);
    checkPresentation(ctx, frame);
}

void checkDockAndDialogs() {
    dock::DockWorkspace workspace;
    require(workspace.addPanel("editor", "Editor", ui::dsl::label("Page").build()), "Add panel");
    const auto saved = workspace.saveLayoutJsonString();
    dock::DockWorkspace restored;
    require(restored.registerPanel("editor", "Editor", ui::dsl::label("Page").build()),
            "Register panel for restore");
    require(restored.restoreLayoutJson(saved) && restored.isPanelDocked("editor") &&
            restored.saveLayoutJsonString() == saved, "Restore dock layout");

    dialogs::ColorPickerDialog colors;
    dialogs::FontPickerDialog fonts;
    require(colors.setHex("#336699") && !colors.setHex("#xyz"), "Color input");
    require(fonts.selectedFont().sizePt > 0.f, "Font picker size");
}

void checkDocument(const ui::UiContext& ctx) {
    const richtext::RichDocument doc = html::parseHtml("<p>Hello <strong>Nuski</strong></p>");
    require(doc.plainText() == "Hello Nuski", "HTML text");
    const richtext::RichLayout layout =
        richtext::RichLayoutEngine::layout(doc, ctx.fontCollection(false), 320.f);
    require(layout.height() > 0.f && !layout.lines().empty() &&
            layout.findText("Nuski").size() == 1, "Rich text layout");
}

void checkEditingText() {
    const editing::Selection reversed{3, 0};
    require(reversed.start() == 0, "Editing selection start");
    require(reversed.end() == 3, "Editing selection end");
    require(!reversed.empty(), "Editing selection non-empty");

    const auto planned = editing::plan("one two three", {{{8, 13}, "c"}, {reversed, "a"}});
    require(planned.start == 0 && planned.end == 13, "Editing splice range");
    require(planned.text == "a two c", "Editing splice text");
    require(planned.carets.size() == 2, "Editing splice caret count");
    require(planned.carets.back() == editing::Selection{7, 7}, "Editing splice caret");
    require(editing::transformLines("b\na\nb\n", editing::LineAction::Unique) == "b\na\n",
            "Editing line transform");

    editing::Lines lines;
    lines.reset("alpha\nbeta\n");
    require(lines.count() == 3 && lines.start(1) == 6, "Editing initial lines");
    require(lines.lineAt(7) == 1, "Editing initial lineAt");
    lines.replace(6, 10, "gamma\ndelta");
    require(lines.count() == 4 && lines.start(2) == 12, "Editing updated lines");
    require(lines.lineAt(12) == 2, "Editing updated lineAt");
}

void checkEditingPages() {
    editing::PieceBuffer buffer(11);
    buffer.replace(5, 11, " nuski");
    require(buffer.size() == 11, "PieceBuffer size");
    require(buffer.spans().size() == 2, "PieceBuffer span count");
    require(buffer.spans()[0].original(), "PieceBuffer original span");
    require(buffer.spans()[0].length == 5, "PieceBuffer original length");
    require(!buffer.spans()[1].original(), "PieceBuffer inserted span");
    require(buffer.spans()[1].text == " nuski", "PieceBuffer inserted text");

    const auto slice = buffer.range(3, 8);
    require(slice.size() == 2, "PieceBuffer range size");
    require(slice[0].offset == 3 && slice[0].length == 2, "PieceBuffer range original");
    require(slice[1].text == " nu", "PieceBuffer range inserted");

    const std::string_view pagedSource = "line1\nline2\n";
    const auto page = editing::TextPage::load(
        static_cast<std::uint64_t>(pagedSource.size()), 0,
        [pagedSource](std::uint64_t offset, std::uint64_t count) {
            return std::string(pagedSource.substr(static_cast<std::size_t>(offset),
                                                  static_cast<std::size_t>(count)));
        });
    require(page.start == 0 && page.end == pagedSource.size(), "TextPage bounds");
    require(page.text == pagedSource, "TextPage content");
    require(editing::TextPage::boundary("abc\ndef") == 4, "TextPage boundary");
}

void checkEditingCheckpoint() {
    const auto dir = fs::temp_directory_path() / ("nuski-sdk-ckpt-" + core::uuidV4());
    require(fs::create_directory(dir), "Create checkpoint directory");
    std::error_code ec;
    try {
        const auto path = dir / "draft.ckpt";
        const editing::Checkpoint checkpoint(path, 1024);
        checkpoint.write("v1", "first");
        checkpoint.write("v2", "second");
        const auto latest = checkpoint.read();
        require(latest.has_value() && !latest->recovered, "Checkpoint read");
        require(latest->metadata == "v2", "Checkpoint metadata");
        require(latest->text == "second", "Checkpoint text");
        {
            std::ofstream corrupt(path, std::ios::binary);
            corrupt << "corrupt";
        }
        const auto fallback = checkpoint.read();
        require(fallback.has_value() && fallback->recovered, "Checkpoint recovery");
        require(fallback->text == "first", "Checkpoint backup content");
        checkpoint.clear();
        require(!checkpoint.exists(), "Checkpoint clear");
    } catch (...) {
        fs::remove_all(dir, ec);
        throw;
    }
    fs::remove_all(dir, ec);
}

void checkEditing() {
    checkEditingText();
    checkEditingPages();
    checkEditingCheckpoint();
}

void checkEditorRowAndViewport(const ui::UiContext& ctx) {
    const auto& fonts = ctx.fontCollection(false);
    require(!gfx::EditorRow::shape("plain ascii", fonts, 14.0, 2.0).has_value(),
            "EditorRow skips ASCII fast path");
    const std::string_view sample = "Nuski\xe2\x80\x94" "edit";
    const auto row = gfx::EditorRow::shape(sample, fonts, 14.0, 2.0);
    require(row.has_value(), "EditorRow shapes complex UTF-8");
    const double startX = row->caret(0);
    const double midX = row->caret(5);
    const double endX = row->caret(sample.size());
    require(startX >= 0.0 && midX > startX, "EditorRow caret advance");
    require(endX > midX, "EditorRow end caret");
    require(row->hit(0.0) == 0, "EditorRow hit start");
    require(row->hit(endX + 10.0) == sample.size(), "EditorRow hit end");
    require(row->step(0, false) == 1, "EditorRow step right");
    require(row->step(1, true) == 0, "EditorRow step left");
    const auto rects = row->selection(0, 5);
    require(!rects.empty(), "EditorRow selection rects");
    require(rects.front().x1 > rects.front().x0, "EditorRow selection width");

    richtext::BlockViewport viewport;
    const double estimates[] = {20.0, 0.0, 30.0, 40.0};
    viewport.reset(estimates);
    require(viewport.size() == 4, "BlockViewport size");
    require(viewport.height() == 90.0, "BlockViewport initial height");
    require(viewport.top(3) == 50.0, "BlockViewport initial top");
    require(viewport.blockAt(25.0) == 2, "BlockViewport blockAt");
    viewport.measure(2, 45.0);
    require(viewport.extent(2) == 45.0, "BlockViewport updated extent");
    require(viewport.top(3) == 65.0, "BlockViewport updated top");
    require(viewport.height() == 105.0, "BlockViewport updated height");
    const auto range = viewport.visible(20.0, 50.0);
    require(range.first == 2 && range.end == 4, "BlockViewport visible range");
}

void checkCanvasAndPdf(ui::UiContext& ctx) {
    gfx::DrawList drawing;
    gfx::Painter painter(drawing);
    const gfx::RectF viewport{0.f, 0.f, 32.f, 32.f};
    painter.fillRoundedRect(viewport, {}, {255, 255, 255, 255});
    {
        canvas::Canvas2D surface(painter, ctx.glyphs.atlas, ctx.sprites.atlas, viewport);
        surface.roundedRect({4.f, 4.f, 24.f, 24.f}, 3.f);
        require(surface.fill(gfx::Rgba8{0, 64, 128, 255}), "Canvas fill");
    }
    gfx::SoftwareBackend backend;
    require(backend.resize(32, 32, gfx::FramebufferFormat::RGBA8), "Resize canvas framebuffer");
    backend.render(drawing, ctx.glyphs.atlas, ctx.sprites.atlas);
    const auto pixels = backend.pixels();
    require(pixels.size() == 32 * 32 * 4, "Canvas framebuffer size");
    constexpr std::size_t center = (16 * 32 + 16) * 4;
    require(pixels[center] == 0 && pixels[center + 1] == 64 &&
            pixels[center + 2] == 128 && pixels[center + 3] == 255, "Canvas center RGBA");
    const gfx::Image image{32, 32, {pixels.begin(), pixels.end()}};
    const auto decoded = canvas::decodeQoi(canvas::encodeQoi(image));
    require(decoded && decoded->width == image.width && decoded->height == image.height &&
            decoded->pixels == image.pixels, "QOI round trip");

    pdf::PdfDocument document;
    document.addDrawListPage(viewport.width, viewport.height, drawing);
    const auto bytes = document.finalize();
    require(!bytes.empty(), "Empty PDF");
    const std::string_view output(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    require(output.starts_with("%PDF-") && output.ends_with("%%EOF\n"), "PDF markers");
}

void checkStore() {
    require(store::crc32c("123456789") == 0xe3069283u, "CRC32C");
    const auto dir = fs::temp_directory_path() / ("nuski-sdk-" + std::to_string(std::random_device{}()));
    require(fs::create_directory(dir), "Create store directory");
    std::error_code ec;
    try {
        const auto wal = dir / "test.wal";
        {
            store::Store db(wal);
            store::Transaction tx;
            tx.put("document", "saved");
            db.commit(tx);
        }
        store::Store reopened(wal);
        require(reopened.snapshot().get("document") == "saved", "Store recovery");
    } catch (...) {
        fs::remove_all(dir, ec);
        throw;
    }
    fs::remove_all(dir, ec);
}

class MemoryTransport final : public net::Transport {
public:
    explicit MemoryTransport(std::string& output) : output_(output) {}
    int fd() const noexcept override { return 41; } // Synthetic headless descriptor.

    net::Io write(std::string_view bytes) override {
        output_.append(bytes);
        return {static_cast<std::ptrdiff_t>(bytes.size())};
    }

    net::Io read(std::span<char> destination) override {
        const auto count = input_.copy(destination.data(), destination.size());
        input_.remove_prefix(count);
        return {static_cast<std::ptrdiff_t>(count)};
    }

private:
    std::string& output_;
    std::string_view input_ = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nOK";
};

void checkHttp() {
    HeadlessEventLoop loop;
    std::string sent;
    bool received = false;
    net::Client client(loop, std::make_unique<MemoryTransport>(sent), "sdk.invalid");
    net::Request request;
    request.target = "/status";
    require(client.request(request, [&received](net::Response response, std::string error) {
        received = error.empty() && response.status == 200 && response.body == "OK";
    }), "Start HTTP request");
    loop.run();
    require(received && sent.starts_with("GET /status HTTP/1.1\r\n"), "In-memory HTTP exchange");
}

void appendLe16(std::vector<std::uint8_t>& out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((value >> 8u) & 0xFFu));
}

void appendLe32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>(value & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((value >> 8u) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((value >> 16u) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((value >> 24u) & 0xFFu));
}

void appendTag(std::vector<std::uint8_t>& out, std::string_view tag) {
    for (const char ch : tag) {
        out.push_back(static_cast<std::uint8_t>(ch));
    }
}

std::vector<std::uint8_t> makeSampleWavBytes(std::uint32_t frames) {
    constexpr std::uint16_t channels = 2u;
    constexpr std::uint16_t bitsPerSample = 16u;
    constexpr std::uint16_t blockAlign = channels * (bitsPerSample / 8u);
    const std::uint32_t dataBytes = frames * static_cast<std::uint32_t>(blockAlign);
    std::vector<std::uint8_t> wav;
    wav.reserve(44u + dataBytes);
    appendTag(wav, "RIFF");
    appendLe32(wav, 36u + dataBytes);
    appendTag(wav, "WAVEfmt ");
    appendLe32(wav, 16u);
    appendLe16(wav, 1u);
    appendLe16(wav, channels);
    appendLe32(wav, audio::kDefaultSampleRate);
    appendLe32(wav, audio::kDefaultSampleRate * static_cast<std::uint32_t>(blockAlign));
    appendLe16(wav, blockAlign);
    appendLe16(wav, bitsPerSample);
    appendTag(wav, "data");
    appendLe32(wav, dataBytes);
    for (std::uint32_t i = 0u; i < frames; ++i) {
        const auto sample = static_cast<std::uint16_t>((i & 1u) == 0u ? 16384u : 49152u);
        appendLe16(wav, sample);
        appendLe16(wav, sample);
    }
    return wav;
}

void checkAudio() {
    constexpr std::uint32_t frames = 64u;
    const auto wavBytes = makeSampleWavBytes(frames);
    auto clip = audio::decodeWav(wavBytes);
    require(clip.has_value() && !clip->empty() && clip->frameCount() == frames, "Decode WAV");

    audio::AudioMixer mixer;
    const audio::ClipId clipId = mixer.registerClip(std::move(*clip));
    require(clipId != audio::kInvalidClipId && mixer.hasClip(clipId) && mixer.clipCount() == 1u,
            "Register audio clip");
    const audio::VoiceId voiceId = mixer.play(clipId, audio::PlayOptions{});
    require(voiceId != audio::kInvalidVoiceId, "Play voice");

    constexpr std::uint32_t renderCount = 32u;
    std::array<float, renderCount * 2u> stereo{};
    mixer.renderFrames(stereo, renderCount);
    require(mixer.activeVoiceCount() == 1u, "Active voice after render");
    const bool nonZero = std::any_of(stereo.begin(), stereo.end(),
                                     [](float sample) { return sample != 0.0f; });
    require(nonZero, "Audio mixer rendered samples");
    require(audio::AudioMixer::softLimit(0.0f) == 0.0f &&
                audio::AudioMixer::softLimit(2.0f) <= 1.0f,
            "Audio softLimit");
}

void checkHolo(ui::UiContext& ctx) {
    const holo::DraftingPalette palette = holo::draftingPaletteFromTheme(ctx.theme);
    holo::HoloFb fb;
    fb.resizeClear(64u, 32u);
    fb.fillBg(palette.paper);
    holo::penLineAA(fb, 4.0f, 4.0f, 60.0f, 28.0f, palette.ink, holo::PenNib::Fine);
    require(!fb.empty() && fb.width() == 64u && fb.height() == 32u, "HoloFb dimensions");
    const auto px = fb.pixels();
    require(px.size() == 64u * 32u * 4u, "HoloFb pixel size");

    holo::AnnotationList list;
    list.addLabel(8.0f, 8.0f, "SDK", ctx.theme.text);
    require(!list.empty() && list.labels.size() == 1u, "AnnotationList addLabel");

    holo::HoloViewport viewport;
    viewport.semanticId = "sdk/holo";
    viewport.setStreamKey("sdk/holo");
    bool rendered = false;
    viewport.onRenderAnnotated = [&rendered, &palette, &ctx](
                                     holo::HoloFb& target, holo::AnnotationList& annotations,
                                     const holo::ViewportState&) {
        rendered = true;
        target.fillBg(palette.paper);
        holo::penLineAA(target, 2.0f, 2.0f, 60.0f, 30.0f, palette.ink, holo::PenNib::Fine);
        annotations.addLabel(6.0f, 6.0f, "HOLO", ctx.theme.text);
    };
    gfx::DrawList drawList;
    ctx.RenderFrame(viewport, drawList, 128.0f, 96.0f, 1.0f);
    require(rendered && viewport.uploadCount() >= 1u && !viewport.annotations().empty() &&
                !drawList.prims().empty(),
            "HoloViewport annotated render");
}
} // namespace

int main() {
    try {
        checkCore();
        checkLocaleAndDesktop();
        checkEditing();
        checkAudio();
        checkStore();
        checkHttp();
        checkDockAndDialogs();
        nuski::ui::UiContext ctx(systemFace(), nuski::themeTokens(nuski::Theme::Daylight));
        checkDocument(ctx);
        checkEditorRowAndViewport(ctx);
        checkCanvasAndPdf(ctx);
        checkHolo(ctx);
        checkUi(ctx);
        std::cout << "All 22 Nuski SDK modules passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Nuski SDK check failed: " << error.what() << '\n';
        return 1;
    }
}
