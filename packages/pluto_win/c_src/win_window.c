#include "pluto_win_internal.h"
#include <stdio.h>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

PlutoCallbacks g_cb;
HWND g_hwnd = NULL;
float g_scale = 1.0f;
int g_fullscreen = PLUTO_FS_OFF;
PlutoView* g_ui_view = NULL;
PlutoView* g_active_view = NULL;
PlutoRectF* g_hits = NULL;
uint32_t g_hit_count = 0;
bool g_has_max_btn = false;
PlutoRectF g_max_btn;

static PlutoView* g_hover_view = NULL;
static bool g_near = false;
static bool g_tracking = false;
static bool g_at_edge = false;
static bool g_has_placement = false;
static WINDOWPLACEMENT g_saved_placement;
static LONG_PTR g_saved_style = 0;

static const float REVEAL_DIP = 12.0f;
static const float TOP_GRIP_DIP = 4.0f;
static const float SCROLLBAR_DIP = 16.0f;
static const float TITLE_STRIP_DIP = 58.0f;

static bool rect_contains(const PlutoRectF* r, float x, float y) {
    return x >= r->x && y >= r->y && x < r->x + r->w && y < r->y + r->h;
}

void pluto_window_client_size(int* w, int* h) {
    RECT r = { 0, 0, 1280, 820 };
    if (g_hwnd) GetClientRect(g_hwnd, &r);
    if (w) *w = r.right;
    if (h) *h = r.bottom;
}

void pluto_window_to_ui_json(const char* json) {
    if (!g_ui_view || !g_ui_view->web || !json) return;
    wchar_t* w = pluto_utf8_to_wide(json);
    if (w) {
        g_ui_view->web->lpVtbl->PostWebMessageAsJson(g_ui_view->web, w);
        free(w);
    }
}

void pluto_window_forget_view(PlutoView* v) {
    if (g_hover_view == v) g_hover_view = NULL;
}

static void set_near(bool is_near) {
    if (g_near != is_near) {
        g_near = is_near;
        pluto_window_to_ui_json(is_near ? "{\"t\":\"enter\"}" : "{\"t\":\"leave\"}");
    }
}

static void set_hover(PlutoView* next) {
    if (g_hover_view == next) return;
    if (g_hover_view) {
        g_hover_view->hovered = false;
        POINT z = { 0, 0 };
        pluto_wv_view_mouse(g_hover_view, WM_MOUSELEAVE, 0, 0, z);
    }
    g_hover_view = next;
    if (g_hover_view) {
        g_hover_view->hovered = true;
    }
}

static PlutoView* target_at(POINT pt) {
    float x = (float)pt.x / g_scale;
    float y = (float)pt.y / g_scale;
    if (g_fullscreen != PLUTO_FS_PAGE && g_ui_view) {
        for (uint32_t i = 0; i < g_hit_count; i++) {
            if (rect_contains(&g_hits[i], x, y)) {
                return g_ui_view;
            }
        }
    }
    return g_active_view;
}

static void track_leave(HWND hwnd, DWORD extra) {
    TRACKMOUSEEVENT t = { sizeof(TRACKMOUSEEVENT), TME_LEAVE | extra, hwnd, 0 };
    TrackMouseEvent(&t);
}

static void spare_taskbar(HWND hwnd, RECT* r) {
    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { sizeof(MONITORINFO) };
    if (!GetMonitorInfoW(mon, &mi)) return;
    UINT edges[4] = { ABE_BOTTOM, ABE_TOP, ABE_LEFT, ABE_RIGHT };
    for (int i = 0; i < 4; i++) {
        APPBARDATA abd;
        ZeroMemory(&abd, sizeof(abd));
        abd.cbSize = sizeof(abd);
        abd.uEdge = edges[i];
        abd.rc = mi.rcMonitor;
        if (SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &abd)) {
            if (edges[i] == ABE_BOTTOM) r->bottom -= 2;
            else if (edges[i] == ABE_TOP) r->top += 2;
            else if (edges[i] == ABE_LEFT) r->left += 2;
            else if (edges[i] == ABE_RIGHT) r->right -= 2;
        }
    }
}

