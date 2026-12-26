// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <algorithm>
#include <cmath>
#include <new>
#include <utility>
#include <nuski/a11y/uia_bridge.h>
#include <nuski/gfx/text_layout.h>
#include "native_snapshot.h"
#ifdef _WIN32
#include <atomic>
#include <unordered_set>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <uiautomation.h>
#endif

namespace nuski::a11y {
using Action = ui::SemanticAction;
using Node = ui::A11yNode;
using Id = ui::NodeId;

bool password(const Node& n) {
    return n.text && n.text->password;
}
std::string_view visibleValue(const Node& n) {
    return detail::protectedNode(n) ? std::string_view{} : n.value;
}
namespace {
void redact(Node& n) {
    n.sensitive = true;
    n.name.clear();
    n.description.clear();
    n.semanticId.clear();
    n.value.clear();
    n.rowKey.clear();
    n.textTruncated = false;
    n.actions &= ~ui::actionBit(Action::SetTextSelection);
    if (n.range) {
        n.range.reset();
        n.actions &= ~ui::actionBit(Action::SetValue);
    }
    if (n.tableCell)
        n.tableCell->headerText.clear();
    if (n.text) {
        n.text->caretByte = n.text->anchorByte = n.text->lengthBytes = 0;
        n.text->ranges.clear();
    }
}

// Share ordinary snapshots. Redact once at publication so provider queries,
// cached native properties and event delivery all see the same projection.
Snapshot nativeSnapshot(const Snapshot& source) {
    if (!source || std::none_of(source->nodes.begin(), source->nodes.end(), detail::protectedNode))
        return source;
    auto result = std::make_shared<ui::SemanticSnapshot>(*source);
    for (auto& n : result->nodes)
        if (detail::protectedNode(n))
            redact(n);
    return result;
}
constexpr int controls[] = {50032, 50033, 50020, 50000, 50000, 50002, 50013, 50026, 50003,
                            50004, 50004, 50008, 50007, 50033, 50009, 50011, 50032, 50007,
                            50015, 50012, 50018, 50019, 50038, 50006, 50026, 50036, 50029,
                            50029, 50023, 50024, 50010, 50021, 50017, 50016, 50021, 50030};
static_assert(std::size(controls) == static_cast<unsigned>(ui::SemanticRole::RichText) + 1);
TextRange selection(const Node& n) {
    if (!n.text)
        return {};
    auto s = visibleValue(n);
    auto a = utf16(s.substr(0, n.text->anchorByte)).size();
    auto b = utf16(s.substr(0, n.text->caretByte)).size();
    return {std::min(a, b), std::max(a, b) - std::min(a, b), b};
}
bool writable(const Node& n, const ui::SemanticActionRequest& r) {
    if (r.action != Action::SetValue)
        return true;
    if (n.text && n.text->readOnly)
        return false;
    if (!n.range || (n.text && !r.stringArg.empty()))
        return true;
    return std::isfinite(r.numberArg) && r.numberArg >= n.range->min && r.numberArg <= n.range->max;
}
} // namespace
std::size_t codepointOffset(std::string_view s, std::size_t byte) {
    std::size_t count = 0;
    for (std::size_t i = 0; i < std::min(byte, s.size()); i = gfx::decodeUtf8(s, i).next_byte)
        ++count;
    return count;
}
std::size_t byteOffset(std::string_view s, std::size_t cp) {
    std::size_t i = 0;
    while (i < s.size() && cp > 0) {
        i = gfx::decodeUtf8(s, i).next_byte;
        --cp;
    }
    return i;
}
std::u16string utf16(std::string_view s) {
    std::u16string out;
    for (std::size_t i = 0; i < s.size();) {
        auto [c, next] = gfx::decodeUtf8(s, i);
        i = next;
        if (c >= 65536) {
            c -= 65536;
            out += static_cast<char16_t>(0xd800 + (c >> 10));
            c = 0xdc00 + (c & 1023);
        }
        out += static_cast<char16_t>(c);
    }
    return out;
}
bool UiaProvider::supports(Action a) const {
    return (node.actions & ui::actionBit(a)) != 0;
}
#ifdef _WIN32
namespace detail {
void notifyUiaDelta(UiaBridge& bridge, HWND hwnd, const Snapshot& prev, const Snapshot& next,
                    const ui::SemanticDelta& delta);
} // namespace detail
#endif

UiaBridge::UiaBridge(EventLoop& loop, ui::SemanticActionDispatcher dispatcher)
    : poster_(loop.poster()), dispatcher_(std::move(dispatcher)) {
}
UiaBridge::~UiaBridge() {
    detachLifetime();
#ifdef _WIN32
    setNativeWindow(nullptr);
#endif
}
void UiaBridge::onSnapshot(const Snapshot& source, const ui::SemanticDelta* delta) {
    auto s = nativeSnapshot(source);
    Snapshot prev;
    {
        std::lock_guard lock(snapshotMutex_);
        prev = std::exchange(snapshot_, s);
    }
#ifdef _WIN32
    if (delta && s)
        detail::notifyUiaDelta(*this, static_cast<HWND>(nativeWindow_.load()), prev, s, *delta);
#else
    (void)prev;
    (void)delta;
#endif
}
Snapshot UiaBridge::snapshot() const {
    std::lock_guard lock(snapshotMutex_);
    return snapshot_;
}
std::optional<UiaProvider> UiaBridge::provider(Id id) const {
    auto s = snapshot();
    auto* n = s ? s->find(id) : nullptr;
    if (!n)
        return {};
    return UiaProvider{*n, controls[static_cast<unsigned>(n->role)], utf16(visibleValue(*n)), selection(*n)};
}
bool UiaBridge::perform(ui::SemanticActionRequest request) const {
    auto s = snapshot();
    auto n = s ? s->find(request.targetId) : nullptr;
    if (!n || !n->states.enabled || !dispatcher_)
        return false;
    if (!(n->actions & ui::actionBit(request.action)) || !writable(*n, request))
        return false;
    request.windowGeneration = s->windowGeneration;
    request.expectedRevision = s->revision;
    return poster_.post(WeakRef<const UiaBridge>(*this),
                        [r = std::move(request)](const UiaBridge& self) {
                            auto dispatch = self.dispatcher_;
                            dispatch(r);
                        });
}

} // namespace nuski::a11y

