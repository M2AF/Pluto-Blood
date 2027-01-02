#include "pluto_win_internal.h"
#include <stdio.h>
#include <stddef.h>

static ICoreWebView2Environment* g_env = NULL;
static bool g_reviewing_dl = false;

/* ── Opener deferral slot table (for NewWindowRequested -> window.opener) ─ */

typedef struct OpenerSlot {
    int64_t id;
    ICoreWebView2NewWindowRequestedEventArgs* args;
    ICoreWebView2Deferral* deferral;
    bool in_use;
} OpenerSlot;

static OpenerSlot g_openers[16];
static int64_t g_next_opener_id = 1;

static int64_t opener_store(ICoreWebView2NewWindowRequestedEventArgs* args, ICoreWebView2Deferral* def) {
    for (int i = 0; i < 16; i++) {
        if (!g_openers[i].in_use) {
            g_openers[i].in_use = true;
            g_openers[i].id = g_next_opener_id++;
            g_openers[i].args = args;
            g_openers[i].deferral = def;
            args->lpVtbl->AddRef(args);
            def->lpVtbl->AddRef(def);
            return g_openers[i].id;
        }
    }
    return 0;
}

static bool opener_take(int64_t id, ICoreWebView2NewWindowRequestedEventArgs** out_args, ICoreWebView2Deferral** out_def) {
    if (id <= 0) return false;
    for (int i = 0; i < 16; i++) {
        if (g_openers[i].in_use && g_openers[i].id == id) {
            *out_args = g_openers[i].args;
            *out_def = g_openers[i].deferral;
            g_openers[i].in_use = false;
            g_openers[i].args = NULL;
            g_openers[i].deferral = NULL;
            return true;
        }
    }
    return false;
}

/* ── Download slot table ─────────────────────────────────────────────── */

typedef struct DlSlot {
    uint32_t id;
    uint32_t tab_id;
    ICoreWebView2DownloadOperation* op;
    bool in_use;
} DlSlot;

static DlSlot g_dls[128];
static uint32_t g_next_dl_id = 1;

static uint32_t dl_register(uint32_t tab_id, ICoreWebView2DownloadOperation* op) {
    for (int i = 0; i < 128; i++) {
        if (!g_dls[i].in_use) {
            g_dls[i].in_use = true;
            g_dls[i].id = g_next_dl_id++;
            g_dls[i].tab_id = tab_id;
            g_dls[i].op = op;
            op->lpVtbl->AddRef(op);
            return g_dls[i].id;
        }
    }
    return 0;
}

static DlSlot* dl_find(uint32_t dl_id) {
    for (int i = 0; i < 128; i++) {
        if (g_dls[i].in_use && g_dls[i].id == dl_id) return &g_dls[i];
    }
    return NULL;
}

/* ── Base64 encoder for PNG favicons ─────────────────────────────────── */

static char* base64_png_uri(IStream* stream) {
    if (!stream) return _strdup("");
    LARGE_INTEGER zero = { 0 };
    stream->lpVtbl->Seek(stream, zero, STREAM_SEEK_SET, NULL);
    uint8_t* raw = (uint8_t*)malloc(262144);
    if (!raw) return _strdup("");
    size_t total = 0;
    for (;;) {
        ULONG got = 0;
        HRESULT hr = stream->lpVtbl->Read(stream, raw + total, (ULONG)(262144 - total), &got);
        if (FAILED(hr) || got == 0) break;
        total += got;
        if (total >= 262144) {
            free(raw);
            return _strdup("");
        }
    }
    if (total == 0) {
        free(raw);
        return _strdup("");
    }
    static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const char* prefix = "data:image/png;base64,";
    size_t plen = strlen(prefix);
    size_t olen = plen + ((total + 2) / 3) * 4 + 1;
    char* out = (char*)malloc(olen);
    if (!out) { free(raw); return _strdup(""); }
    memcpy(out, prefix, plen);
    char* p = out + plen;
    for (size_t i = 0; i < total; i += 3) {
        uint32_t v = ((uint32_t)raw[i] << 16)
                   | ((i + 1 < total) ? ((uint32_t)raw[i + 1] << 8) : 0)
                   | ((i + 2 < total) ? (uint32_t)raw[i + 2] : 0);
        *p++ = b64[(v >> 18) & 63];
        *p++ = b64[(v >> 12) & 63];
        *p++ = (i + 1 < total) ? b64[(v >> 6) & 63] : '=';
        *p++ = (i + 2 < total) ? b64[v & 63] : '=';
    }
    *p = '\0';
    free(raw);
    return out;
}

/* ── Helper: build WebResourceResponse from memory ───────────────────── */

static ICoreWebView2WebResourceResponse* make_mem_response(
    int status, const wchar_t* reason, const wchar_t* headers, const uint8_t* body, size_t len)
{
    if (!g_env) return NULL;
    IStream* st = (len > 0 && body) ? SHCreateMemStream(body, (UINT)len) : NULL;
    ICoreWebView2WebResourceResponse* resp = NULL;
    g_env->lpVtbl->CreateWebResourceResponse(g_env, st, status, reason, headers, &resp);
    if (st) st->lpVtbl->Release(st);
    return resp;
}

static char* take_wstr_utf8(LPWSTR ws) {
    if (!ws) return _strdup("");
    char* u8 = pluto_wide_to_utf8(ws);
    CoTaskMemFree(ws);
    return u8 ? u8 : _strdup("");
}

static const char* ctx_to_kind(COREWEBVIEW2_WEB_RESOURCE_CONTEXT c) {
    switch (c) {
        case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_DOCUMENT: return "document";
        case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_STYLESHEET: return "stylesheet";
        case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_SCRIPT: return "script";
        case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_IMAGE: return "image";
        case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_FONT: return "font";
        case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_MEDIA: return "media";
        case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_PING: return "ping";
        case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_CSP_VIOLATION_REPORT: return "csp_report";
        case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_WEBSOCKET: return "websocket";
        case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_XML_HTTP_REQUEST:
        case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_FETCH:
        case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_EVENT_SOURCE: return "xmlhttprequest";
        default: return "other";
    }
}

/* ── EnvironmentOptions COM object (ICoreWebView2EnvironmentOptions + 6) ─ */

typedef struct PlutoEnvOpts {
    ICoreWebView2EnvironmentOptionsVtbl* vtbl1;
    ICoreWebView2EnvironmentOptions6Vtbl* vtbl6;
    LONG refs;
} PlutoEnvOpts;

