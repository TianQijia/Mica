#include "app.hpp"
#include <oleacc.h>
#include <atomic>
#include <cmath>

namespace mica::win2 {
// OleInitialize gives the window an STA. COM marshals MSAA calls to it.
// A retained interface owns only its last painted data after WM_DESTROY.
struct Accessibility::Provider final : IAccessible {
    std::atomic<ULONG> refs{1};
    const DWORD owner = GetCurrentThreadId();
    HWND window;
    std::function<void(int, size_t)> invoke;
    std::vector<Hit> hits;
    HWND control = nullptr; // the visible search editor or progress bar
    float scale = 1;
    LONG focus = 0;
    Provider(HWND w, const std::function<void(int, size_t)>& fn) : window(w), invoke(fn) {}
    bool live() const { return GetCurrentThreadId() == owner && window && IsWindow(window); }
    LONG count() const { return LONG(hits.size()) + (control != nullptr); }
    bool valid(VARIANT v) const {
        return live() && v.vt == VT_I4 && v.lVal >= CHILDID_SELF && v.lVal <= count();
    }
    static HRESULT number(VARIANT* out, LONG value) {
        if (!out) return E_POINTER;
        VariantInit(out); out->vt = VT_I4; out->lVal = value; return S_OK;
    }
    static HRESULT text(BSTR* out, const wchar_t* value = nullptr) {
        if (!out) return E_POINTER;
        *out = value ? SysAllocString(value) : nullptr;
        return !value ? S_FALSE : *out ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT child(LONG id, VARIANT* out) {
        if (id <= LONG(hits.size())) return number(out, id);
        IDispatch* object = nullptr;
        auto hr = AccessibleObjectFromWindow(control, OBJID_CLIENT, IID_PPV_ARGS(&object));
        if (SUCCEEDED(hr)) { out->vt = VT_DISPATCH; out->pdispVal = object; }
        return hr;
    }
    RECT bounds(LONG id) const {
        RECT r{};
        if (id > LONG(hits.size())) { GetWindowRect(control, &r); return r; }
        GetClientRect(window, &r);
        if (id) {
            const auto& b = hits[id - 1].rect;
            RECT target{LONG(std::floor(b.left * scale)), LONG(std::floor(b.top * scale)),
                        LONG(std::ceil(b.right * scale)), LONG(std::ceil(b.bottom * scale))};
            IntersectRect(&r, &r, &target);
        }
        MapWindowPoints(window, nullptr, reinterpret_cast<POINT*>(&r), 2);
        return r;
    }
    STDMETHODIMP QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != IID_IDispatch && iid != IID_IAccessible) return E_NOINTERFACE;
        *out = static_cast<IAccessible*>(this); AddRef(); return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG n = --refs; if (!n) delete this; return n; }
    STDMETHODIMP GetTypeInfoCount(UINT* n) override {
        if (!n) return E_POINTER;
        *n = 1; return S_OK;
    }
    STDMETHODIMP GetTypeInfo(UINT index, LCID locale, ITypeInfo** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (index) return DISP_E_BADINDEX;
        ComPtr<ITypeLib> lib;
        auto hr = LoadRegTypeLib(LIBID_Accessibility, 1, 1, locale, &lib);
        return FAILED(hr) ? hr : lib->GetTypeInfoOfGuid(IID_IAccessible, out);
    }
    STDMETHODIMP GetIDsOfNames(REFIID, LPOLESTR* names, UINT n, LCID locale, DISPID* ids) override {
        ComPtr<ITypeInfo> info;
        auto hr = GetTypeInfo(0, locale, &info);
        return FAILED(hr) ? hr : DispGetIDsOfNames(info.Get(), names, n, ids);
    }
    STDMETHODIMP Invoke(DISPID id, REFIID, LCID locale, WORD flags, DISPPARAMS* args,
                        VARIANT* result, EXCEPINFO* ex, UINT* bad) override {
        ComPtr<ITypeInfo> info;
        auto hr = GetTypeInfo(0, locale, &info);
        return FAILED(hr) ? hr : DispInvoke(this, info.Get(), id, flags, args, result, ex, bad);
    }
    STDMETHODIMP get_accParent(IDispatch** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        return live() ? AccessibleObjectFromWindow(window, OBJID_WINDOW, IID_PPV_ARGS(out)) : CO_E_OBJNOTCONNECTED;
    }
    STDMETHODIMP get_accChildCount(LONG* out) override {
        if (!out) return E_POINTER;
        *out = 0;
        if (!live()) return CO_E_OBJNOTCONNECTED;
        *out = count(); return S_OK;
    }
    STDMETHODIMP get_accChild(VARIANT v, IDispatch** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (!valid(v) || !v.lVal) return E_INVALIDARG;
        if (v.lVal <= LONG(hits.size())) return S_FALSE;
        return AccessibleObjectFromWindow(control, OBJID_CLIENT, IID_PPV_ARGS(out));
    }
    STDMETHODIMP get_accName(VARIANT v, BSTR* out) override {
        if (!valid(v)) return E_INVALIDARG;
        if (!v.lVal) {
            wchar_t title[512]{};
            GetWindowTextW(window, title, 512);
            return text(out, title);
        }
        if (v.lVal > LONG(hits.size())) {
            if (GetDlgCtrlID(control) == 503) return text(out, L"搜索当前文件夹");
            wchar_t caption[512]{};
            return text(out, GetWindowTextW(control, caption, 512) ? caption : L"任务进度");
        }
        return text(out, hits[v.lVal - 1].tip.c_str());
    }
    STDMETHODIMP get_accValue(VARIANT v, BSTR* out) override {
        if (!valid(v)) return E_INVALIDARG;
        wchar_t status[1024]{};
        return !v.lVal && GetDlgItemTextW(window, 501, status, 1024) ? text(out, status) : text(out);
    }
    STDMETHODIMP get_accRole(VARIANT v, VARIANT* out) override {
        if (!valid(v)) return E_INVALIDARG;
        if (!v.lVal) return number(out, ROLE_SYSTEM_CLIENT);
        if (v.lVal > LONG(hits.size())) return number(out, GetDlgCtrlID(control) == 503 ? ROLE_SYSTEM_TEXT : ROLE_SYSTEM_PROGRESSBAR);
        switch (hits[v.lVal - 1].command) {
            case MarkRow: return number(out, ROLE_SYSTEM_CHECKBUTTON);
            case FileRow: case QueueRow: return number(out, ROLE_SYSTEM_LISTITEM);
            case NavFolder: return number(out, ROLE_SYSTEM_OUTLINEITEM);
            default: return number(out, ROLE_SYSTEM_PUSHBUTTON);
        }
    }
    STDMETHODIMP get_accState(VARIANT v, VARIANT* out) override {
        if (!valid(v)) return E_INVALIDARG;
        if (v.lVal > LONG(hits.size())) return number(out, GetFocus() == control ? STATE_SYSTEM_FOCUSED : 0);
        LONG state = STATE_SYSTEM_FOCUSABLE;
        if (!IsWindowEnabled(window)) state |= STATE_SYSTEM_UNAVAILABLE;
        if (!IsWindowVisible(window)) state |= STATE_SYSTEM_INVISIBLE;
        if (GetFocus() == window && v.lVal == focus) state |= STATE_SYSTEM_FOCUSED;
        if (v.lVal) {
            const auto& item = hits[v.lVal - 1];
            if (item.partial) state |= STATE_SYSTEM_MIXED;
            else if (item.checked) state |= STATE_SYSTEM_CHECKED;
        }
        return number(out, state);
    }
    STDMETHODIMP get_accFocus(VARIANT* out) override {
        if (!out) return E_POINTER;
        VariantInit(out);
        if (!live()) return CO_E_OBJNOTCONNECTED;
        if (control && GetFocus() == control) return child(count(), out);
        return GetFocus() == window ? number(out, focus) : S_FALSE;
    }
    STDMETHODIMP get_accDefaultAction(VARIANT v, BSTR* out) override {
        if (!valid(v)) return E_INVALIDARG;
        if (!v.lVal || v.lVal > LONG(hits.size())) return text(out);
        const auto& item = hits[v.lVal - 1];
        return text(out, item.command == MarkRow ? (item.checked ? L"取消选择" : L"选择") : L"按下");
    }
    STDMETHODIMP accDoDefaultAction(VARIANT v) override {
        if (!valid(v) || !v.lVal || v.lVal > LONG(hits.size())) return E_INVALIDARG;
        if (!IsWindowEnabled(window) || !IsWindowVisible(window) || GetUpdateRect(window, nullptr, FALSE)) return S_FALSE;
        try {
            // Commands may pump messages and even destroy the window.
            auto action = invoke;
            const auto& item = hits[v.lVal - 1];
            action(item.command, item.id);
            return S_OK;
        } catch (...) { return E_FAIL; }
    }
    STDMETHODIMP accLocation(LONG* x, LONG* y, LONG* w, LONG* h, VARIANT v) override {
        if (!x || !y || !w || !h) return E_POINTER;
        if (!valid(v)) return E_INVALIDARG;
        auto r = bounds(v.lVal);
        *x = r.left; *y = r.top; *w = r.right - r.left; *h = r.bottom - r.top;
        return S_OK;
    }
    STDMETHODIMP accHitTest(LONG x, LONG y, VARIANT* out) override {
        if (!out) return E_POINTER;
        VariantInit(out);
        if (!live()) return CO_E_OBJNOTCONNECTED;
        for (LONG i = count(); i >= 0; --i) {
            const auto r = bounds(i);
            if (PtInRect(&r, {x, y})) return child(i, out);
        }
        return S_FALSE;
    }
    STDMETHODIMP accNavigate(LONG direction, VARIANT v, VARIANT* out) override {
        if (!out) return E_POINTER;
        VariantInit(out);
        if (!valid(v)) return E_INVALIDARG;
        if (!v.lVal && count() && direction == NAVDIR_FIRSTCHILD) return child(1, out);
        if (!v.lVal && count() && direction == NAVDIR_LASTCHILD) return child(count(), out);
        if (v.lVal && v.lVal < count() && direction == NAVDIR_NEXT) return child(v.lVal + 1, out);
        if (v.lVal > 1 && direction == NAVDIR_PREVIOUS) return child(v.lVal - 1, out);
        return S_FALSE;
    }
    STDMETHODIMP get_accSelection(VARIANT* out) override { if (!out) return E_POINTER; VariantInit(out); return S_FALSE; }
    STDMETHODIMP get_accDescription(VARIANT, BSTR* out) override { return text(out); }
    STDMETHODIMP get_accHelp(VARIANT, BSTR* out) override { return text(out); }
    STDMETHODIMP get_accHelpTopic(BSTR* s, VARIANT, LONG* n) override { if (n) *n = 0; return text(s); }
    STDMETHODIMP get_accKeyboardShortcut(VARIANT, BSTR* out) override { return text(out); }
    STDMETHODIMP put_accName(VARIANT, BSTR) override { return E_NOTIMPL; }
    STDMETHODIMP put_accValue(VARIANT, BSTR) override { return E_NOTIMPL; }
    STDMETHODIMP accSelect(LONG, VARIANT) override { return S_FALSE; }
};

