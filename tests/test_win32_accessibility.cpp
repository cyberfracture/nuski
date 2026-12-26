// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/app/application.h>
#include <nuski/ui/controls.h>
#include <nuski/ui/layout.h>
#include <nuski/ui/semantics.h>
#include <nuski/ui/text_controls.h>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <uiautomation.h>
#include <wrl/client.h>

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <semaphore>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace {
using namespace nuski;
using namespace std::chrono_literals;
using Microsoft::WRL::ComPtr;

void check(bool ok, const char* operation) {
    if (ok) return;
    std::cerr << "Win32 UI Automation failed at " << operation << '\n';
    // A stalled COM call can still be waiting for this thread to pump messages.
    std::_Exit(EXIT_FAILURE);
}

void checked(HRESULT hr, const char* operation) {
    if (FAILED(hr)) std::cerr << "HRESULT 0x" << std::hex << hr << ' ';
    check(SUCCEEDED(hr), operation);
}

struct Target {
    std::string id;
    bool password;
    window::WindowHandle handle{};
    HWND hwnd{};
    int clicks{};
    std::counting_semaphore<> delivered{0};
};

void openWindow(app::Application& application, Target& target) {
    auto root = std::make_unique<ui::FlexBox>(ui::Direction::Column);
    auto& button = root->emplace<ui::Button>("Run");
    button.semanticId = target.id;
    button.keep(button.clicked.connect([&target, owner = GetCurrentThreadId()] {
        check(owner == GetCurrentThreadId(), "button clicked on the UI thread");
        ++target.clicks;
        target.delivered.release();
    }));
    auto& edit = root->emplace<ui::LineEdit>("private value");
    edit.accessibleName = "private name";
    edit.semanticId = "private/id";
    edit.passwordMode = target.password;
    edit.sensitiveData = !target.password;

    window::WindowConfig config;
    config.visible = false;
    config.renderer = window::RendererPolicy::Software;
    config.width = 320;
    config.height = 160;
    target.handle = application.createWindow(std::move(root), config);
    auto* session = application.session(target.handle);
    check(session != nullptr, application.lastError().c_str());
    auto& ctx = session->context();
    target.hwnd = static_cast<HWND>(ctx.window->accessibilityHost());
    check(IsWindow(target.hwnd) && !IsWindowVisible(target.hwnd), "hidden native HWND");
    // Hidden windows receive no paint. Publish through the managed session's observer.
    gfx::DrawList frame;
    ctx.RenderFrame(session->root(), frame, float(config.width), float(config.height), ctx.window->scale());
    const auto snapshot = ctx.semanticSnapshot();
    const auto* node = snapshot ? snapshot->find(button.nodeId()) : nullptr;
    check(node && node->semanticId == target.id && !node->sensitive, "public button in managed snapshot");
}

void closeWindow(app::Application& application, const Target& target) {
    check(application.close(target.handle), "close managed window");
    application.loop().pumpNonBlocking(); // Deliver CloseEvent and retire the HWND.
    check(!application.session(target.handle) && !IsWindow(target.hwnd), "window retired");
}

struct Text {
    BSTR data{};
    ~Text() { SysFreeString(data); }
    std::wstring_view view() const { return {data ? data : L"", SysStringLen(data)}; }
    std::string utf8() const {
        if (view().empty()) return {};
        const int size = static_cast<int>(view().size());
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, data, size, nullptr, 0, nullptr, nullptr);
        std::string result(static_cast<std::size_t>(bytes), '\0');
        WideCharToMultiByte(CP_UTF8, 0, data, size, result.data(), bytes, nullptr, nullptr);
        return result;
    }
};

ComPtr<IUIAutomationElement> findControl(IUIAutomation& client, IUIAutomationElement& root,
                                        CONTROLTYPEID type, const Target& target) {
    VARIANT value{};
    value.vt = VT_I4;
    value.lVal = type;
    ComPtr<IUIAutomationCondition> condition;
    checked(client.CreatePropertyCondition(UIA_ControlTypePropertyId, value, &condition), "control type");
    ComPtr<IUIAutomationElementArray> matches;
    checked(root.FindAll(TreeScope_Descendants, condition.Get(), &matches), "FindAll under HWND");
    int count{};
    checked(matches->get_Length(&count), "matching control count");
    std::string observed;
    for (int i = 0; i < count; ++i) {
        ComPtr<IUIAutomationElement> candidate;
        checked(matches->GetElement(i, &candidate), "control candidate");
        if (type == UIA_EditControlTypeId) return candidate; // Its ID must be redacted.
        // The decorated HWND also exposes system buttons, possibly before the app's controls.
        Text id;
        checked(candidate->get_CurrentAutomationId(&id.data), "button automation ID");
        const auto actual = id.utf8();
        if (actual == target.id) return candidate;
        observed += " [" + actual + "]";
    }
    Text provider;
    root.get_CurrentProviderDescription(&provider.data);
    std::cerr << "HWND " << target.hwnd << " for " << target.id << ", provider " << provider.utf8()
              << ", UIA type " << type << ", matches " << count << observed << '\n';
    check(false, type == UIA_ButtonControlTypeId ? "button automation ID under HWND" : "edit discovery");
    return {};
}