static HRESULT envopts_qi_impl(PlutoEnvOpts* o, REFIID riid, void** ppv) {
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_ICoreWebView2EnvironmentOptions)) {
        *ppv = &o->vtbl1;
        InterlockedIncrement(&o->refs);
        return S_OK;
    }
    if (IsEqualIID(riid, &IID_ICoreWebView2EnvironmentOptions6)) {
        *ppv = &o->vtbl6;
        InterlockedIncrement(&o->refs);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG envopts_rel_impl(PlutoEnvOpts* o) {
    ULONG r = (ULONG)InterlockedDecrement(&o->refs);
    if (r == 0) free(o);
    return r;
}

static LPWSTR dup_cotask_w(const wchar_t* s) {
    size_t n = (wcslen(s) + 1) * sizeof(wchar_t);
    LPWSTR p = (LPWSTR)CoTaskMemAlloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static HRESULT STDMETHODCALLTYPE eo1_qi(ICoreWebView2EnvironmentOptions* s, REFIID r, void** p) { return envopts_qi_impl((PlutoEnvOpts*)s, r, p); }
static ULONG STDMETHODCALLTYPE eo1_add(ICoreWebView2EnvironmentOptions* s) { return (ULONG)InterlockedIncrement(&((PlutoEnvOpts*)s)->refs); }
static ULONG STDMETHODCALLTYPE eo1_rel(ICoreWebView2EnvironmentOptions* s) { return envopts_rel_impl((PlutoEnvOpts*)s); }
static HRESULT STDMETHODCALLTYPE eo1_get_args(ICoreWebView2EnvironmentOptions* s, LPWSTR* v) {
    (void)s;
    *v = dup_cotask_w(L"--host-resolver-rules=\"MAP *.pluto.invalid ^NOTFOUND\"");
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE eo1_put_args(ICoreWebView2EnvironmentOptions* s, LPCWSTR v) { (void)s; (void)v; return S_OK; }
static HRESULT STDMETHODCALLTYPE eo1_get_lang(ICoreWebView2EnvironmentOptions* s, LPWSTR* v) { (void)s; *v = NULL; return S_OK; }
static HRESULT STDMETHODCALLTYPE eo1_put_lang(ICoreWebView2EnvironmentOptions* s, LPCWSTR v) { (void)s; (void)v; return S_OK; }
static HRESULT STDMETHODCALLTYPE eo1_get_ver(ICoreWebView2EnvironmentOptions* s, LPWSTR* v) { (void)s; *v = dup_cotask_w(L"131.0.2903.40"); return S_OK; }
static HRESULT STDMETHODCALLTYPE eo1_put_ver(ICoreWebView2EnvironmentOptions* s, LPCWSTR v) { (void)s; (void)v; return S_OK; }
static HRESULT STDMETHODCALLTYPE eo1_get_sso(ICoreWebView2EnvironmentOptions* s, BOOL* v) { (void)s; *v = FALSE; return S_OK; }
static HRESULT STDMETHODCALLTYPE eo1_put_sso(ICoreWebView2EnvironmentOptions* s, BOOL v) { (void)s; (void)v; return S_OK; }

static ICoreWebView2EnvironmentOptionsVtbl g_eo1_vtbl = {
    eo1_qi, eo1_add, eo1_rel,
    eo1_get_args, eo1_put_args,
    eo1_get_lang, eo1_put_lang,
    eo1_get_ver, eo1_put_ver,
    eo1_get_sso, eo1_put_sso
};

static PlutoEnvOpts* eo_from_6(ICoreWebView2EnvironmentOptions6* s) {
    return (PlutoEnvOpts*)((char*)s - offsetof(PlutoEnvOpts, vtbl6));
}
static HRESULT STDMETHODCALLTYPE eo6_qi(ICoreWebView2EnvironmentOptions6* s, REFIID r, void** p) { return envopts_qi_impl(eo_from_6(s), r, p); }
static ULONG STDMETHODCALLTYPE eo6_add(ICoreWebView2EnvironmentOptions6* s) { return (ULONG)InterlockedIncrement(&eo_from_6(s)->refs); }
static ULONG STDMETHODCALLTYPE eo6_rel(ICoreWebView2EnvironmentOptions6* s) { return envopts_rel_impl(eo_from_6(s)); }
static HRESULT STDMETHODCALLTYPE eo6_get_sb(ICoreWebView2EnvironmentOptions6* s, COREWEBVIEW2_SCROLLBAR_STYLE* v) {
    (void)s; *v = COREWEBVIEW2_SCROLLBAR_STYLE_FLUENT_OVERLAY; return S_OK;
}
static HRESULT STDMETHODCALLTYPE eo6_put_sb(ICoreWebView2EnvironmentOptions6* s, COREWEBVIEW2_SCROLLBAR_STYLE v) { (void)s; (void)v; return S_OK; }

static ICoreWebView2EnvironmentOptions6Vtbl g_eo6_vtbl = {
    eo6_qi, eo6_add, eo6_rel, eo6_get_sb, eo6_put_sb
};

/* ── Generic COM handler macro for single-Invoke WebView2 callbacks ──── */

#define DEFINE_WV_HANDLER(Name, Iface, Arg1T, Arg2T, ExtraFields) \
typedef struct Name { \
    Iface##Vtbl* lpVtbl; \
    LONG refs; \
    ExtraFields \
} Name; \
static HRESULT STDMETHODCALLTYPE Name##_qi(Iface* s, REFIID riid, void** ppv) { \
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_##Iface)) { \
        *ppv = s; s->lpVtbl->AddRef(s); return S_OK; \
    } \
    *ppv = NULL; return E_NOINTERFACE; \
} \
static ULONG STDMETHODCALLTYPE Name##_add(Iface* s) { return (ULONG)InterlockedIncrement(&((Name*)s)->refs); } \
static ULONG STDMETHODCALLTYPE Name##_rel(Iface* s) { \
    ULONG r = (ULONG)InterlockedDecrement(&((Name*)s)->refs); \
    if (r == 0) free(s); \
    return r; \
} \
static HRESULT STDMETHODCALLTYPE Name##_invoke(Iface* self_i, Arg1T a1, Arg2T a2); \
static Iface##Vtbl Name##_vtbl = { Name##_qi, Name##_add, Name##_rel, Name##_invoke }; \
static Name* Name##_new(void) { \
    Name* h = (Name*)calloc(1, sizeof(Name)); \
    h->lpVtbl = &Name##_vtbl; \
    h->refs = 1; \
    return h; \
}

/* ── Handler definitions ─────────────────────────────────────────────── */

DEFINE_WV_HANDLER(EnvDoneH, ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, HRESULT, ICoreWebView2Environment*, int unused;)
DEFINE_WV_HANDLER(CompDoneH, ICoreWebView2CreateCoreWebView2CompositionControllerCompletedHandler, HRESULT, ICoreWebView2CompositionController*, uint32_t tab_id; bool is_ui; IUnknown* visual; wchar_t* watch_js; int64_t opener_id;)
DEFINE_WV_HANDLER(ScriptDoneH, ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler, HRESULT, LPCWSTR, PlutoView* view; int64_t opener_id;)
DEFINE_WV_HANDLER(ExecDoneH, ICoreWebView2ExecuteScriptCompletedHandler, HRESULT, LPCWSTR, int unused;)
DEFINE_WV_HANDLER(CursorH, ICoreWebView2CursorChangedEventHandler, ICoreWebView2CompositionController*, IUnknown*, PlutoView* view;)
DEFINE_WV_HANDLER(AccelH, ICoreWebView2AcceleratorKeyPressedEventHandler, ICoreWebView2Controller*, ICoreWebView2AcceleratorKeyPressedEventArgs*, uint32_t tab_id;)
DEFINE_WV_HANDLER(UiResH, ICoreWebView2WebResourceRequestedEventHandler, ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs*, int unused;)
DEFINE_WV_HANDLER(UiNavH, ICoreWebView2NavigationStartingEventHandler, ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs*, int unused;)
DEFINE_WV_HANDLER(UiNewWinH, ICoreWebView2NewWindowRequestedEventHandler, ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs*, int unused;)
DEFINE_WV_HANDLER(UiMsgH, ICoreWebView2WebMessageReceivedEventHandler, ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs*, int unused;)
DEFINE_WV_HANDLER(UiFailH, ICoreWebView2ProcessFailedEventHandler, ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs*, int unused;)

DEFINE_WV_HANDLER(TabResH, ICoreWebView2WebResourceRequestedEventHandler, ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs*, uint32_t tab_id;)
DEFINE_WV_HANDLER(TabFrameH, ICoreWebView2NavigationStartingEventHandler, ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs*, uint32_t tab_id;)
DEFINE_WV_HANDLER(TabNavH, ICoreWebView2NavigationStartingEventHandler, ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs*, uint32_t tab_id;)
DEFINE_WV_HANDLER(TabSrcH, ICoreWebView2SourceChangedEventHandler, ICoreWebView2*, ICoreWebView2SourceChangedEventArgs*, uint32_t tab_id;)
DEFINE_WV_HANDLER(TabHistH, ICoreWebView2HistoryChangedEventHandler, ICoreWebView2*, IUnknown*, uint32_t tab_id;)
DEFINE_WV_HANDLER(TabTitleH, ICoreWebView2DocumentTitleChangedEventHandler, ICoreWebView2*, IUnknown*, uint32_t tab_id;)
DEFINE_WV_HANDLER(TabDoneH, ICoreWebView2NavigationCompletedEventHandler, ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs*, uint32_t tab_id;)
DEFINE_WV_HANDLER(TabLoadH, ICoreWebView2ContentLoadingEventHandler, ICoreWebView2*, ICoreWebView2ContentLoadingEventArgs*, uint32_t tab_id;)
DEFINE_WV_HANDLER(TabFavH, ICoreWebView2FaviconChangedEventHandler, ICoreWebView2*, IUnknown*, uint32_t tab_id;)
DEFINE_WV_HANDLER(TabFavDoneH, ICoreWebView2GetFaviconCompletedHandler, HRESULT, IStream*, uint32_t tab_id;)
DEFINE_WV_HANDLER(TabNewWinH, ICoreWebView2NewWindowRequestedEventHandler, ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs*, uint32_t tab_id;)
DEFINE_WV_HANDLER(TabCloseH, ICoreWebView2WindowCloseRequestedEventHandler, ICoreWebView2*, IUnknown*, uint32_t tab_id;)
DEFINE_WV_HANDLER(TabFsH, ICoreWebView2ContainsFullScreenElementChangedEventHandler, ICoreWebView2*, IUnknown*, uint32_t tab_id;)
DEFINE_WV_HANDLER(TabFailH, ICoreWebView2ProcessFailedEventHandler, ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs*, uint32_t tab_id;)
DEFINE_WV_HANDLER(TabMsgH, ICoreWebView2WebMessageReceivedEventHandler, ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs*, uint32_t tab_id;)
DEFINE_WV_HANDLER(TabAudioH, ICoreWebView2IsDocumentPlayingAudioChangedEventHandler, ICoreWebView2*, IUnknown*, uint32_t tab_id;)
DEFINE_WV_HANDLER(TabDlDlgH, ICoreWebView2IsDefaultDownloadDialogOpenChangedEventHandler, ICoreWebView2*, IUnknown*, uint32_t tab_id;)
DEFINE_WV_HANDLER(TabDlStartH, ICoreWebView2DownloadStartingEventHandler, ICoreWebView2*, ICoreWebView2DownloadStartingEventArgs*, uint32_t tab_id;)
DEFINE_WV_HANDLER(DlBytesH, ICoreWebView2BytesReceivedChangedEventHandler, ICoreWebView2DownloadOperation*, IUnknown*, uint32_t dl_id;)
DEFINE_WV_HANDLER(DlStateH, ICoreWebView2StateChangedEventHandler, ICoreWebView2DownloadOperation*, IUnknown*, uint32_t dl_id;)
DEFINE_WV_HANDLER(PermDoneH, ICoreWebView2GetNonDefaultPermissionSettingsCompletedHandler, HRESULT, ICoreWebView2PermissionSettingCollectionView*, uint32_t tab_id; bool discard; ICoreWebView2_3* web3; char* url;)
DEFINE_WV_HANDLER(SuspDoneH, ICoreWebView2TrySuspendCompletedHandler, HRESULT, BOOL, int unused;)

