// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/app_chrome.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace nuski::ui {
namespace {

constexpr float kPaletteRowHeight = 34.f;

char asciiLower(char ch) noexcept {
    return static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
}

bool isWordBoundary(char prev) noexcept {
    return prev == ' ' || prev == '-' || prev == '_' || prev == '.' || prev == '/' || prev == ':';
}

int charMatchBonus(std::string_view candidate, std::size_t pos, std::size_t prevPos, bool hasPrev,
                   char qChar) noexcept {
    int score = 10;
    if (pos == 0) score += 15;
    else if (isWordBoundary(candidate[pos - 1])) score += 12;
    if (hasPrev && pos == prevPos + 1) score += 8;
    else if (hasPrev) score -= std::min<int>(5, static_cast<int>(pos - prevPos - 1));
    if (candidate[pos] == qChar) score += 2;
    return score;
}

class MenuBarButton final : public Button {
public:
    explicit MenuBarButton(std::string title) : Button(std::move(title), ButtonVariant::Ghost) {
        focusPolicy = FocusPolicy::KeyboardOnly;
        minSize = {44.f, 28.f};
        preferred.height = 28.f;
        flexShrink = 0;
    }

    bool onPointer(const PointerButtonEvent& e, UiContext& c) override {
        return parent() && parent()->onPointer(e, c);
    }
};

std::string fallbackGlyph(const Action& action) {
    if (action.label.empty()) return "*";
    const std::size_t end = gfx::nextGraphemeCluster(action.label, 0);
    return end > 0 ? action.label.substr(0, end) : std::string("*");
}

WeakRef<ActionRegistry> weakRegistry(ActionRegistry* registry) {
    return registry ? WeakRef<ActionRegistry>(*registry) : WeakRef<ActionRegistry>{};
}

std::uint64_t hashSvgText(std::string_view text) noexcept {
    std::uint64_t h = 14695981039346656037ull;
    for (unsigned char ch : text) {
        h ^= ch;
        h *= 1099511628211ull;
    }
    return h;
}

void applyToolButtonIcon(ToolButton& btn, const std::string& actionId,
                         const std::string& iconSvg, std::string& lastIconSvg) {
    if (iconSvg == lastIconSvg) return;
    lastIconSvg = iconSvg;
    if (iconSvg.empty()) {
        btn.setMaskProvider({}, {});
        return;
    }
    std::string key = "toolbar/" + actionId + "#" + std::to_string(hashSvgText(iconSvg));
    std::string svg = iconSvg;
    btn.setMaskProvider(std::move(key), [svg = std::move(svg)](unsigned px) {
        return icons::render(svg, px);
    });
}

std::optional<int> bestActionScore(std::string_view query, const Action& action) {
    auto labelScore = fuzzyScore(query, action.label);
    auto idScore = fuzzyScore(query, action.id);
    if (labelScore && idScore) return std::max(*labelScore, *idScore - 4);
    if (labelScore) return labelScore;
    return idScore;
}

bool isPaletteBubbleKey(const KeyEvent& e, bool emptyText) noexcept {
    static constexpr Key kAlwaysBubble[]{Key::Up,     Key::Down,   Key::PageUp,
                                         Key::PageDown, Key::Return, Key::Escape};
    for (Key k : kAlwaysBubble) {
        if (e.key == k) return true;
    }
    if (e.key == Key::Home || e.key == Key::End) {
        return emptyText || (e.mods & window::ModCtrl) != 0;
    }
    return false;
}

std::optional<std::size_t> paletteNavTarget(Key key, std::size_t cur, std::size_t count,
                                            std::size_t page) noexcept {
    if (key == Key::Home) return 0;
    if (key == Key::End) return count - 1;
    if (key == Key::PageUp) return cur > page ? cur - page : 0;
    if (key == Key::PageDown) return std::min(count - 1, cur + page);
    return std::nullopt;
}

class PaletteFilterEdit final : public LineEdit {
public:
    bool onKey(const KeyEvent& e, UiContext& c) override {
        if (preedit().empty() && isPaletteBubbleKey(e, text().empty())) return false;
        return LineEdit::onKey(e, c);
    }
};

enum BevelTone : std::uint8_t {
    ToneHiBright = 0,
    ToneHiSoft = 1,
    ToneShMid = 2,
    ToneShDark = 3
};

struct BevelPalette {
    std::array<gfx::Rgba8, 4> colors;
};

struct BevelLayers {
    std::uint8_t outerTL;
    std::uint8_t outerBR;
    std::uint8_t innerTL;
    std::uint8_t innerBR;
    bool twoRings;
};

BevelPalette makeBevelPalette(const ThemeTokens& t) noexcept {
    if (relativeLuminance(t.window) >= 0.32) {
        return {{{
            UiContext::rgba({0xFF, 0xFF, 0xFF, 255}),
            UiContext::rgba({0xE4, 0xE1, 0xDA, 255}),
            UiContext::rgba({0x80, 0x80, 0x80, 255}),
            UiContext::rgba({0x40, 0x40, 0x40, 255}),
        }}};
    }
    return {{{
        UiContext::rgba(blend({255, 255, 255, 90}, t.surfaceRaised)),
        UiContext::rgba(blend({255, 255, 255, 42}, t.surfaceRaised)),
        UiContext::rgba(blend({0, 0, 0, 110}, t.surface)),
        UiContext::rgba(blend({0, 0, 0, 185}, t.surface)),
    }}};
}

BevelLayers bevelLayersFor(BevelStyle style) noexcept {
    static constexpr std::array<BevelLayers, 6> kTable{{
        {ToneHiBright, ToneShDark, ToneHiSoft, ToneShMid, true},    // Raised
        {ToneShMid, ToneHiBright, ToneShDark, ToneHiSoft, true},    // Sunken
        {ToneHiBright, ToneShMid, 0, 0, false},                     // ThinRaised
        {ToneShMid, ToneHiBright, 0, 0, false},                     // ThinSunken
        {ToneShMid, ToneHiBright, ToneHiBright, ToneShMid, true},   // Etched
        {ToneHiSoft, ToneShDark, ToneHiBright, ToneShMid, true},    // WindowFrame
    }};
    const auto idx = static_cast<std::size_t>(style);
    return idx < kTable.size() ? kTable[idx] : kTable[0];
}

bool finiteBevelBox(gfx::RectF b) noexcept {
    return std::isfinite(b.x) && std::isfinite(b.y) &&
           std::isfinite(b.width) && std::isfinite(b.height);
}

bool snapPhysicalBevelBox(const UiContext& c, gfx::RectF box, gfx::RectF& out,
                          float& step) noexcept {
    if (!finiteBevelBox(box) || box.empty()) return false;
    const auto phys = c.physical(box);
    const float x0 = std::round(phys.x);
    const float y0 = std::round(phys.y);
    const float x1 = std::round(phys.right());
    const float y1 = std::round(phys.bottom());
    step = std::max(1.f, std::round(c.scale));
    out = {x0, y0, x1 - x0, y1 - y0};
    return out.width >= step * 2.f && out.height >= step * 2.f;
}

void paintBevelRing(gfx::Painter& p, gfx::RectF r, float t, gfx::Rgba8 tl, gfx::Rgba8 br) {
    if (r.width < t * 2.f || r.height < t * 2.f) return;
    p.fillRoundedRect({r.x, r.y, r.width - t, t}, {}, tl);
    if (r.height > t * 2.f) p.fillRoundedRect({r.x, r.y + t, t, r.height - t * 2.f}, {}, tl);
    p.fillRoundedRect({r.right() - t, r.y, t, r.height - t}, {}, br);
    p.fillRoundedRect({r.x, r.bottom() - t, r.width, t}, {}, br);
}

} // namespace

