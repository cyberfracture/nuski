#pragma once

#include <nuski/core/reactive.h>
#include <nuski/ui/controls.h>
#include <nuski/ui/desktop_controls.h>
#include <nuski/ui/layout.h>
#include <nuski/ui/text_controls.h>

#include <concepts>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace nuski::ui::dsl {

template <class W>
class Builder;

namespace detail {

struct ChildItem {
    std::unique_ptr<Widget> widget;
    std::optional<GridPlacement> placement;
};

struct OptionalChild {
    std::unique_ptr<Widget> widget;
    std::optional<GridPlacement> placement;

    explicit operator bool() const noexcept { return static_cast<bool>(widget); }
    operator std::unique_ptr<Widget>() && noexcept { return std::move(widget); }
};

struct ChildList {
    std::vector<ChildItem> items;
};

template <class T>
struct IsBuilder : std::false_type {};

template <class W>
struct IsBuilder<Builder<W>> : std::true_type {};

template <class T>
struct IsWidgetPtr : std::false_type {};

template <class W>
    requires std::derived_from<W, Widget>
struct IsWidgetPtr<std::unique_ptr<W>> : std::true_type {};

template <class T>
struct IsReactiveSource : std::false_type {};

template <class T>
struct IsReactiveSource<Observable<T>> : std::true_type {};

template <class T>
struct IsReactiveSource<Computed<T>> : std::true_type {};

template <class T>
concept SingleChildArg = IsBuilder<std::remove_cvref_t<T>>::value ||
                         IsWidgetPtr<std::remove_cvref_t<T>>::value ||
                         std::same_as<std::remove_cvref_t<T>, OptionalChild>;

template <class T>
concept ChildArg = SingleChildArg<T> || std::same_as<std::remove_cvref_t<T>, ChildList>;

template <class T>
struct CreatedWidgetType {
    using type = Widget;
};

template <class W>
struct CreatedWidgetType<Builder<W>> {
    using type = W;
};

template <class W>
    requires std::derived_from<W, Widget>
struct CreatedWidgetType<std::unique_ptr<W>> {
    using type = W;
};

template <class W>
ChildItem toChildItem(Builder<W>&& builder) {
    return builder.takeItem();
}

template <class W>
    requires std::derived_from<W, Widget>
ChildItem toChildItem(std::unique_ptr<W>&& ptr) {
    return {std::move(ptr), std::nullopt};
}

inline ChildItem toChildItem(OptionalChild&& child) {
    return {std::move(child.widget), std::move(child.placement)};
}

inline void addItemTo(Widget& parent, ChildItem&& item) {
    if (!item.widget) return;
    parent.add(std::move(item.widget));
}

inline void addItemTo(GridBox& parent, ChildItem&& item) {
    if (!item.widget) return;
    Widget& added = parent.add(std::move(item.widget));
    if (item.placement) parent.setPlacement(added, std::move(*item.placement));
}

template <class Parent, SingleChildArg Child>
void appendChild(Parent& parent, Child&& child) {
    addItemTo(parent, toChildItem(std::move(child)));
}

template <class Parent>
void appendChild(Parent& parent, ChildList&& list) {
    for (auto& item : list.items) addItemTo(parent, std::move(item));
}

template <class Source>
void bindReadOnly(Label& w, const Source& src) {
    using T = std::remove_cvref_t<decltype(src.get())>;
    if constexpr (std::same_as<T, std::string>) {
        w.keep(bindObservable(src, WeakRef<Label>(w),
                              [](Label& target, const std::string& v) {
                                  target.accessibleName = v;
                              }));
    } else {
        w.keep(bindObservable(src, WeakRef<Label>(w),
                              [](Label& target, const T& v) {
                                  target.accessibleName = std::to_string(v);
                              }));
    }
}

template <class Source>
void bindReadOnly(ToggleSwitch& w, const Source& src) {
    w.keep(bindObservable(src, WeakRef<ToggleSwitch>(w),
                          [](ToggleSwitch& target, bool v) {
                              if (target.states.checked != v) target.setChecked(v);
                          }));
}

template <class Source>
void bindReadOnly(Button& w, const Source& src) {
    w.keep(bindObservable(src, WeakRef<Button>(w),
                          [](Button& target, const std::string& v) {
                              target.accessibleName = v;
                          }));
}

template <class Source>
void bindReadOnly(LineEdit& w, const Source& src) {
    w.keep(bindObservable(src, WeakRef<LineEdit>(w),
                          [](LineEdit& target, const std::string& v) {
                              if (target.text() != v) target.setText(v);
                          }));
}

template <class Source>
void bindReadOnly(Slider& w, const Source& src) {
    w.keep(bindObservable(src, WeakRef<Slider>(w),
                          [](Slider& target, float v) {
                              if (target.value() != v) target.setValue(v);
                          }));
}

template <class T>
std::weak_ptr<int> attachObservableSentinel(Widget& w, Observable<T>& obs) {
    auto alive = std::make_shared<int>(1);
    std::weak_ptr<int> weak = alive;
    w.keep(obs.subscribe([token = std::move(alive)](const T&) { (void)token; }));
    return weak;
}

template <class T>
void bindTwoWayReverse(Widget&, Observable<T>&) {}

inline void bindTwoWayReverse(ToggleSwitch& w, Observable<bool>& obs) {
    auto weak = attachObservableSentinel(w, obs);
    w.keep(w.toggled.connect([&obs, weak = std::move(weak)](bool v) {
        if (weak.lock()) obs.set(v);
    }));
}

inline void bindTwoWayReverse(LineEdit& w, Observable<std::string>& obs) {
    auto weak = attachObservableSentinel(w, obs);
    w.keep(w.changed.connect([&obs, weak = std::move(weak)](const std::string& v) {
        if (weak.lock()) obs.set(v);
    }));
}

inline void bindTwoWayReverse(Slider& w, Observable<float>& obs) {
    auto weak = attachObservableSentinel(w, obs);
    w.keep(w.valueChanged.connect([&obs, weak = std::move(weak)](float v) {
        if (weak.lock()) obs.set(v);
    }));
}

template <class Fn>
void connectChange(ToggleSwitch& w, Fn&& fn) {
    w.keep(w.toggled.connect(std::forward<Fn>(fn)));
}

template <class Fn>
void connectChange(LineEdit& w, Fn&& fn) {
    w.keep(w.changed.connect(std::forward<Fn>(fn)));
}

template <class Fn>
void connectChange(Slider& w, Fn&& fn) {
    w.keep(w.valueChanged.connect(std::forward<Fn>(fn)));
}

template <class Fn>
void connectChange(SegmentedControl& w, Fn&& fn) {
    w.keep(w.changed.connect(std::forward<Fn>(fn)));
}

template <class CreatedW, class Item, class UpdateFn>
void invokeReconcileUpdate(Widget& widget, const Item& item, UpdateFn& updateFn) {
    if constexpr (std::invocable<UpdateFn&, CreatedW&, const Item&>) {
        std::invoke(updateFn, static_cast<CreatedW&>(widget), item);
    } else if constexpr (std::invocable<UpdateFn&, Widget&, const Item&>) {
        std::invoke(updateFn, widget, item);
    }
}

inline void applyPlacementIfGrid(Widget& container, Widget& child,
                                 std::optional<GridPlacement>&& placement) {
    if (!placement) return;
    if (auto* grid = dynamic_cast<GridBox*>(&container))
        grid->setPlacement(child, std::move(*placement));
}

} // namespace detail