#ifdef _WIN32
namespace nuski::a11y {
namespace {
using Simple = IRawElementProviderSimple;
using Fragment = IRawElementProviderFragment;
using Root = IRawElementProviderFragmentRoot;
BSTR bstr(const std::u16string& s) {
    return SysAllocStringLen(reinterpret_cast<const wchar_t*>(s.data()), static_cast<UINT>(s.size()));
}
std::string narrow(LPCWSTR s) {
    int size = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
    if (!size)
        return {};
    std::string out(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s, -1, out.data(), size, nullptr, nullptr);
    out.pop_back();
    return out;
}
Id sibling(const ui::SemanticSnapshot& s, const Node& n, bool next) {
    auto p = s.find(n.parentId);
    if (!p)
        return 0;
    auto& c = p->children;
    auto it = std::find(c.begin(), c.end(), n.id);
    if (it == c.end())
        return 0;
    if (next)
        return ++it == c.end() ? 0 : *it;
    return it == c.begin() ? 0 : *--it;
}
Id navigate(const ui::SemanticSnapshot& s, const Node& n, NavigateDirection d) {
    if (d == NavigateDirection_Parent)
        return n.parentId;
    if (d == NavigateDirection_NextSibling)
        return sibling(s, n, true);
    if (d == NavigateDirection_PreviousSibling)
        return sibling(s, n, false);
    if (n.children.empty())
        return 0;
    if (d == NavigateDirection_FirstChild)
        return n.children.front();
    if (d == NavigateDirection_LastChild)
        return n.children.back();
    return 0;
}
double windowDpiScale(HWND hwnd) noexcept {
    if (!hwnd || !IsWindow(hwnd))
        return 1.0;
    const UINT dpi = GetDpiForWindow(hwnd);
    return dpi > 0 ? static_cast<double>(dpi) / 96.0 : 1.0;
}

HRESULT stringProperty(VARIANT* result, const std::string& s) {
    BSTR val = bstr(utf16(s));
    if (!val) {
        VariantInit(result);
        return E_OUTOFMEMORY;
    }
    result->vt = VT_BSTR;
    result->bstrVal = val;
    return S_OK;
}
HRESULT properties(const UiaProvider& p, PROPERTYID id, VARIANT* v) {
    auto& n = p.node;
    if (id == UIA_NamePropertyId)
        return stringProperty(v, n.name);
    if (id == UIA_AutomationIdPropertyId)
        return stringProperty(v, n.semanticId);
    if (id == UIA_HelpTextPropertyId)
        return stringProperty(v, n.description);
    if (id == UIA_ControlTypePropertyId) {
        v->vt = VT_I4;
        v->lVal = p.controlType;
        return S_OK;
    }
    const std::pair<PROPERTYID, bool> flags[] = {{UIA_IsEnabledPropertyId, n.states.enabled},
                                                 {UIA_IsKeyboardFocusablePropertyId, n.states.focusable},
                                                 {UIA_HasKeyboardFocusPropertyId, n.states.focused},
                                                 {UIA_IsPasswordPropertyId, password(n)},
                                                 {UIA_IsOffscreenPropertyId, n.clippedBounds.empty()},
                                                 {UIA_IsControlElementPropertyId, true},
                                                 {UIA_IsContentElementPropertyId, true}};
    for (auto [key, val] : flags)
        if (id == key) {
            v->vt = VT_BOOL;
            v->boolVal = val ? VARIANT_TRUE : VARIANT_FALSE;
        }
    return S_OK;
}
class Provider final : public Simple,
                       public Fragment,
                       public Root,
                       public IInvokeProvider,
                       public IToggleProvider,
                       public IValueProvider,
                       public IRangeValueProvider,
                       public ISelectionItemProvider,
                       public IExpandCollapseProvider,
                       public IScrollItemProvider {
    std::atomic<ULONG> references_{1};
    WeakRef<UiaBridge> bridge_;
    HWND window_;
    Id id_;
    std::uint64_t generation_;
    bool root_;
    Snapshot current() const {
        Snapshot s;
        bridge_.invoke([&](auto& b) { s = b.snapshot(); });
        if (!s || s->windowGeneration != generation_ || !s->find(id_))
            return {};
        return s;
    }
    std::optional<UiaProvider> read() const {
        std::optional<UiaProvider> result;
        bridge_.invoke([&](auto& b) {
            auto s = b.snapshot();
            if (s && s->windowGeneration == generation_)
                result = b.provider(id_);
        });
        return result;
    }
    template <class T> HRESULT element(const Snapshot& s, Id id, T** out) {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (!s)
            return UIA_E_ELEMENTNOTAVAILABLE;
        if (!id || !s->find(id))
            return S_OK;
        if (id == id_) {
            *out = static_cast<T*>(this);
            AddRef();
            return S_OK;
        }
        auto p = new (std::nothrow) Provider(bridge_, window_, id, *s);
        if (!p)
            return E_OUTOFMEMORY;
        *out = static_cast<T*>(p);
        return S_OK;
    }
    HRESULT act(Action a, double number = 0, std::string text = {}) {
        HRESULT hr = UIA_E_ELEMENTNOTAVAILABLE;
        bridge_.invoke([&](auto& b) {
            auto s = b.snapshot();
            if (!s || s->windowGeneration != generation_)
                return;
            auto n = s->find(id_);
            if (!n)
                return;
            if (!n->states.enabled) {
                hr = UIA_E_ELEMENTNOTENABLED;
                return;
            }
            ui::SemanticActionRequest r;
            r.targetId = id_;
            r.action = a;
            r.numberArg = number;
            r.stringArg = std::move(text);
            hr = b.perform(std::move(r)) ? S_OK : UIA_E_INVALIDOPERATION;
        });
        return hr;
    }
    template <class T, class F> HRESULT get(T* out, F f) {
        if (!out)
            return E_POINTER;
        auto p = read();
        if (!p)
            return UIA_E_ELEMENTNOTAVAILABLE;
        *out = static_cast<T>(f(*p));
        return S_OK;
    }
    HRESULT range(double* out, double ui::A11yRangeValue::* field) {
        if (!out)
            return E_POINTER;
        auto p = read();
        if (!p || !p->node.range)
            return UIA_E_ELEMENTNOTAVAILABLE;
        *out = (*p->node.range).*field;
        return S_OK;
    }
    struct Pattern {
        PATTERNID id;
        const IID& iid;
        IUnknown* provider;
        bool available;
    };
    IUnknown* pattern(const UiaProvider& p, PATTERNID id, REFIID iid) {
        const Pattern patterns[] = {
            {UIA_InvokePatternId, __uuidof(IInvokeProvider), static_cast<IInvokeProvider*>(this),
             p.supports(Action::Click)},
            {UIA_TogglePatternId, __uuidof(IToggleProvider), static_cast<IToggleProvider*>(this),
             p.supports(Action::Toggle)},
            {UIA_ValuePatternId, __uuidof(IValueProvider), static_cast<IValueProvider*>(this),
             p.node.text.has_value()},
            {UIA_RangeValuePatternId, __uuidof(IRangeValueProvider),
             static_cast<IRangeValueProvider*>(this), p.node.range.has_value()},
            {UIA_SelectionItemPatternId, __uuidof(ISelectionItemProvider),
             static_cast<ISelectionItemProvider*>(this), p.supports(Action::Select)},
            {UIA_ExpandCollapsePatternId, __uuidof(IExpandCollapseProvider),
             static_cast<IExpandCollapseProvider*>(this),
             p.supports(Action::Expand) || p.supports(Action::Collapse)},
            {UIA_ScrollItemPatternId, __uuidof(IScrollItemProvider),
             static_cast<IScrollItemProvider*>(this), p.supports(Action::ScrollIntoView)}};
        for (auto& item : patterns)
            if (item.available && (item.id == id || item.iid == iid))
                return item.provider;
        return nullptr;
    }
    HRESULT pointUnavailable(Fragment** out) const {
        if (out)
            *out = nullptr;
        return out ? UIA_E_ELEMENTNOTAVAILABLE : E_POINTER;
    }
    bool logicalPoint(double x, double y, float& lx, float& ly) const {
        POINT origin{};
        if (!IsWindow(window_) || !ClientToScreen(window_, &origin))
            return false;
        const double scale = windowDpiScale(window_);
        if (!std::isfinite(scale) || scale <= 0.0)
            return false;
        lx = static_cast<float>((x - origin.x) / scale);
        ly = static_cast<float>((y - origin.y) / scale);
        return true;
    }
    static Id hitTestNode(const Snapshot& s, float lx, float ly) {
        Id hit{};
        if (!s)
            return hit;
        for (auto& n : s->nodes)
            if (ui::contains(n.clippedBounds, lx, ly))
                hit = n.id;
        return hit;
    }

  public:
    Provider(WeakRef<UiaBridge> b, HWND hwnd, Id id, const ui::SemanticSnapshot& s)
        : bridge_(b), window_(hwnd), id_(id), generation_(s.windowGeneration), root_(id == s.rootId) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(Simple))
            *out = static_cast<Simple*>(this);
        else if (iid == __uuidof(Fragment))
            *out = static_cast<Fragment*>(this);
        else if (root_ && iid == __uuidof(Root))
            *out = static_cast<Root*>(this);
        else if (auto p = read())
            *out = pattern(*p, 0, iid);
        if (!*out)
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG left = --references_;
        if (!left)
            delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions* out) override {
        if (!out)
            return E_POINTER;
        *out = ProviderOptions_ServerSideProvider;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID id, IUnknown** out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        auto p = read();
        if (!p)
            return UIA_E_ELEMENTNOTAVAILABLE;
        *out = pattern(*p, id, __uuidof(IUnknown));
        if (*out)
            AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID id, VARIANT* out) override {
        if (!out)
            return E_POINTER;
        VariantInit(out);
        auto p = read();
        return p ? properties(*p, id, out) : UIA_E_ELEMENTNOTAVAILABLE;
    }
    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(Simple** out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (!current() || !IsWindow(window_))
            return UIA_E_ELEMENTNOTAVAILABLE;
        return root_ ? UiaHostProviderFromHwnd(window_, out) : S_OK;
    }
    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection dir, Fragment** out) override {
        auto s = current();
        return element(s, s ? navigate(*s, *s->find(id_), dir) : 0, out);
    }
    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY** out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (!current())
            return UIA_E_ELEMENTNOTAVAILABLE;
        if (root_)
            return S_OK;
        auto array = SafeArrayCreateVector(VT_I4, 0, 3);
        if (!array)
            return E_OUTOFMEMORY;
        LONG parts[] = {UiaAppendRuntimeId, static_cast<LONG>(id_ >> 32), static_cast<LONG>(id_)};
        for (LONG j = 0; j < 3; ++j)
            SafeArrayPutElement(array, &j, &parts[j]);
        *out = array;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect* out) override {
        if (!out)
            return E_POINTER;
        if (!IsWindow(window_))
            return UIA_E_ELEMENTNOTAVAILABLE;
        auto p = read();
        if (!p)
            return UIA_E_ELEMENTNOTAVAILABLE;
        POINT origin{};
        if (!ClientToScreen(window_, &origin))
            return UIA_E_ELEMENTNOTAVAILABLE;
        const double scale = windowDpiScale(window_);
        auto b = p->node.bounds;
        *out = {b.x * scale + origin.x, b.y * scale + origin.y, b.width * scale, b.height * scale};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY** out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        return current() ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
    }
    HRESULT STDMETHODCALLTYPE SetFocus() override { return act(Action::Focus); }
    HRESULT STDMETHODCALLTYPE get_FragmentRoot(Root** out) override {
        auto s = current();
        return element(s, s ? s->rootId : 0, out);
    }
    HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(double x, double y, Fragment** out) override {
        float lx = 0.f;
        float ly = 0.f;
        if (!logicalPoint(x, y, lx, ly))
            return pointUnavailable(out);
        auto s = current();
        return element(s, hitTestNode(s, lx, ly), out);
    }
    HRESULT STDMETHODCALLTYPE GetFocus(Fragment** out) override {
        auto s = current();
        return element(s, s ? s->focusedId : 0, out);
    }
    HRESULT STDMETHODCALLTYPE Invoke() override { return act(Action::Click); }
    HRESULT STDMETHODCALLTYPE Toggle() override { return act(Action::Toggle); }
    HRESULT STDMETHODCALLTYPE get_ToggleState(ToggleState* out) override {
        return get(out,
                   [](auto& p) { return p.node.states.checked ? ToggleState_On : ToggleState_Off; });
    }
    HRESULT STDMETHODCALLTYPE SetValue(LPCWSTR s) override {
        return s ? act(Action::SetValue, 0, narrow(s)) : E_INVALIDARG;
    }
    HRESULT STDMETHODCALLTYPE get_Value(BSTR* out) override {
        if (!out)
            return E_POINTER;
        auto p = read();
        if (!p)
            return UIA_E_ELEMENTNOTAVAILABLE;
        if (password(p->node))
            return E_ACCESSDENIED;
        *out = bstr(p->text);
        return *out ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE get_IsReadOnly(BOOL* out) override {
        return get(out, [](auto& p) {
            return !p.supports(Action::SetValue) || (p.node.text && p.node.text->readOnly);
        });
    }
    HRESULT STDMETHODCALLTYPE SetValue(double x) override { return act(Action::SetValue, x); }
    HRESULT STDMETHODCALLTYPE get_Value(double* out) override {
        return range(out, &ui::A11yRangeValue::value);
    }
    HRESULT STDMETHODCALLTYPE get_Minimum(double* out) override {
        return range(out, &ui::A11yRangeValue::min);
    }
    HRESULT STDMETHODCALLTYPE get_Maximum(double* out) override {
        return range(out, &ui::A11yRangeValue::max);
    }
    HRESULT STDMETHODCALLTYPE get_SmallChange(double* out) override {
        return range(out, &ui::A11yRangeValue::step);
    }
    HRESULT STDMETHODCALLTYPE get_LargeChange(double* out) override { return get_SmallChange(out); }
    HRESULT STDMETHODCALLTYPE Select() override { return act(Action::Select); }
    HRESULT STDMETHODCALLTYPE AddToSelection() override { return Select(); }
    HRESULT STDMETHODCALLTYPE RemoveFromSelection() override {
        return current() ? UIA_E_INVALIDOPERATION : UIA_E_ELEMENTNOTAVAILABLE;
    }
    HRESULT STDMETHODCALLTYPE get_IsSelected(BOOL* out) override {
        return get(out, [](auto& p) { return p.node.states.selected; });
    }
    HRESULT STDMETHODCALLTYPE get_SelectionContainer(Simple** out) override {
        auto s = current();
        return element(s, s ? s->find(id_)->parentId : 0, out);
    }
    HRESULT STDMETHODCALLTYPE Expand() override { return act(Action::Expand); }
    HRESULT STDMETHODCALLTYPE Collapse() override { return act(Action::Collapse); }
    HRESULT STDMETHODCALLTYPE get_ExpandCollapseState(ExpandCollapseState* out) override {
        return get(out, [](auto& p) {
            return p.node.states.expanded ? ExpandCollapseState_Expanded : ExpandCollapseState_Collapsed;
        });
    }
    HRESULT STDMETHODCALLTYPE ScrollIntoView() override { return act(Action::ScrollIntoView); }
};
void raiseAutomationEvent(UiaBridge& bridge, HWND hwnd, const ui::SemanticSnapshot& s, Id id,
                          EVENTID eventId) {
    if (!id || !s.find(id))
        return;
    auto* p = new (std::nothrow) Provider(WeakRef<UiaBridge>(bridge), hwnd, id, s);
    if (!p)
        return;
    UiaRaiseAutomationEvent(static_cast<Simple*>(p), eventId);
    p->Release();
}