void paintBevel(gfx::Painter& p, const UiContext& c, gfx::RectF box, BevelStyle style) {
    gfx::RectF phys{};
    float step = 1.f;
    if (!snapPhysicalBevelBox(c, box, phys, step)) return;
    const auto pal = makeBevelPalette(c.theme);
    const auto layers = bevelLayersFor(style);
    paintBevelRing(p, phys, step, pal.colors[layers.outerTL], pal.colors[layers.outerBR]);
    if (!layers.twoRings) return;
    const gfx::RectF inner{phys.x + step, phys.y + step,
                           phys.width - step * 2.f, phys.height - step * 2.f};
    paintBevelRing(p, inner, step, pal.colors[layers.innerTL], pal.colors[layers.innerBR]);
}

// --- ActionRegistry ---

void ActionRegistry::installActionQuiet(Action action) {
    if (auto* existing = find(action.id)) {
        *existing = std::move(action);
    } else {
        actions_.push_back(std::move(action));
    }
}

void ActionRegistry::registerAction(Action action) {
    const std::string actionId = action.id;
    installActionQuiet(std::move(action));
    notifyActionChanged(actionId);
}

Action* ActionRegistry::find(std::string_view id) noexcept {
    for (auto& action : actions_) {
        if (action.id == id) return &action;
    }
    return nullptr;
}

const Action* ActionRegistry::find(std::string_view id) const noexcept {
    for (const auto& action : actions_) {
        if (action.id == id) return &action;
    }
    return nullptr;
}

bool ActionRegistry::trigger(std::string_view id) {
    auto* action = find(id);
    if (!action || !action->enabled) return false;
    auto callback = action->trigger;
    const std::string actionId = action->id;
    if (action->checkable) {
        action->checked = !action->checked;
        notifyActionChanged(actionId);
    }
    if (callback) callback();
    return true;
}

bool ActionRegistry::setEnabledQuiet(std::string_view id, bool enabled) {
    auto* action = find(id);
    if (!action || action->enabled == enabled) return false;
    action->enabled = enabled;
    return true;
}

bool ActionRegistry::setEnabled(std::string_view id, bool enabled) {
    auto* action = find(id);
    if (!action) return false;
    if (action->enabled == enabled) return true;
    action->enabled = enabled;
    const std::string actionId = action->id;
    notifyActionChanged(actionId);
    return true;
}

bool ActionRegistry::setChecked(std::string_view id, bool checked) {
    auto* action = find(id);
    if (!action) return false;
    if (action->checked == checked) return true;
    action->checked = checked;
    const std::string actionId = action->id;
    notifyActionChanged(actionId);
    return true;
}

void UiContext::bindRegistry(ActionRegistry& registry, Widget* owner) {
    const NodeId id = owner ? owner->nodeId() : 0;
    std::erase_if(registries_, [&](auto& entry) {
        bool duplicate = false;
        entry.registry.invoke([&](ActionRegistry& old) { duplicate = &old == &registry && id == entry.id; });
        return duplicate || !entry.registry.alive() || (entry.id && !entry.owner.alive());
    });
    registries_.push_back({WeakRef<ActionRegistry>(registry), owner ? WeakRef<Widget>(*owner) : WeakRef<Widget>{}, id});
}

namespace {
bool handleShortcut(WeakRef<ActionRegistry> weak, const KeyEvent& e) {
    bool matched = false;
    weak.invoke([&](ActionRegistry& registry) {
        for (const auto& a : registry.all()) {
            if (a.key == Key::Unknown || a.key != e.key || a.mods != e.mods) continue;
            matched = true; // A disabled local action still shadows its parent.
            registry.trigger(a.id);
            return;
        }
    });
    return matched;
}

void syncButtonState(Button& button, const Action* action) {
    button.states.enabled = action && action->enabled;
    if (!action) return;
    button.accessibleName = action->label;
    button.states.checked = action->checkable && action->checked;
}

template <class Binding>
bool bindingLive(const Binding& entry) noexcept {
    return entry.target.alive() && entry.connections && entry.connections->active();
}
} // namespace

bool UiContext::matchRegistry(NodeId id, const KeyEvent& e) {
    for (auto it = registries_.rbegin(); it != registries_.rend(); ++it) {
        if (it->id == id && handleShortcut(it->registry, e)) return true;
    }
    return false;
}

bool UiContext::dispatchAction(Widget& root, Widget& scope, const KeyEvent& e) {
    auto* current = focused();
    if (!current || !current->within(scope)) current = &scope;
    for (;;) {
        const auto id = current ? current->nodeId() : 0;
        if (matchRegistry(id, e)) return true;
        if (!current) return false;
        if (current == &scope && &scope != &root) return false;
        current = current == &scope ? nullptr : current->parent();
    }
}

void ActionRegistry::bindShortcuts(UiContext& context) { context.bindRegistry(*this, nullptr); }

void ActionRegistry::bindShortcuts(UiContext& context, Widget& scope) { context.bindRegistry(*this, &scope); }

std::string ActionRegistry::shortcutConflict(std::string_view id, Key key, std::uint8_t mods) const {
    if (key != Key::Unknown)
        for (const auto& a : actions_)
            if (a.id != id && a.key == key && a.mods == mods) return a.id;
    return {};
}

bool ActionRegistry::setShortcut(std::string_view id, Key key, std::uint8_t mods, std::string hint) {
    auto* action = find(id);
    if (!action || !shortcutConflict(id, key, mods).empty()) return false;
    action->key = key;
    action->mods = key == Key::Unknown ? std::uint8_t(window::ModNone) : mods;
    action->shortcutHint = key == Key::Unknown ? std::string{} : std::move(hint);
    const std::string actionId = action->id;
    notifyActionChanged(actionId);
    return true;
}

