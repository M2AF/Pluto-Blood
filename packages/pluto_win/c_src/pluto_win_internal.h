#ifndef PLUTO_WIN_INTERNAL_H
#define PLUTO_WIN_INTERNAL_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#ifndef CINTERFACE
#define CINTERFACE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <objbase.h>
#include <ole2.h>
#include <dwmapi.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <shlobj.h>
#include <shellapi.h>
#include <winhttp.h>
#include <dpapi.h>
#include <bcrypt.h>
#include <roapi.h>
#include <winstring.h>
#include <windows.ui.composition.h>
#include <windows.ui.composition.desktop.h>
#include <windows.ui.composition.effects.h>
#include <windows.security.credentials.ui.h>
#include <UserConsentVerifierInterop.h>
#include "WebView2.h"

#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

/* Custom window messages */
#define PLUTO_WM_WAKE       (WM_APP + 1)
#define PLUTO_WM_HTTP_PROG  (WM_APP + 2)
#define PLUTO_WM_HTTP_DONE  (WM_APP + 3)
#define PLUTO_WM_HELLO_DONE (WM_APP + 4)

/* Single-instance WM_COPYDATA magic ("PLUT") */
#define PLUTO_HANDOFF_MAGIC 0x504c5554u

/* WebView2 event kinds sent to Blood cb_web */
#define WV_EVT_ENV_READY        1
#define WV_EVT_UI_READY         2
#define WV_EVT_TAB_READY        3
#define WV_EVT_NAV_STARTING     4   /* returns 1 to cancel (phishing) */
#define WV_EVT_SOURCE_CHANGED   5
#define WV_EVT_HISTORY_CHANGED  6   /* a0=can_back, a1=can_forward */
#define WV_EVT_TITLE_CHANGED    7
#define WV_EVT_NAV_COMPLETED    8   /* a0=is_success */
#define WV_EVT_CONTENT_LOADING  9
#define WV_EVT_FAVICON_CHANGED  10  /* text=data:image/png;base64,... */
#define WV_EVT_NEW_WINDOW       11  /* a0=background(0/1), a1=opener_id, text=url */
#define WV_EVT_CLOSE_REQUESTED  12
#define WV_EVT_FULLSCREEN       13  /* a0=on(0/1) */
#define WV_EVT_PROCESS_FAILED   14
#define WV_EVT_PAGE_MSG         15  /* text="source\njson" */
#define WV_EVT_AUDIO_CHANGED    16  /* a0=playing(0/1) */
#define WV_EVT_DL_STARTED       17  /* a0=dl_id, text=url\npath */
#define WV_EVT_DL_CHANGED       18  /* a0=dl_id, a1=state(0=run,1=done,2=int), text=received\ntotal\nreason\npath */
#define WV_EVT_REST_RESULT      19  /* a0=discard(0/1), a1=allowed_to_rest(0/1) */
#define WV_EVT_SHORTCUT         20  /* a0=vk, a1=mods(1=ctrl,2=shift,4=alt) */
#define WV_EVT_ENV_FAILED       21

/* Fullscreen modes */
#define PLUTO_FS_OFF    0
#define PLUTO_FS_WINDOW 1
#define PLUTO_FS_PAGE   2

/* Callback function types registered by Blood */
typedef void (*pluto_cb_ui_msg_fn)(uint64_t ctx, const char* json);
typedef int64_t (*pluto_cb_web_fn)(uint64_t ctx, uint32_t tab_id, int32_t kind, int64_t a0, int64_t a1, const char* text);
typedef int32_t (*pluto_cb_guard_fn)(uint64_t ctx, uint32_t tab_id, const char* url, const char* referrer, const char* kind);
typedef uint64_t (*pluto_cb_asset_fn)(uint64_t ctx, const char* path, uint8_t* out_buf, uint64_t cap, char* mime_buf, uint64_t mime_cap);
typedef void (*pluto_cb_timer_fn)(uint64_t ctx, uint32_t timer_id);
typedef void (*pluto_cb_wake_fn)(uint64_t ctx, uint32_t kind);
typedef void (*pluto_cb_http_prog_fn)(uint64_t ctx, uint64_t req_id, uint64_t got);
typedef void (*pluto_cb_http_done_fn)(uint64_t ctx, uint64_t req_id, int32_t status, const uint8_t* data, uint64_t len, const char* err);
typedef void (*pluto_cb_hello_fn)(uint64_t ctx, int32_t ok);
typedef void (*pluto_cb_handoff_fn)(uint64_t ctx, const char* url);