/* ── View helpers ────────────────────────────────────────────────────── */

void pluto_wv_view_layout(PlutoView* v, int w, int h, float scale) {
    if (!v || !v->ctl) return;
    ICoreWebView2Controller3* c3 = NULL;
    if (SUCCEEDED(v->ctl->lpVtbl->QueryInterface(v->ctl, &IID_ICoreWebView2Controller3, (void**)&c3)) && c3) {
        c3->lpVtbl->put_ShouldDetectMonitorScaleChanges(c3, FALSE);
        c3->lpVtbl->put_RasterizationScale(c3, (double)scale);
        c3->lpVtbl->Release(c3);
    }
    RECT rc = { 0, 0, w, h };
    v->ctl->lpVtbl->put_Bounds(v->ctl, rc);
}

void pluto_wv_view_mouse(PlutoView* v, UINT msg, WPARAM wp, UINT32 data, POINT pt) {
    if (!v || !v->comp) return;
    v->comp->lpVtbl->SendMouseInput(
        v->comp,
        (COREWEBVIEW2_MOUSE_EVENT_KIND)msg,
        (COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS)(wp & 0xffff),
        data,
        pt);
}

void pluto_wv_view_focus(PlutoView* v) {
    if (!v || !v->ctl) return;
    v->ctl->lpVtbl->MoveFocus(v->ctl, COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
}

void pluto_wv_view_show(PlutoView* v, bool on) {
    if (!v || !v->ctl) return;
    v->ctl->lpVtbl->put_IsVisible(v->ctl, on ? TRUE : FALSE);
}

/* ── Handler implementations ─────────────────────────────────────────── */

static HRESULT STDMETHODCALLTYPE EnvDoneH_invoke(ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler* s, HRESULT hr, ICoreWebView2Environment* env) {
    (void)s;
    if (FAILED(hr) || !env) {
        if (g_cb.web) g_cb.web(g_cb.ctx, 0, WV_EVT_ENV_FAILED, (int64_t)hr, 0, "");
        return S_OK;
    }
    g_env = env;
    g_env->lpVtbl->AddRef(g_env);
    if (g_cb.web) g_cb.web(g_cb.ctx, 0, WV_EVT_ENV_READY, 0, 0, "");
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE CursorH_invoke(ICoreWebView2CursorChangedEventHandler* s, ICoreWebView2CompositionController* comp, IUnknown* args) {
    (void)args;
    PlutoView* v = ((CursorH*)s)->view;
    if (v && comp) {
        HCURSOR cur = NULL;
        if (SUCCEEDED(comp->lpVtbl->get_Cursor(comp, &cur))) {
            v->cursor = cur;
            if (v->hovered && cur) SetCursor(cur);
        }
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE AccelH_invoke(ICoreWebView2AcceleratorKeyPressedEventHandler* s, ICoreWebView2Controller* ctl, ICoreWebView2AcceleratorKeyPressedEventArgs* args) {
    (void)ctl;
    if (!args) return S_OK;
    COREWEBVIEW2_KEY_EVENT_KIND kind = 0;
    UINT vk = 0;
    args->lpVtbl->get_KeyEventKind(args, &kind);
    args->lpVtbl->get_VirtualKey(args, &vk);
    if (kind != COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN && kind != COREWEBVIEW2_KEY_EVENT_KIND_SYSTEM_KEY_DOWN) {
        return S_OK;
    }
    int64_t mods = 0;
    if (GetKeyState(VK_CONTROL) < 0) mods |= 1;
    if (GetKeyState(VK_SHIFT) < 0) mods |= 2;
    if (GetKeyState(VK_MENU) < 0) mods |= 4;
    if (g_cb.web && g_cb.web(g_cb.ctx, ((AccelH*)s)->tab_id, WV_EVT_SHORTCUT, (int64_t)vk, mods, "") == 1) {
        args->lpVtbl->put_Handled(args, TRUE);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE UiResH_invoke(ICoreWebView2WebResourceRequestedEventHandler* s, ICoreWebView2* web, ICoreWebView2WebResourceRequestedEventArgs* args) {
    (void)s; (void)web;
    if (!args || !g_env || !g_cb.asset) return S_OK;
    ICoreWebView2WebResourceRequest* req = NULL;
    if (FAILED(args->lpVtbl->get_Request(args, &req)) || !req) return S_OK;
    LPWSTR wuri = NULL;
    req->lpVtbl->get_Uri(req, &wuri);
    req->lpVtbl->Release(req);
    char* uri = take_wstr_utf8(wuri);

    const char* prefix = "https://ui.pluto.invalid/";
    const char* path = (strncmp(uri, prefix, strlen(prefix)) == 0) ? (uri + strlen(prefix)) : "?";

    uint64_t cap = 2 * 1024 * 1024;
    uint8_t* buf = (uint8_t*)malloc((size_t)cap);
    char mime[128] = {0};
    uint64_t n = buf ? g_cb.asset(g_cb.ctx, path, buf, cap, mime, sizeof(mime)) : 0;
    ICoreWebView2WebResourceResponse* resp = NULL;
    if (n > 0 && mime[0]) {
        char hdr[512];
        snprintf(hdr, sizeof(hdr),
            "Content-Type: %s\r\nContent-Security-Policy: default-src 'self'; img-src 'self' data:; style-src 'self' 'unsafe-inline'",
            mime);
        wchar_t* whdr = pluto_utf8_to_wide(hdr);
        resp = make_mem_response(200, L"OK", whdr ? whdr : L"", buf, (size_t)n);
        free(whdr);
    } else {
        resp = make_mem_response(404, L"Not Found", L"", NULL, 0);
    }
    if (resp) {
        args->lpVtbl->put_Response(args, resp);
        resp->lpVtbl->Release(resp);
    }
    free(buf);
    free(uri);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE UiNavH_invoke(ICoreWebView2NavigationStartingEventHandler* s, ICoreWebView2* web, ICoreWebView2NavigationStartingEventArgs* args) {
    (void)s; (void)web;
    if (!args) return S_OK;
    LPWSTR wuri = NULL;
    args->lpVtbl->get_Uri(args, &wuri);
    if (!wuri || wcscmp(wuri, L"https://ui.pluto.invalid/") != 0) {
        args->lpVtbl->put_Cancel(args, TRUE);
    }
    if (wuri) CoTaskMemFree(wuri);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE UiNewWinH_invoke(ICoreWebView2NewWindowRequestedEventHandler* s, ICoreWebView2* web, ICoreWebView2NewWindowRequestedEventArgs* args) {
    (void)s; (void)web;
    if (args) args->lpVtbl->put_Handled(args, TRUE);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE UiMsgH_invoke(ICoreWebView2WebMessageReceivedEventHandler* s, ICoreWebView2* web, ICoreWebView2WebMessageReceivedEventArgs* args) {
    (void)s; (void)web;
    if (!args || !g_cb.ui_msg) return S_OK;
    LPWSTR wsrc = NULL;
    args->lpVtbl->get_Source(args, &wsrc);
    bool ok = (wsrc && wcscmp(wsrc, L"https://ui.pluto.invalid/") == 0);
    if (wsrc) CoTaskMemFree(wsrc);
    if (!ok) return S_OK;
    LPWSTR wmsg = NULL;
    if (SUCCEEDED(args->lpVtbl->get_WebMessageAsJson(args, &wmsg)) && wmsg) {
        char* u8 = take_wstr_utf8(wmsg);
        g_cb.ui_msg(g_cb.ctx, u8);
        free(u8);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE UiFailH_invoke(ICoreWebView2ProcessFailedEventHandler* s, ICoreWebView2* web, ICoreWebView2ProcessFailedEventArgs* args) {
    (void)s;
    if (web && args) {
        COREWEBVIEW2_PROCESS_FAILED_KIND k = 0;
        if (SUCCEEDED(args->lpVtbl->get_ProcessFailedKind(args, &k)) &&
            k == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED) {
            web->lpVtbl->Reload(web);
        }
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ExecDoneH_invoke(ICoreWebView2ExecuteScriptCompletedHandler* s, HRESULT hr, LPCWSTR res) {
    (void)s; (void)hr; (void)res; return S_OK;
}

static HRESULT STDMETHODCALLTYPE TabResH_invoke(ICoreWebView2WebResourceRequestedEventHandler* s, ICoreWebView2* web, ICoreWebView2WebResourceRequestedEventArgs* args) {
    (void)web;
    if (!args || !g_env) return S_OK;
    uint32_t tab_id = ((TabResH*)s)->tab_id;
    ICoreWebView2WebResourceRequest* req = NULL;
    if (FAILED(args->lpVtbl->get_Request(args, &req)) || !req) return S_OK;
    LPWSTR wuri = NULL;
    req->lpVtbl->get_Uri(req, &wuri);
    char* uri = take_wstr_utf8(wuri);

    if (strncmp(uri, "https://start.pluto.invalid/", 28) == 0 && g_cb.asset) {
        uint64_t cap = 4 * 1024 * 1024;
        uint8_t* buf = (uint8_t*)malloc((size_t)cap);
        char mime[128] = {0};
        uint64_t n = buf ? g_cb.asset(g_cb.ctx, "__start__", buf, cap, mime, sizeof(mime)) : 0;
        ICoreWebView2WebResourceResponse* resp = make_mem_response(200, L"OK", L"Content-Type: text/html; charset=utf-8", buf, (size_t)n);
        if (resp) {
            args->lpVtbl->put_Response(args, resp);
            resp->lpVtbl->Release(resp);
        }
        free(buf);
        free(uri);
        req->lpVtbl->Release(req);
        return S_OK;
    }

    char* ref = _strdup("");
    ICoreWebView2HttpRequestHeaders* hdrs = NULL;
    if (SUCCEEDED(req->lpVtbl->get_Headers(req, &hdrs)) && hdrs) {
        LPWSTR wref = NULL;
        if (SUCCEEDED(hdrs->lpVtbl->GetHeader(hdrs, L"Referer", &wref)) && wref) {
            free(ref);
            ref = take_wstr_utf8(wref);
        }
        hdrs->lpVtbl->Release(hdrs);
    }
    req->lpVtbl->Release(req);

    COREWEBVIEW2_WEB_RESOURCE_CONTEXT rctx = COREWEBVIEW2_WEB_RESOURCE_CONTEXT_OTHER;
    args->lpVtbl->get_ResourceContext(args, &rctx);
    if (g_cb.guard && g_cb.guard(g_cb.ctx, tab_id, uri, ref, ctx_to_kind(rctx)) != 0) {
        ICoreWebView2WebResourceResponse* resp = make_mem_response(403, L"Blocked by Magic Guard", L"", NULL, 0);
        if (resp) {
            args->lpVtbl->put_Response(args, resp);
            resp->lpVtbl->Release(resp);
        }
    }
    free(uri);
    free(ref);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE TabFrameH_invoke(ICoreWebView2NavigationStartingEventHandler* s, ICoreWebView2* web, ICoreWebView2NavigationStartingEventArgs* args) {
    (void)web;
    if (!args || !g_cb.guard) return S_OK;
    uint32_t tab_id = ((TabFrameH*)s)->tab_id;
    LPWSTR wuri = NULL;
    args->lpVtbl->get_Uri(args, &wuri);
    char* uri = take_wstr_utf8(wuri);
    char* ref = _strdup("");
    ICoreWebView2HttpRequestHeaders* hdrs = NULL;
    if (SUCCEEDED(args->lpVtbl->get_RequestHeaders(args, &hdrs)) && hdrs) {
        LPWSTR wref = NULL;
        if (SUCCEEDED(hdrs->lpVtbl->GetHeader(hdrs, L"Referer", &wref)) && wref) {
            free(ref);
            ref = take_wstr_utf8(wref);
        }
        hdrs->lpVtbl->Release(hdrs);
    }
    if (g_cb.guard(g_cb.ctx, tab_id, uri, ref, "subdocument") != 0) {
        args->lpVtbl->put_Cancel(args, TRUE);
    }
    free(uri);
    free(ref);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE TabNavH_invoke(ICoreWebView2NavigationStartingEventHandler* s, ICoreWebView2* web, ICoreWebView2NavigationStartingEventArgs* args) {
    (void)web;
    if (!args || !g_cb.web) return S_OK;
    LPWSTR wuri = NULL;
    args->lpVtbl->get_Uri(args, &wuri);
    char* uri = take_wstr_utf8(wuri);
    if (g_cb.web(g_cb.ctx, ((TabNavH*)s)->tab_id, WV_EVT_NAV_STARTING, 0, 0, uri) == 1) {
        args->lpVtbl->put_Cancel(args, TRUE);
    }
    free(uri);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE TabSrcH_invoke(ICoreWebView2SourceChangedEventHandler* s, ICoreWebView2* web, ICoreWebView2SourceChangedEventArgs* args) {
    (void)args;
    if (!web || !g_cb.web) return S_OK;
    LPWSTR wuri = NULL;
    web->lpVtbl->get_Source(web, &wuri);
    char* uri = take_wstr_utf8(wuri);
    g_cb.web(g_cb.ctx, ((TabSrcH*)s)->tab_id, WV_EVT_SOURCE_CHANGED, 0, 0, uri);
    free(uri);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE TabHistH_invoke(ICoreWebView2HistoryChangedEventHandler* s, ICoreWebView2* web, IUnknown* args) {
    (void)args;
    if (!web || !g_cb.web) return S_OK;
    BOOL back = FALSE, fwd = FALSE;
    web->lpVtbl->get_CanGoBack(web, &back);
    web->lpVtbl->get_CanGoForward(web, &fwd);
    g_cb.web(g_cb.ctx, ((TabHistH*)s)->tab_id, WV_EVT_HISTORY_CHANGED, back ? 1 : 0, fwd ? 1 : 0, "");
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE TabTitleH_invoke(ICoreWebView2DocumentTitleChangedEventHandler* s, ICoreWebView2* web, IUnknown* args) {
    (void)args;
    if (!web || !g_cb.web) return S_OK;
    LPWSTR wt = NULL;
    web->lpVtbl->get_DocumentTitle(web, &wt);
    char* t = take_wstr_utf8(wt);
    g_cb.web(g_cb.ctx, ((TabTitleH*)s)->tab_id, WV_EVT_TITLE_CHANGED, 0, 0, t);
    free(t);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE TabDoneH_invoke(ICoreWebView2NavigationCompletedEventHandler* s, ICoreWebView2* web, ICoreWebView2NavigationCompletedEventArgs* args) {
    (void)web;
    if (!args || !g_cb.web) return S_OK;
    BOOL ok = FALSE;
    args->lpVtbl->get_IsSuccess(args, &ok);
    g_cb.web(g_cb.ctx, ((TabDoneH*)s)->tab_id, WV_EVT_NAV_COMPLETED, ok ? 1 : 0, 0, "");
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE TabLoadH_invoke(ICoreWebView2ContentLoadingEventHandler* s, ICoreWebView2* web, ICoreWebView2ContentLoadingEventArgs* args) {
    (void)web; (void)args;
    if (g_cb.web) g_cb.web(g_cb.ctx, ((TabLoadH*)s)->tab_id, WV_EVT_CONTENT_LOADING, 0, 0, "");
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE TabFavDoneH_invoke(ICoreWebView2GetFaviconCompletedHandler* s, HRESULT hr, IStream* stream) {
    if (SUCCEEDED(hr) && stream && g_cb.web) {
        char* uri = base64_png_uri(stream);
        g_cb.web(g_cb.ctx, ((TabFavDoneH*)s)->tab_id, WV_EVT_FAVICON_CHANGED, 0, 0, uri);
        free(uri);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE TabFavH_invoke(ICoreWebView2FaviconChangedEventHandler* s, ICoreWebView2* web, IUnknown* args) {
    (void)args;
    if (!web) return S_OK;
    ICoreWebView2_15* w15 = NULL;
    if (SUCCEEDED(web->lpVtbl->QueryInterface(web, &IID_ICoreWebView2_15, (void**)&w15)) && w15) {
        TabFavDoneH* dh = TabFavDoneH_new();
        dh->tab_id = ((TabFavH*)s)->tab_id;
        w15->lpVtbl->GetFavicon(w15, COREWEBVIEW2_FAVICON_IMAGE_FORMAT_PNG, (ICoreWebView2GetFaviconCompletedHandler*)dh);
        dh->lpVtbl->Release((ICoreWebView2GetFaviconCompletedHandler*)dh);
        w15->lpVtbl->Release(w15);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE TabNewWinH_invoke(ICoreWebView2NewWindowRequestedEventHandler* s, ICoreWebView2* web, ICoreWebView2NewWindowRequestedEventArgs* args) {
    (void)web;
    if (!args) return S_OK;
    args->lpVtbl->put_Handled(args, TRUE);
    BOOL user = FALSE;
    args->lpVtbl->get_IsUserInitiated(args, &user);
    if (!user || !g_cb.web) return S_OK;
    ICoreWebView2Deferral* def = NULL;
    int64_t opener_id = 0;
    if (SUCCEEDED(args->lpVtbl->GetDeferral(args, &def)) && def) {
        opener_id = opener_store(args, def);
        def->lpVtbl->Release(def);
    }
    LPWSTR wuri = NULL;
    args->lpVtbl->get_Uri(args, &wuri);
    char* uri = take_wstr_utf8(wuri);
    int64_t bg = (GetKeyState(VK_CONTROL) < 0 && !(GetKeyState(VK_SHIFT) < 0)) ? 1 : 0;
    g_cb.web(g_cb.ctx, ((TabNewWinH*)s)->tab_id, WV_EVT_NEW_WINDOW, bg, opener_id, uri);
    free(uri);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE TabCloseH_invoke(ICoreWebView2WindowCloseRequestedEventHandler* s, ICoreWebView2* web, IUnknown* args) {
    (void)web; (void)args;
    if (g_cb.web) g_cb.web(g_cb.ctx, ((TabCloseH*)s)->tab_id, WV_EVT_CLOSE_REQUESTED, 0, 0, "");
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE TabFsH_invoke(ICoreWebView2ContainsFullScreenElementChangedEventHandler* s, ICoreWebView2* web, IUnknown* args) {
    (void)args;
    if (!web || !g_cb.web) return S_OK;
    BOOL on = FALSE;
    web->lpVtbl->get_ContainsFullScreenElement(web, &on);
    g_cb.web(g_cb.ctx, ((TabFsH*)s)->tab_id, WV_EVT_FULLSCREEN, on ? 1 : 0, 0, "");
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE TabFailH_invoke(ICoreWebView2ProcessFailedEventHandler* s, ICoreWebView2* web, ICoreWebView2ProcessFailedEventArgs* args) {
    (void)web;
    if (!args || !g_cb.web) return S_OK;
    COREWEBVIEW2_PROCESS_FAILED_KIND k = 0;
    if (SUCCEEDED(args->lpVtbl->get_ProcessFailedKind(args, &k)) &&
        k == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED) {
        g_cb.web(g_cb.ctx, ((TabFailH*)s)->tab_id, WV_EVT_PROCESS_FAILED, 0, 0, "");
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE TabMsgH_invoke(ICoreWebView2WebMessageReceivedEventHandler* s, ICoreWebView2* web, ICoreWebView2WebMessageReceivedEventArgs* args) {
    (void)web;
    if (!args || !g_cb.web) return S_OK;
    LPWSTR wsrc = NULL, wmsg = NULL;
    args->lpVtbl->get_Source(args, &wsrc);
    args->lpVtbl->get_WebMessageAsJson(args, &wmsg);
    char* src = take_wstr_utf8(wsrc);
    char* msg = take_wstr_utf8(wmsg);
    size_t n = strlen(src) + strlen(msg) + 2;
    char* joined = (char*)malloc(n);
    if (joined) {
        snprintf(joined, n, "%s\n%s", src, msg);
        g_cb.web(g_cb.ctx, ((TabMsgH*)s)->tab_id, WV_EVT_PAGE_MSG, 0, 0, joined);
        free(joined);
    }
    free(src);
    free(msg);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE TabAudioH_invoke(ICoreWebView2IsDocumentPlayingAudioChangedEventHandler* s, ICoreWebView2* web, IUnknown* args) {
    (void)args;
    if (!web || !g_cb.web) return S_OK;
    ICoreWebView2_8* w8 = NULL;
    BOOL playing = FALSE;
    if (SUCCEEDED(web->lpVtbl->QueryInterface(web, &IID_ICoreWebView2_8, (void**)&w8)) && w8) {
        w8->lpVtbl->get_IsDocumentPlayingAudio(w8, &playing);
        w8->lpVtbl->Release(w8);
    }
    g_cb.web(g_cb.ctx, ((TabAudioH*)s)->tab_id, WV_EVT_AUDIO_CHANGED, playing ? 1 : 0, 0, "");
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE TabDlDlgH_invoke(ICoreWebView2IsDefaultDownloadDialogOpenChangedEventHandler* s, ICoreWebView2* web, IUnknown* args) {
    (void)s; (void)args;
    if (!web) return S_OK;
    ICoreWebView2_9* w9 = NULL;
    if (SUCCEEDED(web->lpVtbl->QueryInterface(web, &IID_ICoreWebView2_9, (void**)&w9)) && w9) {
        BOOL open = FALSE;
        w9->lpVtbl->get_IsDefaultDownloadDialogOpen(w9, &open);
        if (!open) {
            g_reviewing_dl = false;
        } else if (!g_reviewing_dl) {
            w9->lpVtbl->CloseDefaultDownloadDialog(w9);
        }
        w9->lpVtbl->Release(w9);
    }
    return S_OK;
}

static void emit_dl_changed(uint32_t dl_id, ICoreWebView2DownloadOperation* op) {
    if (!op || !g_cb.web) return;
    COREWEBVIEW2_DOWNLOAD_STATE st = COREWEBVIEW2_DOWNLOAD_STATE_INTERRUPTED;
    COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON reason = COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_NONE;
    INT64 recv = 0, total = 0;
    LPWSTR wpath = NULL;
    op->lpVtbl->get_State(op, &st);
    op->lpVtbl->get_InterruptReason(op, &reason);
    op->lpVtbl->get_BytesReceived(op, &recv);
    op->lpVtbl->get_TotalBytesToReceive(op, &total);
    op->lpVtbl->get_ResultFilePath(op, &wpath);
    char* path = take_wstr_utf8(wpath);
    if (total < 0) total = 0;

    int64_t s_code = (st == COREWEBVIEW2_DOWNLOAD_STATE_IN_PROGRESS) ? 0
                   : (st == COREWEBVIEW2_DOWNLOAD_STATE_COMPLETED) ? 1 : 2;
    size_t cap = strlen(path) + 128;
    char* info = (char*)malloc(cap);
    if (info) {
        snprintf(info, cap, "%lld\n%lld\n%d\n%s", (long long)recv, (long long)total, (int)reason, path);
        DlSlot* sl = dl_find(dl_id);
        g_cb.web(g_cb.ctx, sl ? sl->tab_id : 0, WV_EVT_DL_CHANGED, (int64_t)dl_id, s_code, info);
        free(info);
    }
    free(path);
}

static HRESULT STDMETHODCALLTYPE DlBytesH_invoke(ICoreWebView2BytesReceivedChangedEventHandler* s, ICoreWebView2DownloadOperation* op, IUnknown* args) {
    (void)args;
    emit_dl_changed(((DlBytesH*)s)->dl_id, op);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE DlStateH_invoke(ICoreWebView2StateChangedEventHandler* s, ICoreWebView2DownloadOperation* op, IUnknown* args) {
    (void)args;
    emit_dl_changed(((DlStateH*)s)->dl_id, op);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE TabDlStartH_invoke(ICoreWebView2DownloadStartingEventHandler* s, ICoreWebView2* web, ICoreWebView2DownloadStartingEventArgs* args) {
    (void)web;
    if (!args || !g_cb.web) return S_OK;
    ICoreWebView2DownloadOperation* op = NULL;
    if (FAILED(args->lpVtbl->get_DownloadOperation(args, &op)) || !op) return S_OK;
    uint32_t tab_id = ((TabDlStartH*)s)->tab_id;
    uint32_t dl_id = dl_register(tab_id, op);

    EventRegistrationToken tok = { 0 };
    DlBytesH* bh = DlBytesH_new(); bh->dl_id = dl_id;
    op->lpVtbl->add_BytesReceivedChanged(op, (ICoreWebView2BytesReceivedChangedEventHandler*)bh, &tok);
    bh->lpVtbl->Release((ICoreWebView2BytesReceivedChangedEventHandler*)bh);

    DlStateH* sh = DlStateH_new(); sh->dl_id = dl_id;
    op->lpVtbl->add_StateChanged(op, (ICoreWebView2StateChangedEventHandler*)sh, &tok);
    sh->lpVtbl->Release((ICoreWebView2StateChangedEventHandler*)sh);

    LPWSTR wuri = NULL, wpath = NULL;
    op->lpVtbl->get_Uri(op, &wuri);
    op->lpVtbl->get_ResultFilePath(op, &wpath);
    char* uri = take_wstr_utf8(wuri);
    char* path = take_wstr_utf8(wpath);
    size_t n = strlen(uri) + strlen(path) + 2;
    char* joined = (char*)malloc(n);
    if (joined) {
        snprintf(joined, n, "%s\n%s", uri, path);
        g_cb.web(g_cb.ctx, tab_id, WV_EVT_DL_STARTED, (int64_t)dl_id, 0, joined);
        free(joined);
    }
    free(uri);
    free(path);
    op->lpVtbl->Release(op);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE SuspDoneH_invoke(ICoreWebView2TrySuspendCompletedHandler* s, HRESULT hr, BOOL ok) {
    (void)s; (void)hr; (void)ok; return S_OK;
}

static HRESULT STDMETHODCALLTYPE PermDoneH_invoke(ICoreWebView2GetNonDefaultPermissionSettingsCompletedHandler* s, HRESULT hr, ICoreWebView2PermissionSettingCollectionView* view) {
    PermDoneH* ph = (PermDoneH*)s;
    bool allow_rest = true;
    if (SUCCEEDED(hr) && view) {
        UINT32 count = 0;
        view->lpVtbl->get_Count(view, &count);
        for (UINT32 i = 0; i < count; i++) {
            ICoreWebView2PermissionSetting* ps = NULL;
            if (SUCCEEDED(view->lpVtbl->GetValueAtIndex(view, i, &ps)) && ps) {
                COREWEBVIEW2_PERMISSION_KIND kind = 0;
                COREWEBVIEW2_PERMISSION_STATE st = 0;
                ps->lpVtbl->get_PermissionKind(ps, &kind);
                ps->lpVtbl->get_PermissionState(ps, &st);
                if (st == COREWEBVIEW2_PERMISSION_STATE_ALLOW &&
                    (kind == COREWEBVIEW2_PERMISSION_KIND_MICROPHONE || kind == COREWEBVIEW2_PERMISSION_KIND_CAMERA)) {
                    LPWSTR worig = NULL;
                    ps->lpVtbl->get_PermissionOrigin(ps, &worig);
                    char* orig = take_wstr_utf8(worig);
                    if (ph->url && orig[0] && strncmp(ph->url, orig, strlen(orig)) == 0) {
                        allow_rest = false;
                    }
                    free(orig);
                }
                ps->lpVtbl->Release(ps);
            }
        }
    }
    if (allow_rest) {
        if (ph->discard) {
            if (g_cb.web) g_cb.web(g_cb.ctx, ph->tab_id, WV_EVT_REST_RESULT, 1, 1, "");
        } else if (ph->web3) {
            SuspDoneH* sh = SuspDoneH_new();
            ph->web3->lpVtbl->TrySuspend(ph->web3, (ICoreWebView2TrySuspendCompletedHandler*)sh);
            sh->lpVtbl->Release((ICoreWebView2TrySuspendCompletedHandler*)sh);
        }
    }
    if (ph->web3) ph->web3->lpVtbl->Release(ph->web3);
    free(ph->url);
    return S_OK;
}

static void wire_tab_view(PlutoView* v) {
    ICoreWebView2* web = v->web;
    EventRegistrationToken tok = { 0 };
    ICoreWebView2Settings* st = NULL;
    if (SUCCEEDED(web->lpVtbl->get_Settings(web, &st)) && st) {
        st->lpVtbl->put_IsWebMessageEnabled(st, TRUE);
        st->lpVtbl->put_AreDevToolsEnabled(st, TRUE);
        st->lpVtbl->put_AreHostObjectsAllowed(st, FALSE);
        st->lpVtbl->Release(st);
    }

    /* WebResourceRequested */
    ICoreWebView2_22* w22 = NULL;
    if (SUCCEEDED(web->lpVtbl->QueryInterface(web, &IID_ICoreWebView2_22, (void**)&w22)) && w22) {
        w22->lpVtbl->AddWebResourceRequestedFilterWithRequestSourceKinds(
            w22, L"*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL, COREWEBVIEW2_WEB_RESOURCE_REQUEST_SOURCE_KINDS_ALL);
        w22->lpVtbl->Release(w22);
    } else {
        web->lpVtbl->AddWebResourceRequestedFilter(web, L"*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
    }
    TabResH* h_res = TabResH_new(); h_res->tab_id = v->tab_id;
    web->lpVtbl->add_WebResourceRequested(web, (ICoreWebView2WebResourceRequestedEventHandler*)h_res, &tok);
    h_res->lpVtbl->Release((ICoreWebView2WebResourceRequestedEventHandler*)h_res);

    TabFrameH* h_fr = TabFrameH_new(); h_fr->tab_id = v->tab_id;
    web->lpVtbl->add_FrameNavigationStarting(web, (ICoreWebView2NavigationStartingEventHandler*)h_fr, &tok);
    h_fr->lpVtbl->Release((ICoreWebView2NavigationStartingEventHandler*)h_fr);

    TabNavH* h_nav = TabNavH_new(); h_nav->tab_id = v->tab_id;
    web->lpVtbl->add_NavigationStarting(web, (ICoreWebView2NavigationStartingEventHandler*)h_nav, &tok);
    h_nav->lpVtbl->Release((ICoreWebView2NavigationStartingEventHandler*)h_nav);

    TabSrcH* h_src = TabSrcH_new(); h_src->tab_id = v->tab_id;
    web->lpVtbl->add_SourceChanged(web, (ICoreWebView2SourceChangedEventHandler*)h_src, &tok);
    h_src->lpVtbl->Release((ICoreWebView2SourceChangedEventHandler*)h_src);

    TabHistH* h_hist = TabHistH_new(); h_hist->tab_id = v->tab_id;
    web->lpVtbl->add_HistoryChanged(web, (ICoreWebView2HistoryChangedEventHandler*)h_hist, &tok);
    h_hist->lpVtbl->Release((ICoreWebView2HistoryChangedEventHandler*)h_hist);

    TabTitleH* h_ttl = TabTitleH_new(); h_ttl->tab_id = v->tab_id;
    web->lpVtbl->add_DocumentTitleChanged(web, (ICoreWebView2DocumentTitleChangedEventHandler*)h_ttl, &tok);
    h_ttl->lpVtbl->Release((ICoreWebView2DocumentTitleChangedEventHandler*)h_ttl);

    TabDoneH* h_done = TabDoneH_new(); h_done->tab_id = v->tab_id;
    web->lpVtbl->add_NavigationCompleted(web, (ICoreWebView2NavigationCompletedEventHandler*)h_done, &tok);
    h_done->lpVtbl->Release((ICoreWebView2NavigationCompletedEventHandler*)h_done);

    TabLoadH* h_ld = TabLoadH_new(); h_ld->tab_id = v->tab_id;
    web->lpVtbl->add_ContentLoading(web, (ICoreWebView2ContentLoadingEventHandler*)h_ld, &tok);
    h_ld->lpVtbl->Release((ICoreWebView2ContentLoadingEventHandler*)h_ld);

    ICoreWebView2_15* w15 = NULL;
    if (SUCCEEDED(web->lpVtbl->QueryInterface(web, &IID_ICoreWebView2_15, (void**)&w15)) && w15) {
        TabFavH* h_fav = TabFavH_new(); h_fav->tab_id = v->tab_id;
        w15->lpVtbl->add_FaviconChanged(w15, (ICoreWebView2FaviconChangedEventHandler*)h_fav, &tok);
        h_fav->lpVtbl->Release((ICoreWebView2FaviconChangedEventHandler*)h_fav);
        w15->lpVtbl->Release(w15);
    }

    TabNewWinH* h_nw = TabNewWinH_new(); h_nw->tab_id = v->tab_id;
    web->lpVtbl->add_NewWindowRequested(web, (ICoreWebView2NewWindowRequestedEventHandler*)h_nw, &tok);
    h_nw->lpVtbl->Release((ICoreWebView2NewWindowRequestedEventHandler*)h_nw);

    TabCloseH* h_cl = TabCloseH_new(); h_cl->tab_id = v->tab_id;
    web->lpVtbl->add_WindowCloseRequested(web, (ICoreWebView2WindowCloseRequestedEventHandler*)h_cl, &tok);
    h_cl->lpVtbl->Release((ICoreWebView2WindowCloseRequestedEventHandler*)h_cl);

    TabFsH* h_fs = TabFsH_new(); h_fs->tab_id = v->tab_id;
    web->lpVtbl->add_ContainsFullScreenElementChanged(web, (ICoreWebView2ContainsFullScreenElementChangedEventHandler*)h_fs, &tok);
    h_fs->lpVtbl->Release((ICoreWebView2ContainsFullScreenElementChangedEventHandler*)h_fs);

    TabFailH* h_fl = TabFailH_new(); h_fl->tab_id = v->tab_id;
    web->lpVtbl->add_ProcessFailed(web, (ICoreWebView2ProcessFailedEventHandler*)h_fl, &tok);
    h_fl->lpVtbl->Release((ICoreWebView2ProcessFailedEventHandler*)h_fl);

    TabMsgH* h_msg = TabMsgH_new(); h_msg->tab_id = v->tab_id;
    web->lpVtbl->add_WebMessageReceived(web, (ICoreWebView2WebMessageReceivedEventHandler*)h_msg, &tok);
    h_msg->lpVtbl->Release((ICoreWebView2WebMessageReceivedEventHandler*)h_msg);

    ICoreWebView2_8* w8 = NULL;
    if (SUCCEEDED(web->lpVtbl->QueryInterface(web, &IID_ICoreWebView2_8, (void**)&w8)) && w8) {
        TabAudioH* h_au = TabAudioH_new(); h_au->tab_id = v->tab_id;
        w8->lpVtbl->add_IsDocumentPlayingAudioChanged(w8, (ICoreWebView2IsDocumentPlayingAudioChangedEventHandler*)h_au, &tok);
        h_au->lpVtbl->Release((ICoreWebView2IsDocumentPlayingAudioChangedEventHandler*)h_au);
        w8->lpVtbl->Release(w8);
    }

    ICoreWebView2_9* w9 = NULL;
    if (SUCCEEDED(web->lpVtbl->QueryInterface(web, &IID_ICoreWebView2_9, (void**)&w9)) && w9) {
        TabDlDlgH* h_dd = TabDlDlgH_new(); h_dd->tab_id = v->tab_id;
        w9->lpVtbl->add_IsDefaultDownloadDialogOpenChanged(w9, (ICoreWebView2IsDefaultDownloadDialogOpenChangedEventHandler*)h_dd, &tok);
        h_dd->lpVtbl->Release((ICoreWebView2IsDefaultDownloadDialogOpenChangedEventHandler*)h_dd);
        w9->lpVtbl->Release(w9);
    }

    ICoreWebView2_4* w4 = NULL;
    if (SUCCEEDED(web->lpVtbl->QueryInterface(web, &IID_ICoreWebView2_4, (void**)&w4)) && w4) {
        TabDlStartH* h_ds = TabDlStartH_new(); h_ds->tab_id = v->tab_id;
        w4->lpVtbl->add_DownloadStarting(w4, (ICoreWebView2DownloadStartingEventHandler*)h_ds, &tok);
        h_ds->lpVtbl->Release((ICoreWebView2DownloadStartingEventHandler*)h_ds);
        w4->lpVtbl->Release(w4);
    }

    AccelH* h_acc = AccelH_new(); h_acc->tab_id = v->tab_id;
    v->ctl->lpVtbl->add_AcceleratorKeyPressed(v->ctl, (ICoreWebView2AcceleratorKeyPressedEventHandler*)h_acc, &tok);
    h_acc->lpVtbl->Release((ICoreWebView2AcceleratorKeyPressedEventHandler*)h_acc);
}

static HRESULT STDMETHODCALLTYPE ScriptDoneH_invoke(ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler* s, HRESULT hr, LPCWSTR id) {
    (void)hr; (void)id;
    ScriptDoneH* sh = (ScriptDoneH*)s;
    PlutoView* v = sh->view;
    int64_t opener_id = sh->opener_id;
    ICoreWebView2NewWindowRequestedEventArgs* o_args = NULL;
    ICoreWebView2Deferral* o_def = NULL;
    bool had_opener = opener_take(opener_id, &o_args, &o_def);
    if (had_opener && o_args && v && v->web) {
        o_args->lpVtbl->put_NewWindow(o_args, v->web);
    }
    if (g_cb.web && v) {
        g_cb.web(g_cb.ctx, v->tab_id, WV_EVT_TAB_READY, (int64_t)(uintptr_t)v, had_opener ? 1 : 0, "");
    }
    if (had_opener) {
        if (o_def) { o_def->lpVtbl->Complete(o_def); o_def->lpVtbl->Release(o_def); }
        if (o_args) o_args->lpVtbl->Release(o_args);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE CompDoneH_invoke(ICoreWebView2CreateCoreWebView2CompositionControllerCompletedHandler* s, HRESULT hr, ICoreWebView2CompositionController* comp) {
    CompDoneH* ch = (CompDoneH*)s;
    if (FAILED(hr) || !comp) {
        if (!ch->is_ui && ch->visual) pluto_glass_remove_page_visual(ch->visual);
        ICoreWebView2NewWindowRequestedEventArgs* o_args = NULL;
        ICoreWebView2Deferral* o_def = NULL;
        if (opener_take(ch->opener_id, &o_args, &o_def)) {
            if (o_def) { o_def->lpVtbl->Complete(o_def); o_def->lpVtbl->Release(o_def); }
            if (o_args) o_args->lpVtbl->Release(o_args);
        }
        free(ch->watch_js);
        return S_OK;
    }

    PlutoView* v = (PlutoView*)calloc(1, sizeof(PlutoView));
    v->comp = comp;
    v->comp->lpVtbl->AddRef(v->comp);
    v->comp->lpVtbl->QueryInterface(v->comp, &IID_ICoreWebView2Controller, (void**)&v->ctl);
    v->ctl->lpVtbl->get_CoreWebView2(v->ctl, &v->web);
    v->visual = ch->visual;
    v->tab_id = ch->tab_id;
    v->is_ui = ch->is_ui;

    v->comp->lpVtbl->put_RootVisualTarget(v->comp, v->visual);

    EventRegistrationToken tok = { 0 };
    CursorH* curh = CursorH_new(); curh->view = v;
    v->comp->lpVtbl->add_CursorChanged(v->comp, (ICoreWebView2CursorChangedEventHandler*)curh, &tok);
    curh->lpVtbl->Release((ICoreWebView2CursorChangedEventHandler*)curh);

    int cw = 1280, ch_px = 820;
    pluto_window_client_size(&cw, &ch_px);
    pluto_wv_view_layout(v, cw, ch_px, g_scale);

    if (v->is_ui) {
        ICoreWebView2Controller2* c2 = NULL;
        if (SUCCEEDED(v->ctl->lpVtbl->QueryInterface(v->ctl, &IID_ICoreWebView2Controller2, (void**)&c2)) && c2) {
            COREWEBVIEW2_COLOR trans = { 0, 0, 0, 0 };
            c2->lpVtbl->put_DefaultBackgroundColor(c2, trans);
            c2->lpVtbl->Release(c2);
        }
        ICoreWebView2Settings* st = NULL;
        if (SUCCEEDED(v->web->lpVtbl->get_Settings(v->web, &st)) && st) {
            st->lpVtbl->put_AreDevToolsEnabled(st, FALSE);
            st->lpVtbl->put_IsStatusBarEnabled(st, FALSE);
            st->lpVtbl->put_IsZoomControlEnabled(st, FALSE);
            st->lpVtbl->put_AreHostObjectsAllowed(st, FALSE);
            ICoreWebView2Settings3* s3 = NULL;
            if (SUCCEEDED(st->lpVtbl->QueryInterface(st, &IID_ICoreWebView2Settings3, (void**)&s3)) && s3) {
                s3->lpVtbl->put_AreBrowserAcceleratorKeysEnabled(s3, FALSE);
                s3->lpVtbl->Release(s3);
            }
            st->lpVtbl->Release(st);
        }
        v->web->lpVtbl->AddWebResourceRequestedFilter(v->web, L"*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);

        UiResH* r1 = UiResH_new();
        v->web->lpVtbl->add_WebResourceRequested(v->web, (ICoreWebView2WebResourceRequestedEventHandler*)r1, &tok);
        r1->lpVtbl->Release((ICoreWebView2WebResourceRequestedEventHandler*)r1);

        UiNavH* r2 = UiNavH_new();
        v->web->lpVtbl->add_NavigationStarting(v->web, (ICoreWebView2NavigationStartingEventHandler*)r2, &tok);
        r2->lpVtbl->Release((ICoreWebView2NavigationStartingEventHandler*)r2);

        UiNewWinH* r3 = UiNewWinH_new();
        v->web->lpVtbl->add_NewWindowRequested(v->web, (ICoreWebView2NewWindowRequestedEventHandler*)r3, &tok);
        r3->lpVtbl->Release((ICoreWebView2NewWindowRequestedEventHandler*)r3);

        UiMsgH* r4 = UiMsgH_new();
        v->web->lpVtbl->add_WebMessageReceived(v->web, (ICoreWebView2WebMessageReceivedEventHandler*)r4, &tok);
        r4->lpVtbl->Release((ICoreWebView2WebMessageReceivedEventHandler*)r4);

        UiFailH* r5 = UiFailH_new();
        v->web->lpVtbl->add_ProcessFailed(v->web, (ICoreWebView2ProcessFailedEventHandler*)r5, &tok);
        r5->lpVtbl->Release((ICoreWebView2ProcessFailedEventHandler*)r5);

        AccelH* r6 = AccelH_new(); r6->tab_id = 0;
        v->ctl->lpVtbl->add_AcceleratorKeyPressed(v->ctl, (ICoreWebView2AcceleratorKeyPressedEventHandler*)r6, &tok);
        r6->lpVtbl->Release((ICoreWebView2AcceleratorKeyPressedEventHandler*)r6);

        g_ui_view = v;
        v->web->lpVtbl->Navigate(v->web, L"https://ui.pluto.invalid/");
        if (g_cb.web) g_cb.web(g_cb.ctx, 0, WV_EVT_UI_READY, (int64_t)(uintptr_t)v, 0, "");
        free(ch->watch_js);
        return S_OK;
    }

    wire_tab_view(v);
    if (ch->watch_js && ch->watch_js[0]) {
        ScriptDoneH* sh = ScriptDoneH_new();
        sh->view = v;
        sh->opener_id = ch->opener_id;
        v->web->lpVtbl->AddScriptToExecuteOnDocumentCreated(
            v->web, ch->watch_js, (ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler*)sh);
        sh->lpVtbl->Release((ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler*)sh);
    } else {
        ICoreWebView2NewWindowRequestedEventArgs* o_args = NULL;
        ICoreWebView2Deferral* o_def = NULL;
        bool had_opener = opener_take(ch->opener_id, &o_args, &o_def);
        if (had_opener && o_args) o_args->lpVtbl->put_NewWindow(o_args, v->web);
        if (g_cb.web) g_cb.web(g_cb.ctx, v->tab_id, WV_EVT_TAB_READY, (int64_t)(uintptr_t)v, had_opener ? 1 : 0, "");
        if (had_opener) {
            if (o_def) { o_def->lpVtbl->Complete(o_def); o_def->lpVtbl->Release(o_def); }
            if (o_args) o_args->lpVtbl->Release(o_args);
        }
    }
    free(ch->watch_js);
    return S_OK;
}

/* ── Public FFI functions for Blood ──────────────────────────────────── */

bool pluto_wv_start_env(const char* user_data_dir) {
    wchar_t* wdir = pluto_utf8_to_wide(user_data_dir);
    PlutoEnvOpts* opts = (PlutoEnvOpts*)calloc(1, sizeof(PlutoEnvOpts));
    opts->vtbl1 = &g_eo1_vtbl;
    opts->vtbl6 = &g_eo6_vtbl;
    opts->refs = 1;
    EnvDoneH* h = EnvDoneH_new();
    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        NULL, wdir, (ICoreWebView2EnvironmentOptions*)opts,
        (ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*)h);
    h->lpVtbl->Release((ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*)h);
    opts->vtbl1->Release((ICoreWebView2EnvironmentOptions*)opts);
    free(wdir);
    return SUCCEEDED(hr);
}

static bool create_comp_view(uint32_t tab_id, bool is_ui, const char* profile_name, IUnknown* visual, const char* watch_js, int64_t opener_id) {
    if (!g_env || !visual) return false;
    ICoreWebView2Environment10* e10 = NULL;
    if (FAILED(g_env->lpVtbl->QueryInterface(g_env, &IID_ICoreWebView2Environment10, (void**)&e10)) || !e10) {
        return false;
    }
    ICoreWebView2ControllerOptions* copts = NULL;
    HRESULT hr = e10->lpVtbl->CreateCoreWebView2ControllerOptions(e10, &copts);
    if (FAILED(hr) || !copts) {
        e10->lpVtbl->Release(e10);
        return false;
    }
    if (profile_name && profile_name[0]) {
        wchar_t* wp = pluto_utf8_to_wide(profile_name);
        copts->lpVtbl->put_ProfileName(copts, wp);
        free(wp);
    }
    CompDoneH* ch = CompDoneH_new();
    ch->tab_id = tab_id;
    ch->is_ui = is_ui;
    ch->visual = visual;
    ch->watch_js = (watch_js && watch_js[0]) ? pluto_utf8_to_wide(watch_js) : NULL;
    ch->opener_id = opener_id;
    hr = e10->lpVtbl->CreateCoreWebView2CompositionControllerWithOptions(
        e10, g_hwnd, copts, (ICoreWebView2CreateCoreWebView2CompositionControllerCompletedHandler*)ch);
    ch->lpVtbl->Release((ICoreWebView2CreateCoreWebView2CompositionControllerCompletedHandler*)ch);
    copts->lpVtbl->Release(copts);
    e10->lpVtbl->Release(e10);
    return SUCCEEDED(hr);
}

bool pluto_wv_create_ui(void) {
    return create_comp_view(0, true, "PlutoInterface", pluto_glass_ui_visual(), NULL, 0);
}

bool pluto_wv_create_tab(uint32_t tab_id, const char* watch_js, int64_t opener_id) {
    IUnknown* vis = pluto_glass_new_page_visual();
    if (!vis) return false;
    if (!create_comp_view(tab_id, false, NULL, vis, watch_js, opener_id)) {
        pluto_glass_remove_page_visual(vis);
        return false;
    }
    return true;
}

void pluto_wv_ui_post_json(const char* json) {
    pluto_window_to_ui_json(json);
}

void pluto_wv_navigate(void* view_ptr, const char* url) {
    PlutoView* v = (PlutoView*)view_ptr;
    if (!v || !v->web || !url) return;
    wchar_t* wu = pluto_utf8_to_wide(url);
    v->web->lpVtbl->Navigate(v->web, wu);
    free(wu);
}

void pluto_wv_go_back(void* view_ptr) {
    PlutoView* v = (PlutoView*)view_ptr;
    if (v && v->web) v->web->lpVtbl->GoBack(v->web);
}

void pluto_wv_go_forward(void* view_ptr) {
    PlutoView* v = (PlutoView*)view_ptr;
    if (v && v->web) v->web->lpVtbl->GoForward(v->web);
}

void pluto_wv_reload(void* view_ptr) {
    PlutoView* v = (PlutoView*)view_ptr;
    if (v && v->web) v->web->lpVtbl->Reload(v->web);
}

void pluto_wv_stop(void* view_ptr) {
    PlutoView* v = (PlutoView*)view_ptr;
    if (v && v->web) v->web->lpVtbl->Stop(v->web);
}

void pluto_wv_show_tab(void* view_ptr, bool on) {
    PlutoView* v = (PlutoView*)view_ptr;
    if (!v) return;
    pluto_glass_set_page_visible(v->visual, on);
    pluto_wv_view_show(v, on);
    if (on) {
        g_active_view = v;
        int cw = 1280, ch = 820;
        pluto_window_client_size(&cw, &ch);
        pluto_wv_view_layout(v, cw, ch, g_scale);
    } else if (g_active_view == v) {
        g_active_view = NULL;
    }
}

void pluto_wv_focus(void* view_ptr) {
    PlutoView* v = (PlutoView*)view_ptr;
    if (v) pluto_wv_view_focus(v);
}

void pluto_wv_focus_ui(void) {
    if (g_ui_view) pluto_wv_view_focus(g_ui_view);
}

void pluto_wv_close_tab(void* view_ptr) {
    PlutoView* v = (PlutoView*)view_ptr;
    if (!v) return;
    pluto_window_forget_view(v);
    if (g_active_view == v) g_active_view = NULL;
    if (v->visual) {
        pluto_glass_remove_page_visual(v->visual);
        v->visual = NULL;
    }
    if (v->ctl) {
        v->ctl->lpVtbl->Close(v->ctl);
        v->ctl->lpVtbl->Release(v->ctl);
    }
    if (v->comp) v->comp->lpVtbl->Release(v->comp);
    if (v->web) v->web->lpVtbl->Release(v->web);
    free(v);
}

void pluto_wv_execute_script(void* view_ptr, const char* script) {
    PlutoView* v = (PlutoView*)view_ptr;
    if (!v || !v->web || !script) return;
    wchar_t* ws = pluto_utf8_to_wide(script);
    ExecDoneH* h = ExecDoneH_new();
    v->web->lpVtbl->ExecuteScript(v->web, ws, (ICoreWebView2ExecuteScriptCompletedHandler*)h);
    h->lpVtbl->Release((ICoreWebView2ExecuteScriptCompletedHandler*)h);
    free(ws);
}

bool pluto_wv_is_playing_audio(void* view_ptr) {
    PlutoView* v = (PlutoView*)view_ptr;
    if (!v || !v->web) return false;
    ICoreWebView2_8* w8 = NULL;
    BOOL playing = FALSE;
    if (SUCCEEDED(v->web->lpVtbl->QueryInterface(v->web, &IID_ICoreWebView2_8, (void**)&w8)) && w8) {
        w8->lpVtbl->get_IsDocumentPlayingAudio(w8, &playing);
        w8->lpVtbl->Release(w8);
    }
    return playing ? true : false;
}

void pluto_wv_rest_tab(void* view_ptr, uint32_t tab_id, bool discard, const char* tab_url) {
    PlutoView* v = (PlutoView*)view_ptr;
    if (!v || !v->web) return;
    ICoreWebView2_3* w3 = NULL;
    if (FAILED(v->web->lpVtbl->QueryInterface(v->web, &IID_ICoreWebView2_3, (void**)&w3)) || !w3) return;
    if (!discard) {
        BOOL susp = FALSE;
        if (SUCCEEDED(w3->lpVtbl->get_IsSuspended(w3, &susp)) && susp) {
            w3->lpVtbl->Release(w3);
            return;
        }
    }
    ICoreWebView2_13* w13 = NULL;
    if (SUCCEEDED(v->web->lpVtbl->QueryInterface(v->web, &IID_ICoreWebView2_13, (void**)&w13)) && w13) {
        ICoreWebView2Profile* prof = NULL;
        if (SUCCEEDED(w13->lpVtbl->get_Profile(w13, &prof)) && prof) {
            ICoreWebView2Profile4* p4 = NULL;
            if (SUCCEEDED(prof->lpVtbl->QueryInterface(prof, &IID_ICoreWebView2Profile4, (void**)&p4)) && p4) {
                PermDoneH* ph = PermDoneH_new();
                ph->tab_id = tab_id;
                ph->discard = discard;
                ph->web3 = w3;
                w3->lpVtbl->AddRef(w3);
                ph->url = _strdup(tab_url ? tab_url : "");
                p4->lpVtbl->GetNonDefaultPermissionSettings(p4, (ICoreWebView2GetNonDefaultPermissionSettingsCompletedHandler*)ph);
                ph->lpVtbl->Release((ICoreWebView2GetNonDefaultPermissionSettingsCompletedHandler*)ph);
                p4->lpVtbl->Release(p4);
            }
            prof->lpVtbl->Release(prof);
        }
        w13->lpVtbl->Release(w13);
    }
    w3->lpVtbl->Release(w3);
}

void pluto_wv_dl_cancel(uint32_t dl_id) {
    DlSlot* sl = dl_find(dl_id);
    if (sl && sl->op) sl->op->lpVtbl->Cancel(sl->op);
}

void pluto_wv_dl_review(void* view_ptr) {
    PlutoView* v = (PlutoView*)view_ptr;
    if (!v || !v->web) return;
    ICoreWebView2_9* w9 = NULL;
    if (SUCCEEDED(v->web->lpVtbl->QueryInterface(v->web, &IID_ICoreWebView2_9, (void**)&w9)) && w9) {
        g_reviewing_dl = true;
        w9->lpVtbl->OpenDefaultDownloadDialog(w9);
        w9->lpVtbl->Release(w9);
    }
}

void pluto_wv_shutdown(void) {
    for (int i = 0; i < 128; i++) {
        if (g_dls[i].in_use) {
            if (g_dls[i].op) g_dls[i].op->lpVtbl->Release(g_dls[i].op);
            g_dls[i].in_use = false;
            g_dls[i].op = NULL;
        }
    }
    for (int i = 0; i < 16; i++) {
        if (g_openers[i].in_use) {
            if (g_openers[i].deferral) g_openers[i].deferral->lpVtbl->Release(g_openers[i].deferral);
            if (g_openers[i].args) g_openers[i].args->lpVtbl->Release(g_openers[i].args);
            g_openers[i].in_use = false;
        }
    }
    if (g_ui_view) {
        if (g_ui_view->ctl) {
            g_ui_view->ctl->lpVtbl->Close(g_ui_view->ctl);
            g_ui_view->ctl->lpVtbl->Release(g_ui_view->ctl);
        }
        if (g_ui_view->comp) g_ui_view->comp->lpVtbl->Release(g_ui_view->comp);
        if (g_ui_view->web) g_ui_view->web->lpVtbl->Release(g_ui_view->web);
        free(g_ui_view);
        g_ui_view = NULL;
    }
    if (g_env) {
        g_env->lpVtbl->Release(g_env);
        g_env = NULL;
    }
}