PopupMenu::ManagedEntryState ActionRegistry::managedEntryState(const Action* action) {
    if (!action) return {};
    return {action->enabled, action->label, action->checkable,
            action->checkable && action->checked, action->shortcutHint};
}

void ActionRegistry::syncBoundTargets(const std::string& id, std::vector<WeakRef<Widget>>& dirty) {
    const Action* action = find(id);
    const auto state = managedEntryState(action);
    for (const auto& entry : buttonBindings_) {
        if (entry.actionId != id || !bindingLive(entry)) continue;
        entry.target.invoke([&](Button& btn) {
            syncButtonState(btn, action);
            dirty.emplace_back(btn);
        });
    }
    for (const auto& entry : menuBindings_) {
        if (!bindingLive(entry)) continue;
        entry.target.invoke([&](PopupMenu& menu) {
            if (menu.syncManagedEntry(id, state)) dirty.emplace_back(menu);
        });
    }
}

void ActionRegistry::notifyActionsChanged(std::span<const ActionNotify> items) {
    if (items.empty()) return;
    const std::vector<ActionNotify> copy(items.begin(), items.end());
    const WeakRef<ActionRegistry> self(*this);
    std::vector<WeakRef<Widget>> dirty;
    for (const auto& item : copy) syncBoundTargets(item.id, dirty);
    std::erase_if(buttonBindings_, [](const ButtonBinding& b) { return !bindingLive(b); });
    std::erase_if(menuBindings_, [](const MenuBinding& m) { return !bindingLive(m); });
    for (const auto& item : copy) {
        if (!self.alive()) break;
        if (item.undoToken != 0 && !ownsUndoAction(item.id, item.undoToken)) continue;
        actionChanged.emit(item.id);
    }
    for (auto& widget : dirty) {
        widget.invoke([](Widget& w) { w.requestFrame(); });
    }
}

void ActionRegistry::notifyActionChanged(const std::string& id) {
    const ActionNotify item{id, 0};
    notifyActionsChanged(std::span<const ActionNotify>(&item, 1));
}

std::uint64_t ActionRegistry::claimUndoAction(std::string_view id) {
    const std::uint64_t token = ++nextUndoToken_;
    for (auto& owner : undoOwners_) {
        if (owner.actionId == id) {
            owner.token = token;
            return token;
        }
    }
    undoOwners_.push_back({std::string(id), token});
    return token;
}

bool ActionRegistry::ownsUndoAction(std::string_view id, std::uint64_t token) const noexcept {
    for (const auto& owner : undoOwners_) {
        if (owner.actionId == id) return owner.token == token;
    }
    return false;
}

std::shared_ptr<ActionRegistry::ConnectionPair> ActionRegistry::claimTargetBinding(
    bool menuSlot, Widget& target, ScopedConnection connection) {
    struct SlotEntry {
        WeakRef<Widget> target;
        std::weak_ptr<ConnectionPair> connections;
    };
    struct Table {
        std::unordered_map<NodeId, SlotEntry> entries;
        std::size_t pruneAt{64};
    };
    // ActionRegistry/Widget bindings are UI-thread affine.
    thread_local Table tables[2];
    auto& table = tables[menuSlot ? 1 : 0];
    if (table.entries.size() >= table.pruneAt) {
        std::erase_if(table.entries, [](const auto& kv) {
            return !kv.second.target.alive() || kv.second.connections.expired();
        });
        table.pruneAt = std::max<std::size_t>(64, table.entries.size() * 2);
    }
    const NodeId id = target.nodeId();
    if (auto it = table.entries.find(id); it != table.entries.end()) {
        if (auto prev = it->second.connections.lock()) prev->disconnect();
    }
    auto pair = std::make_shared<ConnectionPair>(ConnectionPair{std::move(connection), true});
    table.entries[id] = SlotEntry{WeakRef<Widget>(target), pair};
    return pair;
}

void ActionRegistry::bind(Button& button, std::string id) {
    const WeakRef<ActionRegistry> self(*this);
    const WeakRef<Button> btnRef(button);
    if (button.semanticId.empty()) button.semanticId = id;
    syncButtonState(button, find(id));
    auto clickConn = button.clicked.connect(self, [id](ActionRegistry& r) { r.trigger(id); });
    auto pair = claimTargetBinding(false, button, std::move(clickConn));
    std::erase_if(buttonBindings_, [&](const ButtonBinding& entry) {
        return entry.id == button.nodeId() || !bindingLive(entry);
    });
    buttonBindings_.push_back({button.nodeId(), std::move(id), btnRef, std::move(pair)});
    btnRef.invoke([](Button& b) { b.requestFrame(); });
}

std::vector<std::string> ActionRegistry::resolveMenuIds(const std::vector<std::string>& ids) const {
    std::vector<std::string> resolved;
    resolved.reserve(ids.size());
    for (const auto& id : ids) {
        if (id.empty() || find(id) != nullptr) resolved.push_back(id);
    }
    return resolved;
}

bool ActionRegistry::syncMenuAction(PopupMenu& menu, std::string_view id) const {
    return menu.syncManagedEntry(id, managedEntryState(find(id)));
}

void ActionRegistry::syncManagedMenuItems(PopupMenu& menu,
                                          const std::vector<std::string>& resolved) const {
    for (const auto& id : resolved) {
        if (!id.empty()) (void)syncMenuAction(menu, id);
    }
}

void ActionRegistry::buildManagedMenuItems(PopupMenu& menu,
                                           const std::vector<std::string>& resolved) const {
    for (const auto& id : resolved) {
        if (id.empty()) {
            menu.addManagedSeparator();
            continue;
        }
        const auto* action = find(id);
        if (!action) continue;
        auto& item = menu.addManagedItem(id, action->label, action->checkable, action->checked,
                                         action->shortcutHint);
        syncButtonState(item, action);
    }
}

void ActionRegistry::populate(PopupMenu& menu, const std::vector<std::string>& ids) {
    const std::vector<std::string> requestedIds(ids);
    const WeakRef<ActionRegistry> self(*this);
    const WeakRef<PopupMenu> menuRef(menu);
    menu.dismissOpenSubmenus();
    if (!self.alive() || !menuRef.alive()) return;
    const auto resolved = resolveMenuIds(requestedIds);
    if (menu.matchesManagedLayout(resolved)) {
        menu.cancelManagedPresses();
        syncManagedMenuItems(menu, resolved);
    } else {
        menu.clearManagedItems();
        if (!self.alive() || !menuRef.alive()) return;
        buildManagedMenuItems(menu, resolved);
    }
    menu.setManagedTrigger([self](std::string_view id) {
        self.invoke([&](ActionRegistry& r) { r.trigger(id); });
    });
    auto pair = claimTargetBinding(true, menu);
    std::erase_if(menuBindings_, [&](const MenuBinding& entry) {
        return entry.id == menu.nodeId() || !bindingLive(entry);
    });
    menuBindings_.push_back({menu.nodeId(), menuRef, std::move(pair)});
    menuRef.invoke([](PopupMenu& m) { m.requestFrame(); });
}