void raiseStringChange(Simple* provider, PROPERTYID prop, std::string_view oldText,
                       std::string_view newText) {
    VARIANT oldVar{}, newVar{};
    VariantInit(&oldVar);
    VariantInit(&newVar);
    if (SUCCEEDED(stringProperty(&oldVar, std::string(oldText))) &&
        SUCCEEDED(stringProperty(&newVar, std::string(newText)))) {
        UiaRaiseAutomationPropertyChangedEvent(provider, prop, oldVar, newVar);
    }
    VariantClear(&oldVar);
    VariantClear(&newVar);
}

void raiseIntChange(Simple* provider, PROPERTYID prop, LONG oldVal, LONG newVal) {
    VARIANT oldVar{}, newVar{};
    VariantInit(&oldVar);
    VariantInit(&newVar);
    oldVar.vt = VT_I4;
    oldVar.lVal = oldVal;
    newVar.vt = VT_I4;
    newVar.lVal = newVal;
    UiaRaiseAutomationPropertyChangedEvent(provider, prop, oldVar, newVar);
}

void raiseBoolChange(Simple* provider, PROPERTYID prop, bool oldVal, bool newVal) {
    VARIANT oldVar{}, newVar{};
    VariantInit(&oldVar);
    VariantInit(&newVar);
    oldVar.vt = VT_BOOL;
    oldVar.boolVal = oldVal ? VARIANT_TRUE : VARIANT_FALSE;
    newVar.vt = VT_BOOL;
    newVar.boolVal = newVal ? VARIANT_TRUE : VARIANT_FALSE;
    UiaRaiseAutomationPropertyChangedEvent(provider, prop, oldVar, newVar);
}