static void handle_mouse(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    POINT at = { (int)(short)LOWORD(lp), (int)(short)HIWORD(lp) };
    bool wheel = (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL);
    if (wheel) ScreenToClient(hwnd, &at);
    if (!g_tracking) {
        g_tracking = true;
        track_leave(hwnd, 0);
    }
    bool captured = (GetCapture() == hwnd);
    PlutoView* target = captured ? g_hover_view : NULL;
    if (!target) target = target_at(at);
    if (!target) return;

    bool on_ui = (target == g_ui_view);
    if (!captured) {
        set_near(on_ui || ((float)at.y < REVEAL_DIP * g_scale));
        set_hover(target);
    }

    bool down = (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN || msg == WM_XBUTTONDOWN);
    bool up = (msg == WM_LBUTTONUP || msg == WM_RBUTTONUP || msg == WM_MBUTTONUP || msg == WM_XBUTTONUP);
    if (down) {
        SetCapture(hwnd);
        if (!on_ui) {
            pluto_window_to_ui_json("{\"t\":\"outside\"}");
            pluto_wv_view_focus(target);
        }
    }
    UINT32 data = 0;
    if (wheel) data = (UINT32)(int)(short)HIWORD(wp);
    else if (msg == WM_XBUTTONDOWN || msg == WM_XBUTTONUP || msg == WM_XBUTTONDBLCLK) data = (UINT32)HIWORD(wp);

    pluto_wv_view_mouse(target, msg, wp, data, at);

    int cw = 0, ch = 0;
    pluto_window_client_size(&cw, &ch);
    bool at_edge = (msg == WM_MOUSEMOVE) && ((wp & 0x73) == 0) && (!on_ui) && ((float)at.x >= (float)cw - SCROLLBAR_DIP * g_scale);
    if (msg == WM_MOUSEMOVE && g_at_edge != at_edge) {
        g_at_edge = at_edge;
        if (at_edge) pluto_wv_view_mouse(target, WM_MOUSEHWHEEL, 0, 1, at);
    }
    if (up && ((wp & 0x73) == 0) && captured) {
        ReleaseCapture();
    }
}

static LRESULT handle_hittest(HWND hwnd, WPARAM wp, LPARAM lp) {
    LRESULT hit = DefWindowProcW(hwnd, WM_NCHITTEST, wp, lp);
    if (hit != HTCLIENT || g_fullscreen != PLUTO_FS_OFF) return hit;
    POINT at = { (int)(short)LOWORD(lp), (int)(short)HIWORD(lp) };
    ScreenToClient(hwnd, &at);
    float x = (float)at.x / g_scale;
    float y = (float)at.y / g_scale;
    int cw = 0, ch = 0;
    pluto_window_client_size(&cw, &ch);
    if (y < TOP_GRIP_DIP && !IsZoomed(hwnd)) {
        float w = (float)cw / g_scale;
        if (x < 12.0f) return HTTOPLEFT;
        if (x > w - 12.0f) return HTTOPRIGHT;
        return HTTOP;
    }
    if (g_has_max_btn && rect_contains(&g_max_btn, x, y)) {
        return HTMAXBUTTON;
    }
    if (g_has_max_btn && y < TITLE_STRIP_DIP) {
        bool in_hit = false;
        for (uint32_t i = 0; i < g_hit_count; i++) {
            if (rect_contains(&g_hits[i], x, y)) { in_hit = true; break; }
        }
        if (!in_hit) return HTCAPTION;
    }
    return hit;
}

/* ── IDropTarget forwarding to WebView2CompositionController3 ────────── */

typedef struct PlutoDropTarget {
    IDropTargetVtbl* lpVtbl;
    LONG refs;
    PlutoView* over;
} PlutoDropTarget;

