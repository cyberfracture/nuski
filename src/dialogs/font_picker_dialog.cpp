// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/dialogs/font_picker_dialog.h>

#include <nuski/core/unicode_norm.h>
#include <nuski/gfx/font.h>
#include <nuski/gfx/text_layout.h>
#include <nuski/ui/rich_controls.h>
#include <nuski/ui/text_controls.h>
#include <nuski/ui/virtual_list.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <optional>
#include <string_view>
#include <tuple>
#include <utility>

namespace nuski::dialogs {
using namespace ui;
namespace {
bool validText(std::string_view text) {
    return text.find('\0') == text.npos && core::isValidUtf8(text);
}

std::optional<gfx::FontFace> loadFace(const std::string& path, std::uint32_t index) {
    if (path.empty() || !validText(path)) return {};
    std::error_code ec;
    const std::filesystem::path file(std::u8string(path.begin(), path.end()));
    if (!std::filesystem::is_regular_file(file, ec)) return {};
    return gfx::FontFace::loadFile(file, index);
}

std::vector<FontOption> systemFonts() {
    std::vector<FontOption> result;
    for (const auto& font : gfx::discoverSystemFonts()) {
        const auto path = font.path.u8string();
        result.push_back({font.names.family, std::string(path.begin(), path.end()), false,
                          font.names.weight, font.face_index, font.names.italic});
    }
    return result;
}

bool isMonospace(const FontOption& option) {
    const auto face = loadFace(option.path, option.faceIndex);
    if (!face) return false;
    const auto narrow = face->glyphId(U'i');
    const auto wide = face->glyphId(U'W');
    return narrow && wide && face->glyphMetrics(narrow).advance == face->glyphMetrics(wide).advance;
}

// Probe once per family, only when the user first requests the monospace filter.
void classifyFamilies(std::vector<FontOption>& fonts) {
    std::string_view family;
    bool mono = false;
    for (auto& font : fonts) {
        if (font.family != family) {
            family = font.family;
            mono = isMonospace(font);
        }
        font.monospace = mono;
    }
}

bool matches(const FontOption& option, bool mono, std::string_view query) {
    return (!mono || option.monospace) &&
           (query.empty() || core::caseFold(option.family).find(query) != std::string::npos);
}

bool requestedFamily(const FontOption& option, const FontSelection& desired) {
    if (!desired.family.empty()) return option.family == desired.family;
    return !desired.path.empty() && option.path == desired.path;
}

int rankFace(const FontOption& option, const FontSelection& desired) {
    if (!desired.path.empty() && desired.path == option.path && desired.faceIndex == option.faceIndex)
        return -1;
    return std::abs(int(option.weight) - desired.weight) * 2 + int(option.italic);
}

void populate(VirtualList& list, std::vector<VirtualList::Item> items, std::size_t index) {
    list.setItems(std::move(items));
    list.select(index);
    // Before layout, VirtualList::select would reveal against a zero-height viewport.
    if (list.bounds.empty()) list.scrollTo(float(index) * list.compactStride);
}

VirtualList& addList(FlexBox& row, const char* name, const char* id, float width) {
    auto& column = row.emplace<FlexBox>(Direction::Column, 4.f);
    column.flexGrow = 1;
    column.emplace<Label>(name, 13.f, true);
    auto& list = column.emplace<VirtualList>();
    list.semanticId = id;
    list.accessibleName = name;
    list.preferred = {width, 168};
    list.flexGrow = 1;
    list.reorderable = false;
    list.setMode(VirtualList::Mode::Compact);
    return list;
}
} // namespace

// Keep only the current run. Browsing fonts must not install fallback faces
// into shared text resources or retain all previously previewed font files.
class FontPickerDialog::Specimen final : public Widget {
public:
    Specimen() : Widget(SemanticRole::Label, "Font preview") {
        semanticId = "font/specimen";
        preferred.height = 96;
    }

    void update(const FontSelection& next) {
        if (next.path != font_.path || next.faceIndex != font_.faceIndex) {
            face_ = loadFace(next.path, next.faceIndex);
            pixels_ = 0;
        }
        font_ = next;
        if (font_.family.empty()) value = "No matching fonts";
        else if (!face_) value = "Preview unavailable";
        else value = "Aa Bb 0123  The quick brown fox";
    }