void UndoStack::execute(const std::function<void()>& fn) {
    executing_ = true;
    try {
        fn();
    } catch (...) {
        executing_ = false;
        throw;
    }
    executing_ = false;
}

bool UndoStack::push(std::function<void()> apply, std::function<void()> revert) {
    if (executing_ || !apply || !revert || !limit_) return false;
    entries_.reserve(cursor_ + 1);
    execute(apply);
    entries_.resize(cursor_);
    entries_.push_back({std::move(apply), std::move(revert)});
    if (entries_.size() > limit_) entries_.erase(entries_.begin());
    cursor_ = entries_.size();
    ++epoch_;
    changed.emit();
    return true;
}

bool UndoStack::undo() {
    if (!canUndo() || executing_) return false;
    execute(entries_[cursor_ - 1].revert);
    --cursor_;
    ++epoch_;
    changed.emit();
    return true;
}

bool UndoStack::redo() {
    if (!canRedo() || executing_) return false;
    execute(entries_[cursor_].apply);
    ++cursor_;
    ++epoch_;
    changed.emit();
    return true;
}

void UndoStack::clear() {
    if (executing_) return;
    entries_.clear();
    cursor_ = 0;
    ++epoch_;
    changed.emit();
}

bool UndoStack::syncQuietAction(ActionRegistry& registry, const std::string& id,
                                std::uint64_t token, bool enabled,
                                std::vector<ActionRegistry::ActionNotify>& changed) {
    if (!registry.ownsUndoAction(id, token)) return false;
    if (registry.setEnabledQuiet(id, enabled)) changed.push_back({id, token});
    return true;
}

bool UndoStack::syncPair(WeakRef<UndoStack> self, WeakRef<ActionRegistry> regRef,
                         const std::string& undoId, std::uint64_t undoToken,
                         const std::string& redoId, std::uint64_t redoToken) {
    std::uint64_t expectedEpoch = 0;
    bool undoAvail = false;
    bool redoAvail = false;
    if (!self.invoke([&](const UndoStack& stack) {
            expectedEpoch = stack.epoch_;
            undoAvail = stack.canUndo();
            redoAvail = stack.canRedo();
        })) {
        return false;
    }
    bool owned = false;
    regRef.invoke([&](ActionRegistry& r) {
        std::vector<ActionRegistry::ActionNotify> changed;
        const bool u =
            undoId != redoId && syncQuietAction(r, undoId, undoToken, undoAvail, changed);
        const bool rd = syncQuietAction(r, redoId, redoToken, redoAvail, changed);
        owned = u || rd;
        if (!changed.empty()) r.notifyActionsChanged(changed);
    });
    bool epochUnchanged = false;
    self.invoke([&](const UndoStack& stack) { epochUnchanged = stack.epoch_ == expectedEpoch; });
    return owned && epochUnchanged && regRef.alive();
}

void UndoStack::syncAndPrune(WeakRef<UndoStack> self, WeakRef<ActionRegistry> regRef,
                             const std::string& undoId, std::uint64_t undoToken,
                             const std::string& redoId, std::uint64_t redoToken) {
    if (!syncPair(self, regRef, undoId, undoToken, redoId, redoToken)) {
        self.invoke([](UndoStack& stack) { stack.pruneBindings(); });
    }
}

bool UndoStack::ownsAction(WeakRef<ActionRegistry> regRef, std::string_view id,
                           std::uint64_t token) noexcept {
    bool owned = false;
    regRef.invoke([&](const ActionRegistry& r) { owned = r.ownsUndoAction(id, token); });
    return owned;
}

bool UndoStack::bindingActive(const Binding& binding) noexcept {
    bool active = false;
    binding.registry.invoke([&](const ActionRegistry& r) {
        active = r.ownsUndoAction(binding.undoId, binding.undoToken) ||
                 r.ownsUndoAction(binding.redoId, binding.redoToken);
    });
    return active;
}

void UndoStack::pruneBindings() {
    std::erase_if(bindings_, [](const Binding& b) { return !bindingActive(b); });
}

void UndoStack::installAction(ActionRegistry& registry, WeakRef<UndoStack> self,
                              WeakRef<ActionRegistry> regRef, const std::string& id,
                              std::uint64_t token, const char* label, bool undoing, bool enabled) {
    Action action;
    if (auto* existing = registry.find(id)) action = *existing;
    else {
        action.id = id;
        action.label = label;
    }
    action.enabled = enabled;
    action.trigger = [self, regRef, id, token, undoing] {
        if (!UndoStack::ownsAction(regRef, id, token)) return;
        self.invoke([&](UndoStack& stack) { undoing ? stack.undo() : stack.redo(); });
    };
    registry.installActionQuiet(std::move(action));
}

void UndoStack::bind(ActionRegistry& registry, std::string undoId, std::string redoId) {
    const auto self = WeakRef<UndoStack>(*this);
    const auto regRef = WeakRef<ActionRegistry>(registry);
    const std::uint64_t undoToken = registry.claimUndoAction(undoId);
    const std::uint64_t redoToken = registry.claimUndoAction(redoId);
    pruneBindings();
    installAction(registry, self, regRef, undoId, undoToken, "Undo", true, canUndo());
    installAction(registry, self, regRef, redoId, redoToken, "Redo", false, canRedo());
    std::vector<ActionRegistry::ActionNotify> notify;
    if (undoId != redoId) notify.push_back({undoId, undoToken});
    notify.push_back({redoId, redoToken});
    registry.notifyActionsChanged(notify);
    if (!self.alive() || !regRef.alive()) return;
    if (!ownsAction(regRef, undoId, undoToken) && !ownsAction(regRef, redoId, redoToken)) return;
    auto conn = changed.connect([self, regRef, undoId, redoId, undoToken, redoToken] {
        syncAndPrune(self, regRef, undoId, undoToken, redoId, redoToken);
    });
    bindings_.push_back({regRef, undoId, redoId, undoToken, redoToken, std::move(conn)});
    syncAndPrune(self, regRef, undoId, undoToken, redoId, redoToken);
}
// --- MenuBar ---

MenuBar::MenuBar(ActionRegistry* registry)
    : FlexBox(Direction::Row, 2.f, 4.f), registry_(weakRegistry(registry)) {
    role = SemanticRole::MenuBar;
    align = Align::Center;
}

void MenuBar::setRegistry(ActionRegistry* registry) {
    registry_ = weakRegistry(registry);
}

const MenuBar::MenuGroup* MenuBar::findGroup(std::string_view key) const noexcept {
    for (const auto& g : groups_) {
        if (g.key == key) return &g;
    }
    return nullptr;
}

