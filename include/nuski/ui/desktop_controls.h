// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/gfx/image.h>
#include <nuski/ui/controls.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nuski::ui {

class Slider : public Widget {
public:
    explicit Slider(float min = 0.f, float max = 1.f, float initial = 0.f, float step = 0.f);

    float min{0.f};
    float max{1.f};
    float step{0.f};

    float value() const noexcept { return value_; }
    void setValue(float v);
    void setRange(float minVal, float maxVal);

    Signal<float> valueChanged;

    window::CursorShape cursorShape() const override;
    SizeF measure(float availW, float availH) override;
    void paint(Painter& p, UiContext& c) override;
    bool onPointer(const PointerButtonEvent& e, UiContext& c) override;
    bool onMove(const PointerMoveEvent& e, UiContext& c) override;
    void onCancel() override;
    bool onKey(const KeyEvent& e, UiContext& c) override;

private:
    float clampAndSnap(float v) const;
    float fraction() const;
    float valueFromX(float x) const;
    float smallStep() const;
    float pageStep() const;
    void syncValueString();

    float value_{0.f};
};

class ProgressBar : public Widget {
public:
    explicit ProgressBar(float progress = 0.f);
    ~ProgressBar() override;

    bool reducedMotion{false};

    float progress() const noexcept { return progress_; }
    void setProgress(float value);
    bool indeterminate() const noexcept { return indeterminate_; }
    void setIndeterminate(bool enabled);
    float indeterminatePhase() const noexcept { return phase_; }

    SizeF measure(float availW, float availH) override;
    void paint(Painter& p, UiContext& c) override;

private:
    void syncValueString();
    void stopAnimation(UiContext* c);
    void syncIndeterminate(UiContext& c);

    float progress_{0.f};
    float phase_{0.5f};
    bool indeterminate_{false};
    bool animating_{false};
    std::uint64_t trackKey_{0};
};

enum class TabStyle : std::uint8_t { Underline, Document };

struct TabOptions {
    bool closable = false;
    bool pinned = false;
    bool iconOnly = false;
    std::string tooltip;
};

class TabBar : public FlexBox {
public:
    TabBar();

    Button& addTab(std::string key, std::string label, bool closable = false);
    Button& addTab(std::string key, std::string label, TabOptions opts);
    bool removeTab(std::string_view key);
    void clearTabs();
    void select(std::size_t index);
    bool selectKey(std::string_view key);
    std::size_t currentIndex() const noexcept { return current_; }
    std::string_view currentKey() const noexcept;
    std::size_t tabCount() const noexcept { return keys_.size(); }

    bool compact{false};
    TabStyle style{TabStyle::Underline};
    Signal<std::string> changed;
    Signal<std::string> closeRequested;

    SizeF measure(float availW, float availH) override;
    void arrange(RectF box) override;
    void paint(Painter& p, UiContext& c) override;
    bool onKey(const KeyEvent& e, UiContext& c) override;

private:
    static constexpr std::size_t kNone = std::string::npos;

    std::size_t focusedTabIndex(const UiContext& c) const;
    Widget* tabWidget(std::size_t index) const;
    void syncSelectedStates();
    void retireTabButton(Button*);

    std::vector<std::string> keys_;
    std::vector<TabOptions> options_;
    std::vector<WeakRef<Button>> tabs_;
    std::size_t current_{kNone};
};

class Splitter : public Widget {
public:
    explicit Splitter(Direction direction = Direction::Row, float ratio = 0.5f);
    Splitter(std::unique_ptr<Widget> first, std::unique_ptr<Widget> second,
             Direction direction = Direction::Row, float ratio = 0.5f);

    static constexpr float dividerThickness = 8.f;

    Direction direction{Direction::Row};
    float thickness{dividerThickness};
    float minPaneSize{80.f};
    std::optional<float> minFirst, minSecond; // Unset panes inherit minPaneSize.
    bool secondVisible{true};
    // Drag below half the first pane minimum to collapse. The divider remains reachable.
    bool firstCollapsible{false};

    float ratio() const noexcept { return ratio_; }
    void setRatio(float ratio);
    void setSecondVisible(bool visible);
    Widget* first() const noexcept;
    Widget* second() const noexcept;
    RectF dividerBounds() const;

    Signal<float> ratioChanged;

    SizeF measure(float availW, float availH) override;
    void arrange(RectF box) override;
    Widget* hitTest(float x, float y) override;
    window::CursorShape cursorShape() const override;
    void paint(Painter& p, UiContext& c) override;
    bool onPointer(const PointerButtonEvent& e, UiContext& c) override;
    bool onMove(const PointerMoveEvent& e, UiContext& c) override;
    void onCancel() override;
    bool onKey(const KeyEvent& e, UiContext& c) override;

private:
    struct Layout {
        RectF first;
        RectF divider;
        RectF second;
    };

    float firstPaneSize(float usable, float ratio) const;
    Layout computeLayout(RectF box) const;
    void syncValueString();
    bool stepKey(Key key);

    float ratio_{0.5f};
    bool dragging_{false};
    bool overDivider_{false};
};

enum class ScaleMode { Contain, Cover, Stretch, PixelExact };

class ImageView : public Widget {
public:
    explicit ImageView(std::string name = {});

    ScaleMode scaleMode{ScaleMode::Contain};
    float cornerRadius{0.f};

    void setImage(std::string key, gfx::Image image);
    void clearImage();
    bool hasImage() const noexcept { return image_.has_value(); }
    const std::string& imageKey() const noexcept { return key_; }

    SizeF measure(float availW, float availH) override;
    void paint(Painter& p, UiContext& c) override;

private:
    std::string key_;
    std::optional<gfx::Image> image_;
};

enum class ToastSeverity { Info, Success, Warning, Error };

class ToastHost : public Widget {
public:
    ToastHost();
    ~ToastHost() override;

    bool reducedMotion{false};

    std::uint64_t show(std::string title, std::string body = {}, int durationMs = 3500,
                       ToastSeverity severity = ToastSeverity::Info);
    bool dismiss(std::uint64_t id);
    void clear();
    std::size_t count() const noexcept { return entries_.size(); }
    float entranceProgress(std::uint64_t id) const noexcept;

    SizeF measure(float availW, float availH) override;
    void arrange(RectF box) override;
    Widget* hitTest(float x, float y) override;

private:
    struct Entry {
        std::uint64_t id{};
        WeakRef<Widget> card{};
        int durationMs{};
        EventLoop::TimerId timerId{};
        std::uint64_t trackKey{};
        float progress{0.f};
        bool started{false};
    };

    void activateEntry(Entry& entry, UiContext& c);
    void cancelEntry(Entry& entry, UiContext* c);
    void syncPending(UiContext& c);
    void syncValueString();
    void updateCardProgress(std::uint64_t id, float value);

    std::vector<Entry> entries_;
    std::uint64_t nextId_{0};
};

} // namespace nuski::ui
