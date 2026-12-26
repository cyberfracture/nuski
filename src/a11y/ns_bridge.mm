// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#import <AppKit/AppKit.h>
#include <nuski/a11y/ns_bridge.h>
#include <nuski/gfx/text_layout.h>
#include "native_snapshot.h"
using namespace nuski;
using namespace nuski::a11y;
using Action = ui::SemanticAction;

static std::string sanitizeUtf8(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t pos = 0; pos < s.size();) {
        auto [cp, next] = gfx::decodeUtf8(s, pos);
        if (cp == 0 || cp == 0xfffd)
            out.append("\xEF\xBF\xBD");
        else
            out.append(s.substr(pos, next - pos));
        pos = next;
    }
    return out;
}

static NSString* nsString(std::string_view s) {
    if (s.empty())
        return @"";
    NSString* str = [[NSString alloc] initWithBytes:s.data()
                                             length:s.size()
                                           encoding:NSUTF8StringEncoding];
    if (str)
        return str;
    auto clean = sanitizeUtf8(s);
    str = [[NSString alloc] initWithBytes:clean.data()
                                   length:clean.size()
                                 encoding:NSUTF8StringEncoding];
    return str ? str : @"";
}

static bool nodeValueChanged(const ui::A11yNode& prev, const ui::A11yNode& next) noexcept {
    if (password(prev) != password(next) || visibleValue(prev) != visibleValue(next))
        return true;
    if (prev.range != next.range)
        return true;
    return prev.states.checked != next.states.checked ||
           prev.states.selected != next.states.selected;
}

static bool nodeSelectionChanged(const ui::A11yNode& prev, const ui::A11yNode& next) noexcept {
    if (!next.text || password(next))
        return false;
    if (!prev.text || password(prev))
        return true;
    return prev.text->caretByte != next.text->caretByte ||
           prev.text->anchorByte != next.text->anchorByte;
}
@interface NuskiSemanticElement : NSAccessibilityElement {
  @public
    WeakRef<NsAdapter> adapter;
    ui::NodeId nodeId;
}
@property(nonatomic, weak) NSView* view;
@end
@implementation NuskiSemanticElement
- (BOOL)dispatchAction:(Action)action number:(double)number text:(NSString*)text {
    ui::SemanticActionRequest request;
    request.targetId = nodeId;
    request.action = action;
    request.numberArg = number;
    if (text)
        request.stringArg = text.UTF8String;
    bool posted = false;
    adapter.invoke([&](auto& a) { posted = a.perform(request); });
    return posted;
}
- (BOOL)accessibilityPerformPress {
    Action action = Action::Click;
    adapter.invoke([&](auto& a) {
        auto p = a.provider(nodeId);
        if (!p || p->supports(Action::Click))
            return;
        if (p->supports(Action::Toggle))
            action = Action::Toggle;
        else if (p->supports(Action::Select))
            action = Action::Select;
        else
            action = p->node.states.expanded ? Action::Collapse : Action::Expand;
    });
    return [self dispatchAction:action number:0 text:nil];
}
- (BOOL)accessibilityPerformIncrement {
    return [self dispatchAction:Action::Increment number:0 text:nil];
}
- (BOOL)accessibilityPerformDecrement {
    return [self dispatchAction:Action::Decrement number:0 text:nil];
}
- (void)setAccessibilityFocused:(BOOL)focused {
    if (focused)
        [self dispatchAction:Action::Focus number:0 text:nil];
}
- (BOOL)isAccessibilityFocused {
    bool focused = false;
    adapter.invoke([&](auto& a) {
        auto p = a.provider(nodeId);
        focused = p && p->node.states.focused;
    });
    return focused;
}
- (void)setAccessibilityValue:(id)value {
    if ([value isKindOfClass:NSNumber.class])
        [self dispatchAction:Action::SetValue number:[value doubleValue] text:nil];
    else if ([value isKindOfClass:NSString.class])
        [self dispatchAction:Action::SetValue number:0 text:value];
}
- (id)accessibilityValue {
    id value = nil;
    adapter.invoke([&](auto& a) {
        auto p = a.provider(nodeId);
        if (!p || password(p->node))
            return;
        if (p->node.role == ui::SemanticRole::Radio || p->node.role == ui::SemanticRole::Tab)
            value = @(p->node.states.selected);
        else if (p->node.range)
            value = @(p->node.range->value);
        else if (p->supports(Action::Toggle))
            value = @(p->node.states.checked);
        else
            value = nsString(p->node.value);
    });
    return value;
}
- (NSRange)accessibilitySelectedTextRange {
    NSRange range = NSMakeRange(0, 0);
    adapter.invoke([&](auto& a) {
        auto p = a.provider(nodeId);
        if (p)
            range = NSMakeRange(p->selection.start, p->selection.length);
    });
    return range;
}
- (NSRect)accessibilityFrame {
    NSView* view = self.view;
    if (!view || !view.window)
        return NSZeroRect;
    NSRect frame = NSZeroRect;
    adapter.invoke([&](auto& a) {
        auto p = a.provider(nodeId);
        if (!p)
            return;
        auto b = p->node.bounds;
        CGFloat y = view.isFlipped ? b.y : NSHeight(view.bounds) - b.bottom();
        auto local = NSMakeRect(b.x, y, b.width, b.height);
        frame = [view.window convertRectToScreen:[view convertRect:local toView:nil]];
    });
    return frame;
}
@end