typedef struct PlutoCallbacks {
    uint64_t ctx;
    pluto_cb_ui_msg_fn ui_msg;
    pluto_cb_web_fn web;
    pluto_cb_guard_fn guard;
    pluto_cb_asset_fn asset;
    pluto_cb_timer_fn timer;
    pluto_cb_wake_fn wake;
    pluto_cb_http_prog_fn http_prog;
    pluto_cb_http_done_fn http_done;
    pluto_cb_hello_fn hello;
    pluto_cb_handoff_fn handoff;
} PlutoCallbacks;

typedef struct PlutoRectF {
    float x, y, w, h;
} PlutoRectF;

typedef struct PlutoIsland {
    char id[64];
    float x, y, w, h, r, o;
} PlutoIsland;

typedef struct PlutoView {
    ICoreWebView2* web;
    ICoreWebView2Controller* ctl;
    ICoreWebView2CompositionController* comp;
    IUnknown* visual; /* __x_ABI_CWindows_CUI_CComposition_CIContainerVisual* */
    HCURSOR cursor;
    bool hovered;
    uint32_t tab_id; /* 0 = UI view */
    bool is_ui;
} PlutoView;

/* Global host state owned by win_window.c */
extern PlutoCallbacks g_cb;
extern HWND g_hwnd;
extern float g_scale;
extern int g_fullscreen;
extern PlutoView* g_ui_view;
extern PlutoView* g_active_view;
extern PlutoRectF* g_hits;
extern uint32_t g_hit_count;
extern bool g_has_max_btn;
extern PlutoRectF g_max_btn;

/* UTF helpers (win_util.c) */
wchar_t* pluto_utf8_to_wide(const char* s);
char* pluto_wide_to_utf8(const wchar_t* w);
uint64_t pluto_copy_str_out(const char* src, uint8_t* out, uint64_t cap);
void pluto_util_handle_http_msg(UINT msg, WPARAM wp, LPARAM lp);
void pluto_util_handle_hello_msg(WPARAM wp, LPARAM lp);

/* Glass compositor (win_glass.c) */
bool pluto_glass_init(HWND hwnd);
void pluto_glass_shutdown(void);
void pluto_glass_resize(int w, int h);
IUnknown* pluto_glass_ui_visual(void);
IUnknown* pluto_glass_new_page_visual(void);
void pluto_glass_remove_page_visual(IUnknown* visual);
void pluto_glass_set_page_visible(IUnknown* visual, bool visible);
void pluto_glass_update_islands(const PlutoIsland* islands, uint32_t count, float scale);

/* WebView2 (win_wv2.c) */
void pluto_wv_view_layout(PlutoView* v, int w, int h, float scale);
void pluto_wv_view_mouse(PlutoView* v, UINT msg, WPARAM wp, UINT32 data, POINT pt);
void pluto_wv_view_focus(PlutoView* v);
void pluto_wv_view_show(PlutoView* v, bool on);
void pluto_wv_shutdown(void);
void pluto_window_forget_view(PlutoView* v);
void pluto_window_on_resize(int w, int h);
void pluto_window_to_ui_json(const char* json);
void pluto_window_client_size(int* w, int* h);

#endif /* PLUTO_WIN_INTERNAL_H */