    void paint(Painter& p, UiContext& c) override {
        c.surface(p, bounds, c.theme.surfaceSunken, 6, c.theme.border);
        const auto area = inset(bounds, 10, 4);
        if (!face_) {
            c.text(p, area, value, c.theme.textSecondary, 14, true);
            return;
        }
        const float px = std::clamp(font_.sizePt * (96.f / 72.f) * c.scale, 1.f, 256.f);
        auto& atlas = c.glyphs.atlas;
        if (px != pixels_ || atlas.identity() != atlasId_ || expired(atlas)) rasterize(atlas, px);
        const auto box = c.physical(area);
        p.pushClip(box);
        for (const auto& glyph : glyphs_) {
            auto b = glyph.box;
            b.x += std::round(box.x);
            b.y += std::round(box.y + box.height * 0.5f + px * 0.33f);
            p.drawGlyph(b, glyph.region, c.rgba(c.theme.text));
        }
        p.popClip();
    }

private:
    struct Glyph {
        RectF box;
        gfx::AtlasRegion region;
    };
    FontSelection font_;
    std::optional<gfx::FontFace> face_;
    std::vector<Glyph> glyphs_;
    float pixels_{};
    std::uint64_t atlasId_{};

    bool expired(const gfx::SkylineAtlas& atlas) const {
        return std::any_of(glyphs_.begin(), glyphs_.end(),
                           [&](const Glyph& glyph) { return !atlas.valid(glyph.region); });
    }