Button& MenuBar::addMenu(std::string key, std::string title, std::vector<std::string> actionIds) {
    auto& btn = emplace<MenuBarButton>(std::move(title));
    btn.semanticId = (semanticId.empty() ? std::string("menubar") : semanticId) + "/" + key;
    std::string groupKey = key;
    btn.keep(btn.clicked.connect(WeakRef<MenuBar>(*this), [groupKey](MenuBar& bar) {
        if (auto* c = bar.contextPtr()) bar.openMenu(groupKey, *c);
    }));
    groups_.push_back(MenuGroup{std::move(key), WeakRef<Button>(btn), std::move(actionIds)});
    return btn;
}

const MenuBar::MenuGroup* MenuBar::groupAt(float x, float y) const {
    for (const auto& group : groups_) {
        bool hit = false;
        group.button.invoke([&](Button& b) {
            hit = b.interactive() && contains(b.clippedBounds, x, y);
        });
        if (hit) return &group;
    }
    return nullptr;
}

bool MenuBar::onPointer(const PointerButtonEvent& e, UiContext& c) {
    if (e.button != MouseButton::Left) return false;
    if (!e.pressed) return true;
    auto* group = groupAt(e.x, e.y);
    bool expanded = false;
    if (group) group->button.invoke([&](Button& b) { expanded = b.states.expanded; });
    if (group && !expanded) return showMenu(*group, c, false);
    const auto active = activeMenu_;
    active.invoke([&](PopupMenu& menu) { menu.closeSubmenus(c); });
    return active.invoke([&](PopupMenu& menu) { menu.closeMenuChain(c); });
}

bool MenuBar::onMove(const PointerMoveEvent& e, UiContext& c) {
    if (!activeMenu_.alive()) return false;
    auto* group = groupAt(e.x, e.y);
    return group && showMenu(*group, c, false);
}

bool MenuBar::openMenu(std::string_view key, UiContext& context) {
    const auto* group = findGroup(key);
    return group && showMenu(*group, context, true);
}

void MenuBar::switchMenu(std::string_view key, int step, UiContext& c) {
    auto* group = findGroup(key);
    if (!group) return;
    const size_t count = groups_.size();
    size_t i = static_cast<size_t>(group - groups_.data());
    for (size_t n = 0; n < count; ++n) {
        i = (i + (step > 0 ? 1 : count - 1)) % count;
        if (showMenu(groups_[i], c, true)) return;
    }
}

bool MenuBar::showMenu(const MenuGroup& group, UiContext& c, bool keyboard) {
    auto* stack = OverlayStack::ancestor(*this);
    Button* button{};
    group.button.invoke([&](Button& b) {
        if (b.interactive()) button = &b;
    });
    if (!stack || !button || !registry_.alive()) return false;
    if (button->states.expanded) return true;

    auto popup = std::make_unique<PopupMenu>();
    popup->semanticId = button->semanticId + "/popup";
    popup->minimumWidth = 180.f;
    registry_.invoke([&](ActionRegistry& reg) { reg.populate(*popup, group.actionIds); });
    if (keyboard) popup->highlightFirst();
    connectMenu(*popup, group);
    button->states.expanded = true;
    const auto active = WeakRef<PopupMenu>(*popup);
    stack->push(std::move(popup), c, button->bounds, WeakRef<Widget>(*this));
    activeMenu_ = active;
    return true;
}

void MenuBar::connectMenu(PopupMenu& popup, const MenuGroup& group) {
    popup.keep(popup.dismissed.connect(group.button, [](Button& b) { b.states.expanded = false; }));
    popup.keep(popup.dismissed.connect(WeakRef<MenuBar>(*this), [id = popup.nodeId()](MenuBar& bar) {
        const auto active = bar.activeMenu_;
        active.invoke([&](PopupMenu& menu) {
            if (menu.nodeId() == id) bar.activeMenu_ = {};
        });
    }));
    popup.keep(popup.crossed.connect(WeakRef<MenuBar>(*this), [key = group.key](MenuBar& bar, int dir) {
        if (auto* ctx = bar.contextPtr()) bar.switchMenu(key, dir, *ctx);
    }));
}

void MenuBar::paint(Painter& p, UiContext& c) {
    c.fill(p, bounds, c.theme.surfaceRaised);
    c.fill(p, {bounds.x, bounds.bottom() - 1.f, bounds.width, 1.f}, c.theme.divider);
}

// --- ToolBar ---

ToolBar::ToolBar(ActionRegistry* registry)
    : FlexBox(Direction::Row, 4.f, 4.f), registry_(weakRegistry(registry)) {
    role = SemanticRole::ToolBar;
    align = Align::Center;
    connectRegistry();
}

void ToolBar::setRegistry(ActionRegistry* registry) {
    const WeakRef<ToolBar> self(*this);
    registry_ = weakRegistry(registry);
    connectRegistry();
    syncFromRegistry();
    self.invoke([](ToolBar& bar) { bar.requestFrame(); });
}

void ToolBar::connectRegistry() {
    registryConn_.disconnect();
    registry_.invoke([this](ActionRegistry& reg) {
        registryConn_ = reg.actionChanged.connect(
            WeakRef<ToolBar>(*this), [](ToolBar& bar, std::string) {
                const WeakRef<ToolBar> self(bar);
                bar.syncFromRegistry();
                self.invoke([](ToolBar& live) { live.requestFrame(); });
            });
    });
}

void ToolBar::syncItem(Item& item) {
    bool found = false;
    registry_.invoke([&](const ActionRegistry& reg) {
        const auto* action = reg.find(item.actionId);
        if (!action) return;
        found = true;
        item.button.invoke([&](ToolButton& btn) {
            btn.states.enabled = action->enabled;
            btn.states.checked = action->checkable && action->checked;
            btn.accessibleName = action->label;
            btn.tooltip = action->label;
            btn.glyph_ = fallbackGlyph(*action);
            applyToolButtonIcon(btn, item.actionId, action->iconSvg, item.lastIconSvg);
        });
    });
    if (found) return;
    item.button.invoke([&](ToolButton& btn) {
        btn.states.enabled = false;
        btn.states.checked = false;
        btn.accessibleName = item.actionId;
        btn.tooltip = item.actionId;
        btn.glyph_ = "*";
        item.lastIconSvg.clear();
        if (btn.hasMask()) btn.setMaskProvider({}, {});
    });
}

void ToolBar::syncFromRegistry() {
    const WeakRef<ToolBar> self(*this);
    std::erase_if(items_, [](const Item& item) { return !item.button.alive(); });
    for (std::size_t i = 0; self.alive() && i < items_.size(); ++i) syncItem(items_[i]);
}

