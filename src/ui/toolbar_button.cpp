// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/toolbar_button.h>
#include <nuski/gfx/text_layout.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

namespace nuski::ui {
namespace {

bool validIcon(const gfx::Image& source) {
    const auto area = std::uint64_t{source.width} * source.height;
    return area && area <= 16777216 && source.pixels.size() == 4 * area;
}

// Walk both grids in lockstep. In common units one source cell spans 'dest'
// and one output cell spans 'source'. Each step exhausts at least one cell.
template<class Add>
void overlaps(unsigned source, unsigned dest, Add add) {
    unsigned i = 0, j = 0;
    unsigned left = dest, room = source;
    while (j < dest) {
        const unsigned length = std::min(left, room);
        add(i, j, length);
        left -= length;
        room -= length;
        if (!left) {
            ++i;
            left = dest;
        }
        if (!room) {
            ++j;
            room = source;
        }
    }
}

struct Dimensions {
    float button;
    float icon;
};

Dimensions dimensions(const UiContext* context) {
    if (context && context->compactMetrics()) return {29, 18};
    if (context && context->style.density == UiDensity::Comfortable) return {36, 22};
    return {32, 20};
}

Color iconColor(const ToolbarButton& button, const ThemeTokens& theme,
                const ButtonAppearance& face) {
    if (!button.interactive()) return theme.textDisabled;
    if (button.states.selected || !(button.tinted || button.hovered)) return face.text;
    // A ghost fill may be translucent. Measure contrast on the displayed
    // colors, including the two ends of a gradient on a raised button.
    const std::array surfaces{
        blend(face.fill, theme.window), blend(face.gradientTop, theme.window),
        blend(face.fill, theme.surface), blend(face.gradientTop, theme.surface),
        blend(face.fill, theme.surfaceRaised), blend(face.gradientTop, theme.surfaceRaised)};
    return ensureContrastOnAll(theme.accent, surfaces, 3.0);
}

} // namespace

gfx::MaskImage toolbarIconMask(const gfx::Image& source, unsigned pixels) {
    if (!pixels || pixels > 1024 || !validIcon(source)) return {};
    const auto longest = std::max(source.width, source.height);
    const auto fit = [=](unsigned side) {
        return std::max(1u, unsigned((std::uint64_t{pixels} * side + longest / 2) / longest));
    };
    gfx::MaskImage result{fit(source.width), fit(source.height), {}};
    std::vector<std::uint64_t> sums(result.width * result.height);
    overlaps(source.height, result.height, [&](unsigned row, unsigned y, unsigned rows) {
        const auto offset = row * source.width;
        overlaps(source.width, result.width, [&](unsigned col, unsigned x, unsigned cols) {
            const auto alpha = source.pixels[4 * (offset + col) + 3];
            sums[y * result.width + x] += std::uint64_t{alpha} * rows * cols;
        });
    });
    const auto weight = source.width * source.height;
    const bool reinforce = pixels <= 24 && pixels < longest;
    result.pixels.reserve(sums.size());
    for (auto sum : sums) {
        if (reinforce) sum += sum / 4;
        const auto alpha = (sum + weight / 2) / weight;
        result.pixels.push_back(static_cast<std::uint8_t>(std::min<std::uint64_t>(255, alpha)));
    }
    return result;
}

ToolbarButton::ToolbarButton(std::string name)
    : ToolButton(name.substr(0, gfx::nextGrapheme(name, 0)), name) {
    focusPolicy = FocusPolicy::KeyboardOnly;
    buttonSize = ButtonSize::Compact;
    flexShrink = 0;
}

void ToolbarButton::setIconImage(std::string key, gfx::Image image) {
    if (!validIcon(image)) {
        setMaskProvider({}, {});
        return;
    }
    setMaskProvider(std::move(key), [image = std::move(image)](unsigned pixels) {
        return toolbarIconMask(image, pixels);
    });
}

SizeF ToolbarButton::measure(float availableWidth, float availableHeight) {
    if (showTextBesideIcon) return ToolButton::measure(availableWidth, availableHeight);
    const auto side = dimensions(contextPtr()).button;
    return sized({side, side});
}

void ToolbarButton::paint(Painter& painter, UiContext& context) {
    variant = states.selected && interactive() ? ButtonVariant::Primary
             : framed ? ButtonVariant::Tonal : ButtonVariant::Ghost;
    if (showTextBesideIcon) return ToolButton::paint(painter, context);
    const auto face = paintBackground(painter, context);
    if (paintLoading(painter, context, face.text)) return;
    const float side = std::min({bounds.width, bounds.height, dimensions(&context).icon});
    const auto slot = inset(bounds, (bounds.width - side) * .5f, (bounds.height - side) * .5f);
    if (mask() && mask()->draw(painter, context, slot, iconColor(*this, context.theme, face))) return;
    const auto initial = std::string_view(accessibleName).substr(0, gfx::nextGrapheme(accessibleName, 0));
    context.text(painter, bounds, initial, face.text, 15, true);
}

} // namespace nuski::ui