void raiseDoubleChange(Simple* provider, PROPERTYID prop, double oldVal, double newVal) {
    VARIANT oldVar{}, newVar{};
    VariantInit(&oldVar);
    VariantInit(&newVar);
    oldVar.vt = VT_R8;
    oldVar.dblVal = oldVal;
    newVar.vt = VT_R8;
    newVar.dblVal = newVal;
    UiaRaiseAutomationPropertyChangedEvent(provider, prop, oldVar, newVar);
}

void raiseNodeStateProps(Simple* provider, const Node& prev, const Node& next) {
    if (prev.states.checked != next.states.checked) {
        raiseIntChange(provider, UIA_ToggleToggleStatePropertyId,
                       prev.states.checked ? ToggleState_On : ToggleState_Off,
                       next.states.checked ? ToggleState_On : ToggleState_Off);
    }
    if (prev.states.expanded != next.states.expanded) {
        raiseIntChange(provider, UIA_ExpandCollapseExpandCollapseStatePropertyId,
                       prev.states.expanded ? ExpandCollapseState_Expanded : ExpandCollapseState_Collapsed,
                       next.states.expanded ? ExpandCollapseState_Expanded : ExpandCollapseState_Collapsed);
    }
    if (prev.states.selected != next.states.selected) {
        raiseBoolChange(provider, UIA_SelectionItemIsSelectedPropertyId,
                        prev.states.selected, next.states.selected);
    }
}

