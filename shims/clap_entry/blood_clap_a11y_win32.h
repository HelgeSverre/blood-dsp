#ifndef BLOOD_CLAP_A11Y_WIN32_H
#define BLOOD_CLAP_A11Y_WIN32_H

/*
 * Blood DSP — Native Windows UI Automation (UIA) Accessibility Bridge
 *
 * Included directly by `shims/clap_entry/blood_clap_gui_win32.cpp` so Windows
 * CLAP and Direct VST3 plugins expose full Narrator / NVDA / JAWS / UIA control
 * trees (`IRawElementProviderFragmentRoot`, `IRawElementProviderFragment`,
 * `IRangeValueProvider`, `IToggleProvider`) + keyboard parameter navigation.
 *
 * Loads `uiautomationcore.dll` and `oleaut32.dll` dynamically at runtime so
 * downstream Windows builds incur ZERO additional `.lib` link dependencies.
 */

#ifdef _WIN32

#include "blood_dsp_a11y_v1.h"

#include <oleauto.h>
#include <uiautomation.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#ifdef BLOOD_PLUGIN_MANIFEST_HEADER
#include "blood_plugin_profile.h"
#define BLOOD_WIN_A11Y_HAS_MANIFEST 1
#else
#define BLOOD_WIN_A11Y_HAS_MANIFEST 0
#endif

struct BloodWinA11yItem {
    uint32_t index;
    uint32_t param_id;
    int32_t  param_slot;
    double   min_val;
    double   max_val;
    double   def_val;
    bool     is_stepped;
    bool     is_checkbox;
    bool     has_explicit_rect;
    float    rect_x;
    float    rect_y;
    float    rect_w;
    float    rect_h;
    char     name[128];
    char     identifier[128];
};

struct BloodWinUiaApi {
    bool initialized;
    HMODULE uia_mod;
    HMODULE ole_mod;
    LRESULT (WINAPI *ReturnRawElementProvider)(HWND, WPARAM, LPARAM, IRawElementProviderSimple *);
    HRESULT (WINAPI *HostProviderFromHwnd)(HWND, IRawElementProviderSimple **);
    HRESULT (WINAPI *RaiseAutomationEvent)(IRawElementProviderSimple *, EVENTID);
    HRESULT (WINAPI *RaiseAutomationPropertyChangedEvent)(IRawElementProviderSimple *, PROPERTYID, VARIANT, VARIANT);
    BSTR    (WINAPI *AllocString)(const OLECHAR *);
    SAFEARRAY *(WINAPI *SafeArrayCreateVec)(VARTYPE, LONG, ULONG);
    HRESULT (WINAPI *SafeArrayPutEl)(SAFEARRAY *, LONG *, void *);
    HRESULT (WINAPI *SafeArrayDestr)(SAFEARRAY *);
};

static BloodWinUiaApi g_blood_uia_api = {};

static void blood_win_uia_load_api(void) {
    if (g_blood_uia_api.initialized) return;
    g_blood_uia_api.initialized = true;
    g_blood_uia_api.uia_mod = LoadLibraryW(L"uiautomationcore.dll");
    if (g_blood_uia_api.uia_mod) {
        g_blood_uia_api.ReturnRawElementProvider =
            reinterpret_cast<LRESULT (WINAPI *)(HWND, WPARAM, LPARAM, IRawElementProviderSimple *)>(
                GetProcAddress(g_blood_uia_api.uia_mod, "UiaReturnRawElementProvider")
            );
        g_blood_uia_api.HostProviderFromHwnd =
            reinterpret_cast<HRESULT (WINAPI *)(HWND, IRawElementProviderSimple **)>(
                GetProcAddress(g_blood_uia_api.uia_mod, "UiaHostProviderFromHwnd")
            );
        g_blood_uia_api.RaiseAutomationEvent =
            reinterpret_cast<HRESULT (WINAPI *)(IRawElementProviderSimple *, EVENTID)>(
                GetProcAddress(g_blood_uia_api.uia_mod, "UiaRaiseAutomationEvent")
            );
        g_blood_uia_api.RaiseAutomationPropertyChangedEvent =
            reinterpret_cast<HRESULT (WINAPI *)(IRawElementProviderSimple *, PROPERTYID, VARIANT, VARIANT)>(
                GetProcAddress(g_blood_uia_api.uia_mod, "UiaRaiseAutomationPropertyChangedEvent")
            );
    }
    g_blood_uia_api.ole_mod = LoadLibraryW(L"oleaut32.dll");
    if (g_blood_uia_api.ole_mod) {
        g_blood_uia_api.AllocString =
            reinterpret_cast<BSTR (WINAPI *)(const OLECHAR *)>(
                GetProcAddress(g_blood_uia_api.ole_mod, "SysAllocString")
            );
        g_blood_uia_api.SafeArrayCreateVec =
            reinterpret_cast<SAFEARRAY *(WINAPI *)(VARTYPE, LONG, ULONG)>(
                GetProcAddress(g_blood_uia_api.ole_mod, "SafeArrayCreateVector")
            );
        g_blood_uia_api.SafeArrayPutEl =
            reinterpret_cast<HRESULT (WINAPI *)(SAFEARRAY *, LONG *, void *)>(
                GetProcAddress(g_blood_uia_api.ole_mod, "SafeArrayPutElement")
            );
        g_blood_uia_api.SafeArrayDestr =
            reinterpret_cast<HRESULT (WINAPI *)(SAFEARRAY *)>(
                GetProcAddress(g_blood_uia_api.ole_mod, "SafeArrayDestroy")
            );
    }
}

