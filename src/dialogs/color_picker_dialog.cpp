// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/dialogs/color_picker_dialog.h>

#include <nuski/ui/desktop_controls.h>
#include <nuski/ui/text_controls.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <string>

namespace nuski::dialogs {
using namespace ui;
namespace {
constexpr Color white{255, 255, 255};

struct Hsv {
    float h{}, s{}, v{}; // All channels normalized to [0, 1].
};

Hsv toHsv(Color c, float lastHue) {
    const float hi = std::max({c.r, c.g, c.b});
    const float span = hi - std::min({c.r, c.g, c.b});
    if (!span) return {lastHue, 0, hi / 255};
    float h;
    if (hi == c.r) h = (c.g - c.b) / span;
    else if (hi == c.g) h = 2 + (c.b - c.r) / span;
    else h = 4 + (c.r - c.g) / span;
    return {(h < 0 ? h + 6 : h) / 6, span / hi, hi / 255};
}

Color rgb(Hsv hsv, std::uint8_t alpha = 255) {
    const auto channel = [&](float offset) {
        const float k = std::fmod(offset + hsv.h * 6, 6.f);
        const float amount = std::clamp(std::min(k, 4 - k), 0.f, 1.f);
        return static_cast<std::uint8_t>(std::lround(255 * hsv.v * (1 - hsv.s * amount)));
    };
    return {channel(5), channel(3), channel(1), alpha};
}

std::string hexText(Color color, bool alpha) {
    constexpr char digits[] = "0123456789ABCDEF";
    std::string result = "#";
    for (auto byte : {color.r, color.g, color.b, color.a}) {
        result += digits[byte >> 4];
        result += digits[byte & 15];
    }
    if (!alpha) result.resize(7);
    return result;
}

std::optional<Color> parseHex(std::string_view text) {
    if ((text.size() != 7 && text.size() != 9) || text.front() != '#') return {};
    std::uint32_t n{};
    const auto end = text.data() + text.size();
    auto [ptr, error] = std::from_chars(text.data() + 1, end, n, 16);
    if (error != std::errc{} || ptr != end) return {};
    if (text.size() == 7) n = (n << 8) | 255;
    return Color{std::uint8_t(n >> 24), std::uint8_t(n >> 16), std::uint8_t(n >> 8), std::uint8_t(n)};
}

std::string ratioText(double ratio) {
    char buffer[24];
    auto result = std::to_chars(buffer, buffer + sizeof buffer, ratio, std::chars_format::fixed, 2);
    return std::string(buffer, result.ptr) + ":1";
}

class Swatch final : public Button {
public:
    explicit Swatch(Color color) : Button(hexText(color, false)), color_(color) {
        preferred = {32, 28};
        flexGrow = 1;
        tooltip = accessibleName;
        semanticId = "color/swatch/" + accessibleName.substr(1);
    }
    void paint(Painter& p, UiContext& c) override {
        c.surface(p, inset(bounds, 1, 1), color_, c.controlRadius(5), hovered ? c.theme.focusRing : c.theme.borderStrong);
    }
private:
    Color color_;
};
} // namespace

class ColorPickerDialog::Sample final : public Widget {
public:
    Sample() : Widget(SemanticRole::Image, "Selected color") {
        preferred = {64, 28};
        semanticId = "color/sample";
    }

    Color color;
    std::optional<Color> background;

    void paint(Painter& p, UiContext& c) override {
        c.fill(p, bounds, background.value_or(white));
        if (!background) {
            const float w = bounds.width / 8, h = bounds.height / 4;
            for (int y = 0; y < 4; ++y)
                for (int x = y % 2; x < 8; x += 2)
                    c.fill(p, {bounds.x + x * w, bounds.y + y * h, w, h}, {192, 192, 192});
        }
        c.fill(p, bounds, color);
        c.outline(p, bounds, c.theme.borderStrong);
    }
};

class ColorPickerDialog::Field final : public Widget {
public:
    explicit Field(bool hue) : Widget(SemanticRole::Slider, hue ? "Hue" : "Saturation and value"),
                               hue_(hue) {
        semanticId = hue ? "color/hue" : "color/sv";
        preferred.height = hue ? 24.f : 160.f;
        states.focusable = true;
    }

