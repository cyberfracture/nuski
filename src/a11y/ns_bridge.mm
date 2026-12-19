#import <AppKit/AppKit.h>
#include <nuski/a11y/ns_bridge.h>
using namespace nuski;
using namespace nuski::a11y;
using Action = ui::SemanticAction;

static NSString* nsString(std::string_view s) {
    return [[NSString alloc] initWithBytes:s.data() length:s.size() encoding:NSUTF8StringEncoding];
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
    void notify(const ui::SemanticDelta& delta) {
        for (auto& n : delta.upserts) {
            auto e = elements[@(n.id)];
            if (!e)
                continue;
            NSAccessibilityPostNotification(e, NSAccessibilityValueChangedNotification);
            if (n.text)
                NSAccessibilityPostNotification(e, NSAccessibilitySelectedTextChangedNotification);
        }
        if (delta.focusedId) {
            auto e = elements[@(*delta.focusedId)];
            if (e)
                NSAccessibilityPostNotification(e, NSAccessibilityFocusedUIElementChangedNotification);
        }
        if (!delta.announcements.empty())
            announce(delta);
    }
    void announce(const ui::SemanticDelta& delta) {
        NSWindow* window = view.window;
        id target = window ? (id)window : (id)NSApp;
        if (!target)
            return;
        for (auto& a : delta.announcements) {
            NSString* message = nsString(a.title + " " + a.detail);
            if (!message)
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
        e->adapter = {};
        NSAccessibilityPostNotification(e, NSAccessibilityUIElementDestroyedNotification);
        [elements removeObjectForKey:key];
    }
};
NsBridge::NsBridge(EventLoop& loop, ui::SemanticActionDispatcher d, void* view)
    : NsAdapter(loop, std::move(d)), impl_(std::make_unique<Impl>((__bridge NSView*)view)) {
}
NsBridge::~NsBridge() {
    detachLifetime();
    impl_->view.accessibilityChildren = @[];
}
void* NsBridge::rootElement() const {
    auto s = snapshot();
    if (!s)
        return nullptr;
    return (__bridge void*)impl_->elements[@(s->rootId)];
}
void NsBridge::onSnapshot(const Snapshot& s, const ui::SemanticDelta* delta) {
    auto old = snapshot();
    NsAdapter::onSnapshot(s, delta);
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
        p.notify(*delta);
    NSView* view = p.view;
    if (view && (!old || old->layoutRevision != s->layoutRevision))
        NSAccessibilityPostNotification(view, NSAccessibilityLayoutChangedNotification);
}
} // namespace nuski::a11y