template <class W>
class Builder {
    static_assert(std::derived_from<W, Widget>, "Builder<W> requires W to derive from Widget");

public:
    explicit Builder(std::unique_ptr<W> widget) noexcept : widget_(std::move(widget)) {}
    Builder(Builder&&) noexcept = default;
    Builder& operator=(Builder&&) noexcept = default;
    Builder(const Builder&) = delete;
    Builder& operator=(const Builder&) = delete;

    [[nodiscard]] W* get() const noexcept { return widget_.get(); }
    [[nodiscard]] std::unique_ptr<W> build() noexcept { return std::move(widget_); }

    operator std::unique_ptr<Widget>() && noexcept { return std::move(widget_); }

    Builder&& id(std::string_view semanticId) {
        widget_->semanticId = std::string(semanticId);
        return std::move(*this);
    }

    Builder&& name(std::string accessibleName) {
        widget_->accessibleName = std::move(accessibleName);
        return std::move(*this);
    }

    Builder&& tooltip(std::string tip) {
        widget_->tooltip = std::move(tip);
        return std::move(*this);
    }

    Builder&& grow(float weight = 1.0f) {
        widget_->flexGrow = weight;
        return std::move(*this);
    }

    Builder&& shrink(float weight) {
        widget_->flexShrink = weight;
        return std::move(*this);
    }