namespace nuski::a11y {
struct NsBridge::Impl {
    __weak NSView* view;
    NSMutableDictionary<NSNumber*, NuskiSemanticElement*>* elements = [NSMutableDictionary dictionary];
    explicit Impl(NSView* v) : view(v) {}
    void populate(NsBridge& bridge, const ui::A11yNode& n) {
        auto element = elements[@(n.id)];
        if (!element) {
            element = [NuskiSemanticElement new];
            elements[@(n.id)] = element;
            element->nodeId = n.id;
            element->adapter = WeakRef<NsAdapter>(bridge);
            element.view = view;
        }
        element.accessibilityRole = nsString(nsRole(n.role));
        element.accessibilitySubrole = password(n) ? NSAccessibilitySecureTextFieldSubrole : nil;
        element.accessibilityLabel = nsString(n.name);
        element.accessibilityHelp = nsString(n.description);
        element.accessibilityIdentifier = nsString(n.semanticId);
        element.accessibilityEnabled = n.states.enabled;
        element.accessibilitySelected = n.states.selected;
        element.accessibilityExpanded = n.states.expanded;
        element.accessibilityMinValue = n.range ? @(n.range->min) : nil;
        element.accessibilityMaxValue = n.range ? @(n.range->max) : nil;
    }
    void connect(const ui::A11yNode& n) {
        auto element = elements[@(n.id)];
        if (n.parentId)
            element.accessibilityParent = elements[@(n.parentId)];
        else
            element.accessibilityParent = view;
        NSMutableArray* children = [NSMutableArray array];
        for (auto id : n.children)
            if (elements[@(id)])
                [children addObject:elements[@(id)]];
        element.accessibilityChildren = children;
    }
    void notifyUpsert(NuskiSemanticElement* e, const ui::A11yNode& n, const Snapshot& old) {
        const auto* prev = old ? old->find(n.id) : nullptr;
        if (!prev)
            return;
        if (nodeValueChanged(*prev, n))
            NSAccessibilityPostNotification(e, NSAccessibilityValueChangedNotification);
        if (nodeSelectionChanged(*prev, n))
            NSAccessibilityPostNotification(e, NSAccessibilitySelectedTextChangedNotification);
    }
    void notify(const ui::SemanticDelta& delta, const Snapshot& old, const ui::SemanticSnapshot& next) {
        for (auto& n : delta.upserts) {
            auto e = elements[@(n.id)];
            if (const auto* current = next.find(n.id); e && current)
                notifyUpsert(e, *current, old);
        }
        if (delta.focusedId) {
            if (auto e = elements[@(*delta.focusedId)])
                NSAccessibilityPostNotification(e, NSAccessibilityFocusedUIElementChangedNotification);
        }
        if (!delta.announcements.empty())
            announce(delta, next);
    }
    void announce(const ui::SemanticDelta& delta, const ui::SemanticSnapshot& next) {
        NSWindow* window = view.window;
        id target = window ? (id)window : (id)NSApp;
        if (!target)
            return;
        for (auto& a : delta.announcements) {
            if (!a11y::detail::canAnnounce(next, a))
                continue;
            NSString* message = nsString(a.title + " " + a.detail);
            if (message.length == 0)
                continue;
            auto priority = a.polite ? NSAccessibilityPriorityMedium : NSAccessibilityPriorityHigh;
            NSAccessibilityPostNotificationWithUserInfo(
                target, NSAccessibilityAnnouncementRequestedNotification, @{
                    NSAccessibilityAnnouncementKey : message,
                    NSAccessibilityPriorityKey : @(priority)
                });
        }
    }
    void prune(const Snapshot& s, const Snapshot& old) {
        for (NSNumber* key in elements.allKeys) {
            if (!s || !old || s->windowGeneration != old->windowGeneration ||
                !s->find(key.unsignedLongLongValue))
                remove(key);
        }
    }
    void remove(NSNumber* key) {
        auto e = elements[key];
        if (!e)
            return;
        e->adapter = {};
        e.accessibilityParent = nil;
        e.accessibilityChildren = @[];
        e.view = nil;
        NSAccessibilityPostNotification(e, NSAccessibilityUIElementDestroyedNotification);
        [elements removeObjectForKey:key];
    }
    void clearAll() {
        for (NSNumber* key in [elements.allKeys copy]) {
            remove(key);
        }
        view.accessibilityChildren = @[];
    }
};
NsBridge::NsBridge(EventLoop& loop, ui::SemanticActionDispatcher d, void* view)
    : NsAdapter(loop, std::move(d)), impl_(std::make_unique<Impl>((__bridge NSView*)view)) {
}
NsBridge::~NsBridge() {
    detachLifetime();
    impl_->clearAll();
}
void* NsBridge::rootElement() const {
    auto s = snapshot();
    if (!s)
        return nullptr;
    return (__bridge void*)impl_->elements[@(s->rootId)];
}
void NsBridge::onSnapshot(const Snapshot& source, const ui::SemanticDelta* delta) {
    auto old = snapshot();
    NsAdapter::onSnapshot(source, delta);
    auto s = snapshot();
    auto& p = *impl_;
    p.prune(s, old);
    if (!s) {
        p.view.accessibilityChildren = @[];
        return;
    }
    for (auto& n : s->nodes)
        p.populate(*this, n);
    for (auto& n : s->nodes)
        p.connect(n);
    auto root = p.elements[@(s->rootId)];
    p.view.accessibilityChildren = root ? @[ root ] : @[];
    if (delta)
        p.notify(*delta, old, *s);
    NSView* view = p.view;
    if (view && (!old || old->layoutRevision != s->layoutRevision))
        NSAccessibilityPostNotification(view, NSAccessibilityLayoutChangedNotification);
}
} // namespace nuski::a11y