static std::wstring blood_win_utf8_to_wide(const char *utf8) {
    if (!utf8 || !utf8[0]) return std::wstring();
    int len = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    if (len <= 1) return std::wstring();
    std::wstring out((size_t)(len - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, &out[0], len - 1);
    return out;
}

static BSTR blood_win_alloc_bstr(const std::wstring &ws) {
    blood_win_uia_load_api();
    if (!g_blood_uia_api.AllocString) return nullptr;
    return g_blood_uia_api.AllocString(ws.c_str());
}

static SAFEARRAY *blood_win_make_runtime_id(const int *ids, LONG count) {
    blood_win_uia_load_api();
    if (!g_blood_uia_api.SafeArrayCreateVec || !g_blood_uia_api.SafeArrayPutEl) return nullptr;
    SAFEARRAY *sa = g_blood_uia_api.SafeArrayCreateVec(VT_I4, 0, (ULONG)count);
    if (!sa) return nullptr;
    for (LONG i = 0; i < count; ++i) {
        int val = ids[i];
        if (FAILED(g_blood_uia_api.SafeArrayPutEl(sa, &i, &val))) {
            if (g_blood_uia_api.SafeArrayDestr) g_blood_uia_api.SafeArrayDestr(sa);
            return nullptr;
        }
    }
    return sa;
}

#if BLOOD_WIN_A11Y_HAS_MANIFEST
static const BloodPluginProfile *win_a11y_resolve_profile(const char *plugin_name) {
    if (BLOOD_PLUGIN_PROFILE_COUNT == 0u) return nullptr;
    if (plugin_name && plugin_name[0] != '\0') {
        for (uint32_t i = 0u; i < BLOOD_PLUGIN_PROFILE_COUNT; ++i) {
            if (kBloodPlugins[i].name && std::strcmp(kBloodPlugins[i].name, plugin_name) == 0) {
                return &kBloodPlugins[i];
            }
        }
    }
    return &kBloodPlugins[0];
}

static const BloodParamMeta *win_a11y_find_meta(const BloodPluginProfile *pr, uint32_t pid) {
    if (!pr || !pr->params || pr->param_count == 0u) return nullptr;
    if (pid < pr->param_count && pr->params[pid].id == pid) return &pr->params[pid];
    for (uint32_t i = 0u; i < pr->param_count; ++i) {
        if (pr->params[i].id == pid) return &pr->params[i];
    }
    return nullptr;
}
#endif

static void win_a11y_build_items(BloodClapGuiWin *g, std::vector<BloodWinA11yItem> &out_items) {
    out_items.clear();
    if (!g) return;

#if defined(BLOOD_UI_HAS_A11Y_TREE)
    {
        std::vector<BloodA11yNodeV1> nodes(256u);
        std::vector<uint8_t> txt(16384u);
        uint32_t nlen = 0u, tlen = 0u;
        gui_lock(g);
        int32_t rc = blood_dsp_v1_gui_build_a11y(
            g->shared_handle,
            nodes.data(), (uint32_t)nodes.size(), &nlen,
            txt.data(), (uint32_t)txt.size(), &tlen
        );
        gui_unlock(g);
        if (rc > 0 && nlen > 0u) {
            uint32_t idx = 0u;
            for (uint32_t i = 0u; i < nlen; ++i) {
                const BloodA11yNodeV1 &nd = nodes[i];
                if (nd.param_id < 0) continue;
                BloodWinA11yItem it = {};
                it.index = idx++;
                it.param_id = (uint32_t)nd.param_id;
                it.param_slot = -1;
                for (uint32_t s = 0u; s < g->param_count; ++s) {
                    if (g->param_ids && g->param_ids[s] == it.param_id) {
                        it.param_slot = (int32_t)s;
                        break;
                    }
                }
                it.min_val = nd.min_val;
                it.max_val = (nd.max_val > nd.min_val) ? nd.max_val : (nd.min_val + 1.0);
                it.def_val = nd.cur_val;
                it.is_stepped = (nd.flags & BLOOD_A11Y_FLAG_STEPPED) != 0u;
                it.is_checkbox = (nd.role == BLOOD_A11Y_ROLE_TOGGLE);
                it.has_explicit_rect = (nd.w > 0.5f && nd.h > 0.5f);
                it.rect_x = nd.x;
                it.rect_y = nd.y;
                it.rect_w = nd.w;
                it.rect_h = nd.h;
                if (nd.label_len > 0u && nd.label_off + nd.label_len <= tlen) {
                    size_t copy_n = nd.label_len < sizeof(it.name) - 1u ? nd.label_len : sizeof(it.name) - 1u;
                    std::memcpy(it.name, txt.data() + nd.label_off, copy_n);
                    it.name[copy_n] = '\0';
                } else {
                    std::snprintf(it.name, sizeof(it.name), "Parameter %u", it.param_id);
                }
                std::snprintf(it.identifier, sizeof(it.identifier), "param_%u", it.param_id);
                out_items.push_back(it);
            }
            if (!out_items.empty()) return;
        }
    }
#endif

#if BLOOD_WIN_A11Y_HAS_MANIFEST
    const BloodPluginProfile *pr = win_a11y_resolve_profile(g->plugin_name);
#endif
    uint32_t count = g->param_count;
#if BLOOD_WIN_A11Y_HAS_MANIFEST
    if (count == 0u && pr) count = pr->param_count;
#endif
    out_items.reserve(count);
    for (uint32_t i = 0u; i < count; ++i) {
        BloodWinA11yItem it = {};
        it.index = i;
        it.param_id = (g->param_ids && i < g->param_count) ? g->param_ids[i] : i;
        it.param_slot = (i < g->param_count) ? (int32_t)i : -1;
        it.min_val = 0.0;
        it.max_val = 1.0;
        it.def_val = 0.0;
        std::snprintf(it.name, sizeof(it.name), "Parameter %u", it.param_id);
        std::snprintf(it.identifier, sizeof(it.identifier), "param_%u", it.param_id);
#if BLOOD_WIN_A11Y_HAS_MANIFEST
        const BloodParamMeta *pm = win_a11y_find_meta(pr, it.param_id);
        if (pm) {
            it.min_val = pm->min_val;
            it.max_val = pm->max_val;
            it.def_val = pm->def_val;
            it.is_stepped = pm->is_stepped;
            it.is_checkbox = (pm->is_stepped && pm->min_val == 0.0 && pm->max_val == 1.0);
            if (pm->name && pm->name[0]) std::snprintf(it.name, sizeof(it.name), "%s", pm->name);
            if (pm->symbol && pm->symbol[0]) std::snprintf(it.identifier, sizeof(it.identifier), "%s", pm->symbol);
        }
#endif
        out_items.push_back(it);
    }
}

static UiaRect win_a11y_item_screen_rect(BloodClapGuiWin *g, const BloodWinA11yItem &it, uint32_t total) {
    UiaRect out = { 0.0, 0.0, 0.0, 0.0 };
    if (!g || !g->hwnd) return out;
    RECT crc = {};
    if (!GetClientRect(g->hwnd, &crc)) return out;
    double cw = (double)(crc.right - crc.left);
    double ch = (double)(crc.bottom - crc.top);
    if (cw < 1.0) cw = (double)g->logical_w;
    if (ch < 1.0) ch = (double)g->logical_h;

    double lx = 0.0, ly = 0.0, lw = 1.0, lh = 1.0;
    if (it.has_explicit_rect && g->logical_w > 0u && g->logical_h > 0u) {
        double sx = cw / (double)g->logical_w;
        double sy = ch / (double)g->logical_h;
        lx = it.rect_x * sx;
        ly = it.rect_y * sy;
        lw = it.rect_w * sx;
        lh = it.rect_h * sy;
    } else {
        uint32_t n = total > 0u ? total : 1u;
        double aspect = cw / ch;
        if (aspect < 0.25) aspect = 0.25;
        if (aspect > 4.0) aspect = 4.0;
        uint32_t cols = (uint32_t)std::ceil(std::sqrt((double)n * aspect));
        if (cols < 1u) cols = 1u;
        uint32_t rows = (n + cols - 1u) / cols;
        if (rows < 1u) rows = 1u;
        uint32_t col = it.index % cols;
        uint32_t row = it.index / cols;
        lw = cw / (double)cols;
        lh = ch / (double)rows;
        lx = (double)col * lw;
        ly = (double)row * lh;
    }

    POINT tl = { (LONG)std::floor(lx), (LONG)std::floor(ly) };
    ClientToScreen(g->hwnd, &tl);
    out.left   = (double)tl.x;
    out.top    = (double)tl.y;
    out.width  = lw > 1.0 ? lw : 1.0;
    out.height = lh > 1.0 ? lh : 1.0;
    return out;
}

static double win_a11y_read_param(BloodClapGuiWin *g, const BloodWinA11yItem &it) {
    if (!g) return it.def_val;
    double val = it.def_val;
    gui_lock(g);
    int32_t rc = blood_dsp_v1_param_get(g->shared_handle, it.param_id, &val);
    int32_t trap = BLOOD_RT_LAST_TRAP_CODE();
    gui_unlock(g);
    if (rc != BLOOD_OK || trap != 0 || !std::isfinite(val)) return it.def_val;
    return val;
}

static std::wstring win_a11y_format_param(BloodClapGuiWin *g, const BloodWinA11yItem &it, double val) {
    char buf[128] = {0};
    if (g) {
        gui_lock(g);
        int32_t rc = blood_dsp_v1_param_format(
            g->shared_handle, it.param_id, val, reinterpret_cast<uint8_t *>(buf), (uint32_t)sizeof(buf)
        );
        gui_unlock(g);
        if (rc == BLOOD_OK && buf[0] != '\0') {
            return blood_win_utf8_to_wide(buf);
        }
    }
    std::snprintf(buf, sizeof(buf), it.is_stepped ? "%.0f" : "%.3f", val);
    return blood_win_utf8_to_wide(buf);
}

static bool win_a11y_apply_param(BloodClapGuiWin *g, const BloodWinA11yItem &it, double raw_val) {
    if (!g || !std::isfinite(raw_val)) return false;
    double next = it.is_stepped ? std::floor(raw_val + 0.5) : raw_val;
    if (it.max_val > it.min_val) {
        if (next < it.min_val) next = it.min_val;
        if (next > it.max_val) next = it.max_val;
    }
    double applied = next;
    gui_lock(g);
    int32_t rc = blood_dsp_v1_param_set(g->shared_handle, it.param_id, next);
    int32_t trap = BLOOD_RT_LAST_TRAP_CODE();
    if (rc == BLOOD_OK && trap == 0) {
        double rb = next;
        if (blood_dsp_v1_param_get(g->shared_handle, it.param_id, &rb) == BLOOD_OK
            && BLOOD_RT_LAST_TRAP_CODE() == 0 && std::isfinite(rb)) {
            applied = rb;
        }
    }
    gui_unlock(g);
    if (rc != BLOOD_OK || trap != 0) return false;

    if (it.param_slot >= 0 && g->last_param_vals && (uint32_t)it.param_slot < g->param_count) {
        g->last_param_vals[it.param_slot] = applied;
    }
    g->has_last_touched_param = true;
    g->last_touched_param_id = it.param_id;
    if (g->param_cb) {
        g->param_cb(g->param_user_data, BLOOD_CLAP_GUI_PARAM_GESTURE_BEGIN, it.param_id, applied);
        g->param_cb(g->param_user_data, BLOOD_CLAP_GUI_PARAM_VALUE, it.param_id, applied);
        g->param_cb(g->param_user_data, BLOOD_CLAP_GUI_PARAM_GESTURE_END, it.param_id, applied);
    }
    if (gui_rebuild_frame(g) && g->hwnd) {
        InvalidateRect(g->hwnd, nullptr, FALSE);
        UpdateWindow(g->hwnd);
    }
    return true;
}

class BloodWinA11yChild;

class BloodWinA11yRoot final
    : public IRawElementProviderSimple,
      public IRawElementProviderFragmentRoot,
      public IRawElementProviderFragment {
public:
    explicit BloodWinA11yRoot(BloodClapGuiWin *gui)
        : ref_count_(1), gui_(gui), focused_index_(-1) {
        win_a11y_build_items(gui, items_);
    }

    ~BloodWinA11yRoot() = default;

    void Detach() { gui_ = nullptr; }

    uint32_t ChildCount() const { return (uint32_t)items_.size(); }
    int32_t FocusedIndex() const { return focused_index_; }
    void SetFocusedIndex(int32_t idx) { focused_index_ = idx; }
    BloodClapGuiWin *Gui() const { return gui_; }
    const std::vector<BloodWinA11yItem> &Items() const { return items_; }

    IRawElementProviderFragment *CreateChildFragment(uint32_t idx);

    /* IUnknown */
    ULONG STDMETHODCALLTYPE AddRef() override {
        return (ULONG)++ref_count_;
    }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG next = --ref_count_;
        if (next == 0) delete this;
        return (ULONG)next;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IRawElementProviderSimple)) {
            *ppv = static_cast<IRawElementProviderSimple *>(this);
        } else if (riid == __uuidof(IRawElementProviderFragmentRoot)) {
            *ppv = static_cast<IRawElementProviderFragmentRoot *>(this);
        } else if (riid == __uuidof(IRawElementProviderFragment)) {
            *ppv = static_cast<IRawElementProviderFragment *>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    /* IRawElementProviderSimple */
    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions *pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = static_cast<ProviderOptions>(ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID, IUnknown **pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID propertyId, VARIANT *pRetVal) override {
        if (!pRetVal) return E_POINTER;
        pRetVal->vt = VT_EMPTY;
        if (!gui_) return UIA_E_ELEMENTNOTAVAILABLE;
        switch (propertyId) {
            case UIA_ControlTypePropertyId:
                pRetVal->vt = VT_I4;
                pRetVal->lVal = UIA_PaneControlTypeId;
                break;
            case UIA_NamePropertyId: {
                const char *nm = (gui_->plugin_name[0] != '\0') ? gui_->plugin_name : "Blood DSP Plugin";
                pRetVal->bstrVal = blood_win_alloc_bstr(blood_win_utf8_to_wide(nm));
                if (pRetVal->bstrVal) pRetVal->vt = VT_BSTR;
                break;
            }
            case UIA_AutomationIdPropertyId:
                pRetVal->bstrVal = blood_win_alloc_bstr(L"BloodDspCanvasRoot");
                if (pRetVal->bstrVal) pRetVal->vt = VT_BSTR;
                break;
            case UIA_IsKeyboardFocusablePropertyId:
            case UIA_IsContentElementPropertyId:
            case UIA_IsControlElementPropertyId:
            case UIA_IsEnabledPropertyId:
                pRetVal->vt = VT_BOOL;
                pRetVal->boolVal = VARIANT_TRUE;
                break;
            default:
                break;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple **pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        if (!gui_ || !gui_->hwnd) return S_OK;
        blood_win_uia_load_api();
        if (!g_blood_uia_api.HostProviderFromHwnd) return S_OK;
        return g_blood_uia_api.HostProviderFromHwnd(gui_->hwnd, pRetVal);
    }

    /* IRawElementProviderFragment */
    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction, IRawElementProviderFragment **pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        if (!gui_) return UIA_E_ELEMENTNOTAVAILABLE;
        if (items_.empty()) return S_OK;
        if (direction == NavigateDirection_FirstChild) {
            *pRetVal = CreateChildFragment(0u);
        } else if (direction == NavigateDirection_LastChild) {
            *pRetVal = CreateChildFragment((uint32_t)items_.size() - 1u);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY **pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        return S_OK; /* Host HWND provides runtime ID for root */
    }
    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect *pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = { 0.0, 0.0, 0.0, 0.0 };
        if (!gui_ || !gui_->hwnd) return UIA_E_ELEMENTNOTAVAILABLE;
        RECT rc = {};
        if (GetWindowRect(gui_->hwnd, &rc)) {
            pRetVal->left   = (double)rc.left;
            pRetVal->top    = (double)rc.top;
            pRetVal->width  = (double)(rc.right - rc.left);
            pRetVal->height = (double)(rc.bottom - rc.top);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY **pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFocus() override {
        if (!gui_ || !gui_->hwnd) return UIA_E_ELEMENTNOTAVAILABLE;
        ::SetFocus(gui_->hwnd);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot **pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = static_cast<IRawElementProviderFragmentRoot *>(this);
        AddRef();
        return S_OK;
    }

    /* IRawElementProviderFragmentRoot */
    HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(double x, double y, IRawElementProviderFragment **pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        if (!gui_) return UIA_E_ELEMENTNOTAVAILABLE;
        uint32_t total = (uint32_t)items_.size();
        for (uint32_t i = 0u; i < total; ++i) {
            UiaRect r = win_a11y_item_screen_rect(gui_, items_[i], total);
            if (x >= r.left && x <= r.left + r.width && y >= r.top && y <= r.top + r.height) {
                *pRetVal = CreateChildFragment(i);
                return S_OK;
            }
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFocus(IRawElementProviderFragment **pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        if (!gui_) return UIA_E_ELEMENTNOTAVAILABLE;
        if (focused_index_ >= 0 && (uint32_t)focused_index_ < items_.size()) {
            *pRetVal = CreateChildFragment((uint32_t)focused_index_);
        }
        return S_OK;
    }

private:
    std::atomic<LONG>              ref_count_;
    BloodClapGuiWin               *gui_;
    int32_t                        focused_index_;
    std::vector<BloodWinA11yItem>  items_;
};

class BloodWinA11yChild final
    : public IRawElementProviderSimple,
      public IRawElementProviderFragment,
      public IRangeValueProvider,
      public IToggleProvider {
public:
    BloodWinA11yChild(BloodWinA11yRoot *root, uint32_t index)
        : ref_count_(1), root_(root), index_(index) {
        if (root_) root_->AddRef();
    }

    ~BloodWinA11yChild() {
        if (root_) root_->Release();
    }

    /* IUnknown */
    ULONG STDMETHODCALLTYPE AddRef() override {
        return (ULONG)++ref_count_;
    }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG next = --ref_count_;
        if (next == 0) delete this;
        return (ULONG)next;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IRawElementProviderSimple)) {
            *ppv = static_cast<IRawElementProviderSimple *>(this);
        } else if (riid == __uuidof(IRawElementProviderFragment)) {
            *ppv = static_cast<IRawElementProviderFragment *>(this);
        } else if (riid == __uuidof(IRangeValueProvider)) {
            *ppv = static_cast<IRangeValueProvider *>(this);
        } else if (riid == __uuidof(IToggleProvider)) {
            *ppv = static_cast<IToggleProvider *>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    /* IRawElementProviderSimple */
    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions *pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = static_cast<ProviderOptions>(ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID patternId, IUnknown **pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        const BloodWinA11yItem *it = Item();
        if (!it) return UIA_E_ELEMENTNOTAVAILABLE;
        if (patternId == UIA_RangeValuePatternId) {
            *pRetVal = static_cast<IRangeValueProvider *>(this);
            AddRef();
        } else if (patternId == UIA_TogglePatternId && it->is_checkbox) {
            *pRetVal = static_cast<IToggleProvider *>(this);
            AddRef();
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID propertyId, VARIANT *pRetVal) override {
        if (!pRetVal) return E_POINTER;
        pRetVal->vt = VT_EMPTY;
        const BloodWinA11yItem *it = Item();
        BloodClapGuiWin *g = root_ ? root_->Gui() : nullptr;
        if (!it || !g) return UIA_E_ELEMENTNOTAVAILABLE;
        switch (propertyId) {
            case UIA_ControlTypePropertyId:
                pRetVal->vt = VT_I4;
                pRetVal->lVal = it->is_checkbox ? UIA_CheckBoxControlTypeId : UIA_SliderControlTypeId;
                break;
            case UIA_NamePropertyId:
                pRetVal->bstrVal = blood_win_alloc_bstr(blood_win_utf8_to_wide(it->name));
                if (pRetVal->bstrVal) pRetVal->vt = VT_BSTR;
                break;
            case UIA_AutomationIdPropertyId:
                pRetVal->bstrVal = blood_win_alloc_bstr(blood_win_utf8_to_wide(it->identifier));
                if (pRetVal->bstrVal) pRetVal->vt = VT_BSTR;
                break;
            case UIA_ValueValuePropertyId: {
                double val = win_a11y_read_param(g, *it);
                pRetVal->bstrVal = blood_win_alloc_bstr(win_a11y_format_param(g, *it, val));
                if (pRetVal->bstrVal) pRetVal->vt = VT_BSTR;
                break;
            }
            case UIA_IsKeyboardFocusablePropertyId:
            case UIA_IsContentElementPropertyId:
            case UIA_IsControlElementPropertyId:
            case UIA_IsEnabledPropertyId:
                pRetVal->vt = VT_BOOL;
                pRetVal->boolVal = VARIANT_TRUE;
                break;
            case UIA_HasKeyboardFocusPropertyId:
                pRetVal->vt = VT_BOOL;
                pRetVal->boolVal = (root_->FocusedIndex() == (int32_t)index_) ? VARIANT_TRUE : VARIANT_FALSE;
                break;
            default:
                break;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple **pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        return S_OK;
    }

    /* IRawElementProviderFragment */
    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction, IRawElementProviderFragment **pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        if (!root_ || !root_->Gui()) return UIA_E_ELEMENTNOTAVAILABLE;
        uint32_t n = root_->ChildCount();
        if (direction == NavigateDirection_Parent) {
            *pRetVal = static_cast<IRawElementProviderFragment *>(root_);
            root_->AddRef();
        } else if (direction == NavigateDirection_NextSibling && index_ + 1u < n) {
            *pRetVal = root_->CreateChildFragment(index_ + 1u);
        } else if (direction == NavigateDirection_PreviousSibling && index_ > 0u) {
            *pRetVal = root_->CreateChildFragment(index_ - 1u);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY **pRetVal) override {
        if (!pRetVal) return E_POINTER;
        const BloodWinA11yItem *it = Item();
        if (!it) { *pRetVal = nullptr; return UIA_E_ELEMENTNOTAVAILABLE; }
        int ids[3] = { UiaAppendRuntimeId, 2, (int)it->param_id };
        *pRetVal = blood_win_make_runtime_id(ids, 3);
        return *pRetVal ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect *pRetVal) override {
        if (!pRetVal) return E_POINTER;
        const BloodWinA11yItem *it = Item();
        BloodClapGuiWin *g = root_ ? root_->Gui() : nullptr;
        if (!it || !g) return UIA_E_ELEMENTNOTAVAILABLE;
        *pRetVal = win_a11y_item_screen_rect(g, *it, root_->ChildCount());
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY **pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFocus() override {
        BloodClapGuiWin *g = root_ ? root_->Gui() : nullptr;
        if (!g) return UIA_E_ELEMENTNOTAVAILABLE;
        root_->SetFocusedIndex((int32_t)index_);
        if (g->hwnd) ::SetFocus(g->hwnd);
        blood_win_uia_load_api();
        if (g_blood_uia_api.RaiseAutomationEvent) {
            g_blood_uia_api.RaiseAutomationEvent(
                static_cast<IRawElementProviderSimple *>(this),
                UIA_AutomationFocusChangedEventId
            );
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot **pRetVal) override {
        if (!pRetVal) return E_POINTER;
        if (!root_) return UIA_E_ELEMENTNOTAVAILABLE;
        *pRetVal = static_cast<IRawElementProviderFragmentRoot *>(root_);
        root_->AddRef();
        return S_OK;
    }

    /* IRangeValueProvider */
    HRESULT STDMETHODCALLTYPE SetValue(double val) override {
        const BloodWinA11yItem *it = Item();
        BloodClapGuiWin *g = root_ ? root_->Gui() : nullptr;
        if (!it || !g) return UIA_E_ELEMENTNOTAVAILABLE;
        double old_v = win_a11y_read_param(g, *it);
        if (!win_a11y_apply_param(g, *it, val)) return E_FAIL;
        double new_v = win_a11y_read_param(g, *it);
        blood_win_uia_load_api();
        if (g_blood_uia_api.RaiseAutomationPropertyChangedEvent) {
            VARIANT ov = {}, nv = {};
            ov.vt = VT_R8; ov.dblVal = old_v;
            nv.vt = VT_R8; nv.dblVal = new_v;
            g_blood_uia_api.RaiseAutomationPropertyChangedEvent(
                static_cast<IRawElementProviderSimple *>(this),
                UIA_RangeValueValuePropertyId, ov, nv
            );
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_Value(double *pRetVal) override {
        if (!pRetVal) return E_POINTER;
        const BloodWinA11yItem *it = Item();
        BloodClapGuiWin *g = root_ ? root_->Gui() : nullptr;
        if (!it || !g) return UIA_E_ELEMENTNOTAVAILABLE;
        *pRetVal = win_a11y_read_param(g, *it);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_IsReadOnly(BOOL *pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = FALSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_Maximum(double *pRetVal) override {
        if (!pRetVal) return E_POINTER;
        const BloodWinA11yItem *it = Item();
        if (!it) return UIA_E_ELEMENTNOTAVAILABLE;
        *pRetVal = it->max_val;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_Minimum(double *pRetVal) override {
        if (!pRetVal) return E_POINTER;
        const BloodWinA11yItem *it = Item();
        if (!it) return UIA_E_ELEMENTNOTAVAILABLE;
        *pRetVal = it->min_val;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_LargeChange(double *pRetVal) override {
        if (!pRetVal) return E_POINTER;
        const BloodWinA11yItem *it = Item();
        if (!it) return UIA_E_ELEMENTNOTAVAILABLE;
        *pRetVal = it->is_stepped ? 1.0 : ((it->max_val - it->min_val) * 0.1);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_SmallChange(double *pRetVal) override {
        if (!pRetVal) return E_POINTER;
        const BloodWinA11yItem *it = Item();
        if (!it) return UIA_E_ELEMENTNOTAVAILABLE;
        *pRetVal = it->is_stepped ? 1.0 : ((it->max_val - it->min_val) * 0.02);
        return S_OK;
    }

    /* IToggleProvider */
    HRESULT STDMETHODCALLTYPE Toggle() override {
        const BloodWinA11yItem *it = Item();
        BloodClapGuiWin *g = root_ ? root_->Gui() : nullptr;
        if (!it || !g) return UIA_E_ELEMENTNOTAVAILABLE;
        double cur = win_a11y_read_param(g, *it);
        double mid = 0.5 * (it->min_val + it->max_val);
        double next = (cur >= mid) ? it->min_val : it->max_val;
        return SetValue(next);
    }
    HRESULT STDMETHODCALLTYPE get_ToggleState(ToggleState *pRetVal) override {
        if (!pRetVal) return E_POINTER;
        const BloodWinA11yItem *it = Item();
        BloodClapGuiWin *g = root_ ? root_->Gui() : nullptr;
        if (!it || !g) return UIA_E_ELEMENTNOTAVAILABLE;
        double cur = win_a11y_read_param(g, *it);
        double mid = 0.5 * (it->min_val + it->max_val);
        *pRetVal = (cur >= mid) ? ToggleState_On : ToggleState_Off;
        return S_OK;
    }

private:
    const BloodWinA11yItem *Item() const {
        if (!root_ || index_ >= root_->ChildCount()) return nullptr;
        return &root_->Items()[index_];
    }

    std::atomic<LONG>  ref_count_;
    BloodWinA11yRoot  *root_;
    uint32_t           index_;
};

inline IRawElementProviderFragment *BloodWinA11yRoot::CreateChildFragment(uint32_t idx) {
    if (idx >= items_.size()) return nullptr;
    return static_cast<IRawElementProviderFragment *>(new BloodWinA11yChild(this, idx));
}

static BloodWinA11yRoot *blood_win_a11y_ensure_root(BloodClapGuiWin *g) {
    if (!g) return nullptr;
    if (!g->a11y_root) {
        g->a11y_root = new BloodWinA11yRoot(g);
    }
    return g->a11y_root;
}

static LRESULT blood_win_a11y_handle_getobject(BloodClapGuiWin *g, HWND hwnd, WPARAM wParam, LPARAM lParam) {
    if ((LONG)lParam != (LONG)UiaRootObjectId) {
        return DefWindowProcW(hwnd, WM_GETOBJECT, wParam, lParam);
    }
    blood_win_uia_load_api();
    if (!g_blood_uia_api.ReturnRawElementProvider) return 0;
    BloodWinA11yRoot *root = blood_win_a11y_ensure_root(g);
    if (!root) return 0;
    return g_blood_uia_api.ReturnRawElementProvider(
        hwnd, wParam, lParam, static_cast<IRawElementProviderSimple *>(root)
    );
}

static bool blood_win_a11y_handle_keydown(BloodClapGuiWin *g, WPARAM vk, uint32_t mods) {
    BloodWinA11yRoot *root = blood_win_a11y_ensure_root(g);
    if (!root || root->ChildCount() == 0u) return false;
    uint32_t n = root->ChildCount();
    int32_t cur = root->FocusedIndex();

    if (vk == VK_TAB) {
        bool shift = (mods & 1u) != 0u;
        int32_t next = (cur < 0)
            ? (shift ? (int32_t)(n - 1u) : 0)
            : (shift ? (int32_t)((cur + (int32_t)n - 1) % (int32_t)n) : (int32_t)((cur + 1) % (int32_t)n));
        root->SetFocusedIndex(next);
        IRawElementProviderFragment *frag = root->CreateChildFragment((uint32_t)next);
        if (frag) {
            blood_win_uia_load_api();
            if (g_blood_uia_api.RaiseAutomationEvent) {
                IRawElementProviderSimple *simple = nullptr;
                if (SUCCEEDED(frag->QueryInterface(__uuidof(IRawElementProviderSimple), reinterpret_cast<void **>(&simple))) && simple) {
                    g_blood_uia_api.RaiseAutomationEvent(simple, UIA_AutomationFocusChangedEventId);
                    simple->Release();
                }
            }
            frag->Release();
        }
        return true;
    }

    if (cur < 0 || (uint32_t)cur >= n) return false;
    const BloodWinA11yItem &it = root->Items()[(uint32_t)cur];
    double val = win_a11y_read_param(g, it);
    bool fine = (mods & 1u) != 0u;
    double step = it.is_stepped ? 1.0 : ((it.max_val - it.min_val) * (fine ? 0.01 : 0.05));
    if (step <= 0.0) step = 0.05;

    double target = val;
    bool handled = true;
    if (vk == VK_UP || vk == VK_RIGHT) target = val + step;
    else if (vk == VK_DOWN || vk == VK_LEFT) target = val - step;
    else if (vk == VK_HOME) target = it.min_val;
    else if (vk == VK_END) target = it.max_val;
    else if (vk == VK_SPACE || vk == VK_RETURN) {
        if (it.is_checkbox) {
            double mid = 0.5 * (it.min_val + it.max_val);
            target = (val >= mid) ? it.min_val : it.max_val;
        } else {
            target = it.def_val;
        }
    } else {
        handled = false;
    }
    if (!handled) return false;

    IRawElementProviderFragment *frag = root->CreateChildFragment((uint32_t)cur);
    if (frag) {
        IRangeValueProvider *rv = nullptr;
        if (SUCCEEDED(frag->QueryInterface(__uuidof(IRangeValueProvider), reinterpret_cast<void **>(&rv))) && rv) {
            rv->SetValue(target);
            rv->Release();
        }
        frag->Release();
    } else {
        win_a11y_apply_param(g, it, target);
    }
    return true;
}

#endif /* _WIN32 */
#endif /* BLOOD_CLAP_A11Y_WIN32_H */
