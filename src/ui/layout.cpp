#include <nuski/ui/layout.h>
#include <numeric>

namespace nuski::ui {
namespace {
struct Axes {
    bool row;
    float main(SizeF s) const { return row ? s.width : s.height; }
    float cross(SizeF s) const { return row ? s.height : s.width; }
    SizeF size(float m, float c) const { return row ? SizeF{m, c} : SizeF{c, m}; }
    RectF place(RectF b, float m, float c, float len, float depth) const {
        if (row) return {b.x + m, b.y + c, len, depth};
        return {b.x + c, b.y + m, depth, len};
    }
};

struct Cell {
    Widget* item;
    float length, depth;
};
struct Line {
    std::vector<Cell> cells;
    float length{}, depth{}, grow{}, shrink{};
    void append(Cell cell, float gap) {
        if (!cells.empty()) length += gap;
        cells.push_back(cell);
        length += cell.length;
        depth = std::max(depth, cell.depth);
        grow += std::max(0.f, cell.item->flexGrow);
        shrink += std::max(0.f, cell.item->flexShrink) * cell.length;
    }
};

std::vector<Line> lines(const FlexBox& box, Axes axes, SizeF space) {
    std::vector<Line> result;
    for (auto& child : box.children()) {
        if (!child->visible) continue;
        auto s = child->measureCached(space.width, space.height);
        float length = axes.main(s);
        if (result.empty() || (box.wrap && result.back().length + box.gap + length > axes.main(space)))
            result.emplace_back();
        result.back().append({child.get(), length, axes.cross(s)}, box.gap);
    }
    return result;
}

float distribute(Line& line, float extra) {
    if (extra >= 0) {
        if (!line.grow) return extra;
        for (auto& cell : line.cells)
            cell.length += extra * std::max(0.f, cell.item->flexGrow) / line.grow;
        return 0;
    }
    // Freeze exhausted cells and redistribute any remaining deficit.
    while (extra < 0 && line.shrink > 0) {
        float deficit = -extra;
        extra = 0;
        float weight = 0;
        for (auto& cell : line.cells) {
            float shrink = std::max(0.f, cell.item->flexShrink);
            float next = cell.length - deficit * shrink * cell.length / line.shrink;
            extra += std::min(0.f, next);
            cell.length = std::max(0.f, next);
            weight += cell.length * shrink;
        }
        line.shrink = weight;
    }
    return 0;
}

float offset(Align align, float space) {
    if (align == Align::End) return space;
    return align == Align::Center ? space / 2 : 0;
}

void arrangeLine(const FlexBox& box, Line& line, RectF b, float cross, Axes axes) {
    float free = distribute(line, axes.main({b.width, b.height}) - line.length);
    float gap = box.gap, cursor = 0;
    if (box.justify == Justify::SpaceBetween && line.cells.size() > 1) gap += free / (line.cells.size() - 1);
    if (box.justify == Justify::Center) cursor = free / 2;
    if (box.justify == Justify::End) cursor = free;
    for (auto& cell : line.cells) {
        float depth = box.align == Align::Stretch ? line.depth : std::min(line.depth, cell.depth);
        float start = cross + offset(box.align, line.depth - depth);
        cell.item->arrange(axes.place(b, cursor, start, cell.length, depth));
        cursor += cell.length + gap;
    }
}

float total(const std::vector<float>& tracks, float gap) {
    if (tracks.empty()) return 0;
    return std::accumulate(tracks.begin(), tracks.end(), gap * (tracks.size() - 1));
}

RectF position(RectF area, SizeF size, std::optional<RectF> anchor) {
    float w = std::clamp(size.width, 0.f, area.width), h = std::clamp(size.height, 0.f, area.height);
    if (!anchor) return {area.x + (area.width - w) / 2, area.y + (area.height - h) / 2, w, h};
    float x = anchor->x, y = anchor->bottom();
    if (x + w > area.right()) x = anchor->right() - w;
    if (y + h > area.bottom()) y = anchor->y - h;
    return {std::clamp(x, area.x, area.right() - w), std::clamp(y, area.y, area.bottom() - h), w, h};
}
} // namespace

SizeF FlexBox::measure(float w, float h) {
    Axes axes{direction == Direction::Row};
    auto space = inset({0, 0, w, h}, padding, padding);
    auto rows = lines(*this, axes, {space.width, space.height});
    float length = 0, depth = 0;
    for (auto& row : rows) {
        length = std::max(length, row.length);
        depth += row.depth;
    }
    if (!rows.empty()) depth += gap * (rows.size() - 1);
    return sized(axes.size(length + 2 * padding, depth + 2 * padding));
}

void FlexBox::arrange(RectF rect) {
    setBounds(rect);
    auto b = inset(rect, padding, padding);
    Axes axes{direction == Direction::Row};
    auto rows = lines(*this, axes, {b.width, b.height});
    float cross = 0;
    for (auto& row : rows) {
        if (!wrap) row.depth = axes.cross({b.width, b.height});
        arrangeLine(*this, row, b, cross, axes);
        cross += row.depth + gap;
    }
}

GridBox::GridBox(std::vector<GridTrack> columns, float gap) : gap(gap), columns_(std::move(columns)) {
    if (columns_.empty()) columns_.push_back(GridTrack::fr());
}

void GridBox::measureColumns(float w, float h) {
    using Kind = GridTrack::Kind;
    auto n = columns_.size();
    widths_.assign(n, 0);
    cells_.clear();
    float weight = 0;
    for (size_t i = 0; i < n; ++i) {
        auto t = columns_[i];
        if (t.kind == Kind::Fixed) widths_[i] = t.units;
        if (t.kind == Kind::Fr) weight += t.units;
    }
    for (auto& child : children()) {
        if (!child->visible) continue;
        size_t col = cells_.size() % n;
        cells_.push_back(child.get());
        if (columns_[col].kind == Kind::Auto)
            widths_[col] = std::max(widths_[col], child->measureCached(w, h).width);
    }
    float unit = weight > 0 ? std::max(0.f, w - total(widths_, gap)) / weight : 0;
    for (size_t i = 0; i < n; ++i)
        if (columns_[i].kind == Kind::Fr) widths_[i] = unit * columns_[i].units;
}

SizeF GridBox::measure(float w, float h) {
    measureColumns(w, h);
    auto n = columns_.size();
    heights_.assign((cells_.size() + n - 1) / n, 0);
    for (size_t i = 0; i < cells_.size(); ++i) {
        auto& row = heights_[i / n];
        row = std::max(row, cells_[i]->measureCached(widths_[i % n], h).height);
    }
    return sized({total(widths_, gap), total(heights_, gap)});
}

void GridBox::arrange(RectF b) {
    setBounds(b);
    measure(b.width, b.height);
    float x = b.x, y = b.y;
    for (size_t i = 0; i < cells_.size(); ++i) {
        auto col = i % columns_.size();
        auto h = heights_[i / columns_.size()];
        cells_[i]->arrange({x, y, widths_[col], h});
        x += widths_[col] + gap;
        if (col + 1 == columns_.size()) {
            x = b.x;
            y += h + gap;
        }
    }
}

void StackBox::sync() {
    for (size_t i = 0; i < children().size(); ++i)
        children()[i]->visible = i == active;
}
SizeF StackBox::measure(float w, float h) {
    sync();
    return Widget::measure(w, h);
}
void StackBox::arrange(RectF b) {
    sync();
    Widget::arrange(b);
}

OverlayStack* OverlayStack::ancestor(Widget& w) {
    for (auto* p = w.parent(); p; p = p->parent())
        if (auto* stack = dynamic_cast<OverlayStack*>(p)) return stack;
    return nullptr;
}

Widget* OverlayStack::top() const {
    Widget* result{};
    if (!layers_.empty()) layers_.back().widget.invoke([&](Widget& w) { result = &w; });
    return result;
}

Widget* OverlayStack::focusScope() {
    return top() ? top() : this;
}

Widget& OverlayStack::push(std::unique_ptr<Widget> child, UiContext& c, std::optional<RectF> anchor) {
    auto& w = add(std::move(child));
    auto previous = c.focused() ? WeakRef<Widget>(*c.focused()) : WeakRef<Widget>{};
    layers_.push_back({WeakRef<Widget>(w), previous, anchor});
    c.cancelCapture();
    arrange(bounds);
    if (!c.traverse(w)) c.focus(nullptr);
    return w;
}

bool OverlayStack::close(UiContext& c) {
    if (layers_.empty()) return false;
    auto layer = layers_.back();
    layers_.pop_back();
    layer.widget.invoke([&](Widget& w) {
        c.destroyLater(w);
        w.onDismiss(c);
    });
    layer.previous.invoke([&](Widget& w) { c.focus(&w); });
    return true;
}

Widget* OverlayStack::hitTest(float x, float y) {
    if (!top()) return Widget::hitTest(x, y);
    if (!visible || !contains(clippedBounds, x, y)) return nullptr;
    if (auto* hit = top()->hitTest(x, y)) return hit;
    return this;
}

void OverlayStack::arrange(RectF b) {
    setBounds(b);
    for (auto& child : children()) {
        if (!child->visible) continue;
        RectF box = b;
        for (auto& layer : layers_)
            layer.widget.invoke([&](Widget& w) {
                if (&w == child.get()) box = position(b, w.measure(b.width, b.height), layer.anchor);
            });
        child->arrange(box);
    }
}

void OverlayStack::paintChildren(Painter& p, UiContext& c) {
    for (auto& child : children()) {
        if (child.get() == top() && !layers_.back().anchor) c.fill(p, bounds, c.theme.scrim);
        child->paintTree(p, c);
    }
}

bool OverlayStack::onPointer(const PointerButtonEvent& e, UiContext& c) {
    auto* w = top();
    if (!w) return false;
    if (e.pressed && !contains(w->bounds, e.x, e.y)) close(c);
    return true;
}
bool OverlayStack::onKey(const KeyEvent& e, UiContext& c) {
    return e.key == Key::Escape && close(c);
}
} // namespace nuski::ui