void raiseValueChange(Simple* provider, const Node& prev, const Node& next) {
    if (visibleValue(prev) == visibleValue(next))
        return;
    const bool scrub = detail::protectedNode(prev) || detail::protectedNode(next);
    const std::string_view oldValue = scrub ? std::string_view{} : visibleValue(prev);
    const std::string_view newValue = scrub ? std::string_view{} : visibleValue(next);
    raiseStringChange(provider, UIA_ValueValuePropertyId, oldValue, newValue);
}

void raiseRangeChange(Simple* provider, const Node& prev, const Node& next) {
    if (prev.range == next.range || !next.range || detail::protectedNode(prev) || detail::protectedNode(next))
        return;
    const double oldVal = prev.range ? prev.range->value : 0.0;
    raiseDoubleChange(provider, UIA_RangeValueValuePropertyId, oldVal, next.range->value);
}

void raiseNodePropertyChanges(UiaBridge& bridge, HWND hwnd, const ui::SemanticSnapshot& s,
                              const Node& prev, const Node& next) {
    auto* p = new (std::nothrow) Provider(WeakRef<UiaBridge>(bridge), hwnd, next.id, s);
    if (!p)
        return;
    auto* simple = static_cast<Simple*>(p);
    if (prev.name != next.name && !detail::protectedNode(next))
        raiseStringChange(simple, UIA_NamePropertyId, prev.name, next.name);
    raiseValueChange(simple, prev, next);
    raiseRangeChange(simple, prev, next);
    raiseNodeStateProps(simple, prev, next);
    p->Release();
}