template<class T>
ComPtr<T> pattern(IUIAutomationElement& element, PATTERNID id) {
    ComPtr<T> result;
    checked(element.GetCurrentPatternAs(id, IID_PPV_ARGS(result.GetAddressOf())), "GetCurrentPatternAs");
    check(result.Get() != nullptr, "pattern available");
    return result;
}

void checkPrivacy(IUIAutomationElement& edit, bool password) {
    BOOL protectedText{};
    checked(edit.get_CurrentIsPassword(&protectedText), "IsPassword");
    check(bool(protectedText) == password, "password flag");
    Text name, id, value;
    checked(edit.get_CurrentName(&name.data), "edit name");
    checked(edit.get_CurrentAutomationId(&id.data), "edit automation ID");
    check(name.view().empty() && id.view().empty(), "redacted edit metadata");
    auto reader = pattern<IUIAutomationValuePattern>(edit, UIA_ValuePatternId);
    const auto hr = reader->get_CurrentValue(&value.data);
    if (!password) checked(hr, "sensitive edit value");
    check(value.view().empty(), "redacted edit value");
}

ComPtr<IUIAutomationInvokePattern> discover(IUIAutomation& client, const Target& target) {
    ComPtr<IUIAutomationElement> root;
    checked(client.ElementFromHandle(target.hwnd, &root), "ElementFromHandle");
    check(root.Get() != nullptr, "native root");
    auto button = findControl(client, *root.Get(), UIA_ButtonControlTypeId, target);
    Text name;
    checked(button->get_CurrentName(&name.data), "button name");
    check(name.view() == L"Run", "button caption");
    auto edit = findControl(client, *root.Get(), UIA_EditControlTypeId, target);
    checkPrivacy(*edit.Get(), target.password);
    return pattern<IUIAutomationInvokePattern>(*button.Get(), UIA_InvokePatternId);
}

void invoke(IUIAutomationInvokePattern& button, Target& target) {
    checked(button.Invoke(), "Invoke");
    check(target.delivered.try_acquire_for(5s), "invoked button delivered to its window");
}

void exercise(Target& retiring, Target& survivor, std::binary_semaphore& ready,
              std::binary_semaphore& closed) {
    ComPtr<IUIAutomation> client;
    checked(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER,
                             IID_PPV_ARGS(client.GetAddressOf())), "create UI Automation client");
    auto stale = discover(*client.Get(), retiring);
    auto live = discover(*client.Get(), survivor);
    invoke(*stale.Get(), retiring);
    invoke(*live.Get(), survivor);
    ready.release();
    check(closed.try_acquire_for(5s), "wait for window retirement");
    check(FAILED(stale->Invoke()), "invoke on a retired provider must fail");
    invoke(*live.Get(), survivor);
    auto rediscovered = discover(*client.Get(), survivor);
    invoke(*rediscovered.Get(), survivor);
}

void pumpUntilReady(EventLoop& loop, std::binary_semaphore& ready) {
    const auto deadline = std::chrono::steady_clock::now() + 12s;
    while (!ready.try_acquire()) {
        check(std::chrono::steady_clock::now() < deadline, "UI Automation client timeout");
        loop.runOnce(10);
    }
}

void runOrder(bool closeFirst) {
    Target first{"first/run", false}, second{"second/run", true};
    app::Application application;
    auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    check(font && application.setFont(std::move(*font)), "fixture font");
    openWindow(application, first);
    openWindow(application, second);
    Target& retiring = closeFirst ? first : second;
    Target& survivor = closeFirst ? second : first;
    std::binary_semaphore ready{0}, closed{0};
    // Keep all UIA client pointers in the MTA, including their final Release.
    std::thread worker([&] {
        checked(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "initialize MTA");
        exercise(retiring, survivor, ready, closed);
        CoUninitialize();
        ready.release();
    });
    pumpUntilReady(application.loop(), ready);
    check(first.clicks == 1 && second.clicks == 1, "one click per window");
    closeWindow(application, retiring);
    closed.release();
    pumpUntilReady(application.loop(), ready);
    worker.join();
    closeWindow(application, survivor);
    check(retiring.clicks == 1 && survivor.clicks == 3, "independent click counts after close");
}
} // namespace

int main() {
    runOrder(true);
    runOrder(false);
}