ToolButton& ToolBar::addAction(std::string actionId) {
    std::string tip = actionId;
    std::string glyph = "*";
    registry_.invoke([&](const ActionRegistry& reg) {
        if (const Action* action = reg.find(actionId)) {
            tip = action->label;
            glyph = fallbackGlyph(*action);
        }
    });
    auto& btn = emplace<ToolButton>(std::move(glyph), std::move(tip));
    btn.semanticId = (semanticId.empty() ? std::string("toolbar") : semanticId) + "/" + actionId;
    btn.buttonSize = ButtonSize::Compact;
    btn.minSize = {28.f, 28.f};
    btn.flexShrink = 0;
    std::string idCopy = actionId;
    btn.keep(btn.clicked.connect(WeakRef<ToolBar>(*this), [idCopy](ToolBar& bar) {
        WeakRef<ActionRegistry> regRef = bar.registry_;
        regRef.invoke([&idCopy](ActionRegistry& reg) { reg.trigger(idCopy); });
    }));
    items_.push_back(Item{std::move(actionId), WeakRef<ToolButton>(btn), {}});
    syncItem(items_.back());
    return btn;
}

void ToolBar::addSeparator() {
    auto& div = emplace<Divider>();
    div.preferred = {1.f, 22.f};
    div.flexShrink = 0;
}

void ToolBar::paint(Painter& p, UiContext& c) {
    c.fill(p, bounds, c.theme.surface);
    c.fill(p, {bounds.x, bounds.bottom() - 1.f, bounds.width, 1.f}, c.theme.divider);
}

// --- StatusBar ---

StatusBar::StatusBar() : FlexBox(Direction::Row, 8.f, 4.f) {
    role = SemanticRole::StatusBar;
    align = Align::Center;
    auto& lead = emplace<FlexBox>(Direction::Row, 12.f, 0.f);
    lead.align = Align::Center;
    lead.flexShrink = 0;
    leading_ = WeakRef<FlexBox>(lead);
    auto& spacer = emplace<Widget>();
    spacer.flexGrow = 1.f;
    spacer.minSize = {0.f, 1.f};
    auto& trail = emplace<FlexBox>(Direction::Row, 12.f, 0.f);
    trail.align = Align::Center;
    trail.flexShrink = 0;
    trailing_ = WeakRef<FlexBox>(trail);
}

StatusBar::Segment* StatusBar::findSegment(std::string_view key) noexcept {
    for (auto& seg : segments_) {
        if (seg.key == key) return &seg;
    }
    return nullptr;
}

const StatusBar::Segment* StatusBar::findSegment(std::string_view key) const noexcept {
    for (const auto& seg : segments_) {
        if (seg.key == key) return &seg;
    }
    return nullptr;
}

void StatusBar::setSegment(std::string key, std::string text, bool trailing) {
    bool sunken = false;
    if (auto* existing = findSegment(key)) {
        sunken = existing->sunken;
        if (existing->trailing == trailing) {
            bool updated = existing->label.invoke([&text](Label& lbl) {
                lbl.accessibleName = text;
                lbl.value = text;
            });
            if (updated) return;
        }
        removeSegment(key);
    }
    WeakRef<FlexBox> boxRef = trailing ? trailing_ : leading_;
    boxRef.invoke([&](FlexBox& box) {
        auto& lbl = box.emplace<Label>(text, 12.f, true);
        lbl.semanticId = (semanticId.empty() ? std::string("statusbar") : semanticId) + "/" + key;
        lbl.value = std::move(text);
        lbl.flexShrink = 0;
        segments_.push_back(Segment{std::move(key), trailing, sunken, WeakRef<Label>(lbl)});
    });
}

void StatusBar::setSegmentWell(std::string_view key, bool sunken) {
    auto* seg = findSegment(key);
    if (!seg || seg->sunken == sunken) return;
    seg->sunken = sunken;
    requestFrame();
}

bool StatusBar::removeSegment(std::string_view key) {
    auto it = std::find_if(segments_.begin(), segments_.end(),
                           [key](const Segment& s) { return s.key == key; });
    if (it == segments_.end()) return false;
    WeakRef<FlexBox> boxRef = it->trailing ? trailing_ : leading_;
    WeakRef<Label> labelRef = it->label;
    segments_.erase(it);
    boxRef.invoke([&labelRef](FlexBox& box) {
        labelRef.invoke([&box](Label& lbl) {
            if (lbl.parent() == &box) box.take(lbl);
        });
    });
    return true;
}

std::string_view StatusBar::segmentText(std::string_view key) const noexcept {
    const auto* seg = findSegment(key);
    if (!seg) return {};
    std::string_view out;
    seg->label.invoke([&out](const Label& lbl) { out = lbl.accessibleName; });
    return out;
}

SizeF StatusBar::measure(float availW, float availH) {
    const bool compact = compactMetrics();
    insets = compact ? gfx::EdgeInsets{6.f, 0.f, 6.f, 0.f} : gfx::EdgeInsets{};
    for (auto& segment : segments_)
        segment.label.invoke([compact](Label& label) { label.fontSize = compact ? 11.5f : 12.f; });
    auto sz = FlexBox::measure(availW, availH);
    return sized({sz.width, std::max(compact ? 24.f : 26.f, sz.height)});
}

void StatusBar::paint(Painter& p, UiContext& c) {
    c.fill(p, bounds, c.theme.surfaceRaised);
    c.fill(p, {bounds.x, bounds.y, bounds.width, 1.f}, c.theme.divider);
    const RectF limit = inset(bounds, 1.f, 2.f);
    for (const auto& seg : segments_) {
        if (!seg.sunken) continue;
        RectF labelBox{};
        seg.label.invoke([&labelBox](const Label& lbl) {
            if (lbl.visible) labelBox = lbl.bounds;
        });
        if (labelBox.empty()) continue;
        const RectF well = RectF{labelBox.x - 4.f, labelBox.y - 1.f,
                                 labelBox.width + 8.f, labelBox.height + 2.f}
                               .intersected(limit);
        if (!well.empty()) paintBevel(p, c, well, BevelStyle::ThinSunken);
    }
}

// --- fuzzyScore ---

std::optional<int> fuzzyScore(std::string_view query, std::string_view candidate) {
    if (query.empty()) return 0;
    int score = 0;
    std::size_t prevPos = 0;
    bool hasPrev = false;
    std::size_t pos = 0;
    for (char qChar : query) {
        char ql = asciiLower(qChar);
        while (pos < candidate.size() && asciiLower(candidate[pos]) != ql) ++pos;
        if (pos == candidate.size()) return std::nullopt;
        score += charMatchBonus(candidate, pos, prevPos, hasPrev, qChar);
        prevPos = pos;
        hasPrev = true;
        ++pos;
    }
    score -= static_cast<int>(candidate.size() - query.size()) / 4;
    return score;
}