    Builder&& size(float width, float height) {
        widget_->preferred = {width, height};
        return std::move(*this);
    }

    Builder&& preferred(float width, float height) {
        widget_->preferred = {width, height};
        return std::move(*this);
    }

    Builder&& minSize(float width, float height) {
        widget_->minSize = {width, height};
        return std::move(*this);
    }

    Builder&& maxSize(float width, float height) {
        widget_->maxSize = {width, height};
        return std::move(*this);
    }

    Builder&& visible(bool isVisible) {
        widget_->visible = isVisible;
        return std::move(*this);
    }

    Builder&& enabled(bool isEnabled) {
        widget_->states.enabled = isEnabled;
        return std::move(*this);
    }

    Builder&& direction(LayoutDirection dir) {
        widget_->layoutDirection = dir;
        return std::move(*this);
    }

    Builder&& place(GridPlacement placement) {
        placement_ = std::move(placement);
        return std::move(*this);
    }

    Builder&& area(std::string areaName) {
        placement_ = GridPlacement{std::nullopt, std::nullopt, 1, 1, std::move(areaName)};
        return std::move(*this);
    }

    Builder&& cell(std::size_t row, std::size_t col, std::size_t rowSpan = 1,
                   std::size_t colSpan = 1) {
        placement_ = GridPlacement{row, col, rowSpan, colSpan, {}};
        return std::move(*this);
    }

    Builder&& ref(W*& out) {
        out = widget_.get();
        return std::move(*this);
    }

    template <class Fn>
        requires std::invocable<Fn&, W&>
    Builder&& tap(Fn&& fn) {
        std::invoke(fn, *widget_);
        return std::move(*this);
    }

    Builder&& gap(float px)
        requires std::derived_from<W, FlexBox> || std::derived_from<W, GridBox>
    {
        widget_->gap = px;
        if constexpr (std::derived_from<W, GridBox>) {
            widget_->rowGap.reset();
            widget_->colGap.reset();
        }
        return std::move(*this);
    }

    Builder&& gap(float rowGapPx, float colGapPx)
        requires std::derived_from<W, GridBox>
    {
        widget_->gap = colGapPx;
        widget_->rowGap = rowGapPx;
        widget_->colGap = colGapPx;
        return std::move(*this);
    }

    Builder&& padding(float px)
        requires std::derived_from<W, FlexBox>
    {
        widget_->padding = px;
        widget_->insets = {};
        return std::move(*this);
    }

    Builder&& padding(gfx::EdgeInsets insets)
        requires std::derived_from<W, FlexBox>
    {
        widget_->insets = insets;
        return std::move(*this);
    }

    Builder&& padding(float left, float top, float right, float bottom)
        requires std::derived_from<W, FlexBox>
    {
        widget_->insets = {left, top, right, bottom};
        return std::move(*this);
    }

    Builder&& align(Align alignment)
        requires std::derived_from<W, FlexBox>
    {
        widget_->align = alignment;
        return std::move(*this);
    }

    Builder&& justify(Justify justification)
        requires std::derived_from<W, FlexBox>
    {
        widget_->justify = justification;
        return std::move(*this);
    }

    Builder&& wrap(bool shouldWrap = true)
        requires std::derived_from<W, FlexBox>
    {
        widget_->wrap = shouldWrap;
        return std::move(*this);
    }

    Builder&& areas(std::vector<std::string> templateAreas)
        requires std::derived_from<W, GridBox>
    {
        widget_->setAreas(std::move(templateAreas));
        return std::move(*this);
    }

    Builder&& columns(std::vector<GridTrack> tracks)
        requires std::derived_from<W, GridBox>
    {
        widget_->setColumns(std::move(tracks));
        return std::move(*this);
    }

    Builder&& rows(std::vector<GridTrack> tracks)
        requires std::derived_from<W, GridBox>
    {
        widget_->setRows(std::move(tracks));
        return std::move(*this);
    }