static HRESULT STDMETHODCALLTYPE dt_qi(IDropTarget* s, REFIID r, void** p) {
    if (IsEqualIID(r, &IID_IUnknown) || IsEqualIID(r, &IID_IDropTarget)) {
        *p = s; s->lpVtbl->AddRef(s); return S_OK;
    }
    *p = NULL; return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE dt_add(IDropTarget* s) { return (ULONG)InterlockedIncrement(&((PlutoDropTarget*)s)->refs); }
static ULONG STDMETHODCALLTYPE dt_rel(IDropTarget* s) {
    ULONG r = (ULONG)InterlockedDecrement(&((PlutoDropTarget*)s)->refs);
    if (r == 0) free(s);
    return r;
}
static HRESULT STDMETHODCALLTYPE dt_enter(IDropTarget* s, IDataObject* obj, DWORD ks, POINTL ptl, DWORD* eff) {
    PlutoDropTarget* dt = (PlutoDropTarget*)s;
    POINT pt = { ptl.x, ptl.y };
    ScreenToClient(g_hwnd, &pt);
    dt->over = g_active_view;
    if (dt->over && dt->over->comp) {
        ICoreWebView2CompositionController3* c3 = NULL;
        if (SUCCEEDED(dt->over->comp->lpVtbl->QueryInterface(dt->over->comp, &IID_ICoreWebView2CompositionController3, (void**)&c3)) && c3) {
            c3->lpVtbl->DragEnter(c3, obj, ks, pt, eff);
            c3->lpVtbl->Release(c3);
            return S_OK;
        }
    }
    *eff = DROPEFFECT_NONE;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE dt_over(IDropTarget* s, DWORD ks, POINTL ptl, DWORD* eff) {
    PlutoDropTarget* dt = (PlutoDropTarget*)s;
    POINT pt = { ptl.x, ptl.y };
    ScreenToClient(g_hwnd, &pt);
    if (dt->over && dt->over->comp) {
        ICoreWebView2CompositionController3* c3 = NULL;
        if (SUCCEEDED(dt->over->comp->lpVtbl->QueryInterface(dt->over->comp, &IID_ICoreWebView2CompositionController3, (void**)&c3)) && c3) {
            c3->lpVtbl->DragOver(c3, ks, pt, eff);
            c3->lpVtbl->Release(c3);
            return S_OK;
        }
    }
    *eff = DROPEFFECT_NONE;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE dt_leave(IDropTarget* s) {
    PlutoDropTarget* dt = (PlutoDropTarget*)s;
    if (dt->over && dt->over->comp) {
        ICoreWebView2CompositionController3* c3 = NULL;
        if (SUCCEEDED(dt->over->comp->lpVtbl->QueryInterface(dt->over->comp, &IID_ICoreWebView2CompositionController3, (void**)&c3)) && c3) {
            c3->lpVtbl->DragLeave(c3);
            c3->lpVtbl->Release(c3);
        }
    }
    dt->over = NULL;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE dt_drop(IDropTarget* s, IDataObject* obj, DWORD ks, POINTL ptl, DWORD* eff) {
    PlutoDropTarget* dt = (PlutoDropTarget*)s;
    POINT pt = { ptl.x, ptl.y };
    ScreenToClient(g_hwnd, &pt);
    if (dt->over && dt->over->comp) {
        ICoreWebView2CompositionController3* c3 = NULL;
        if (SUCCEEDED(dt->over->comp->lpVtbl->QueryInterface(dt->over->comp, &IID_ICoreWebView2CompositionController3, (void**)&c3)) && c3) {
            c3->lpVtbl->Drop(c3, obj, ks, pt, eff);
            c3->lpVtbl->Release(c3);
            dt->over = NULL;
            return S_OK;
        }
    }
    dt->over = NULL;
    *eff = DROPEFFECT_NONE;
    return S_OK;
}
static IDropTargetVtbl g_dt_vtbl = { dt_qi, dt_add, dt_rel, dt_enter, dt_over, dt_leave, dt_drop };

/* ── Window procedure ────────────────────────────────────────────────── */

static LRESULT CALLBACK pluto_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_NCCALCSIZE:
            if (wp != 0) {
                if (g_fullscreen != PLUTO_FS_OFF) return 0;
                NCCALCSIZE_PARAMS* p = (NCCALCSIZE_PARAMS*)lp;
                LONG top = p->rgrc[0].top;
                LRESULT r = DefWindowProcW(hwnd, msg, wp, lp);
                p->rgrc[0].top = top;
                if (IsZoomed(hwnd)) {
                    UINT dpi = GetDpiForWindow(hwnd);
                    p->rgrc[0].top += GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi)
                                    + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
                    spare_taskbar(hwnd, &p->rgrc[0]);
                }
                return r;
            }
            break;

        case WM_NCHITTEST:
            return handle_hittest(hwnd, wp, lp);

        case WM_NCMOUSEMOVE:
            track_leave(hwnd, TME_NONCLIENT);
            if (wp == HTTOP || wp == HTCAPTION) {
                set_near(true);
                set_hover(NULL);
            } else if (wp == HTMAXBUTTON && g_ui_view) {
                POINT at = { (int)(short)LOWORD(lp), (int)(short)HIWORD(lp) };
                ScreenToClient(hwnd, &at);
                set_near(true);
                set_hover(g_ui_view);
                pluto_wv_view_mouse(g_ui_view, WM_MOUSEMOVE, 0, 0, at);
            }
            break;

        case WM_NCLBUTTONDOWN:
            if (wp == HTMAXBUTTON) return 0;
            break;

        case WM_NCLBUTTONUP:
            if (wp == HTMAXBUTTON) {
                ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
                return 0;
            }
            break;

        case WM_NCMOUSELEAVE:
        case WM_MOUSELEAVE:
            g_tracking = false;
            set_hover(NULL);
            set_near(false);
            return 0;

        case WM_MOUSEMOVE:
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_LBUTTONDBLCLK:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP:
        case WM_RBUTTONDBLCLK:
        case WM_MBUTTONDOWN:
        case WM_MBUTTONUP:
        case WM_MBUTTONDBLCLK:
        case WM_XBUTTONDOWN:
        case WM_XBUTTONUP:
        case WM_XBUTTONDBLCLK:
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL:
            handle_mouse(hwnd, msg, wp, lp);
            return 0;

        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT && g_hover_view && g_hover_view->cursor) {
                SetCursor(g_hover_view->cursor);
                return TRUE;
            }
            break;

        case WM_SIZE: {
            int w = LOWORD(lp);
            int h = HIWORD(lp);
            if (wp != SIZE_MINIMIZED) {
                pluto_glass_resize(w, h);
                if (g_ui_view) pluto_wv_view_layout(g_ui_view, w, h, g_scale);
                if (g_active_view) pluto_wv_view_layout(g_active_view, w, h, g_scale);
            }
            if (g_cb.wake) g_cb.wake(g_cb.ctx, 1 /* state/resize */);
            return 0;
        }

        case WM_DPICHANGED: {
            g_scale = (float)HIWORD(wp) / 96.0f;
            RECT* suggested = (RECT*)lp;
            SetWindowPos(hwnd, NULL, suggested->left, suggested->top,
                         suggested->right - suggested->left, suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            int cw = 0, ch = 0;
            pluto_window_client_size(&cw, &ch);
            pluto_glass_resize(cw, ch);
            if (g_ui_view) pluto_wv_view_layout(g_ui_view, cw, ch, g_scale);
            if (g_active_view) pluto_wv_view_layout(g_active_view, cw, ch, g_scale);
            return 0;
        }

        case WM_SETFOCUS:
            if (g_active_view) pluto_wv_view_focus(g_active_view);
            return 0;

        case WM_TIMER:
            if (g_cb.timer) g_cb.timer(g_cb.ctx, (uint32_t)wp);
            return 0;

        case PLUTO_WM_WAKE:
            if (g_cb.wake) g_cb.wake(g_cb.ctx, (uint32_t)wp);
            return 0;

        case PLUTO_WM_HTTP_PROG:
        case PLUTO_WM_HTTP_DONE:
            pluto_util_handle_http_msg(msg, wp, lp);
            return 0;

        case PLUTO_WM_HELLO_DONE:
            pluto_util_handle_hello_msg(wp, lp);
            return 0;

        case WM_COPYDATA: {
            COPYDATASTRUCT* cds = (COPYDATASTRUCT*)lp;
            if (cds && cds->dwData == PLUTO_HANDOFF_MAGIC && g_cb.handoff) {
                size_t wlen = cds->cbData / sizeof(wchar_t);
                wchar_t* wbuf = (wchar_t*)calloc(wlen + 1, sizeof(wchar_t));
                if (wbuf) {
                    if (wlen > 0 && cds->lpData) memcpy(wbuf, cds->lpData, wlen * sizeof(wchar_t));
                    char* u8 = pluto_wide_to_utf8(wbuf);
                    free(wbuf);
                    g_cb.handoff(g_cb.ctx, u8 ? u8 : "");
                    free(u8);
                    return 1;
                }
            }
            return 0;
        }

        case WM_CLOSE:
            if (g_cb.wake) g_cb.wake(g_cb.ctx, 99 /* quit */);
            return 0;

        case WM_DESTROY:
            RevokeDragDrop(hwnd);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ── Public FFI functions for Blood ──────────────────────────────────── */

void pluto_win_register_callbacks(
    uint64_t ctx,
    pluto_cb_ui_msg_fn ui_msg,
    pluto_cb_web_fn web,
    pluto_cb_guard_fn guard,
    pluto_cb_asset_fn asset,
    pluto_cb_timer_fn timer,
    pluto_cb_wake_fn wake,
    pluto_cb_http_prog_fn http_prog,
    pluto_cb_http_done_fn http_done,
    pluto_cb_hello_fn hello,
    pluto_cb_handoff_fn handoff)
{
    g_cb.ctx = ctx;
    g_cb.ui_msg = ui_msg;
    g_cb.web = web;
    g_cb.guard = guard;
    g_cb.asset = asset;
    g_cb.timer = timer;
    g_cb.wake = wake;
    g_cb.http_prog = http_prog;
    g_cb.http_done = http_done;
    g_cb.hello = hello;
    g_cb.handoff = handoff;
}

bool pluto_win_create(const char* class_name) {
    OleInitialize(NULL);
    RoInitialize(RO_INIT_SINGLETHREADED);

    HINSTANCE mod = GetModuleHandleW(NULL);
    wchar_t* wcls = pluto_utf8_to_wide(class_name);
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = pluto_wndproc;
    wc.hInstance = mod;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hIcon = LoadIconW(mod, MAKEINTRESOURCEW(1));
    wc.lpszClassName = wcls;
    wc.style = CS_DBLCLKS;
    if (!RegisterClassExW(&wc)) {
        free(wcls);
        return false;
    }

    HWND hwnd = CreateWindowExW(
        WS_EX_NOREDIRECTIONBITMAP,
        wcls,
        L"Pluto",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT,
        1280, 820,
        NULL, NULL, mod, NULL);
    free(wcls);
    if (!hwnd) return false;
    g_hwnd = hwnd;

    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    g_scale = (float)GetDpiForWindow(hwnd) / 96.0f;

    if (!pluto_glass_init(hwnd)) {
        DestroyWindow(hwnd);
        g_hwnd = NULL;
        return false;
    }

    PlutoDropTarget* dt = (PlutoDropTarget*)calloc(1, sizeof(PlutoDropTarget));
    dt->lpVtbl = &g_dt_vtbl;
    dt->refs = 1;
    RegisterDragDrop(hwnd, (IDropTarget*)dt);
    dt->lpVtbl->Release((IDropTarget*)dt);

    SetWindowPos(hwnd, NULL, 0, 0, (int)(1280.0f * g_scale), (int)(820.0f * g_scale),
                 SWP_NOMOVE | SWP_NOZORDER | SWP_FRAMECHANGED);
    ShowWindow(hwnd, SW_SHOWDEFAULT);
    int cw = 0, ch = 0;
    pluto_window_client_size(&cw, &ch);
    pluto_glass_resize(cw, ch);
    return true;
}

void pluto_win_run_loop(void) {
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    pluto_wv_shutdown();
    pluto_glass_shutdown();
    free(g_hits);
    g_hits = NULL;
    g_hit_count = 0;
    RoUninitialize();
    OleUninitialize();
}

void pluto_win_quit(void) {
    if (g_hwnd) DestroyWindow(g_hwnd);
}

void pluto_win_post_wake(uint32_t kind) {
    if (g_hwnd) PostMessageW(g_hwnd, PLUTO_WM_WAKE, (WPARAM)kind, 0);
}

void pluto_win_set_timer(uint32_t id, uint32_t ms) {
    if (g_hwnd) SetTimer(g_hwnd, (UINT_PTR)id, ms, NULL);
}

void pluto_win_kill_timer(uint32_t id) {
    if (g_hwnd) KillTimer(g_hwnd, (UINT_PTR)id);
}

void pluto_win_set_title(const char* title) {
    if (!g_hwnd) return;
    wchar_t* wt = pluto_utf8_to_wide(title ? title : "Pluto");
    SetWindowTextW(g_hwnd, wt);
    free(wt);
}

void pluto_win_minimize(void) {
    if (g_hwnd) ShowWindow(g_hwnd, SW_MINIMIZE);
}

void pluto_win_toggle_maximize(void) {
    if (g_hwnd) ShowWindow(g_hwnd, IsZoomed(g_hwnd) ? SW_RESTORE : SW_MAXIMIZE);
}

bool pluto_win_is_maximized(void) {
    return g_hwnd ? (IsZoomed(g_hwnd) ? true : false) : false;
}

void pluto_win_bring_forward(void) {
    if (!g_hwnd) return;
    if (IsIconic(g_hwnd)) ShowWindow(g_hwnd, SW_RESTORE);
    SetForegroundWindow(g_hwnd);
}

void pluto_win_begin_drag(void) {
    if (!g_hwnd || GetAsyncKeyState(VK_LBUTTON) >= 0 || g_fullscreen != PLUTO_FS_OFF) return;
    POINT at = { 0, 0 };
    GetCursorPos(&at);
    LPARAM screen = MAKELPARAM(at.x, at.y);
    if (g_ui_view) {
        POINT far_away = { -10000, -10000 };
        pluto_wv_view_mouse(g_ui_view, WM_LBUTTONUP, 0, 0, far_away);
    }
    ReleaseCapture();
    PostMessageW(g_hwnd, WM_NCLBUTTONDOWN, (WPARAM)HTCAPTION, screen);
}

void pluto_win_set_fullscreen(int32_t mode) {
    if (!g_hwnd || g_fullscreen == mode) return;
    int was = g_fullscreen;
    g_fullscreen = mode;
    if (was == PLUTO_FS_OFF) {
        g_saved_placement.length = sizeof(WINDOWPLACEMENT);
        GetWindowPlacement(g_hwnd, &g_saved_placement);
        g_saved_style = GetWindowLongPtrW(g_hwnd, GWL_STYLE);
        g_has_placement = true;
        MONITORINFO mi = { sizeof(MONITORINFO) };
        GetMonitorInfoW(MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTONEAREST), &mi);
        RECT r = mi.rcMonitor;
        SetWindowLongPtrW(g_hwnd, GWL_STYLE, g_saved_style & ~(LONG_PTR)(WS_OVERLAPPEDWINDOW | WS_MAXIMIZE));
        SetWindowPos(g_hwnd, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
    } else if (mode == PLUTO_FS_OFF && g_has_placement) {
        g_has_placement = false;
        SetWindowLongPtrW(g_hwnd, GWL_STYLE, g_saved_style & ~(LONG_PTR)WS_MAXIMIZE);
        SetWindowPlacement(g_hwnd, &g_saved_placement);
        SetWindowPos(g_hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
}

void pluto_win_hits_clear(void) {
    g_hit_count = 0;
}

void pluto_win_hits_push(float x, float y, float w, float h) {
    g_hits = (PlutoRectF*)realloc(g_hits, (size_t)(g_hit_count + 1) * sizeof(PlutoRectF));
    if (g_hits) {
        g_hits[g_hit_count].x = x;
        g_hits[g_hit_count].y = y;
        g_hits[g_hit_count].w = w;
        g_hits[g_hit_count].h = h;
        g_hit_count++;
    }
}

void pluto_win_set_max_button(bool has, float x, float y, float w, float h) {
    g_has_max_btn = has;
    g_max_btn.x = x;
    g_max_btn.y = y;
    g_max_btn.w = w;
    g_max_btn.h = h;
}
