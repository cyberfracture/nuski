// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/ui/controls.h>
#include <nuski/ui/icons.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nuski::ui {

struct TextSpan {
    std::string text;
    bool bold{false};
    bool italic{false};
    bool underline{false};
    bool code{false};
    std::optional<Color> color;
    std::function<void()> onClick;
};

class RichText : public Widget {
public:
    static constexpr std::size_t kNone = std::string::npos;

    explicit RichText(std::vector<TextSpan> spans = {});

    void setSpans(std::vector<TextSpan> spans);
    const std::vector<TextSpan>& spans() const noexcept { return spans_; }
    std::size_t lineCount() const noexcept { return lineCount_; }
    RectF spanBounds(std::size_t spanIndex) const noexcept;

    float fontSize{14.f};
    float lineSpacing{4.f};

    SizeF measure(float availW, float availH) override;
    void arrange(RectF box) override;
    window::CursorShape cursorShape() const override;
    void paint(Painter& p, UiContext& c) override;
    bool onPointer(const PointerButtonEvent& e, UiContext& c) override;
    bool onMove(const PointerMoveEvent& e, UiContext& c) override;
    void onCancel() override;

private:
    struct LayoutState;
    struct LayoutKey {
        float width, fontSize, lineSpacing, scale;
        std::uint64_t fonts, monoFonts;
        bool rtl;
        bool operator==(const LayoutKey&) const = default;
    };
    struct Fragment {
        std::size_t spanIndex{0};
        std::string_view text;
        RectF rect{};
        float textWidth{};
    };

    float measurePiece(std::string_view text, const TextSpan& span) const;
    LayoutKey layoutKey(float maxWidth) const;
    SizeF layoutSpans(float maxWidth);
    void layoutParagraph(std::size_t idx, std::string_view text, LayoutState& state);
    std::size_t linkAt(float x, float y) const noexcept;
    void paintFragment(Painter& p, UiContext& c, const Fragment& frag) const;

    std::vector<TextSpan> spans_;
    std::vector<Fragment> fragments_;
    std::size_t lineCount_{0};
    std::size_t hoveredSpan_{kNone};
    std::size_t pressedSpan_{kNone};
    std::optional<LayoutKey> layoutKey_;
    SizeF layoutSize_{};
};

class SpinBox : public Widget {
public:
    explicit SpinBox(double min = 0.0, double max = 100.0, double initial = 0.0,
                     double step = 1.0, int precision = 0);

    double min{0.0};
    double max{100.0};
    double step{1.0};
    int precision{0};

    double value() const noexcept { return value_; }
    void setValue(double v);
    void setRange(double minVal, double maxVal);
    void stepBy(int steps);

    RectF decrementBounds() const noexcept;
    RectF incrementBounds() const noexcept;

    Signal<double> valueChanged;

    SizeF measure(float availW, float availH) override;
    window::CursorShape cursorShape() const override;
    void paint(Painter& p, UiContext& c) override;
    bool onPointer(const PointerButtonEvent& e, UiContext& c) override;
    bool onMove(const PointerMoveEvent& e, UiContext& c) override;
    bool onScroll(const ScrollEvent& e, UiContext& c) override;
    bool canConsumeScroll(float dx, float dy) const override;
    bool onKey(const KeyEvent& e, UiContext& c) override;
    void onCancel() override;

private:
    enum class Part { None, Decrement, Increment };

    double clampValue(double v) const noexcept;
    void syncValueString();
    Part partAt(float x, float y) const noexcept;
    void paintButton(Painter& p, UiContext& c, RectF box, Part part, IconMask& mask,
                     bool enabled);

    double value_{0.0};
    float wheelRemainder_{};
    Part hoveredPart_{Part::None};
    Part pressedPart_{Part::None};
    IconMask minusMask_;
    IconMask plusMask_;
};

enum class BadgeTone { Neutral, Accent, Success, Warning, Danger };

class Badge : public Widget {
public:
    explicit Badge(std::string text = {}, BadgeTone tone = BadgeTone::Neutral);

    BadgeTone tone{BadgeTone::Neutral};

    void setText(std::string text);
    const std::string& text() const noexcept { return accessibleName; }

    SizeF measure(float availW, float availH) override;
    void paint(Painter& p, UiContext& c) override;
};

class Breadcrumb : public FlexBox {
public:
    Breadcrumb();

    void setItems(std::vector<std::string> items);
    const std::vector<std::string>& items() const noexcept { return items_; }

    Signal<std::size_t> itemClicked;

private:
    std::vector<std::string> items_;
};

class Accordion : public FlexBox {
public:
    Accordion();

    Button& addSection(std::string title, std::unique_ptr<Widget> content, bool expanded = false);
    bool isExpanded(std::size_t index) const noexcept;
    void setExpanded(std::size_t index, bool expanded);
    void toggleSection(std::size_t index);
    std::size_t sectionCount() const noexcept { return sections_.size(); }

    Signal<std::size_t, bool> sectionToggled;

private:
    struct Section {
        WeakRef<Button> header;
        WeakRef<Widget> content;
        bool expanded{false};
    };

    std::vector<Section> sections_;
};

} // namespace nuski::ui