void insertLiveParent(const ui::SemanticSnapshot& next, Id parentId, std::unordered_set<Id>& parents) {
    if (parentId && next.find(parentId))
        parents.insert(parentId);
}

void collectStructureParents(const Snapshot& prev, const ui::SemanticSnapshot& next,
                             const ui::SemanticDelta& delta, std::unordered_set<Id>& parents) {
    for (Id id : delta.removed) {
        if (const auto* old = prev ? prev->find(id) : nullptr)
            insertLiveParent(next, old->parentId, parents);
    }
    for (const auto& n : delta.upserts) {
        const auto* old = prev ? prev->find(n.id) : nullptr;
        if (old && old->parentId == n.parentId)
            continue;
        insertLiveParent(next, n.parentId, parents);
        if (old)
            insertLiveParent(next, old->parentId, parents);
    }
}

void raiseStructureEvents(UiaBridge& bridge, HWND hwnd, const Snapshot& prev,
                          const ui::SemanticSnapshot& next, const ui::SemanticDelta& delta) {
    std::unordered_set<Id> parents;
    collectStructureParents(prev, next, delta, parents);
    for (Id parentId : parents) {
        auto* p = new (std::nothrow) Provider(WeakRef<UiaBridge>(bridge), hwnd, parentId, next);
        if (!p)
            continue;
        UiaRaiseStructureChangedEvent(static_cast<Simple*>(p),
                                      StructureChangeType_ChildrenInvalidated, nullptr, 0);
        p->Release();
    }
}