    Hsv hsv;
    Signal<Hsv> changed;

    void paint(Painter& p, UiContext& c) override {
        const auto box = c.physical(bounds);
        const float left = std::floor(box.x);
        const float width = std::max(1.f, std::ceil(box.right()) - left);
        // Align adjacent gradient strips to device pixels, including at fractional scales.
        const int count = static_cast<int>(std::min(width, 1024.f));
        for (int i = 0; i < count; ++i) {
            const float f = float(i) / std::max(1, count - 1);
            const Color top = hue_ ? rgb({f, 1, 1}) : rgb({hsv.h, f, 1});
            const float start = std::round(i * width / count);
            const float end = std::round((i + 1) * width / count);
            p.fillVerticalGradient({left + start, box.y, end - start, box.height}, {}, c.rgba(top),
                                   c.rgba(hue_ ? top : Color{}));
        }
        const float x = bounds.x + bounds.width * (hue_ ? hsv.h : hsv.s);
        const float y = bounds.y + bounds.height * (hue_ ? 0.5f : 1 - hsv.v);
        c.outline(p, {x - 7, y - 7, 14, 14}, {}, 7, 2);
        c.outline(p, {x - 5, y - 5, 10, 10}, white, 5, 2);
    }

    bool onPointer(const PointerButtonEvent& e, UiContext&) override {
        if (e.button != MouseButton::Left) return false;
        states.pressed = e.pressed;
        if (e.pressed) update(e.x, e.y);
        return true;
    }
    bool onMove(const PointerMoveEvent& e, UiContext&) override {
        if (!states.pressed) return false;
        update(e.x, e.y);
        return true;
    }
    bool onKey(const KeyEvent& e, UiContext&) override {
        int x = (e.key == Key::Right) - (e.key == Key::Left);
        int y = (e.key == Key::Up) - (e.key == Key::Down);
        if (!x && !y) return false;
        if (hue_) hsv.h = std::clamp(hsv.h + (x + y) / 360.f, 0.f, 1.f);
        else {
            hsv.s = std::clamp(hsv.s + x * 0.01f, 0.f, 1.f);
            hsv.v = std::clamp(hsv.v + y * 0.01f, 0.f, 1.f);
        }
        changed.emit(hsv);
        return true;
    }

private:
    bool hue_;
    void update(float x, float y) {
        if (bounds.empty() || !std::isfinite(x) || !std::isfinite(y)) return;
        float f = std::clamp((x - bounds.x) / bounds.width, 0.f, 1.f);
        if (hue_) hsv.h = f;
        else {
            hsv.s = f;
            hsv.v = std::clamp(1 - (y - bounds.y) / bounds.height, 0.f, 1.f);
        }
        changed.emit(hsv);
    }
};

ColorPickerDialog::ColorPickerDialog(Color initial) : ModalDialog("Choose color") {
    semanticId = "color";
    preferred.width = 464;
    plane_ = &body.emplace<Field>(false);
    hue_ = &body.emplace<Field>(true);
    initialFocus = WeakRef<Widget>(*plane_);
    for (auto* field : {plane_, hue_}) {
        keep(field->changed.connect(WeakRef(*this), [](ColorPickerDialog& d, Hsv hsv) {
            d.plane_->hsv = hsv;
            d.apply(rgb(hsv, d.color_.a), true);
        }));
    }
    addInputs();
    addSwatches();
    addActions();
    setColor(initial);
}

void ColorPickerDialog::addInputs() {
    auto& row = body.emplace<FlexBox>(Direction::Row, 6.f);
    row.align = Align::Center;
    constexpr std::array names{"Hex", "R", "G", "B"};
    constexpr std::array ids{"color/hex", "color/red", "color/green", "color/blue"};
    const auto self = WeakRef(*this);
    for (std::size_t i = 0; i < inputs_.size(); ++i) {
        row.emplace<Label>(names[i]);
        auto& input = row.emplace<LineEdit>();
        inputs_[i] = &input;
        input.accessibleName = names[i];
        input.semanticId = ids[i];
        input.preferred.width = i ? 52.f : 112.f;
        input.flexGrow = 1;
        keep(input.changed.connect(self, [i](ColorPickerDialog& d, const std::string& s) { d.edit(i, s); }));
        keep(input.enterPressed.connect(self, &ColorPickerDialog::acceptValid));
        keep(input.escapePressed.connect(self, &ColorPickerDialog::reject));
    }
    auto& opacity = body.emplace<FlexBox>(Direction::Row, 8.f);
    opacity.align = Align::Center;
    alphaToggle_ = &opacity.emplace<CheckBox>("Alpha");
    alphaToggle_->semanticId = "color/alpha-enabled";
    alpha_ = &opacity.emplace<Slider>(0.f, 255.f, 255.f, 1.f);
    alpha_->semanticId = "color/alpha";
    alpha_->accessibleName = "Alpha";
    alpha_->flexGrow = 1;
    sample_ = &opacity.emplace<Sample>();
    keep(alphaToggle_->toggled.connect(self, &ColorPickerDialog::setAlphaEnabled));
    keep(alpha_->valueChanged.connect(self, [](ColorPickerDialog& d, float a) {
        if (d.syncing_ || !d.alphaEnabled_) return;
        auto next = d.color_;
        next.a = static_cast<std::uint8_t>(a);
        d.apply(next, true);
    }));
}

void ColorPickerDialog::addSwatches() {
    auto& row = body.emplace<FlexBox>(Direction::Row, 6.f);
    constexpr Color presets[] = {{}, white, {128, 128, 128}, {220, 38, 38}, {245, 158, 11},
                                 {22, 163, 74}, {8, 145, 178}, {37, 99, 235}, {124, 58, 237}, {219, 39, 119}};
    for (auto color : presets) {
        auto& button = row.emplace<Swatch>(color);
        keep(button.clicked.connect(WeakRef(*this), [color](ColorPickerDialog& d) { d.setColor(color); }));
    }
}

void ColorPickerDialog::addActions() {
    const auto self = WeakRef(*this);
    contrastRow_ = &body.emplace<FlexBox>(Direction::Row, 8.f);
    contrastRow_->align = Align::Center;
    ratio_ = &contrastRow_->emplace<Label>();
    ratio_->semanticId = "color/contrast";
    ratio_->flexGrow = 1;
    badge_ = &contrastRow_->emplace<StatusPill>("Pass");
    badge_->semanticId = "color/badge";
    fix_ = &contrastRow_->emplace<Button>("Auto-Fix Contrast");
    fix_->semanticId = "color/fix";
    keep(fix_->clicked.connect(self, &ColorPickerDialog::autoFixContrast));
    auto& cancel = buttonBar.emplace<Button>("Cancel", ButtonVariant::Ghost);
    cancel.semanticId = "color/cancel";
    ok_ = &buttonBar.emplace<Button>("OK", ButtonVariant::Primary);
    ok_->semanticId = "color/accept";
    keep(cancel.clicked.connect(self, &ColorPickerDialog::reject));
    keep(ok_->clicked.connect(self, &ColorPickerDialog::acceptValid));
    keep(finished.connect(self, [](ColorPickerDialog& d, bool accepted) {
        if (accepted) d.colorAccepted.emit(d.color_);
    }));
}

bool ColorPickerDialog::onKey(const KeyEvent& e, UiContext& c) {
    if (e.key == Key::Return && !ok_->states.enabled) return true;
    return ModalDialog::onKey(e, c);
}

void ColorPickerDialog::acceptValid() {
    if (ok_->states.enabled) accept();
}

void ColorPickerDialog::edit(std::size_t index, std::string_view text) {
    if (syncing_) return;
    ok_->states.enabled = false;
    if (!index) {
        auto parsed = parseHex(text);
        if (parsed) apply(*parsed, false, inputs_[index]);
        return;
    }
    if (text.empty() || text.size() > 3) return;
    unsigned n{};
    const auto end = text.data() + text.size();
    auto [ptr, error] = std::from_chars(text.data(), end, n);
    if (error != std::errc{} || ptr != end || n > 255) return;
    Color next = color_;
    std::array channels{&next.r, &next.g, &next.b};
    *channels[index - 1] = static_cast<std::uint8_t>(n);
    apply(next, false, inputs_[index]);
}

bool ColorPickerDialog::setHex(std::string_view hex) {
    const auto parsed = parseHex(hex);
    if (!parsed) return false;
    setColor(*parsed);
    return true;
}

void ColorPickerDialog::setAlphaEnabled(bool enabled) {
    if (syncing_) return;
    alphaEnabled_ = enabled;
    Color next = color_;
    if (!enabled) next.a = 255;
    apply(next, true);
}

void ColorPickerDialog::setColor(Color color) {
    apply(color, false);
}

void ColorPickerDialog::apply(Color color, bool fromField, LineEdit* source) {
    const bool changed = color_ != color;
    color_ = color;
    if (color.a != 255) alphaEnabled_ = true;
    // Keep continuous coordinates even when RGB8 rounds to gray or black.
    if (!fromField) plane_->hsv = toHsv(color, plane_->hsv.h);
    hue_->hsv = plane_->hsv;
    const auto hsv = plane_->hsv;
    hue_->value = std::to_string(std::lround(hsv.h * 360));
    plane_->value = std::to_string(std::lround(hsv.s * 100)) + "% / " +
                    std::to_string(std::lround(hsv.v * 100)) + "%";
    syncInputs(source);
    updateContrast();
    if (changed) colorChanged.emit(color);
}

void ColorPickerDialog::syncInputs(LineEdit* source) {
    syncing_ = true;
    const std::array values{hexText(color_, alphaEnabled_), std::to_string(color_.r),
                            std::to_string(color_.g), std::to_string(color_.b)};
    for (std::size_t i = 0; i < inputs_.size(); ++i) {
        if (source != inputs_[i] && inputs_[i]->text() != values[i]) inputs_[i]->setText(values[i]);
    }
    alphaToggle_->setChecked(alphaEnabled_);
    alpha_->states.enabled = alphaEnabled_;
    alpha_->setValue(color_.a);
    ok_->states.enabled = true;
    syncing_ = false;
}

void ColorPickerDialog::setContrastTarget(Color bg, double minRatio) {
    bg.a = 255;
    background_ = bg;
    minimum_ = std::isfinite(minRatio) ? std::clamp(minRatio, 1., 21.) : 4.5;
    updateContrast();
}

void ColorPickerDialog::clearContrastTarget() {
    background_.reset();
    updateContrast();
}

std::optional<double> ColorPickerDialog::contrastRatio() const noexcept {
    if (!background_) return {};
    return contrast(blend(color_, *background_), *background_);
}

void ColorPickerDialog::updateContrast() {
    sample_->color = color_;
    sample_->background = background_;
    sample_->value = hexText(color_, alphaEnabled_);
    const auto ratio = contrastRatio();
    contrastRow_->visible = ratio.has_value();
    if (!ratio) return;
    const bool pass = *ratio >= minimum_;
    ratio_->accessibleName = "WCAG " + ratioText(*ratio);
    badge_->accessibleName = pass ? "Pass" : "Fail";
    badge_->tone = pass ? StatusPill::Tone::Success : StatusPill::Tone::Danger;
    fix_->states.enabled = !pass;
}

void ColorPickerDialog::autoFixContrast() {
    if (!background_ || !fix_->states.enabled) return;
    // Use the displayed color as the opaque starting point, including for zero alpha.
    setColor(ensureContrast(blend(color_, *background_), *background_, minimum_));
}
} // namespace nuski::dialogs
