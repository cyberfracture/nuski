#include <nuski/ui/ui_context.h>

namespace nuski::ui {
bool contains(RectF b, float x, float y) {
    return x >= b.x && y >= b.y && x < b.right() && y < b.bottom();
}

RectF inset(RectF b, float x, float y) {
    return {b.x + x, b.y + y, std::max(0.f, b.width - 2 * x), std::max(0.f, b.height - 2 * y)};
}

std::uint32_t semanticHash(std::string_view id) {
    std::uint32_t h = 2166136261u;
    for (unsigned char c : id)
        h = (h ^ c) * 16777619u;
    return id.empty() ? 0 : h;
}

Widget::Widget(SemanticRole role, std::string name) : accessibleName(std::move(name)), role(role) {
}
Widget::~Widget() {
    detachLifetime();
}

void Widget::bind(WeakRef<UiContext> context) {
    context_ = context;
    for (auto& child : children_)
        child->bind(context);
}

Widget& Widget::add(std::unique_ptr<Widget> child) {
    if (!child) throw std::invalid_argument("null widget");
    child->parent_ = this;
    child->bind(context_);
    children_.push_back(std::move(child));
    return *children_.back();
}

std::unique_ptr<Widget> Widget::take(Widget& child) {
    auto it = std::find_if(children_.begin(), children_.end(), [&](auto& w) { return w.get() == &child; });
    if (it == children_.end()) return {};
    auto result = std::move(*it);
    children_.erase(it);
    result->parent_ = nullptr;
    result->bind({});
    return result;
}

Widget* Widget::find(std::string_view id) {
    if (semanticId == id) return this;
    for (auto& child : children_)
        if (auto* found = child->find(id)) return found;
    return nullptr;
}

bool Widget::within(const Widget& ancestor) const {
    for (auto w = this; w; w = w->parent_)
        if (w == &ancestor) return true;
    return false;
}

bool Widget::interactive() const {
    for (auto w = this; w; w = w->parent_)
        if (!w->visible || !w->states.enabled) return false;
    return true;
}

float Widget::textWidth(std::string_view text, float size) const {
    float width = text.size() * size * 0.6f;
    context_.invoke([&](UiContext& c) { width = c.width(text, size); });
    return width;
}

SizeF Widget::sized(SizeF s) const {
    if (preferred.width > 0) s.width = preferred.width;
    if (preferred.height > 0) s.height = preferred.height;
    return s;
}

SizeF Widget::measureCached(float w, float h) {
    std::uint64_t epoch = 0;
    context_.invoke([&](UiContext& c) { epoch = c.layoutEpoch(); });
    if (epoch && epoch == measureEpoch_ && measureW_ == w && measureH_ == h) return measureResult_;
    measureResult_ = measure(w, h);
    measureEpoch_ = epoch;
    measureW_ = w;
    measureH_ = h;
    return measureResult_;
}

SizeF Widget::measure(float w, float h) {
    SizeF s{};
    for (auto& child : children_) {
        if (!child->visible) continue;
        auto size = child->measureCached(w, h);
        s.width = std::max(s.width, size.width);
        s.height = std::max(s.height, size.height);
    }
    return sized(s);
}

void Widget::setBounds(RectF b) {
    bounds = b;
    clippedBounds = parent_ ? b.intersected(parent_->clippedBounds) : b;
}

void Widget::arrange(RectF b) {
    setBounds(b);
    for (auto& child : children_)
        if (child->visible) child->arrange(b);
}

Widget* Widget::hitTest(float x, float y) {
    if (!visible || !contains(clippedBounds, x, y)) return nullptr;
    for (auto it = children_.rbegin(); it != children_.rend(); ++it)
        if (auto* hit = (*it)->hitTest(x, y)) return hit;
    return this;
}

void Widget::paintChildren(Painter& p, UiContext& c) {
    for (auto& child : children_)
        child->paintTree(p, c);
}

Color Widget::focusRingColor(const UiContext& c) const {
    return c.theme.focusRing;
}

void Widget::paintTree(Painter& p, UiContext& c) {
    if (!visible || clippedBounds.empty()) return;
    p.pushClip(c.physical(clippedBounds));
    p.setSemanticId(semanticHash(semanticId));
    textTruncated = false;
    paint(p, c);
    paintChildren(p, c);
    p.setSemanticId(semanticHash(semanticId));
    paintForeground(p, c);
    if (states.focused) c.outline(p, inset(bounds, 1, 1), focusRingColor(c), 5, 2);
    p.popClip();
}
} // namespace nuski::ui