    void rasterize(gfx::SkylineAtlas& atlas, float px) {
        glyphs_.clear();
        pixels_ = px;
        atlasId_ = atlas.identity();
        float pen = 0;
        const auto run = gfx::TextLayout::shape(value, *face_, px);
        for (const auto& g : run.glyphs) {
            const float x = std::round(pen + g.offset_x / 64.f);
            pen += g.advance_26_6 / 64.f;
            if (!g.glyph_id) continue;
            const auto bitmap = face_->rasterize(g.glyph_id, px);
            if (bitmap.width <= 0 || bitmap.height <= 0) continue;
            auto region = atlas.allocate(unsigned(bitmap.width), unsigned(bitmap.height));
            if (!region || !atlas.write(*region, bitmap.alpha)) {
                pixels_ = 0;
                break;
            }
            glyphs_.push_back({{x + bitmap.bearing_x, -std::round(g.offset_y / 64.f) - bitmap.bearing_y,
                                float(bitmap.width), float(bitmap.height)}, *region});
        }
    }
};

FontPickerDialog::FontPickerDialog() : ModalDialog("Choose font") {
    semanticId = "font";
    preferred.width = 500;
    addFilters();
    auto& row = body.emplace<FlexBox>(Direction::Row, 12.f);
    row.flexGrow = 1;
    families_ = &addList(row, "Family", "font/families", 284);
    weights_ = &addList(row, "Weight", "font/weights", 136);
    auto self = WeakRef(*this);
    keep(families_->selectionChanged.connect(self, [](FontPickerDialog& d, const std::string&) {
        if (!d.syncing_) d.selectFamily(d.selection_);
    }));
    keep(weights_->selectionChanged.connect(self, [](FontPickerDialog& d, const std::string&) {
        if (!d.syncing_) d.selectFace(d.selection_);
    }));
    for (auto* list : {families_, weights_}) {
        keep(list->escaped.connect(self, &FontPickerDialog::reject));
        keep(list->activated.connect(self, [](FontPickerDialog& d, const std::string&, bool) {
            d.acceptValid();
        }));
    }
    addActions();
}

void FontPickerDialog::addFilters() {
    auto& row = body.emplace<FlexBox>(Direction::Row, 8.f);
    row.align = Align::Center;
    search_ = &row.emplace<LineEdit>();
    search_->semanticId = "font/search";
    search_->accessibleName = "Search fonts";
    search_->placeholder = "Search fonts";
    search_->clearable = true;
    search_->flexGrow = 1;
    initialFocus = WeakRef<Widget>(*search_);
    mono_ = &row.emplace<CheckBox>("Monospace only");
    mono_->semanticId = "font/monospace";
    auto self = WeakRef(*this);
    keep(search_->changed.connect(self, [](FontPickerDialog& d, const std::string&) {
        if (!d.syncing_) d.rebuild(d.selection_);
    }));
    keep(search_->enterPressed.connect(self, &FontPickerDialog::acceptValid));
    keep(search_->escapePressed.connect(self, &FontPickerDialog::reject));
    keep(mono_->toggled.connect(self, [](FontPickerDialog& d, bool) {
        if (!d.syncing_) d.rebuild(d.selection_);
    }));
}

void FontPickerDialog::addActions() {
    const auto self = WeakRef(*this);
    auto& row = body.emplace<FlexBox>(Direction::Row, 8.f);
    row.align = Align::Center;
    row.emplace<Label>("Size (pt)");
    size_ = &row.emplace<SpinBox>(8., 48., 14., 1., 1);
    size_->semanticId = "font/size";
    size_->accessibleName = "Size in points";
    keep(size_->valueChanged.connect(self, [](FontPickerDialog& d, double pt) {
        if (d.syncing_) return;
        auto next = d.selection_;
        next.sizePt = static_cast<float>(pt);
        d.publish(std::move(next));
    }));
    specimen_ = &body.emplace<Specimen>();
    auto& cancel = buttonBar.emplace<Button>("Cancel", ButtonVariant::Ghost);
    cancel.semanticId = "font/cancel";
    ok_ = &buttonBar.emplace<Button>("OK", ButtonVariant::Primary);
    ok_->semanticId = "font/accept";
    ok_->states.enabled = false;
    keep(cancel.clicked.connect(self, &FontPickerDialog::reject));
    keep(ok_->clicked.connect(self, &FontPickerDialog::acceptValid));
    keep(finished.connect(self, [](FontPickerDialog& d, bool accepted) {
        if (accepted && d.ok_->states.enabled) d.fontAccepted.emit(d.selection_);
    }));
}

SizeF FontPickerDialog::measure(float w, float h) {
    if (!loaded_) {
        discovering_ = true;
        setFonts(systemFonts());
        discovering_ = false;
    }
    return ModalDialog::measure(w, h);
}

bool FontPickerDialog::onKey(const KeyEvent& e, UiContext& c) {
    if (e.key == Key::Return && !ok_->states.enabled) return true;
    if (c.focused() == search_ && (e.key == Key::Up || e.key == Key::Down))
        return families_->onKey(e, c);
    return ModalDialog::onKey(e, c);
}

void FontPickerDialog::acceptValid() {
    if (ok_->states.enabled) accept();
}

void FontPickerDialog::setFonts(std::vector<FontOption> fonts) {
    loaded_ = true;
    classifyMono_ = discovering_;
    std::erase_if(fonts, [](const FontOption& f) {
        return f.family.empty() || !validText(f.family) || !validText(f.path);
    });
    std::stable_sort(fonts.begin(), fonts.end(), [](const auto& a, const auto& b) {
        return std::tie(a.family, a.weight, a.italic) < std::tie(b.family, b.weight, b.italic);
    });
    fonts_ = std::move(fonts);
    rebuild(selection_);
}

void FontPickerDialog::setSelection(FontSelection desired) {
    desired.sizePt = std::isfinite(desired.sizePt) ? std::clamp(desired.sizePt, 8.f, 48.f) : 14.f;
    syncing_ = true;
    size_->setValue(desired.sizePt);
    mono_->setChecked(desired.monospaceOnly);
    if (!search_->text().empty()) search_->setText({});
    syncing_ = false;
    if (loaded_) rebuild(std::move(desired));
    else publish(std::move(desired));
}

void FontPickerDialog::rebuild(FontSelection desired) {
    desired.monospaceOnly = mono_->states.checked;
    if (desired.monospaceOnly && classifyMono_) {
        classifyFamilies(fonts_);
        classifyMono_ = false;
    }
    const auto& text = search_->text();
    const auto query = validText(text) ? core::caseFold(text) : text;
    std::vector<VirtualList::Item> items;
    std::size_t index = 0;
    for (const auto& font : fonts_) {
        if (!matches(font, desired.monospaceOnly, query)) continue;
        if (items.empty() || items.back().title != font.family)
            items.push_back({font.family, font.family, {}});
        if (requestedFamily(font, desired)) index = items.size() - 1;
    }
    syncing_ = true;
    populate(*families_, std::move(items), index);
    syncing_ = false;
    selectFamily(std::move(desired));
}

void FontPickerDialog::selectFamily(FontSelection desired) {
    std::vector<VirtualList::Item> items;
    faces_.clear();
    std::size_t index = 0;
    for (std::size_t i = 0; i < fonts_.size(); ++i) {
        const auto& font = fonts_[i];
        if (font.family != families_->value || (desired.monospaceOnly && !font.monospace)) continue;
        if (faces_.empty() || rankFace(font, desired) < rankFace(fonts_[faces_[index]], desired))
            index = faces_.size();
        faces_.push_back(i);
        auto title = std::to_string(font.weight);
        if (font.italic) title += " Italic";
        items.push_back({std::to_string(i), std::move(title), {}});
    }
    syncing_ = true;
    populate(*weights_, std::move(items), index);
    syncing_ = false;
    selectFace(std::move(desired));
}

void FontPickerDialog::selectFace(FontSelection desired) {
    const auto index = weights_->currentIndex();
    if (index < faces_.size()) {
        const auto& font = fonts_[faces_[index]];
        desired.family = font.family;
        desired.path = font.path;
        desired.faceIndex = font.faceIndex;
        desired.weight = font.weight;
    } else {
        desired.family.clear();
        desired.path.clear();
        desired.faceIndex = 0;
    }
    publish(std::move(desired));
}

void FontPickerDialog::publish(FontSelection next) {
    const bool changed = next != selection_;
    selection_ = std::move(next);
    ok_->states.enabled = !selection_.family.empty();
    specimen_->update(selection_);
    if (changed && !discovering_) fontChanged.emit(selection_);
}
} // namespace nuski::dialogs