    Builder&& variant(ButtonVariant v)
        requires std::derived_from<W, Button>
    {
        widget_->variant = v;
        return std::move(*this);
    }

    Builder&& placeholder(std::string text)
        requires std::derived_from<W, LineEdit>
    {
        widget_->placeholder = std::move(text);
        return std::move(*this);
    }

    template <class Fn>
        requires std::derived_from<W, Button>
    Builder&& onClick(Fn&& fn) {
        widget_->keep(widget_->clicked.connect(std::forward<Fn>(fn)));
        return std::move(*this);
    }

    template <class Fn>
        requires std::derived_from<W, ToggleSwitch>
    Builder&& onToggle(Fn&& fn) {
        widget_->keep(widget_->toggled.connect(std::forward<Fn>(fn)));
        return std::move(*this);
    }

    template <class Fn>
    Builder&& onChange(Fn&& fn) {
        detail::connectChange(*widget_, std::forward<Fn>(fn));
        return std::move(*this);
    }

    template <class Source, class Fn>
    Builder&& bind(const Source& source, Fn&& updater) {
        widget_->keep(bindObservable(source, WeakRef<W>(*widget_), std::forward<Fn>(updater)));
        return std::move(*this);
    }

    // Two-way binding: destroying the bound Observable before the widget is safe
    // (subsequent widget edits become no-ops), whereas moving a currently bound
    // Observable in memory is unsupported.
    template <class T>
    Builder&& bind(Observable<T>& source) {
        detail::bindReadOnly(*widget_, source);
        detail::bindTwoWayReverse(*widget_, source);
        return std::move(*this);
    }

    template <class T>
    Builder&& bind(const Observable<T>& source) {
        detail::bindReadOnly(*widget_, source);
        return std::move(*this);
    }

    template <class T>
    Builder&& bind(const Computed<T>& source) {
        detail::bindReadOnly(*widget_, source);
        return std::move(*this);
    }

    template <detail::ChildArg... Children>
    Builder&& children(Children&&... kids) {
        (detail::appendChild(*widget_, std::move(kids)), ...);
        return std::move(*this);
    }

    detail::ChildItem takeItem() {
        return {std::move(widget_), std::move(placement_)};
    }

private:
    std::unique_ptr<W> widget_;
    std::optional<GridPlacement> placement_;
};

template <class Key>
class KeyedReconciler {
public:
    template <class Range, class KeyFn, class CreateFn, class UpdateFn>
    void reconcile(Widget& container, const Range& items, KeyFn&& keyFn, CreateFn&& createFn,
                   UpdateFn&& updateFn) {
        using ItemRef = decltype(*std::begin(items));
        using RawRet = std::remove_cvref_t<std::invoke_result_t<CreateFn&, ItemRef>>;
        using CreatedW = typename detail::CreatedWidgetType<RawRet>::type;
        auto nextKeys = collectKeys(items, keyFn);
        if (matchesOrder(container, nextKeys) &&
            updateInPlace<CreatedW>(container, items, nextKeys, updateFn)) {
            return;
        }
        rebuildOrdered<CreatedW>(container, items, nextKeys, createFn, updateFn);
    }

    template <class Range, class KeyFn, class CreateFn>
    void reconcile(Widget& container, const Range& items, KeyFn&& keyFn, CreateFn&& createFn) {
        reconcile(container, items, std::forward<KeyFn>(keyFn), std::forward<CreateFn>(createFn),
                  [](Widget&, const auto&) {});
    }

    [[nodiscard]] std::size_t size() const noexcept { return order_.size(); }

private:
    template <class Range, class KeyFn>
    static std::vector<Key> collectKeys(const Range& items, KeyFn& keyFn) {
        std::vector<Key> keys;
        for (const auto& item : items) keys.push_back(std::invoke(keyFn, item));
        return keys;
    }

    [[nodiscard]] static Widget* resolveOwned(const Widget& container,
                                              const WeakRef<Widget>& ref) noexcept {
        Widget* resolved = nullptr;
        ref.invoke([&](Widget& w) {
            if (w.parent() == &container) resolved = &w;
        });
        return resolved;
    }

    [[nodiscard]] Widget* resolveKey(const Widget& container, const Key& key) const noexcept {
        auto it = widgets_.find(key);
        if (it == widgets_.end()) return nullptr;
        return resolveOwned(container, it->second);
    }