// --- CommandPalette ---

class CommandPalette::ResultList final : public Widget {
public:
    explicit ResultList(CommandPalette& owner)
        : Widget(SemanticRole::List), owner_(owner) {
        allowElide = true;
    }

    std::size_t visibleRows() const noexcept {
        float h = bounds.height > 0.f ? bounds.height : kPaletteRowHeight * 7.f;
        return static_cast<std::size_t>(std::max(1.f, std::floor(h / kPaletteRowHeight)));
    }

    std::size_t matchCount() const noexcept {
        std::size_t count = 0;
        owner_.invoke([&count](const CommandPalette& cp) { count = cp.matches_.size(); });
        return count;
    }

    std::size_t maxScrollOffset() const noexcept {
        std::size_t rows = visibleRows();
        std::size_t total = matchCount();
        return total > rows ? total - rows : 0;
    }

    void clampScroll() noexcept {
        scrollOffset_ = std::min(scrollOffset_, maxScrollOffset());
    }

    void resetScroll() noexcept {
        scrollOffset_ = 0;
        hoveredIdx_ = std::string::npos;
    }

    void ensureSelectedVisible() noexcept {
        owner_.invoke([this](const CommandPalette& cp) {
            if (cp.matches_.empty()) {
                scrollOffset_ = 0;
                return;
            }
            std::size_t rows = visibleRows();
            if (cp.selected_ < scrollOffset_) scrollOffset_ = cp.selected_;
            else if (cp.selected_ >= scrollOffset_ + rows) scrollOffset_ = cp.selected_ - rows + 1;
            clampScroll();
        });
    }

    SizeF measure(float availW, float availH) override {
        float h = std::max(kPaletteRowHeight, float(std::min<std::size_t>(matchCount(), 7)) *
                                                  kPaletteRowHeight);
        float w = availW > 0.f && std::isfinite(availW) ? availW : 420.f;
        return sized({w, availH > 0.f && std::isfinite(availH) ? std::min(availH, h) : h});
    }

    void arrange(RectF box) override {
        setBounds(box);
        clampScroll();
    }

    window::CursorShape cursorShape() const override {
        return hoveredIdx_ < matchCount() ? window::CursorShape::Pointer
                                          : window::CursorShape::Default;
    }

    void paint(Painter& p, UiContext& c) override {
        owner_.invoke([&](const CommandPalette& cp) { paintMatches(p, c, cp); });
    }

    bool onMove(const PointerMoveEvent& e, UiContext&) override {
        std::size_t idx = indexAt(e.x, e.y);
        bool changed = std::exchange(hoveredIdx_, idx) != idx;
        owner_.invoke([idx](CommandPalette& cp) {
            if (idx < cp.matches_.size()) {
                cp.selected_ = idx;
                cp.syncSelectionValue();
            }
        });
        return changed;
    }

    bool onPointer(const PointerButtonEvent& e, UiContext& c) override {
        if (e.button != MouseButton::Left || !e.pressed) return false;
        std::size_t idx = indexAt(e.x, e.y);
        if (idx >= matchCount()) return false;
        WeakRef<CommandPalette> ownerRef = owner_;
        return ownerRef.invoke([idx, &c](CommandPalette& cp) { cp.executeIndex(idx, c); });
    }

    bool canConsumeScroll(float, float dy) const override {
        if (dy > 0.f) return scrollOffset_ < maxScrollOffset();
        if (dy < 0.f) return scrollOffset_ > 0;
        return false;
    }

    bool onScroll(const ScrollEvent& e, UiContext&) override {
        std::size_t total = matchCount();
        if (e.deltaY == 0.f || total == 0) return false;
        std::size_t prev = scrollOffset_;
        std::size_t steps = static_cast<std::size_t>(
            std::max(1.f, std::round(std::abs(e.deltaY) / kPaletteRowHeight)));
        if (e.deltaY > 0.f) {
            scrollOffset_ = std::min(maxScrollOffset(), scrollOffset_ + steps);
        } else {
            scrollOffset_ = scrollOffset_ > steps ? scrollOffset_ - steps : 0;
        }
        if (scrollOffset_ == prev) return false;
        std::size_t lastVisible = std::min(total - 1, scrollOffset_ + visibleRows() - 1);
        owner_.invoke([this, lastVisible](CommandPalette& cp) {
            cp.selected_ = std::clamp(cp.selected_, scrollOffset_, lastVisible);
            cp.syncSelectionValue();
        });
        return true;
    }

    void onCancel() override {
        hoveredIdx_ = std::string::npos;
        Widget::onCancel();
    }

private:
    std::size_t indexAt(float x, float y) const noexcept {
        std::size_t total = matchCount();
        if (!contains(clippedBounds, x, y) || total == 0) return std::string::npos;
        std::size_t rel = static_cast<std::size_t>(std::floor((y - bounds.y) / kPaletteRowHeight));
        if (rel >= visibleRows()) return std::string::npos;
        std::size_t idx = scrollOffset_ + rel;
        return idx < total ? idx : std::string::npos;
    }

    void paintMatches(Painter& p, UiContext& c, const CommandPalette& cp) {
        const auto& t = c.theme;
        if (cp.matches_.empty()) {
            c.text(p, inset(bounds, 10.f, 0.f), "No matching commands", t.textSecondary, 13.f);
            return;
        }
        std::size_t maxRows = visibleRows();
        clampScroll();
        std::size_t end = std::min(cp.matches_.size(), scrollOffset_ + maxRows);
        for (std::size_t i = scrollOffset_; i < end; ++i) {
            paintMatchRow(p, c, cp, i, bounds.y + float(i - scrollOffset_) * kPaletteRowHeight);
        }
    }

    void paintMatchRow(Painter& p, UiContext& c, const CommandPalette& cp, std::size_t idx,
                       float y) const {
        const auto& t = c.theme;
        const auto& m = cp.matches_[idx];
        RectF row{bounds.x, y, bounds.width, kPaletteRowHeight};
        bool sel = idx == cp.selected_;
        if (sel) c.fill(p, inset(row, 2.f, 2.f), t.selection, c.itemRadius(6.f));
        else if (hovered && idx == hoveredIdx_) c.fill(p, inset(row, 2.f, 2.f), t.surfaceHover, c.itemRadius(6.f));
        Color fg = sel ? ensureContrast(t.onSelection, t.selection) : t.text;
        RectF inner = inset(row, 10.f, 0.f);
        if (m.shortcutHint.empty()) {
            c.text(p, inner, m.label, fg, 14.f, false, true);
            return;
        }
        float hintW = std::min(inner.width * 0.4f, c.width(m.shortcutHint, 12.f) + 6.f);
        c.text(p, {inner.x, inner.y, std::max(0.f, inner.width - hintW - 8.f), inner.height},
               m.label, fg, 14.f, false, true);
        Color hintFg = sel ? fg : t.textSecondary;
        c.text(p, {inner.right() - hintW, inner.y, hintW, inner.height},
               m.shortcutHint, hintFg, 12.f, false, true);
    }