LRESULT Accessibility::object(HWND window, WPARAM wp, LPARAM lp, const std::vector<Hit>& hits,
                              float scale, int keyboard, const std::function<void(int, size_t)>& invoke) {
    if (destroyed || LONG(lp) != LONG(OBJID_CLIENT) || !window || !IsWindow(window)) return 0;
    if (!provider) {
        provider = new Provider(window, invoke);
        update(hits, scale, keyboard);
    }
    return provider ? LresultFromObject(IID_IAccessible, wp, provider) : 0;
}

void Accessibility::update(const std::vector<Hit>& hits, float scale, int keyboard) {
    if (!provider || !provider->live()) return;
    ComPtr<Provider> p(provider); // event hooks can re-enter the window
    auto control = GetDlgItem(p->window, 503);
    if (!IsWindowVisible(control)) control = GetDlgItem(p->window, 502);
    if (!IsWindowVisible(control)) control = nullptr;
    bool reorder = p->control != control || p->hits.size() != hits.size();
    LONG changed = 0, renamed = 0;
    for (size_t i = 0; !reorder && i < hits.size(); ++i) {
        const auto& a = p->hits[i]; const auto& b = hits[i];
        reorder = a.command != b.command || a.id != b.id;
        if (a.checked != b.checked || a.partial != b.partial) {
            if (changed) reorder = true;
            changed = LONG(i + 1);
        } else if (a.tip != b.tip) renamed = LONG(i + 1);
    }
    const LONG focus = keyboard >= 0 && keyboard < int(hits.size()) ? keyboard + 1 : 0;
    const bool moved = p->focus != focus;
    p->hits = hits; p->control = control; p->scale = scale; p->focus = focus;
    if (reorder) NotifyWinEvent(EVENT_OBJECT_REORDER, p->window, OBJID_CLIENT, CHILDID_SELF);
    else if (changed) NotifyWinEvent(EVENT_OBJECT_STATECHANGE, p->window, OBJID_CLIENT, changed);
    else if (renamed) NotifyWinEvent(EVENT_OBJECT_NAMECHANGE, p->window, OBJID_CLIENT, renamed);
    if (moved && p->live() && GetFocus() == p->window) NotifyWinEvent(EVENT_OBJECT_FOCUS, p->window, OBJID_CLIENT, focus);
}

void Accessibility::clear() {
    destroyed = true;
    if (auto p = std::exchange(provider, nullptr)) {
        p->window = nullptr;
        p->invoke = {};
        p->Release();
    }
}
} // namespace mica::win2