    [[nodiscard]] bool matchesOrder(const Widget& container,
                                    const std::vector<Key>& nextKeys) const noexcept {
        if (order_.size() != nextKeys.size() || order_ != nextKeys) return false;
        for (const auto& key : order_) {
            if (!resolveKey(container, key)) return false;
        }
        return true;
    }

    template <class CreatedW, class Range, class UpdateFn>
    bool updateInPlace(Widget& container, const Range& items, const std::vector<Key>& keys,
                       UpdateFn& updateFn) {
        std::size_t i = 0;
        for (const auto& item : items) {
            Widget* ptr = resolveKey(container, keys[i++]);
            if (!ptr) return false;
            detail::invokeReconcileUpdate<CreatedW>(*ptr, item, updateFn);
        }
        return true;
    }

    std::unordered_map<Key, std::unique_ptr<Widget>> detachAll(Widget& container) {
        std::unordered_map<Key, std::unique_ptr<Widget>> pool;
        pool.reserve(widgets_.size());
        for (const auto& [key, ref] : widgets_) {
            if (Widget* ptr = resolveOwned(container, ref)) {
                if (auto owned = container.take(*ptr)) pool.emplace(key, std::move(owned));
            }
        }
        order_.clear();
        widgets_.clear();
        return pool;
    }

    template <class CreatedW, class Range, class CreateFn, class UpdateFn>
    void rebuildOrdered(Widget& container, const Range& items, const std::vector<Key>& nextKeys,
                        CreateFn& createFn, UpdateFn& updateFn) {
        auto pool = detachAll(container);
        order_.reserve(nextKeys.size());
        std::size_t i = 0;
        for (const auto& item : items) {
            const Key& key = nextKeys[i++];
            if (widgets_.contains(key)) continue;
            if (auto it = pool.find(key); it != pool.end()) {
                Widget& reused = container.add(std::move(it->second));
                pool.erase(it);
                detail::invokeReconcileUpdate<CreatedW>(reused, item, updateFn);
                order_.push_back(key);
                widgets_[key] = WeakRef<Widget>(reused);
                continue;
            }
            auto created = detail::toChildItem(std::invoke(createFn, item));
            if (!created.widget) continue;
            Widget& added = container.add(std::move(created.widget));
            detail::applyPlacementIfGrid(container, added, std::move(created.placement));
            order_.push_back(key);
            widgets_[key] = WeakRef<Widget>(added);
        }
    }

    std::vector<Key> order_;
    std::unordered_map<Key, WeakRef<Widget>> widgets_;
};

template <detail::ChildArg... Children>
Builder<FlexBox> col(Children&&... children) {
    auto box = std::make_unique<FlexBox>(Direction::Column);
    (detail::appendChild(*box, std::move(children)), ...);
    return Builder<FlexBox>(std::move(box));
}

template <detail::ChildArg... Children>
Builder<FlexBox> row(Children&&... children) {
    auto box = std::make_unique<FlexBox>(Direction::Row);
    (detail::appendChild(*box, std::move(children)), ...);
    return Builder<FlexBox>(std::move(box));
}

template <detail::ChildArg... Children>
Builder<GridBox> grid(std::vector<GridTrack> columns, Children&&... children) {
    auto box = std::make_unique<GridBox>(std::move(columns));
    (detail::appendChild(*box, std::move(children)), ...);
    return Builder<GridBox>(std::move(box));
}

template <detail::ChildArg... Children>
Builder<GridBox> grid(std::vector<GridTrack> columns, std::vector<GridTrack> rows,
                      Children&&... children) {
    auto box = std::make_unique<GridBox>(std::move(columns), std::move(rows));
    (detail::appendChild(*box, std::move(children)), ...);
    return Builder<GridBox>(std::move(box));
}

template <detail::ChildArg... Children>
Builder<FlexBox> panel(Children&&... children) {
    auto box = std::make_unique<FlexBox>(Direction::Column);
    box->role = SemanticRole::Panel;
    (detail::appendChild(*box, std::move(children)), ...);
    return Builder<FlexBox>(std::move(box));
}

inline Builder<Label> label(std::string text = {}, float size = 14.0f, bool secondary = false) {
    return Builder<Label>(std::make_unique<Label>(std::move(text), size, secondary));
}