    WeakRef<CommandPalette> owner_;
    std::size_t scrollOffset_{0};
    std::size_t hoveredIdx_{std::string::npos};
};

CommandPalette::CommandPalette(ActionRegistry& registry)
    : FlexBox(Direction::Column, 8.f, 12.f), registry_(registry) {
    role = SemanticRole::Dialog;
    accessibleName = "Command Palette";
    semanticId = "command_palette";
    preferred = {460.f, 300.f};

    auto& edit = emplace<PaletteFilterEdit>();
    edit.semanticId = "command_palette/filter";
    edit.accessibleName = "Filter commands";
    edit.placeholder = "Type a command...";
    edit.setLeadingMask("palette/search",
                        [](unsigned px) { return icons::render(icons::search, px); });
    edit.keep(edit.changed.connect(WeakRef<CommandPalette>(*this),
                                   [](CommandPalette& cp, std::string) { cp.rebuildMatches(); }));
    edit.keep(edit.enterPressed.connect(WeakRef<CommandPalette>(*this), [](CommandPalette& cp) {
        if (auto* c = cp.contextPtr()) cp.executeSelected(*c);
    }));
    edit.keep(edit.escapePressed.connect(WeakRef<CommandPalette>(*this), [](CommandPalette& cp) {
        if (auto* c = cp.contextPtr()) cp.dismiss(*c);
    }));
    filter_ = WeakRef<LineEdit>(edit);

    auto& list = emplace<ResultList>(*this);
    list.semanticId = "command_palette/results";
    list.flexGrow = 1.f;
    results_ = WeakRef<ResultList>(list);
    keep(registry.actionChanged.connect(WeakRef<CommandPalette>(*this), [](CommandPalette& palette, const auto&) {
        palette.rebuildMatches();
        palette.requestFrame();
    }));
    rebuildMatches();
}

LineEdit* CommandPalette::filterPtr() const noexcept {
    LineEdit* ptr = nullptr;
    filter_.invoke([&ptr](LineEdit& edit) { ptr = &edit; });
    return ptr;
}

LineEdit& CommandPalette::filter() const {
    if (auto* ptr = filterPtr()) return *ptr;
    throw std::logic_error("CommandPalette filter has been destroyed");
}

CommandPalette& CommandPalette::open(ActionRegistry& registry, OverlayStack& overlays,
                                     UiContext& context) {
    return open(std::make_unique<CommandPalette>(registry), overlays, context);
}

CommandPalette& CommandPalette::open(std::unique_ptr<CommandPalette> palette, OverlayStack& overlays,
                                     UiContext& context) {
    auto& ref = static_cast<CommandPalette&>(overlays.push(std::move(palette), context));
    if (auto* edit = ref.filterPtr()) context.focus(edit);
    return ref;
}

void CommandPalette::dismiss(UiContext& context) {
    if (auto* stack = OverlayStack::ancestor(*this); stack && stack->top() == this) {
        stack->close(context);
        return;
    }
    visible = false;
    onDismiss(context);
}

void CommandPalette::onDismiss(UiContext&) {
    if (std::exchange(dismissedFlag_, true)) return;
    dismissed.emit();
}

std::string_view CommandPalette::selectedActionId() const noexcept {
    if (selected_ >= matches_.size()) return {};
    return matches_[selected_].id;
}

void CommandPalette::setQuery(std::string query) {
    filter_.invoke([&query](LineEdit& edit) { edit.setText(std::move(query)); });
}

void CommandPalette::syncSelectionValue() {
    Widget::value = selected_ < matches_.size() ? matches_[selected_].id : std::string{};
}

void CommandPalette::rebuildMatches() {
    matches_.clear();
    std::string q;
    filter_.invoke([&q](const LineEdit& edit) { q = edit.text(); });
    registry_.invoke([&](const ActionRegistry& reg) {
        for (const auto& action : reg.all()) {
            if (!action.enabled) continue;
            auto sc = bestActionScore(q, action);
            if (!sc) continue;
            matches_.push_back(Match{action.id, action.label, action.shortcutHint, *sc});
        }
    });
    std::stable_sort(matches_.begin(), matches_.end(),
                     [](const Match& a, const Match& b) { return a.score > b.score; });
    selected_ = 0;
    syncSelectionValue();
    results_.invoke([](ResultList& list) { list.resetScroll(); });
}

void CommandPalette::selectIndex(std::size_t index) {
    if (matches_.empty()) return;
    selected_ = std::min(index, matches_.size() - 1);
    syncSelectionValue();
    results_.invoke([](ResultList& list) { list.ensureSelectedVisible(); });
}

void CommandPalette::moveSelection(int delta) {
    if (matches_.empty()) return;
    const std::size_t n = matches_.size();
    selected_ = (selected_ + (delta > 0 ? 1 : n - 1)) % n;
    syncSelectionValue();
    results_.invoke([](ResultList& list) { list.ensureSelectedVisible(); });
}

void CommandPalette::executeIndex(std::size_t index, UiContext& c) {
    if (index >= matches_.size()) return;
    std::string actionId = matches_[index].id;
    WeakRef<ActionRegistry> regRef = registry_;
    WeakRef<CommandPalette> self(*this);
    dismiss(c);
    bool triggered = false;
    regRef.invoke([&](ActionRegistry& reg) { triggered = reg.trigger(actionId); });
    if (triggered) {
        self.invoke([&](CommandPalette& cp) { cp.executed.emit(actionId); });
    }
}

void CommandPalette::executeSelected(UiContext& c) {
    if (matches_.empty()) {
        dismiss(c);
        return;
    }
    executeIndex(selected_, c);
}

void CommandPalette::paint(Painter& p, UiContext& c) {
    c.fill(p, bounds, c.theme.surfaceRaised, c.surfaceRadius(10.f));
    c.outline(p, bounds, c.theme.border, c.surfaceRadius(10.f));
}

bool CommandPalette::onKey(const KeyEvent& e, UiContext& c) {
    if (e.key == Key::Return) { executeSelected(c); return true; }
    if (e.key == Key::Escape) { dismiss(c); return true; }
    if (e.key == Key::Down) { moveSelection(1); return true; }
    if (e.key == Key::Up) { moveSelection(-1); return true; }
    if (matches_.empty()) return false;
    std::size_t page = 7u;
    results_.invoke([&page](const ResultList& list) { page = list.visibleRows(); });
    if (auto target = paletteNavTarget(e.key, selected_, matches_.size(), page)) {
        selectIndex(*target);
        return true;
    }
    return false;
}

} // namespace nuski::ui
