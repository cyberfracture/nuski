// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/app/application.h>
#include <nuski/ui/controls.h>
#include <nuski/ui/layout.h>
#include <nuski/ui/text_controls.h>
#import <AppKit/AppKit.h>

#include <cstdlib>
#include <iostream>

namespace {
using namespace nuski;

void require(bool ok, const char* step) {
    if (ok) return;
    std::cerr << "Cocoa accessibility failed at " << step << '\n';
    std::exit(1);
}

struct ManagedWindow {
    window::WindowHandle handle;
    NSView* view;
    NSString* title;
    bool password;
};

ManagedWindow openWindow(app::Application& application, NSString* title, int& clicks, bool password) {
    auto root = std::make_unique<ui::FlexBox>(ui::Direction::Column);
    root->semanticId = "form";
    auto& button = root->emplace<ui::Button>(title.UTF8String);
    button.semanticId = "form/submit";
    button.keep(button.clicked.connect([&clicks] { ++clicks; }));
    auto& edit = root->emplace<ui::LineEdit>("private value");
    edit.semanticId = "form/private";
    edit.accessibleName = "private label";
    edit.tooltip = "private help";
    edit.select(2, 6);
    edit.passwordMode = password;
    edit.sensitiveData = !password;

    window::WindowConfig config;
    config.visible = false;
    config.renderer = window::RendererPolicy::Software;
    config.width = 320;
    config.height = 160;
    auto handle = application.createWindow(std::move(root), config);
    auto* session = application.session(handle);
    require(session != nullptr, "managed window");
    auto& ctx = session->context();
    require(ctx.window->surfaceHandle().kind == window::SurfaceKind::Cocoa, "Cocoa surface");
    auto* view = (__bridge NSView*)ctx.window->accessibilityHost();
    require(view && view.window.contentView == view && !view.window.isVisible, "hidden content view");

    // Hidden sessions skip presentation. Publish through their installed observer.
    gfx::DrawList list;
    ctx.RenderFrame(session->root(), list, config.width, config.height, ctx.scale);
    return {handle, view, title, password};
}

void checkPrivateField(NSAccessibilityElement* field, bool password) {
    require([field.accessibilityRole isEqual:NSAccessibilityTextFieldRole], "field role");
    require(bool([field.accessibilitySubrole isEqual:NSAccessibilitySecureTextFieldSubrole]) == password,
            "secure field subrole");
    require(!field.accessibilityIdentifier.length && !field.accessibilityLabel.length &&
            !field.accessibilityHelp.length, "redacted field metadata");
    id value = field.accessibilityValue;
    require(!value || [value isEqual:@""], "redacted field value");
    require(NSEqualRanges(field.accessibilitySelectedTextRange, NSMakeRange(0, 0)), "redacted selection");
}

NSAccessibilityElement* queryButton(const ManagedWindow& w) {
    NSArray* roots = w.view.accessibilityChildren;
    require(roots.count == 1, "host root count");
    NSAccessibilityElement* root = roots.firstObject;
    require(root.accessibilityParent == w.view, "root parent");
    NSArray* children = root.accessibilityChildren;
    require(children.count == 2, "form children");
    NSAccessibilityElement* button = children[0];
    require([button.accessibilityRole isEqual:NSAccessibilityButtonRole], "button role");
    require([button.accessibilityIdentifier isEqual:@"form/submit"], "button identifier");
    require([button.accessibilityLabel isEqual:w.title], "window-specific button label");
    checkPrivateField(children[1], w.password);
    return button;
}

void exercise(int closing) {
    int clicks[2]{};
    app::Application application;
    auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    require(font && application.setFont(std::move(*font)), "fixture font");
    ManagedWindow windows[]{openWindow(application, @"Save", clicks[0], false),
                            openWindow(application, @"Send", clicks[1], true)};
    require(windows[0].view.window != windows[1].view.window, "distinct native windows");
    auto& loop = application.loop();
    for (int i = 0; i < 2; ++i) {
        const int otherClicks = clicks[1 - i];
        auto* button = queryButton(windows[i]);
        require([button accessibilityPerformPress], "press accepted");
        require(clicks[i] == 0, "deferred press");
        loop.pumpNonBlocking();
        require(clicks[i] == 1 && clicks[1 - i] == otherClicks, "press routed to owning session");
    }

    const int survivor = 1 - closing;
    auto* stale = queryButton(windows[closing]);
    require([stale accessibilityPerformPress], "queue press before close");
    require(application.close(windows[closing].handle), "close window");
    loop.pumpNonBlocking();
    require(!windows[closing].view.accessibilityChildren.count, "closed host detached");
    require(![stale accessibilityPerformPress], "retained element rejected");
    auto* live = queryButton(windows[survivor]);
    require([live accessibilityPerformPress], "surviving press accepted");
    loop.pumpNonBlocking();
    require(clicks[closing] == 1 && clicks[survivor] == 2, "stale work discarded and survivor active");
    require(application.close(windows[survivor].handle), "close survivor");
    loop.pumpNonBlocking();
}
} // namespace

int main() {
    @autoreleasepool {
        exercise(0);
        exercise(1);
    }
}