inline Builder<Button> button(std::string caption = {},
                              ButtonVariant variant = ButtonVariant::Tonal) {
    return Builder<Button>(std::make_unique<Button>(std::move(caption), variant));
}

inline Builder<CheckBox> checkbox(std::string caption = {}, bool checked = false) {
    return Builder<CheckBox>(std::make_unique<CheckBox>(std::move(caption), checked));
}

inline Builder<ToggleSwitch> toggle(std::string caption = {}, bool checked = false) {
    return Builder<ToggleSwitch>(std::make_unique<ToggleSwitch>(std::move(caption), checked));
}

inline Builder<LineEdit> input(std::string text = {}) {
    return Builder<LineEdit>(std::make_unique<LineEdit>(std::move(text)));
}

inline Builder<Slider> slider(float min = 0.0f, float max = 1.0f, float initial = 0.0f,
                              float step = 0.0f) {
    return Builder<Slider>(std::make_unique<Slider>(min, max, initial, step));
}

inline Builder<Widget> spacer(float growWeight = 1.0f) {
    auto w = std::make_unique<Widget>(SemanticRole::Panel);
    w->flexGrow = growWeight;
    return Builder<Widget>(std::move(w));
}

inline Builder<Widget> spacer(float width, float height) {
    auto w = std::make_unique<Widget>(SemanticRole::Panel);
    w->preferred = {width, height};
    w->flexGrow = 0.0f;
    w->flexShrink = 0.0f;
    return Builder<Widget>(std::move(w));
}

template <detail::SingleChildArg Child>
detail::OptionalChild when(bool condition, Child&& child) {
    if (!condition) return {};
    auto item = detail::toChildItem(std::move(child));
    return {std::move(item.widget), std::move(item.placement)};
}

template <class Fn>
    requires (!detail::SingleChildArg<Fn>) && std::invocable<Fn&>
detail::OptionalChild when(bool condition, Fn&& factory) {
    if (!condition) return {};
    auto item = detail::toChildItem(std::invoke(factory));
    return {std::move(item.widget), std::move(item.placement)};
}

template <std::ranges::input_range Range, class CreateFn>
    requires (!detail::IsReactiveSource<std::remove_cvref_t<Range>>::value)
detail::ChildList forEach(const Range& items, CreateFn&& createFn) {
    detail::ChildList list;
    for (const auto& item : items) {
        auto built = detail::toChildItem(std::invoke(createFn, item));
        if (built.widget) list.items.push_back(std::move(built));
    }
    return list;
}

template <class Source, class KeyFn, class CreateFn, class UpdateFn>
    requires detail::IsReactiveSource<std::remove_cvref_t<Source>>::value
Builder<FlexBox> forEach(const Source& source, KeyFn&& keyFn, CreateFn&& createFn,
                         UpdateFn&& updateFn) {
    using Range = std::remove_cvref_t<decltype(source.get())>;
    using ItemRef = decltype(*std::begin(source.get()));
    using Key = std::remove_cvref_t<std::invoke_result_t<std::decay_t<KeyFn>&, ItemRef>>;
    auto box = std::make_unique<FlexBox>(Direction::Column);
    auto reconciler = std::make_shared<KeyedReconciler<Key>>();
    auto kfn = std::make_shared<std::decay_t<KeyFn>>(std::forward<KeyFn>(keyFn));
    auto cfn = std::make_shared<std::decay_t<CreateFn>>(std::forward<CreateFn>(createFn));
    auto ufn = std::make_shared<std::decay_t<UpdateFn>>(std::forward<UpdateFn>(updateFn));
    box->keep(bindObservable(source, WeakRef<FlexBox>(*box),
                             [reconciler, kfn, cfn, ufn](FlexBox& container, const Range& items) {
                                 reconciler->reconcile(container, items, *kfn, *cfn, *ufn);
                             }));
    return Builder<FlexBox>(std::move(box));
}

template <class Source, class KeyFn, class CreateFn>
    requires detail::IsReactiveSource<std::remove_cvref_t<Source>>::value
Builder<FlexBox> forEach(const Source& source, KeyFn&& keyFn, CreateFn&& createFn) {
    return forEach(source, std::forward<KeyFn>(keyFn), std::forward<CreateFn>(createFn),
                   [](Widget&, const auto&) {});
}

} // namespace nuski::ui::dsl
