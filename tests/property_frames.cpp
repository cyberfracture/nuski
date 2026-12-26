// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "property_cases.h"

#include <nuski/gfx/software_backend.h>
#include <nuski/ui/controls.h>
#include <nuski/ui/ui_context.h>

#include <tuple>

namespace properties {
namespace {
using namespace nuski;
using namespace nuski::ui;

auto stateKey(const SemanticStates& s) {
    return std::tie(s.enabled, s.focusable, s.focused, s.checked, s.selected, s.expanded, s.pressed);
}

auto rectKey(const RectF& r) { return std::tie(r.x, r.y, r.width, r.height); }

auto metadata(const A11yNode& n) {
    return std::tie(n.semanticId, n.role, n.name, n.description, n.value, n.actions, n.range, n.text,
                    n.posInSet, n.setSize, n.level, n.rowKey, n.textTruncated, n.sensitive, n.tableCell);
}

// NodeIds and revisions are instance-local. Compare every edge by preorder index.
std::size_t indexOf(const SemanticSnapshot& tree, NodeId id) {
    if (!id) return tree.nodes.size();
    for (std::size_t i = 0; i < tree.nodes.size(); ++i)
        if (tree.nodes[i].id == id) return i;
    throw std::runtime_error("dangling accessibility reference");
}

void compare(const SemanticSnapshot& a, const SemanticSnapshot& b) {
    require(a.nodes.size() == b.nodes.size(), "snapshot size");
    require(indexOf(a, a.rootId) == indexOf(b, b.rootId), "root");
    require(indexOf(a, a.focusedId) == indexOf(b, b.focusedId), "focus");
    for (std::size_t i = 0; i < a.nodes.size(); ++i) {
        const auto& x = a.nodes[i];
        const auto& y = b.nodes[i];
        require(metadata(x) == metadata(y), "accessible metadata");
        require(stateKey(x.states) == stateKey(y.states), "accessible states");
        require(rectKey(x.bounds) == rectKey(y.bounds), "layout");
        require(rectKey(x.clippedBounds) == rectKey(y.clippedBounds), "clipping");
        require(indexOf(a, x.parentId) == indexOf(b, y.parentId), "parent");
        require(x.children.size() == y.children.size(), "child count");
        for (std::size_t j = 0; j < x.children.size(); ++j)
            require(indexOf(a, x.children[j]) == indexOf(b, y.children[j]), "child order");
    }
}

struct Row {
    FlexBox& box;
    Label& label;
    Button& button;

    explicit Row(FlexBox& root)
        : box(root.emplace<FlexBox>(Direction::Row, 4.f, 2.f)),
          label(box.emplace<Label>("Ready")), button(box.emplace<Button>("Apply")) {
        box.flexShrink = 0;
        label.flexGrow = 1;
        button.flexShrink = 0;
        // Exercise legacy collisions and fallback tags on real draws.
        button.semanticId = "duplicate";
    }
};

struct Scene {
    UiContext ctx;
    FlexBox root{Direction::Column, 2.f, 2.f};
    Row a{root}, b{root}, c{root};
    gfx::DrawList list;
    gfx::SoftwareBackend backend;
    Label* extra{};

    explicit Scene(const gfx::FontFace& font) : ctx(font) {}

    void configure(std::string_view state) {
        const auto on = [&](char op) { return std::count(state.begin(), state.end(), op) % 2 != 0; };
        a.label.accessibleName = on('a') ? "First very long caption for clipping" : "Ready";
        b.label.accessibleName = on('b') ? "Next" : "Ready";
        c.button.variant = on('c') ? ButtonVariant::Primary : ButtonVariant::Tonal;
        a.label.wordWrap = on('w');
        b.button.hovered = on('h');
        b.button.states.pressed = on('p');
        b.box.states.enabled = !on('d');
        b.box.layoutDirection = on('r') ? LayoutDirection::Rtl : LayoutDirection::Ltr;
        c.button.buttonStyleOverride = on('s') ? ButtonStylePreset::Pill : ButtonStylePreset::Classic;
        a.box.gap = on('g') ? 18.f : 4.f;
        a.label.fontSize = on('f') ? 19.f : 14.f;
        a.label.visible = !on('v');
        b.box.sensitiveData = on('u');
        updateTree(on('j'), on('i'), on('n'));
        viewport(on('t'), on('x'), on('l'));
    }

    void updateTree(bool focus, bool rename, bool insert) {
        ctx.focus(focus ? &a.button : nullptr, FocusReason::Keyboard);
        b.button.semanticId = rename ? "save" : "duplicate";
        if (insert && !extra) extra = &c.box.emplace<Label>("Extra");
        if (!insert && extra) {
            c.box.take(*extra);
            extra = nullptr;
        }
    }

    void viewport(bool dark, bool narrow, bool scaled) {
        ctx.theme = themeTokens(dark ? Theme::Midnight : Theme::Daylight);
        render(narrow ? 154u : 232u, scaled ? 1.5f : 1.f);
    }

    void render(unsigned width, float scale) {
        ctx.RenderFrame(root, list, static_cast<float>(width), 116, scale);
        require(backend.resize(static_cast<unsigned>(static_cast<float>(width) * scale),
                               static_cast<unsigned>(116 * scale)), "resize");
        backend.render(list, ctx.glyphs.atlas, ctx.sprites.atlas);
    }
};

void compare(const Scene& actual, const Scene& fresh) {
    require(std::ranges::equal(actual.backend.pixels(), fresh.backend.pixels()), "rendered pixels");
    const auto a = actual.ctx.semanticSnapshot(), b = fresh.ctx.semanticSnapshot();
    require(a && b, "missing snapshot");
    compare(*a, *b);
    const auto left = actual.list.prims(), right = fresh.list.prims();
    require(left.size() == right.size(), "primitive count");
    for (std::size_t i = 0; i < left.size(); ++i) {
        const auto tag = left[i].semantic_id;
        require(tag == right[i].semantic_id, "draw tag");
        if (!tag) continue;
        auto* x = actual.ctx.frameSemanticId(tag);
        auto* y = fresh.ctx.frameSemanticId(tag);
        require(x && y && indexOf(*a, x->nodeId) == indexOf(*b, y->nodeId), "draw owner");
    }
}

} // namespace

void frames(const nuski::gfx::FontFace& font, std::string_view tape) {
    Scene actual(font);
    actual.configure({});
    actual.configure("a");
    require(actual.ctx.retainedSubtreeHits >= 2, "lost unchanged flex siblings");
    actual.configure({});
    for (std::size_t n = 1; n <= tape.size(); ++n) {
        Scene reference(font);
        const auto state = tape.substr(0, n);
        reference.configure(state);
        actual.configure(state);
        compare(actual, reference);
        const auto hits = actual.ctx.retainedHits;
        actual.configure(state);
        require(actual.ctx.retainedHits == hits + 1, "miss after update");
        compare(actual, reference);
    }
}

} // namespace properties