void raiseUpsertChanges(UiaBridge& bridge, HWND hwnd, const Snapshot& prev,
                        const ui::SemanticSnapshot& next, const ui::SemanticDelta& delta) {
    if (!prev)
        return;
    for (const auto& n : delta.upserts) {
        const auto* old = prev->find(n.id);
        const auto* current = next.find(n.id);
        if (old && current)
            raiseNodePropertyChanges(bridge, hwnd, next, *old, *current);
    }
}

void raiseAnnouncements(UiaBridge& bridge, HWND hwnd, const ui::SemanticSnapshot& next,
                        const ui::SemanticDelta& delta) {
    for (const auto& a : delta.announcements) {
        if (!detail::canAnnounce(next, a))
            continue;
        const Id target = a.sourceId ? a.sourceId : next.rootId;
        raiseAutomationEvent(bridge, hwnd, next, target, UIA_LiveRegionChangedEventId);
    }
}
} // namespace

namespace detail {
void notifyUiaDelta(UiaBridge& bridge, HWND hwnd, const Snapshot& prev, const Snapshot& next,
                    const ui::SemanticDelta& delta) {
    if (!hwnd || !IsWindow(hwnd) || !UiaClientsAreListening())
        return;
    raiseStructureEvents(bridge, hwnd, prev, *next, delta);
    raiseUpsertChanges(bridge, hwnd, prev, *next, delta);
    if (delta.focusedId)
        raiseAutomationEvent(bridge, hwnd, *next, *delta.focusedId, UIA_AutomationFocusChangedEventId);
    raiseAnnouncements(bridge, hwnd, *next, delta);
}

} // namespace detail

void UiaBridge::setNativeWindow(void* window) noexcept {
    auto previous = static_cast<HWND>(nativeWindow_.exchange(window));
    // Release the event-provider map for this HWND only. Other windows may
    // still have live providers in the same process.
    if (previous && previous != window)
        UiaReturnRawElementProvider(previous, 0, 0, nullptr);
}

std::intptr_t UiaBridge::getObject(void* window, std::uintptr_t wParam, std::intptr_t lParam) {
    auto s = snapshot();
    auto hwnd = static_cast<HWND>(window);
    if (static_cast<LONG>(lParam) != UiaRootObjectId || !s || !s->rootId || !IsWindow(hwnd))
        return 0;
    auto p = new (std::nothrow) Provider(WeakRef<UiaBridge>(*this), hwnd, s->rootId, *s);
    if (!p)
        return 0;
    setNativeWindow(window);
    auto result = UiaReturnRawElementProvider(hwnd, wParam, lParam, p);
    p->Release();
    return result;
}
} // namespace nuski::a11y
#endif
