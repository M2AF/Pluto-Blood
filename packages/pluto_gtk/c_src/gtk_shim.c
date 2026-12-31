#include "pluto_gtk_internal.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <unistd.h>
#include <fcntl.h>

/* ── Blood callback table ──────────────────────────────────────────────── */

typedef int32_t (*CbCommandLine)(uint64_t ctx, void *app, const char *args_nl);
typedef void    (*CbAction)(uint64_t ctx, uint64_t tag, int64_t a0, int64_t a1, const char *text);
typedef void    (*CbPointer)(uint64_t ctx, int32_t kind, double x, double y);
typedef int32_t (*CbKey)(uint64_t ctx, uint64_t tag, uint32_t keyval, uint32_t mods);
typedef int64_t (*CbWebEvent)(uint64_t ctx, uint32_t tab_id, int32_t kind, int64_t a0, int64_t a1, const char *text, void *obj);
typedef void    (*CbUriScheme)(uint64_t ctx, void *request, const char *uri);
typedef void    (*CbHttpDone)(uint64_t ctx, uint64_t req_id, int32_t status, const uint8_t *data, uint64_t len, const char *err);
typedef void    (*CbHttpProgress)(uint64_t ctx, uint64_t req_id, uint64_t got);

static CbCommandLine  g_cb_cmdline = NULL;
static CbAction       g_cb_action = NULL;
static CbPointer      g_cb_pointer = NULL;
static CbKey          g_cb_key = NULL;
static CbWebEvent     g_cb_web = NULL;
static CbUriScheme    g_cb_uri = NULL;
static CbHttpDone     g_cb_http_done = NULL;
static CbHttpProgress g_cb_http_progress = NULL;
static uint64_t       g_app_ctx = 0;
static bool           g_drawing = false;

void pluto_gtk_set_ctx(uint64_t ctx) { g_app_ctx = ctx; }
void pluto_gtk_set_drawing(bool drawing) { g_drawing = drawing; }

void pluto_gtk_register_callbacks(
    CbCommandLine cmdline,
    CbAction action,
    CbPointer pointer,
    CbKey key,
    CbWebEvent web,
    CbUriScheme uri,
    CbHttpDone http_done,
    CbHttpProgress http_progress
) {
    g_cb_cmdline = cmdline;
    g_cb_action = action;
    g_cb_pointer = pointer;
    g_cb_key = key;
    g_cb_web = web;
    g_cb_uri = uri;
    g_cb_http_done = http_done;
    g_cb_http_progress = http_progress;
}

uint32_t pluto_gtk_version_major(void) {
    return gtk_get_major_version();
}

void pluto_gtk_init_renderer(void) {
    if (g_getenv("GSK_RENDERER") != NULL) return;
    const char *sw = g_getenv("LIBGL_ALWAYS_SOFTWARE");
    if (sw && strcmp(sw, "1") == 0) {
        g_setenv("GSK_RENDERER", "cairo", TRUE);
        return;
    }
    if (g_file_test("/dev/dxg", G_FILE_TEST_EXISTS)) return;
    static const char *real_drivers[] = {
        "amdgpu", "radeon", "i915", "xe", "nvidia", "nouveau",
        "msm_dpu", "panfrost", "panthor", "v3d", "vc4-drm", "asahi", NULL
    };
    GDir *dir = g_dir_open("/sys/class/drm", 0, NULL);
    bool has_gpu = false;
    if (dir) {
        const char *name;
        while ((name = g_dir_read_name(dir)) != NULL && !has_gpu) {
            if (!g_str_has_prefix(name, "renderD")) continue;
            char *p = g_strdup_printf("/sys/class/drm/%s/device/driver", name);
            char *target = g_file_read_link(p, NULL);
            if (target) {
                char *drv = g_path_get_basename(target);
                for (int i = 0; real_drivers[i] != NULL; i++) {
                    if (strcmp(drv, real_drivers[i]) == 0) { has_gpu = true; break; }
                }
                g_free(drv);
                g_free(target);
            }
            g_free(p);
        }
        g_dir_close(dir);
    }
    if (!has_gpu) {
        g_setenv("GSK_RENDERER", "cairo", TRUE);
    }
}

/* ── Application & Main Loop ───────────────────────────────────────────── */

static int on_command_line_tramp(GApplication *app, GApplicationCommandLine *cmdline, gpointer ud) {
    (void)ud;
    int argc = 0;
    gchar **argv = g_application_command_line_get_arguments(cmdline, &argc);
    GString *joined = g_string_new("");
    for (int i = 1; i < argc; i++) {
        if (i > 1) g_string_append_c(joined, '\n');
        g_string_append(joined, argv[i]);
    }
    int32_t rc = 0;
    if (g_cb_cmdline) {
        rc = g_cb_cmdline(g_app_ctx, (void *)app, joined->str);
    }
    g_string_free(joined, TRUE);
    g_strfreev(argv);
    return (int)rc;
}

int32_t pluto_gtk_run_app(const char *app_id, bool non_unique, int32_t argc, char **argv) {
    GApplicationFlags flags = G_APPLICATION_HANDLES_COMMAND_LINE;
    if (non_unique) flags |= G_APPLICATION_NON_UNIQUE;
    GtkApplication *app = gtk_application_new(app_id, flags);
    g_signal_connect(app, "command-line", G_CALLBACK(on_command_line_tramp), NULL);
    int status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return (int32_t)status;
}

int32_t pluto_gtk_run_app_default(const char *app_id, bool non_unique) {
    /* Read /proc/self/cmdline so GtkApplication receives real CLI arguments */
    GApplicationFlags flags = G_APPLICATION_HANDLES_COMMAND_LINE;
    if (non_unique) flags |= G_APPLICATION_NON_UNIQUE;
    GtkApplication *app = gtk_application_new(app_id, flags);
    g_signal_connect(app, "command-line", G_CALLBACK(on_command_line_tramp), NULL);

    gchar *buf = NULL;
    gsize len = 0;
    int argc = 0;
    char **argv = NULL;
    if (g_file_get_contents("/proc/self/cmdline", &buf, &len, NULL) && len > 0) {
        for (gsize i = 0; i < len; i++) {
            if (buf[i] == '\0') argc++;
        }
        argv = (char **)calloc((size_t)argc + 1, sizeof(char *));
        int idx = 0;
        gsize start = 0;
        for (gsize i = 0; i < len; i++) {
            if (buf[i] == '\0') {
                argv[idx++] = buf + start;
                start = i + 1;
            }
        }
    }
    int status = g_application_run(G_APPLICATION(app), argc, argv);
    free(argv);
    g_free(buf);
    g_object_unref(app);
    return (int32_t)status;
}

typedef struct {
    uint64_t tag;
    int64_t a0;
    bool repeat;
} TimerData;

static gboolean on_timer_tramp(gpointer ud) {
    TimerData *td = (TimerData *)ud;
    uint64_t tag = td->tag;
    int64_t a0 = td->a0;
    bool rep = td->repeat;
    if (g_cb_action) {
        g_cb_action(g_app_ctx, tag, a0, 0, "");
    }
    if (!rep) {
        free(td);
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

uint32_t pluto_gtk_timeout_once(uint32_t ms, uint64_t tag, int64_t a0) {
    TimerData *td = (TimerData *)malloc(sizeof(TimerData));
    td->tag = tag;
    td->a0 = a0;
    td->repeat = false;
    return (uint32_t)g_timeout_add(ms, on_timer_tramp, td);
}

uint32_t pluto_gtk_timeout_repeat(uint32_t ms, uint64_t tag, int64_t a0) {
    TimerData *td = (TimerData *)malloc(sizeof(TimerData));
    td->tag = tag;
    td->a0 = a0;
    td->repeat = true;
    return (uint32_t)g_timeout_add(ms, on_timer_tramp, td);
}

uint32_t pluto_gtk_idle_once(uint64_t tag, int64_t a0) {
    TimerData *td = (TimerData *)malloc(sizeof(TimerData));
    td->tag = tag;
    td->a0 = a0;
    td->repeat = false;
    return (uint32_t)g_idle_add(on_timer_tramp, td);
}

void pluto_gtk_source_remove(uint32_t id) {
    if (id != 0) g_source_remove(id);
}

static gboolean on_tick_once_tramp(GtkWidget *w, GdkFrameClock *c, gpointer ud) {
    (void)w;
    (void)c;
    TimerData *td = (TimerData *)ud;
    if (td->a0 == 0) {
        td->a0 = 1;
        return G_SOURCE_CONTINUE;
    }
    uint64_t tag = td->tag;
    free(td);
    if (g_cb_action) {
        g_cb_action(g_app_ctx, tag, 0, 0, "");
    }
    return G_SOURCE_REMOVE;
}

void pluto_gtk_after_next_frame(void *widget, uint64_t tag) {
    TimerData *td = (TimerData *)malloc(sizeof(TimerData));
    td->tag = tag;
    td->a0 = 0;
    td->repeat = false;
    gtk_widget_add_tick_callback(GTK_WIDGET(widget), on_tick_once_tramp, td, NULL);
}

/* ── CSS & Display ─────────────────────────────────────────────────────── */

void pluto_gtk_load_css(const char *css_text) {
    GtkCssProvider *provider = gtk_css_provider_new();
    gtk_css_provider_load_from_string(provider, css_text);
    GdkDisplay *display = gdk_display_get_default();
    if (display) {
        gtk_style_context_add_provider_for_display(
            display, GTK_STYLE_PROVIDER(provider), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }
    g_object_unref(provider);
}

bool pluto_gtk_monitor_smaller_than(int32_t w, int32_t h) {
    GdkDisplay *display = gdk_display_get_default();
    if (!display) return false;
    GListModel *monitors = gdk_display_get_monitors(display);
    if (!monitors || g_list_model_get_n_items(monitors) == 0) return false;
    GdkMonitor *mon = GDK_MONITOR(g_list_model_get_item(monitors, 0));
    if (!mon) return false;
    GdkRectangle geom;
    gdk_monitor_get_geometry(mon, &geom);
    g_object_unref(mon);
    return geom.width <= w || geom.height <= h;
}

/* ── Window ────────────────────────────────────────────────────────────── */

void *pluto_gtk_window_new(void *app, const char *title, int32_t w, int32_t h, void *child) {
    GtkWidget *win = gtk_application_window_new(GTK_APPLICATION(app));
    gtk_window_set_title(GTK_WINDOW(win), title);
    gtk_window_set_icon_name(GTK_WINDOW(win), "pluto");
    gtk_window_set_default_size(GTK_WINDOW(win), w, h);
    gtk_window_set_child(GTK_WINDOW(win), GTK_WIDGET(child));
    gtk_widget_add_css_class(win, "pluto");
    GtkWidget *no_title = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_visible(no_title, FALSE);
    gtk_window_set_titlebar(GTK_WINDOW(win), no_title);
    gtk_widget_set_overflow(win, GTK_OVERFLOW_HIDDEN);
    return (void *)win;
}

void pluto_gtk_window_present(void *win) { gtk_window_present(GTK_WINDOW(win)); }
void pluto_gtk_window_close(void *win) { gtk_window_close(GTK_WINDOW(win)); }
void pluto_gtk_window_minimize(void *win) { gtk_window_minimize(GTK_WINDOW(win)); }
void pluto_gtk_window_maximize(void *win) { gtk_window_maximize(GTK_WINDOW(win)); }
void pluto_gtk_window_unmaximize(void *win) { gtk_window_unmaximize(GTK_WINDOW(win)); }
bool pluto_gtk_window_is_maximized(void *win) { return gtk_window_is_maximized(GTK_WINDOW(win)); }
void pluto_gtk_window_fullscreen(void *win) { gtk_window_fullscreen(GTK_WINDOW(win)); }
void pluto_gtk_window_unfullscreen(void *win) { gtk_window_unfullscreen(GTK_WINDOW(win)); }
bool pluto_gtk_window_is_fullscreen(void *win) { return gtk_window_is_fullscreen(GTK_WINDOW(win)); }
bool pluto_gtk_window_is_active(void *win) { return gtk_window_is_active(GTK_WINDOW(win)); }
void pluto_gtk_window_set_title(void *win, const char *title) { gtk_window_set_title(GTK_WINDOW(win), title); }

static void on_win_maximized(GObject *obj, GParamSpec *ps, gpointer ud) {
    (void)ps;
    uint64_t tag = (uint64_t)(uintptr_t)ud;
    if (g_cb_action) {
        g_cb_action(g_app_ctx, tag, gtk_window_is_maximized(GTK_WINDOW(obj)) ? 1 : 0, 0, "");
    }
}

static void on_win_destroy(GtkWidget *w, gpointer ud) {
    (void)w;
    uint64_t tag = (uint64_t)(uintptr_t)ud;
    if (g_cb_action) g_cb_action(g_app_ctx, tag, 0, 0, "");
}

void pluto_gtk_window_connect_maximized(void *win, uint64_t tag) {
    g_signal_connect(win, "notify::maximized", G_CALLBACK(on_win_maximized), (gpointer)(uintptr_t)tag);
}

void pluto_gtk_window_connect_destroy(void *win, uint64_t tag) {
    g_signal_connect(win, "destroy", G_CALLBACK(on_win_destroy), (gpointer)(uintptr_t)tag);
}

/* ── Custom Stage / Pages / BarLayout / Icon bridges ───────────────────── */

void *pluto_gtk_pages_new(void) { return (void *)pluto_pages_new(); }
void pluto_gtk_pages_add(void *pages, void *w) { pluto_pages_add(PLUTO_PAGES(pages), GTK_WIDGET(w)); }
void pluto_gtk_pages_remove(void *pages, void *w) { pluto_pages_remove(PLUTO_PAGES(pages), GTK_WIDGET(w)); }
void pluto_gtk_pages_show(void *pages, void *w) { pluto_pages_show(PLUTO_PAGES(pages), GTK_WIDGET(w)); }
void pluto_gtk_pages_set_working(void *pages, void *w, bool on) { pluto_pages_set_working(PLUTO_PAGES(pages), GTK_WIDGET(w), on); }
void pluto_gtk_pages_set_size(void *pages, void *w, int32_t width, int32_t height) { pluto_pages_set_page_size(PLUTO_PAGES(pages), GTK_WIDGET(w), width, height); }

void *pluto_gtk_stage_new(void *page) { return (void *)pluto_stage_new(GTK_WIDGET(page)); }
uint32_t pluto_gtk_stage_add_layer_one(void *stage, void *widget, float radius, double seconds) {
    GtkWidget *gw[1] = { GTK_WIDGET(widget) };
    float r[1] = { radius };
    return pluto_stage_add_layer(PLUTO_STAGE(stage), GTK_WIDGET(widget), gw, r, 1, seconds);
}
uint32_t pluto_gtk_stage_add_layer_many(void *stage, void *widget, void **glass_ptrs, uint32_t count, float radius, double seconds) {
    GtkWidget **gw = (GtkWidget **)malloc(sizeof(GtkWidget *) * (count ? count : 1));
    float *r = (float *)malloc(sizeof(float) * (count ? count : 1));
    for (uint32_t i = 0; i < count; i++) {
        gw[i] = GTK_WIDGET(glass_ptrs[i]);
        r[i] = radius;
    }
    uint32_t id = pluto_stage_add_layer(PLUTO_STAGE(stage), GTK_WIDGET(widget), gw, r, count, seconds);
    free(gw);
    free(r);
    return id;
}
void pluto_gtk_stage_set_open(void *stage, uint32_t layer_id, bool open) { pluto_stage_set_open(PLUTO_STAGE(stage), layer_id, open); }
bool pluto_gtk_stage_is_open(void *stage, uint32_t layer_id) { return pluto_stage_is_open(PLUTO_STAGE(stage), layer_id); }

void pluto_gtk_set_bar_layout(void *bar) {
    gtk_widget_set_layout_manager(GTK_WIDGET(bar), pluto_bar_layout_new());
}

void *pluto_gtk_icon_new(const char *path) { return (void *)pluto_icon_new(path); }
void pluto_gtk_icon_set(void *icon, const char *path) { pluto_icon_set_path(PLUTO_ICON(icon), path); }

/* ── Widgets ───────────────────────────────────────────────────────────── */

void *pluto_gtk_box_new(bool vertical, int32_t spacing) {
    return (void *)gtk_box_new(vertical ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL, spacing);
}
void pluto_gtk_box_append(void *box, void *child) { gtk_box_append(GTK_BOX(box), GTK_WIDGET(child)); }
void pluto_gtk_box_clear(void *box) {
    GtkWidget *c;
    while ((c = gtk_widget_get_first_child(GTK_WIDGET(box))) != NULL) {
        gtk_box_remove(GTK_BOX(box), c);
    }
}
void pluto_gtk_box_set_homogeneous(void *box, bool h) { gtk_box_set_homogeneous(GTK_BOX(box), h); }
void pluto_gtk_box_set_vertical(void *box, bool v) {
    gtk_orientable_set_orientation(GTK_ORIENTABLE(box), v ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL);
}

void *pluto_gtk_label_new(const char *text, bool ellipsize, bool wrap) {
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    if (ellipsize) gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
    if (wrap) {
        gtk_label_set_wrap(GTK_LABEL(l), TRUE);
        gtk_label_set_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR);
    }
    return (void *)l;
}
void pluto_gtk_label_set_text(void *label, const char *text) { gtk_label_set_label(GTK_LABEL(label), text); }
void pluto_gtk_label_set_max_width_chars(void *label, int32_t n) { gtk_label_set_max_width_chars(GTK_LABEL(label), n); }

void *pluto_gtk_button_new(const char *label_text, void *child) {
    GtkWidget *b = label_text && label_text[0] ? gtk_button_new_with_label(label_text) : gtk_button_new();
    if (child) gtk_button_set_child(GTK_BUTTON(b), GTK_WIDGET(child));
    return (void *)b;
}
void pluto_gtk_button_set_label(void *btn, const char *text) { gtk_button_set_label(GTK_BUTTON(btn), text); }

static void on_btn_clicked(GtkButton *b, gpointer ud) {
    (void)b;
    TimerData *td = (TimerData *)ud;
    if (g_cb_action) g_cb_action(g_app_ctx, td->tag, td->a0, 0, "");
}
static void free_td(gpointer ud, GClosure *c) { (void)c; free(ud); }

void pluto_gtk_button_on_click(void *btn, uint64_t tag, int64_t a0) {
    TimerData *td = (TimerData *)malloc(sizeof(TimerData));
    td->tag = tag;
    td->a0 = a0;
    td->repeat = false;
    g_signal_connect_data(btn, "clicked", G_CALLBACK(on_btn_clicked), td, free_td, 0);
}

void *pluto_gtk_switch_new(void) {
    GtkWidget *sw = gtk_switch_new();
    gtk_widget_set_valign(sw, GTK_ALIGN_CENTER);
    return (void *)sw;
}
void pluto_gtk_switch_set_active(void *sw, bool active) {
    gtk_switch_set_active(GTK_SWITCH(sw), active);
}
bool pluto_gtk_switch_get_active(void *sw) {
    return gtk_switch_get_active(GTK_SWITCH(sw));
}
static void on_switch_notify(GObject *obj, GParamSpec *ps, gpointer ud) {
    (void)ps;
    if (g_drawing) return;
    TimerData *td = (TimerData *)ud;
    if (g_cb_action) {
        g_cb_action(g_app_ctx, td->tag, gtk_switch_get_active(GTK_SWITCH(obj)) ? 1 : 0, td->a0, "");
    }
}
void pluto_gtk_switch_on_toggle(void *sw, uint64_t tag, int64_t a0) {
    TimerData *td = (TimerData *)malloc(sizeof(TimerData));
    td->tag = tag;
    td->a0 = a0;
    td->repeat = false;
    g_signal_connect_data(sw, "notify::active", G_CALLBACK(on_switch_notify), td, free_td, 0);
}

void *pluto_gtk_text_new(const char *placeholder, bool password) {
    GtkWidget *t = g_object_new(GTK_TYPE_TEXT, "accessible-role", GTK_ACCESSIBLE_ROLE_TEXT_BOX, NULL);
    if (placeholder && placeholder[0]) gtk_text_set_placeholder_text(GTK_TEXT(t), placeholder);
    if (password) gtk_text_set_visibility(GTK_TEXT(t), FALSE);
    return (void *)t;
}
void pluto_gtk_text_set_text(void *t, const char *s) { gtk_editable_set_text(GTK_EDITABLE(t), s ? s : ""); }
void pluto_gtk_text_select_all(void *t) { gtk_editable_select_region(GTK_EDITABLE(t), 0, -1); }
void pluto_gtk_text_set_width_chars(void *t, int32_t n) { gtk_editable_set_width_chars(GTK_EDITABLE(t), n); }

/* Copies text into caller-provided buffer, returns full length. */
uint64_t pluto_gtk_text_get_text(void *t, uint8_t *out, uint64_t cap) {
    const char *s = gtk_editable_get_text(GTK_EDITABLE(t));
    if (!s) return 0;
    uint64_t len = (uint64_t)strlen(s);
    if (out && cap > 0) {
        uint64_t n = len < cap ? len : cap;
        memcpy(out, s, n);
    }
    return len;
}

static void on_text_changed(GtkEditable *ed, gpointer ud) {
    if (g_drawing) return;
    TimerData *td = (TimerData *)ud;
    const char *s = gtk_editable_get_text(ed);
    if (g_cb_action) g_cb_action(g_app_ctx, td->tag, td->a0, 0, s ? s : "");
}
static void on_text_activate(GtkText *t, gpointer ud) {
    TimerData *td = (TimerData *)ud;
    const char *s = gtk_editable_get_text(GTK_EDITABLE(t));
    if (g_cb_action) g_cb_action(g_app_ctx, td->tag, td->a0, 0, s ? s : "");
}
void pluto_gtk_text_on_changed(void *t, uint64_t tag, int64_t a0) {
    TimerData *td = (TimerData *)malloc(sizeof(TimerData));
    td->tag = tag; td->a0 = a0; td->repeat = false;
    g_signal_connect_data(t, "changed", G_CALLBACK(on_text_changed), td, free_td, 0);
}
void pluto_gtk_text_on_activate(void *t, uint64_t tag, int64_t a0) {
    TimerData *td = (TimerData *)malloc(sizeof(TimerData));
    td->tag = tag; td->a0 = a0; td->repeat = false;
    g_signal_connect_data(t, "activate", G_CALLBACK(on_text_activate), td, free_td, 0);
}

void *pluto_gtk_progress_new(void) { return (void *)gtk_progress_bar_new(); }
void pluto_gtk_progress_set_fraction(void *p, double f) { gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(p), f); }
void pluto_gtk_progress_pulse(void *p) { gtk_progress_bar_pulse(GTK_PROGRESS_BAR(p)); }

void *pluto_gtk_overlay_new(void *child) {
    GtkWidget *ov = gtk_overlay_new();
    gtk_overlay_set_child(GTK_OVERLAY(ov), GTK_WIDGET(child));
    return (void *)ov;
}
void pluto_gtk_overlay_add(void *ov, void *child) {
    gtk_overlay_add_overlay(GTK_OVERLAY(ov), GTK_WIDGET(child));
}

void *pluto_gtk_scroller_new(void *child, int32_t max_h) {
    GtkWidget *sw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sw), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(sw), max_h);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), GTK_WIDGET(child));
    return (void *)sw;
}

void *pluto_gtk_image_from_file(const char *path, int32_t pixel_size) {
    GtkWidget *img = gtk_image_new();
    gtk_image_set_pixel_size(GTK_IMAGE(img), pixel_size);
    gtk_widget_set_overflow(img, GTK_OVERFLOW_HIDDEN);
    GError *err = NULL;
    GdkTexture *tex = gdk_texture_new_from_filename(path, &err);
    if (tex) {
        gtk_image_set_from_paintable(GTK_IMAGE(img), GDK_PAINTABLE(tex));
        g_object_unref(tex);
    }
    if (err) g_error_free(err);
    return (void *)img;
}

void *pluto_gtk_image_from_favicon(void *webview, int32_t pixel_size) {
    GdkTexture *fav = webkit_web_view_get_favicon(WEBKIT_WEB_VIEW(webview));
    if (!fav) return NULL;
    GtkWidget *img = gtk_image_new_from_paintable(GDK_PAINTABLE(fav));
    gtk_image_set_pixel_size(GTK_IMAGE(img), pixel_size);
    return (void *)img;
}

/* ── Generic Widget Properties ─────────────────────────────────────────── */

void pluto_gtk_add_class(void *w, const char *cls) { gtk_widget_add_css_class(GTK_WIDGET(w), cls); }
void pluto_gtk_remove_class(void *w, const char *cls) { gtk_widget_remove_css_class(GTK_WIDGET(w), cls); }
void pluto_gtk_set_visible(void *w, bool v) { gtk_widget_set_visible(GTK_WIDGET(w), v); }
bool pluto_gtk_get_visible(void *w) { return gtk_widget_get_visible(GTK_WIDGET(w)); }
void pluto_gtk_set_sensitive(void *w, bool v) { gtk_widget_set_sensitive(GTK_WIDGET(w), v); }
void pluto_gtk_set_can_target(void *w, bool v) { gtk_widget_set_can_target(GTK_WIDGET(w), v); }
void pluto_gtk_set_focus_on_click(void *w, bool v) { gtk_widget_set_focus_on_click(GTK_WIDGET(w), v); }
void pluto_gtk_set_hexpand(void *w, bool v) { gtk_widget_set_hexpand(GTK_WIDGET(w), v); }
void pluto_gtk_set_halign(void *w, int32_t a) { gtk_widget_set_halign(GTK_WIDGET(w), (GtkAlign)a); }
void pluto_gtk_set_valign(void *w, int32_t a) { gtk_widget_set_valign(GTK_WIDGET(w), (GtkAlign)a); }
void pluto_gtk_set_margins(void *w, int32_t top, int32_t bottom, int32_t start, int32_t end) {
    if (top >= 0) gtk_widget_set_margin_top(GTK_WIDGET(w), top);
    if (bottom >= 0) gtk_widget_set_margin_bottom(GTK_WIDGET(w), bottom);
    if (start >= 0) gtk_widget_set_margin_start(GTK_WIDGET(w), start);
    if (end >= 0) gtk_widget_set_margin_end(GTK_WIDGET(w), end);
}
void pluto_gtk_set_size_request(void *w, int32_t width, int32_t height) {
    gtk_widget_set_size_request(GTK_WIDGET(w), width, height);
}
void pluto_gtk_set_tooltip(void *w, const char *tip) {
    gtk_widget_set_tooltip_text(GTK_WIDGET(w), tip && tip[0] ? tip : NULL);
}
void pluto_gtk_set_accessible_label(void *w, const char *name) {
    gtk_accessible_update_property(GTK_ACCESSIBLE(w), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
}
void pluto_gtk_set_accessible_expanded(void *w, bool expanded) {
    gtk_accessible_update_state(GTK_ACCESSIBLE(w), GTK_ACCESSIBLE_STATE_EXPANDED, (int)expanded, -1);
}
void pluto_gtk_grab_focus(void *w) { gtk_widget_grab_focus(GTK_WIDGET(w)); }
int32_t pluto_gtk_widget_width(void *w) { return gtk_widget_get_width(GTK_WIDGET(w)); }
int32_t pluto_gtk_widget_natural_width(void *w) {
    int m = 0, n = 0;
    gtk_widget_measure(GTK_WIDGET(w), GTK_ORIENTATION_HORIZONTAL, -1, &m, &n, NULL, NULL);
    return n;
}
int32_t pluto_gtk_widget_margin_start(void *w) { return gtk_widget_get_margin_start(GTK_WIDGET(w)); }
int32_t pluto_gtk_widget_width_request(void *w) {
    int rw = -1, rh = -1;
    gtk_widget_get_size_request(GTK_WIDGET(w), &rw, &rh);
    return rw;
}
bool pluto_gtk_compute_bounds(void *w, void *rel, double *x, double *y, double *width, double *height) {
    if (!gtk_widget_get_mapped(GTK_WIDGET(w))) return false;
    graphene_rect_t b;
    if (!gtk_widget_compute_bounds(GTK_WIDGET(w), GTK_WIDGET(rel), &b)) return false;
    if (x) *x = b.origin.x;
    if (y) *y = b.origin.y;
    if (width) *width = b.size.width;
    if (height) *height = b.size.height;
    return true;
}
void pluto_gtk_set_child_class_at(void *box, int32_t index_1based, const char *cls) {
    int32_t i = 1;
    for (GtkWidget *c = gtk_widget_get_first_child(GTK_WIDGET(box)); c != NULL;
         c = gtk_widget_get_next_sibling(c), i++) {
        if (i == index_1based) gtk_widget_add_css_class(c, cls);
        else gtk_widget_remove_css_class(c, cls);
    }
}

/* ── Pointer, Drag, Double-click, Keyboard, Focus Controllers ──────────── */

typedef struct {
    GtkWidget *window;
    GtkWidget *stage;
    GtkWidget *bar;
    GtkWidget *url;
    GtkGesture *double_click;
} PointerCtx;

static void send_point(PointerCtx *pc, int32_t kind, double x, double y) {
    if (!g_cb_pointer) return;
    graphene_point_t pt = GRAPHENE_POINT_INIT((float)x, (float)y);
    graphene_point_t out;
    if (gtk_widget_compute_point(pc->window, pc->stage, &pt, &out)) {
        g_cb_pointer(g_app_ctx, kind, (double)out.x, (double)out.y);
    }
}

static void on_motion_enter(GtkEventControllerMotion *c, double x, double y, gpointer ud) {
    (void)c; send_point((PointerCtx *)ud, 0, x, y);
}
static void on_motion_move(GtkEventControllerMotion *c, double x, double y, gpointer ud) {
    (void)c; send_point((PointerCtx *)ud, 1, x, y);
}
static void on_motion_leave(GtkEventControllerMotion *c, gpointer ud) {
    (void)c; (void)ud;
    if (g_cb_pointer) g_cb_pointer(g_app_ctx, 2, -1.0, -1.0);
}
static void on_pages_press(GtkGestureClick *g, int n, double x, double y, gpointer ud) {
    (void)g; (void)n; (void)ud;
    if (g_cb_pointer) g_cb_pointer(g_app_ctx, 3, x, y);
}

static void on_bar_drag(GtkGestureDrag *drag, double dx, double dy, gpointer ud) {
    PointerCtx *pc = (PointerCtx *)ud;
    if (hypot(dx, dy) < 5.0) return;
    double sx = 0, sy = 0;
    if (!gtk_gesture_drag_get_start_point(drag, &sx, &sy)) return;
    if (gtk_widget_get_visible(pc->url) && gtk_widget_get_mapped(pc->url)) {
        graphene_rect_t b;
        if (gtk_widget_compute_bounds(pc->url, pc->bar, &b)) {
            if (sx >= b.origin.x && sx < b.origin.x + b.size.width &&
                sy >= b.origin.y && sy < b.origin.y + b.size.height) {
                gtk_gesture_set_state(GTK_GESTURE(drag), GTK_EVENT_SEQUENCE_DENIED);
                return;
            }
        }
    }
    GdkSurface *surf = gtk_native_get_surface(GTK_NATIVE(pc->window));
    GdkDevice *dev = gtk_gesture_get_device(GTK_GESTURE(drag));
    if (!surf || !GDK_IS_TOPLEVEL(surf) || !dev) return;
    gtk_gesture_set_state(GTK_GESTURE(drag), GTK_EVENT_SEQUENCE_CLAIMED);
    if (g_cb_pointer) g_cb_pointer(g_app_ctx, 4, sx, sy); /* close panels before move */
    double tx = 0, ty = 0;
    gtk_native_get_surface_transform(GTK_NATIVE(pc->window), &tx, &ty);
    gdk_toplevel_begin_move(
        GDK_TOPLEVEL(surf), dev,
        (int)gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(drag)),
        sx + tx, sy + ty,
        gtk_event_controller_get_current_event_time(GTK_EVENT_CONTROLLER(drag))
    );
    gtk_event_controller_reset(GTK_EVENT_CONTROLLER(drag));
    if (pc->double_click) gtk_event_controller_reset(GTK_EVENT_CONTROLLER(pc->double_click));
}

static void on_bar_double(GtkGestureClick *g, int presses, double x, double y, gpointer ud) {
    (void)g;
    PointerCtx *pc = (PointerCtx *)ud;
    GtkWidget *picked = gtk_widget_pick(pc->bar, x, y, GTK_PICK_DEFAULT);
    if (presses == 2 && picked == pc->bar && g_cb_pointer) {
        g_cb_pointer(g_app_ctx, 5, x, y); /* toggle maximize */
    }
}

void pluto_gtk_wire_pointer_and_drag(void *win, void *stage, void *pages, void *bar, void *url) {
    PointerCtx *pc = (PointerCtx *)calloc(1, sizeof(PointerCtx));
    pc->window = GTK_WIDGET(win);
    pc->stage = GTK_WIDGET(stage);
    pc->bar = GTK_WIDGET(bar);
    pc->url = GTK_WIDGET(url);

    GtkEventController *motion = gtk_event_controller_motion_new();
    gtk_event_controller_set_propagation_phase(motion, GTK_PHASE_CAPTURE);
    g_signal_connect(motion, "enter", G_CALLBACK(on_motion_enter), pc);
    g_signal_connect(motion, "motion", G_CALLBACK(on_motion_move), pc);
    g_signal_connect(motion, "leave", G_CALLBACK(on_motion_leave), pc);
    gtk_widget_add_controller(GTK_WIDGET(win), motion);

    GtkGesture *press = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(press), 0);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(press), GTK_PHASE_CAPTURE);
    g_signal_connect(press, "pressed", G_CALLBACK(on_pages_press), pc);
    gtk_widget_add_controller(GTK_WIDGET(pages), GTK_EVENT_CONTROLLER(press));

    GtkGesture *dbl = gtk_gesture_click_new();
    pc->double_click = dbl;
    g_signal_connect(dbl, "pressed", G_CALLBACK(on_bar_double), pc);
    gtk_widget_add_controller(GTK_WIDGET(bar), GTK_EVENT_CONTROLLER(dbl));

    GtkGesture *drag = gtk_gesture_drag_new();
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(drag), GTK_PHASE_CAPTURE);
    g_signal_connect(drag, "drag-update", G_CALLBACK(on_bar_drag), pc);
    gtk_widget_add_controller(GTK_WIDGET(bar), GTK_EVENT_CONTROLLER(drag));
}

static gboolean on_key_pressed(GtkEventControllerKey *c, guint keyval, guint keycode, GdkModifierType state, gpointer ud) {
    (void)c; (void)keycode;
    uint64_t tag = (uint64_t)(uintptr_t)ud;
    if (g_cb_key) {
        return g_cb_key(g_app_ctx, tag, (uint32_t)keyval, (uint32_t)state) != 0;
    }
    return FALSE;
}

void pluto_gtk_add_key_controller(void *widget, bool capture, uint64_t tag) {
    GtkEventController *ctrl = gtk_event_controller_key_new();
    if (capture) gtk_event_controller_set_propagation_phase(ctrl, GTK_PHASE_CAPTURE);
    g_signal_connect(ctrl, "key-pressed", G_CALLBACK(on_key_pressed), (gpointer)(uintptr_t)tag);
    gtk_widget_add_controller(GTK_WIDGET(widget), ctrl);
}

static void on_focus_leave(GtkEventControllerFocus *c, gpointer ud) {
    (void)c;
    uint64_t tag = (uint64_t)(uintptr_t)ud;
    if (g_cb_action) g_cb_action(g_app_ctx, tag, 0, 0, "");
}

void pluto_gtk_add_focus_leave(void *widget, uint64_t tag) {
    GtkEventController *ctrl = gtk_event_controller_focus_new();
    g_signal_connect(ctrl, "leave", G_CALLBACK(on_focus_leave), (gpointer)(uintptr_t)tag);
    gtk_widget_add_controller(GTK_WIDGET(widget), ctrl);
}

/* ── Dialogs, Clipboard, File Launcher ─────────────────────────────────── */

void pluto_gtk_alert_say(void *win, const char *title, const char *detail) {
    const char *buttons[] = { "OK", NULL };
    GtkAlertDialog *dlg = gtk_alert_dialog_new("%s", title);
    gtk_alert_dialog_set_detail(dlg, detail);
    gtk_alert_dialog_set_buttons(dlg, buttons);
    gtk_alert_dialog_set_modal(dlg, TRUE);
    gtk_alert_dialog_show(dlg, GTK_WINDOW(win));
    g_object_unref(dlg);
}

typedef struct {
    uint64_t tag;
    int64_t a0;
    int64_t a1;
} AlertDoneData;

static gboolean on_alert_idle_dispatch(gpointer ud) {
    AlertDoneData *d = (AlertDoneData *)ud;
    if (g_cb_action) g_cb_action(g_app_ctx, d->tag, d->a0, d->a1, "");
    free(d);
    return G_SOURCE_REMOVE;
}

static void on_alert_choose_done(GObject *src, GAsyncResult *res, gpointer ud) {
    TimerData *td = (TimerData *)ud;
    GError *err = NULL;
    int idx = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(src), res, &err);
    if (err) g_error_free(err);
    AlertDoneData *d = (AlertDoneData *)malloc(sizeof(AlertDoneData));
    d->tag = td->tag;
    d->a0 = idx;
    d->a1 = td->a0;
    free(td);
    g_idle_add(on_alert_idle_dispatch, d);
}

void pluto_gtk_alert_ask(void *win, const char *title, const char *detail,
                         const char *cancel_lbl, const char *yes_lbl,
                         uint64_t tag, int64_t a0) {
    const char *buttons[] = { cancel_lbl, yes_lbl, NULL };
    GtkAlertDialog *dlg = gtk_alert_dialog_new("%s", title);
    gtk_alert_dialog_set_detail(dlg, detail);
    gtk_alert_dialog_set_buttons(dlg, buttons);
    gtk_alert_dialog_set_cancel_button(dlg, 0);
    gtk_alert_dialog_set_default_button(dlg, 0);
    gtk_alert_dialog_set_modal(dlg, TRUE);
    TimerData *td = (TimerData *)malloc(sizeof(TimerData));
    td->tag = tag; td->a0 = a0; td->repeat = false;
    gtk_alert_dialog_choose(dlg, GTK_WINDOW(win), NULL, on_alert_choose_done, td);
    g_object_unref(dlg);
}

static void on_file_dialog_done(GObject *src, GAsyncResult *res, gpointer ud) {
    TimerData *td = (TimerData *)ud;
    GError *err = NULL;
    GFile *file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, &err);
    if (file) {
        char *path = g_file_get_path(file);
        if (g_cb_action) g_cb_action(g_app_ctx, td->tag, 1, td->a0, path ? path : "");
        g_free(path);
        g_object_unref(file);
    } else {
        if (err) g_error_free(err);
        if (g_cb_action) g_cb_action(g_app_ctx, td->tag, 0, td->a0, "");
    }
    free(td);
    g_object_unref(src);
}

void pluto_gtk_file_dialog_open(void *win, const char *title, const char *pattern, uint64_t tag) {
    GtkFileDialog *dlg = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dlg, title);
    if (pattern && pattern[0]) {
        GtkFileFilter *f = gtk_file_filter_new();
        gtk_file_filter_add_pattern(f, pattern);
        gtk_file_filter_set_name(f, pattern);
        GListStore *store = g_list_store_new(GTK_TYPE_FILE_FILTER);
        g_list_store_append(store, f);
        gtk_file_dialog_set_filters(dlg, G_LIST_MODEL(store));
        g_object_unref(f);
        g_object_unref(store);
    }
    TimerData *td = (TimerData *)malloc(sizeof(TimerData));
    td->tag = tag; td->a0 = 0; td->repeat = false;
    gtk_file_dialog_open(dlg, GTK_WINDOW(win), NULL, on_file_dialog_done, td);
}

static void on_file_save_done(GObject *src, GAsyncResult *res, gpointer ud) {
    TimerData *td = (TimerData *)ud;
    GError *err = NULL;
    GFile *file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(src), res, &err);
    if (file) {
        char *path = g_file_get_path(file);
        if (g_cb_action) g_cb_action(g_app_ctx, td->tag, 1, td->a0, path ? path : "");
        g_free(path);
        g_object_unref(file);
    } else {
        if (err) g_error_free(err);
        if (g_cb_action) g_cb_action(g_app_ctx, td->tag, 0, td->a0, "");
    }
    free(td);
}

void pluto_gtk_file_dialog_save(void *win, const char *title, const char *initial_name,
                                const char *pattern, uint64_t tag) {
    GtkFileDialog *dlg = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dlg, title);
    if (initial_name && initial_name[0]) {
        gtk_file_dialog_set_initial_name(dlg, initial_name);
    }
    if (pattern && pattern[0]) {
        GtkFileFilter *f = gtk_file_filter_new();
        gtk_file_filter_add_pattern(f, pattern);
        gtk_file_filter_set_name(f, pattern);
        GListStore *store = g_list_store_new(GTK_TYPE_FILE_FILTER);
        g_list_store_append(store, f);
        gtk_file_dialog_set_filters(dlg, G_LIST_MODEL(store));
        g_object_unref(f);
        g_object_unref(store);
    }
    TimerData *td = (TimerData *)malloc(sizeof(TimerData));
    td->tag = tag; td->a0 = 0; td->repeat = false;
    gtk_file_dialog_save(dlg, GTK_WINDOW(win), NULL, on_file_save_done, td);
    g_object_unref(dlg);
}

bool pluto_gtk_write_private_file(const char *path, const uint8_t *data, uint64_t len) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return false;
    uint64_t done = 0;
    while (done < len) {
        ssize_t n = write(fd, data + done, (size_t)(len - done));
        if (n <= 0) {
            close(fd);
            return false;
        }
        done += (uint64_t)n;
    }
    return close(fd) == 0;
}

void pluto_gtk_open_path(void *win, const char *path) {
    GFile *f = g_file_new_for_path(path);
    GtkFileLauncher *l = gtk_file_launcher_new(f);
    gtk_file_launcher_launch(l, GTK_WINDOW(win), NULL, NULL, NULL);
    g_object_unref(l);
    g_object_unref(f);
}

void pluto_gtk_show_in_folder(void *win, const char *path) {
    GFile *f = g_file_new_for_path(path);
    GtkFileLauncher *l = gtk_file_launcher_new(f);
    gtk_file_launcher_open_containing_folder(l, GTK_WINDOW(win), NULL, NULL, NULL);
    g_object_unref(l);
    g_object_unref(f);
}

void pluto_gtk_clipboard_set(const char *text) {
    GdkDisplay *d = gdk_display_get_default();
    if (!d) return;
    GdkClipboard *cb = gdk_display_get_clipboard(d);
    if (cb) gdk_clipboard_set_text(cb, text ? text : "");
}

void pluto_gtk_clipboard_clear(void) {
    GdkDisplay *d = gdk_display_get_default();
    if (!d) return;
    GdkClipboard *cb = gdk_display_get_clipboard(d);
    if (cb) gdk_clipboard_set_content(cb, NULL);
}

/* ── WebKitGTK 6.0 ─────────────────────────────────────────────────────── */

static GVariant *pack_guard_settings(bool enabled, const char *exceptions_nl) {
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE("as"));
    if (exceptions_nl && exceptions_nl[0]) {
        gchar **parts = g_strsplit(exceptions_nl, "\n", -1);
        for (int i = 0; parts[i] != NULL; i++) {
            if (parts[i][0] != '\0') g_variant_builder_add(&b, "s", parts[i]);
        }
        g_strfreev(parts);
    }
    return g_variant_new("(bas)", (gboolean)enabled, &b);
}

static void on_uri_scheme_req(WebKitURISchemeRequest *req, gpointer ud) {
    (void)ud;
    const char *uri = webkit_uri_scheme_request_get_uri(req);
    if (g_cb_uri) g_cb_uri(g_app_ctx, (void *)req, uri ? uri : "");
}

void pluto_wk_uri_scheme_finish_html(void *req, const char *html, uint64_t len) {
    GBytes *bytes = g_bytes_new(html, (gsize)len);
    GInputStream *stream = g_memory_input_stream_new_from_bytes(bytes);
    webkit_uri_scheme_request_finish(WEBKIT_URI_SCHEME_REQUEST(req), stream, (gint64)len, "text/html; charset=utf-8");
    g_object_unref(stream);
    g_bytes_unref(bytes);
}

void *pluto_wk_context_new(const char *plugin_dir, bool guard_enabled, const char *exceptions_nl) {
    WebKitWebContext *ctx = webkit_web_context_new();
    if (plugin_dir && plugin_dir[0] && g_file_test(plugin_dir, G_FILE_TEST_IS_DIR)) {
        webkit_web_context_add_path_to_sandbox(ctx, plugin_dir, TRUE);
        webkit_web_context_set_web_process_extensions_directory(ctx, plugin_dir);
    }
    GVariant *v = pack_guard_settings(guard_enabled, exceptions_nl);
    webkit_web_context_set_web_process_extensions_initialization_user_data(ctx, v);
    webkit_web_context_register_uri_scheme(ctx, "pluto", on_uri_scheme_req, NULL, NULL);
    return (void *)ctx;
}

void pluto_wk_context_update_guard(void *ctx, bool enabled, const char *exceptions_nl) {
    GVariant *v = g_variant_ref_sink(pack_guard_settings(enabled, exceptions_nl));
    webkit_web_context_set_web_process_extensions_initialization_user_data(WEBKIT_WEB_CONTEXT(ctx), v);
    WebKitUserMessage *msg = webkit_user_message_new("guard", v);
    webkit_web_context_send_message_to_all_extensions(WEBKIT_WEB_CONTEXT(ctx), msg);
    g_variant_unref(v);
}

static void on_dl_started(WebKitNetworkSession *s, WebKitDownload *dl, gpointer ud) {
    (void)s; (void)ud;
    if (g_cb_web) {
        WebKitURIRequest *req = webkit_download_get_request(dl);
        const char *uri = req ? webkit_uri_request_get_uri(req) : "";
        g_cb_web(g_app_ctx, 0, 20 /* DOWNLOAD_STARTED */, 0, 0, uri ? uri : "", (void *)dl);
    }
}

void *pluto_wk_session_new(const char *data_dir, const char *cache_dir, const char *cookies_path, bool persist_creds) {
    WebKitNetworkSession *s = webkit_network_session_new(data_dir, cache_dir);
    WebKitCookieManager *cm = webkit_network_session_get_cookie_manager(s);
    if (cm && cookies_path && cookies_path[0]) {
        webkit_cookie_manager_set_persistent_storage(cm, cookies_path, WEBKIT_COOKIE_PERSISTENT_STORAGE_SQLITE);
    }
    WebKitWebsiteDataManager *dm = webkit_network_session_get_website_data_manager(s);
    if (dm) webkit_website_data_manager_set_favicons_enabled(dm, TRUE);
    webkit_network_session_set_persistent_credential_storage_enabled(s, persist_creds);
    g_signal_connect(s, "download-started", G_CALLBACK(on_dl_started), NULL);
    return (void *)s;
}

void *pluto_wk_settings_new(bool page_cache) {
    WebKitSettings *s = webkit_settings_new();
    webkit_settings_set_enable_developer_extras(s, TRUE);
    webkit_settings_set_enable_smooth_scrolling(s, TRUE);
    webkit_settings_set_enable_page_cache(s, page_cache);
    return (void *)s;
}

/* WebView signal trampolines -> g_cb_web(ctx, tab_id, event_kind, a0, a1, text, obj)
 * Event kinds:
 *  1 = user-message (a0 = 1 if guard-ready, 2 if blocked; a1 = ready bool; text = blocked url)
 *  2 = load-changed (a0 = WebKitLoadEvent: 0=started,1=redirected,2=committed,3=finished)
 *  3 = decide-policy (a0 = WebKitPolicyDecisionType, a1 = buttons/mods, text = url, obj = decision)
 *      returns: 0=default, 1=ignore, 2=download
 *  4 = create-popup (a0 = user_gesture, a1 = background_flag, obj = view) -> returns new WebView* or 0
 *  5 = close
 *  6 = web-process-terminated (a0 = reason)
 *  7 = enter-fullscreen
 *  8 = leave-fullscreen
 *  9 = load-failed (a0 = cancelled/interrupted flag, text = err message)
 * 10 = notify::is-loading (a0 = is_loading)
 * 11 = notify::title (text = title)
 * 12 = notify::uri (text = uri)
 * 13 = notify::favicon
 * 14 = notify::progress (a0 = progress * 10000)
 * 15 = notify::audio (a0 = playing)
 * 16 = script-message (a0 = 1 logins / 2 console, text = json)
 * 17 = find-found (a0 = count; -1 for failed)
 * 18 = script-dialog (a0 = dialog_type, text = message, obj = WebKitScriptDialog*) -> returns 1 if handled
 * 19 = file-chooser (obj = WebKitFileChooserRequest*) -> returns 1 if handled
 * 20 = download-started (obj = WebKitDownload*, text = uri)
 * 21 = download-decide-dest (a0 = dl_id, text = suggested, obj = WebKitDownload*)
 * 22 = download-progress (a0 = dl_id, a1 = received_bytes)
 * 23 = download-failed (a0 = dl_id, a1 = cancelled_by_user, text = err_msg)
 * 24 = download-finished (a0 = dl_id)
 * 25 = eval-js-done (a0 = req_id, a1 = ok, text = json_or_err)
 * 26 = snapshot-done (a0 = req_id, a1 = ok, text = png_base64_or_err)
 */

static gboolean on_wv_user_msg(WebKitWebView *v, WebKitUserMessage *msg, gpointer ud) {
    (void)v;
    uint32_t tab_id = (uint32_t)(uintptr_t)ud;
    const char *name = webkit_user_message_get_name(msg);
    GVariant *p = webkit_user_message_get_parameters(msg);
    if (!name || !p || !g_cb_web) return FALSE;
    if (strcmp(name, "guard-ready") == 0 && g_variant_is_of_type(p, G_VARIANT_TYPE_BOOLEAN)) {
        g_cb_web(g_app_ctx, tab_id, 1, 1, g_variant_get_boolean(p) ? 1 : 0, "", NULL);
        return TRUE;
    }
    if (strcmp(name, "blocked") == 0 && g_variant_is_of_type(p, G_VARIANT_TYPE_STRING)) {
        g_cb_web(g_app_ctx, tab_id, 1, 2, 0, g_variant_get_string(p, NULL), NULL);
        return TRUE;
    }
    return FALSE;
}

static void on_wv_load_changed(WebKitWebView *v, WebKitLoadEvent ev, gpointer ud) {
    (void)v;
    if (g_cb_web) g_cb_web(g_app_ctx, (uint32_t)(uintptr_t)ud, 2, (int64_t)ev, 0, "", NULL);
}

static gboolean on_wv_decide_policy(WebKitWebView *v, WebKitPolicyDecision *dec, WebKitPolicyDecisionType type, gpointer ud) {
    (void)v;
    if (!g_cb_web) return FALSE;
    uint32_t tab_id = (uint32_t)(uintptr_t)ud;
    if (type == WEBKIT_POLICY_DECISION_TYPE_RESPONSE) {
        WebKitResponsePolicyDecision *rdec = WEBKIT_RESPONSE_POLICY_DECISION(dec);
        gboolean supported = webkit_response_policy_decision_is_mime_type_supported(rdec);
        gboolean main_res = webkit_response_policy_decision_is_main_frame_main_resource(rdec);
        WebKitURIResponse *resp = webkit_response_policy_decision_get_response(rdec);
        gboolean attachment = FALSE;
        if (resp) {
            SoupMessageHeaders *hdrs = webkit_uri_response_get_http_headers(resp);
            const char *cd = hdrs ? soup_message_headers_get_one(hdrs, "Content-Disposition") : NULL;
            if (cd) {
                while (*cd == ' ' || *cd == '\t') cd++;
                if (g_ascii_strncasecmp(cd, "attachment", 10) == 0) attachment = TRUE;
            }
        }
        if (!supported || (attachment && main_res)) {
            webkit_policy_decision_download(dec);
            return TRUE;
        }
        return FALSE;
    }
    if (type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION ||
        type == WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION) {
        WebKitNavigationPolicyDecision *ndec = WEBKIT_NAVIGATION_POLICY_DECISION(dec);
        WebKitNavigationAction *act = webkit_navigation_policy_decision_get_navigation_action(ndec);
        WebKitURIRequest *req = act ? webkit_navigation_action_get_request(act) : NULL;
        const char *uri = req ? webkit_uri_request_get_uri(req) : "";
        int64_t nav_type = act ? (int64_t)webkit_navigation_action_get_navigation_type(act) : 0;
        int64_t btn = act ? (int64_t)webkit_navigation_action_get_mouse_button(act) : 0;
        int64_t mods = act ? (int64_t)webkit_navigation_action_get_modifiers(act) : 0;
        int64_t packed = (nav_type & 0xff) | ((btn & 0xff) << 8) | ((mods & 0xffffffff) << 16);
        int64_t action = g_cb_web(g_app_ctx, tab_id, 3, (int64_t)type, packed, uri ? uri : "", (void *)dec);
        if (action == 1) { webkit_policy_decision_ignore(dec); return TRUE; }
        if (action == 2) { webkit_policy_decision_download(dec); return TRUE; }
    }
    return FALSE;
}

static GtkWidget *on_wv_create(WebKitWebView *v, WebKitNavigationAction *act, gpointer ud) {
    if (!g_cb_web) return NULL;
    gboolean gesture = webkit_navigation_action_is_user_gesture(act);
    guint btn = webkit_navigation_action_get_mouse_button(act);
    guint mods = webkit_navigation_action_get_modifiers(act);
    bool bg = (btn == 2) || ((mods & GDK_CONTROL_MASK) && !(mods & GDK_SHIFT_MASK));
    int64_t ptr = g_cb_web(g_app_ctx, (uint32_t)(uintptr_t)ud, 4, gesture ? 1 : 0, bg ? 1 : 0, "", (void *)v);
    return (GtkWidget *)(uintptr_t)ptr;
}

static void on_wv_close(WebKitWebView *v, gpointer ud) {
    (void)v;
    if (g_cb_web) g_cb_web(g_app_ctx, (uint32_t)(uintptr_t)ud, 5, 0, 0, "", NULL);
}
static void on_wv_terminated(WebKitWebView *v, WebKitWebProcessTerminationReason r, gpointer ud) {
    (void)v;
    if (g_cb_web) g_cb_web(g_app_ctx, (uint32_t)(uintptr_t)ud, 6, (int64_t)r, 0, "", NULL);
}
static gboolean on_wv_enter_fs(WebKitWebView *v, gpointer ud) {
    (void)v;
    if (g_cb_web) g_cb_web(g_app_ctx, (uint32_t)(uintptr_t)ud, 7, 0, 0, "", NULL);
    return FALSE;
}
static gboolean on_wv_leave_fs(WebKitWebView *v, gpointer ud) {
    (void)v;
    if (g_cb_web) g_cb_web(g_app_ctx, (uint32_t)(uintptr_t)ud, 8, 0, 0, "", NULL);
    return FALSE;
}
static gboolean on_wv_load_failed(WebKitWebView *v, WebKitLoadEvent ev, const char *uri, GError *err, gpointer ud) {
    (void)v; (void)ev; (void)uri;
    if (g_cb_web) {
        bool cancelled = err && (
            g_error_matches(err, WEBKIT_NETWORK_ERROR, WEBKIT_NETWORK_ERROR_CANCELLED) ||
            g_error_matches(err, WEBKIT_POLICY_ERROR, WEBKIT_POLICY_ERROR_FRAME_LOAD_INTERRUPTED_BY_POLICY_CHANGE));
        g_cb_web(g_app_ctx, (uint32_t)(uintptr_t)ud, 9, cancelled ? 1 : 0, 0, err ? err->message : "", NULL);
    }
    return FALSE;
}
static void on_wv_loading(GObject *o, GParamSpec *p, gpointer ud) {
    (void)p;
    if (g_cb_web) g_cb_web(g_app_ctx, (uint32_t)(uintptr_t)ud, 10, webkit_web_view_is_loading(WEBKIT_WEB_VIEW(o)) ? 1 : 0, 0, "", NULL);
}
static void on_wv_title(GObject *o, GParamSpec *p, gpointer ud) {
    (void)p;
    const char *t = webkit_web_view_get_title(WEBKIT_WEB_VIEW(o));
    if (g_cb_web) g_cb_web(g_app_ctx, (uint32_t)(uintptr_t)ud, 11, 0, 0, t ? t : "", NULL);
}
static void on_wv_uri(GObject *o, GParamSpec *p, gpointer ud) {
    (void)p;
    const char *u = webkit_web_view_get_uri(WEBKIT_WEB_VIEW(o));
    if (g_cb_web) g_cb_web(g_app_ctx, (uint32_t)(uintptr_t)ud, 12, 0, 0, u ? u : "", NULL);
}
static void on_wv_favicon(GObject *o, GParamSpec *p, gpointer ud) {
    (void)o; (void)p;
    if (g_cb_web) g_cb_web(g_app_ctx, (uint32_t)(uintptr_t)ud, 13, 0, 0, "", NULL);
}
static void on_wv_progress(GObject *o, GParamSpec *p, gpointer ud) {
    (void)p;
    double pr = webkit_web_view_get_estimated_load_progress(WEBKIT_WEB_VIEW(o));
    if (g_cb_web) g_cb_web(g_app_ctx, (uint32_t)(uintptr_t)ud, 14, (int64_t)(pr * 10000.0), 0, "", NULL);
}
static void on_wv_audio(GObject *o, GParamSpec *p, gpointer ud) {
    (void)p;
    if (g_cb_web) g_cb_web(g_app_ctx, (uint32_t)(uintptr_t)ud, 15, webkit_web_view_is_playing_audio(WEBKIT_WEB_VIEW(o)) ? 1 : 0, 0, "", NULL);
}
static gboolean on_wv_perm(WebKitWebView *v, WebKitPermissionRequest *req, gpointer ud) {
    (void)v; (void)ud;
    webkit_permission_request_deny(req);
    return TRUE;
}
static gboolean on_wv_script_dialog(WebKitWebView *v, WebKitScriptDialog *dlg, gpointer ud) {
    (void)v;
    if (!g_cb_web) return FALSE;
    int64_t kind = (int64_t)webkit_script_dialog_get_dialog_type(dlg);
    const char *msg = webkit_script_dialog_get_message(dlg);
    return g_cb_web(g_app_ctx, (uint32_t)(uintptr_t)ud, 18, kind, 0, msg ? msg : "", (void *)dlg) != 0;
}
static gboolean on_wv_file_chooser(WebKitWebView *v, WebKitFileChooserRequest *req, gpointer ud) {
    (void)v;
    if (!g_cb_web) return FALSE;
    return g_cb_web(g_app_ctx, (uint32_t)(uintptr_t)ud, 19, 0, 0, "", (void *)req) != 0;
}
static void on_find_found(WebKitFindController *f, guint count, gpointer ud) {
    (void)f;
    if (g_cb_web) g_cb_web(g_app_ctx, (uint32_t)(uintptr_t)ud, 17, (int64_t)count, 0, "", NULL);
}
static void on_find_failed(WebKitFindController *f, gpointer ud) {
    (void)f;
    if (g_cb_web) g_cb_web(g_app_ctx, (uint32_t)(uintptr_t)ud, 17, -1, 0, "", NULL);
}
static void on_script_msg_logins(WebKitUserContentManager *m, JSCValue *val, gpointer ud) {
    (void)m;
    if (!g_cb_web || !val) return;
    char *json = jsc_value_to_json(val, 0);
    if (json) {
        g_cb_web(g_app_ctx, (uint32_t)(uintptr_t)ud, 16, 1, 0, json, NULL);
        g_free(json);
    }
}
static void on_script_msg_console(WebKitUserContentManager *m, JSCValue *val, gpointer ud) {
    (void)m;
    if (!g_cb_web || !val) return;
    char *json = jsc_value_to_json(val, 0);
    if (json) {
        g_cb_web(g_app_ctx, (uint32_t)(uintptr_t)ud, 16, 2, 0, json, NULL);
        g_free(json);
    }
}

void *pluto_wk_webview_new(void *ctx, void *session, void *settings, void *related_view,
                           uint32_t tab_id, const char *watch_script) {
    WebKitUserContentManager *ucm = webkit_user_content_manager_new();
    webkit_user_content_manager_register_script_message_handler(ucm, "pluto", "PlutoLogins");
    webkit_user_content_manager_register_script_message_handler(ucm, "plutoAgents", "PlutoAgents");
    webkit_user_content_manager_register_script_message_handler(ucm, "plutoConsole", NULL);
    if (watch_script && watch_script[0]) {
        WebKitUserScript *us = webkit_user_script_new_for_world(
            watch_script, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
            WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, "PlutoLogins", NULL, NULL);
        webkit_user_content_manager_add_script(ucm, us);
        webkit_user_script_unref(us);
    }
    g_signal_connect(ucm, "script-message-received::pluto", G_CALLBACK(on_script_msg_logins), (gpointer)(uintptr_t)tab_id);
    g_signal_connect(ucm, "script-message-received::plutoConsole", G_CALLBACK(on_script_msg_console), (gpointer)(uintptr_t)tab_id);

    GtkWidget *wv = NULL;
    if (related_view) {
        wv = g_object_new(WEBKIT_TYPE_WEB_VIEW,
            "related-view", WEBKIT_WEB_VIEW(related_view),
            "settings", WEBKIT_SETTINGS(settings),
            "user-content-manager", ucm,
            NULL);
    } else {
        wv = g_object_new(WEBKIT_TYPE_WEB_VIEW,
            "web-context", WEBKIT_WEB_CONTEXT(ctx),
            "network-session", WEBKIT_NETWORK_SESSION(session),
            "settings", WEBKIT_SETTINGS(settings),
            "user-content-manager", ucm,
            NULL);
    }
    g_object_unref(ucm);

    gpointer tid = (gpointer)(uintptr_t)tab_id;
    g_signal_connect(wv, "user-message-received", G_CALLBACK(on_wv_user_msg), tid);
    g_signal_connect(wv, "load-changed", G_CALLBACK(on_wv_load_changed), tid);
    g_signal_connect(wv, "decide-policy", G_CALLBACK(on_wv_decide_policy), tid);
    g_signal_connect(wv, "create", G_CALLBACK(on_wv_create), tid);
    g_signal_connect(wv, "close", G_CALLBACK(on_wv_close), tid);
    g_signal_connect(wv, "web-process-terminated", G_CALLBACK(on_wv_terminated), tid);
    g_signal_connect(wv, "enter-fullscreen", G_CALLBACK(on_wv_enter_fs), tid);
    g_signal_connect(wv, "leave-fullscreen", G_CALLBACK(on_wv_leave_fs), tid);
    g_signal_connect(wv, "load-failed", G_CALLBACK(on_wv_load_failed), tid);
    g_signal_connect(wv, "notify::is-loading", G_CALLBACK(on_wv_loading), tid);
    g_signal_connect(wv, "notify::title", G_CALLBACK(on_wv_title), tid);
    g_signal_connect(wv, "notify::uri", G_CALLBACK(on_wv_uri), tid);
    g_signal_connect(wv, "notify::favicon", G_CALLBACK(on_wv_favicon), tid);
    g_signal_connect(wv, "notify::estimated-load-progress", G_CALLBACK(on_wv_progress), tid);
    g_signal_connect(wv, "notify::is-playing-audio", G_CALLBACK(on_wv_audio), tid);
    g_signal_connect(wv, "permission-request", G_CALLBACK(on_wv_perm), tid);
    g_signal_connect(wv, "script-dialog", G_CALLBACK(on_wv_script_dialog), tid);
    g_signal_connect(wv, "run-file-chooser", G_CALLBACK(on_wv_file_chooser), tid);

    WebKitFindController *fc = webkit_web_view_get_find_controller(WEBKIT_WEB_VIEW(wv));
    if (fc) {
        g_signal_connect(fc, "found-text", G_CALLBACK(on_find_found), tid);
        g_signal_connect(fc, "failed-to-find-text", G_CALLBACK(on_find_failed), tid);
    }
    return (void *)wv;
}

void pluto_wk_load_uri(void *wv, const char *uri) { webkit_web_view_load_uri(WEBKIT_WEB_VIEW(wv), uri); }
void pluto_wk_go_back(void *wv) { webkit_web_view_go_back(WEBKIT_WEB_VIEW(wv)); }
void pluto_wk_go_forward(void *wv) { webkit_web_view_go_forward(WEBKIT_WEB_VIEW(wv)); }
void pluto_wk_reload(void *wv) { webkit_web_view_reload(WEBKIT_WEB_VIEW(wv)); }
void pluto_wk_reload_bypass_cache(void *wv) { webkit_web_view_reload_bypass_cache(WEBKIT_WEB_VIEW(wv)); }
void pluto_wk_stop_loading(void *wv) { webkit_web_view_stop_loading(WEBKIT_WEB_VIEW(wv)); }
void pluto_wk_terminate_process(void *wv) { webkit_web_view_terminate_web_process(WEBKIT_WEB_VIEW(wv)); }
bool pluto_wk_can_go_back(void *wv) { return webkit_web_view_can_go_back(WEBKIT_WEB_VIEW(wv)); }
bool pluto_wk_can_go_forward(void *wv) { return webkit_web_view_can_go_forward(WEBKIT_WEB_VIEW(wv)); }
bool pluto_wk_is_loading(void *wv) { return webkit_web_view_is_loading(WEBKIT_WEB_VIEW(wv)); }
bool pluto_wk_is_playing_audio(void *wv) { return webkit_web_view_is_playing_audio(WEBKIT_WEB_VIEW(wv)); }
bool pluto_wk_is_capturing_media(void *wv) {
    WebKitWebView *v = WEBKIT_WEB_VIEW(wv);
    return webkit_web_view_get_microphone_capture_state(v) != WEBKIT_MEDIA_CAPTURE_STATE_NONE
        || webkit_web_view_get_camera_capture_state(v) != WEBKIT_MEDIA_CAPTURE_STATE_NONE
        || webkit_web_view_get_display_capture_state(v) != WEBKIT_MEDIA_CAPTURE_STATE_NONE;
}
double pluto_wk_get_progress(void *wv) { return webkit_web_view_get_estimated_load_progress(WEBKIT_WEB_VIEW(wv)); }
double pluto_wk_get_zoom(void *wv) { return webkit_web_view_get_zoom_level(WEBKIT_WEB_VIEW(wv)); }
void pluto_wk_set_zoom(void *wv, double z) { webkit_web_view_set_zoom_level(WEBKIT_WEB_VIEW(wv), z); }
void pluto_wk_show_inspector(void *wv) {
    WebKitWebInspector *ins = webkit_web_view_get_inspector(WEBKIT_WEB_VIEW(wv));
    if (ins) webkit_web_inspector_show(ins);
}
void pluto_wk_print(void *wv, void *win) {
    WebKitPrintOperation *op = webkit_print_operation_new(WEBKIT_WEB_VIEW(wv));
    webkit_print_operation_run_dialog(op, GTK_WINDOW(win));
    g_object_unref(op);
}
void pluto_wk_find_search(void *wv, const char *text) {
    WebKitFindController *fc = webkit_web_view_get_find_controller(WEBKIT_WEB_VIEW(wv));
    if (fc) webkit_find_controller_search(fc, text, WEBKIT_FIND_OPTIONS_CASE_INSENSITIVE | WEBKIT_FIND_OPTIONS_WRAP_AROUND, 1000);
}
void pluto_wk_find_next(void *wv) {
    WebKitFindController *fc = webkit_web_view_get_find_controller(WEBKIT_WEB_VIEW(wv));
    if (fc) webkit_find_controller_search_next(fc);
}
void pluto_wk_find_prev(void *wv) {
    WebKitFindController *fc = webkit_web_view_get_find_controller(WEBKIT_WEB_VIEW(wv));
    if (fc) webkit_find_controller_search_previous(fc);
}
void pluto_wk_find_finish(void *wv) {
    WebKitFindController *fc = webkit_web_view_get_find_controller(WEBKIT_WEB_VIEW(wv));
    if (fc) webkit_find_controller_search_finish(fc);
}

uint64_t pluto_wk_get_uri(void *wv, uint8_t *out, uint64_t cap) {
    const char *s = webkit_web_view_get_uri(WEBKIT_WEB_VIEW(wv));
    if (!s) return 0;
    uint64_t len = (uint64_t)strlen(s);
    if (out && cap > 0) memcpy(out, s, len < cap ? len : cap);
    return len;
}
uint64_t pluto_wk_get_title(void *wv, uint8_t *out, uint64_t cap) {
    const char *s = webkit_web_view_get_title(WEBKIT_WEB_VIEW(wv));
    if (!s) return 0;
    uint64_t len = (uint64_t)strlen(s);
    if (out && cap > 0) memcpy(out, s, len < cap ? len : cap);
    return len;
}

void pluto_wk_add_console_script(void *wv, const char *script) {
    WebKitUserContentManager *ucm = webkit_web_view_get_user_content_manager(WEBKIT_WEB_VIEW(wv));
    if (!ucm || !script || !script[0]) return;
    WebKitUserScript *us = webkit_user_script_new(
        script, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
        WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, NULL, NULL);
    webkit_user_content_manager_add_script(ucm, us);
    webkit_user_script_unref(us);
}

typedef struct {
    uint32_t tab_id;
    int64_t req_id;
} AsyncJsCtx;

static void on_eval_js_done(GObject *src, GAsyncResult *res, gpointer ud) {
    AsyncJsCtx *c = (AsyncJsCtx *)ud;
    GError *err = NULL;
    JSCValue *val = webkit_web_view_evaluate_javascript_finish(WEBKIT_WEB_VIEW(src), res, &err);
    if (val) {
        char *json = jsc_value_to_json(val, 0);
        if (g_cb_web) g_cb_web(g_app_ctx, c->tab_id, 25, c->req_id, 1, json ? json : "null", NULL);
        g_free(json);
        g_object_unref(val);
    } else {
        if (g_cb_web) g_cb_web(g_app_ctx, c->tab_id, 25, c->req_id, 0, err ? err->message : "error", NULL);
        if (err) g_error_free(err);
    }
    free(c);
}

void pluto_wk_eval_js(void *wv, uint32_t tab_id, int64_t req_id, const char *script, const char *world) {
    AsyncJsCtx *c = (AsyncJsCtx *)malloc(sizeof(AsyncJsCtx));
    c->tab_id = tab_id;
    c->req_id = req_id;
    webkit_web_view_evaluate_javascript(
        WEBKIT_WEB_VIEW(wv), script, -1,
        (world && world[0]) ? world : NULL,
        NULL, NULL, on_eval_js_done, c);
}

static void on_snapshot_done(GObject *src, GAsyncResult *res, gpointer ud) {
    AsyncJsCtx *c = (AsyncJsCtx *)ud;
    GError *err = NULL;
    GdkTexture *tex = webkit_web_view_get_snapshot_finish(WEBKIT_WEB_VIEW(src), res, &err);
    if (tex) {
        int w = gdk_texture_get_width(tex);
        int h = gdk_texture_get_height(tex);
        char *b64 = NULL;
        if (w > 0 && h > 0) {
            GdkTextureDownloader *dl = gdk_texture_downloader_new(tex);
            gdk_texture_downloader_set_format(dl, GDK_MEMORY_R8G8B8);
            gsize stride = 0;
            GBytes *rgb = gdk_texture_downloader_download_bytes(dl, &stride);
            gdk_texture_downloader_free(dl);
            GdkPixbuf *pb = gdk_pixbuf_new_from_bytes(rgb, GDK_COLORSPACE_RGB, FALSE, 8, w, h, (int)stride);
            gchar *jbuf = NULL;
            gsize jlen = 0;
            GError *jerr = NULL;
            if (pb && gdk_pixbuf_save_to_buffer(pb, &jbuf, &jlen, "jpeg", &jerr, "quality", "80", NULL)) {
                b64 = g_base64_encode((const guchar *)jbuf, jlen);
                g_free(jbuf);
            }
            if (jerr) g_error_free(jerr);
            if (pb) g_object_unref(pb);
            if (rgb) g_bytes_unref(rgb);
        }
        if (!b64) {
            GBytes *png = gdk_texture_save_to_png_bytes(tex);
            gsize len = 0;
            const guchar *data = (const guchar *)g_bytes_get_data(png, &len);
            b64 = g_base64_encode(data, len);
            g_bytes_unref(png);
        }
        if (g_cb_web) g_cb_web(g_app_ctx, c->tab_id, 26, c->req_id, 1, b64 ? b64 : "", NULL);
        g_free(b64);
        g_object_unref(tex);
    } else {
        if (g_cb_web) g_cb_web(g_app_ctx, c->tab_id, 26, c->req_id, 0, err ? err->message : "snapshot failed", NULL);
        if (err) g_error_free(err);
    }
    free(c);
}

void pluto_wk_snapshot(void *wv, uint32_t tab_id, int64_t req_id, bool full_doc) {
    AsyncJsCtx *c = (AsyncJsCtx *)malloc(sizeof(AsyncJsCtx));
    c->tab_id = tab_id;
    c->req_id = req_id;
    webkit_web_view_get_snapshot(
        WEBKIT_WEB_VIEW(wv),
        full_doc ? WEBKIT_SNAPSHOT_REGION_FULL_DOCUMENT : WEBKIT_SNAPSHOT_REGION_VISIBLE,
        WEBKIT_SNAPSHOT_OPTIONS_NONE,
        NULL, on_snapshot_done, c);
}

bool pluto_jsc_check_syntax(const char *code, uint64_t len) {
    JSCContext *ctx = jsc_context_new();
    JSCException *exc = NULL;
    JSCCheckSyntaxResult r = jsc_context_check_syntax(
        ctx, code, (gssize)len, JSC_CHECK_SYNTAX_MODE_SCRIPT, "", 1, &exc);
    if (exc) g_object_unref(exc);
    g_object_unref(ctx);
    return r == JSC_CHECK_SYNTAX_RESULT_SUCCESS;
}

void pluto_wk_file_chooser_select(void *req, const char *path) {
    const char *files[] = { path, NULL };
    webkit_file_chooser_request_select_files(WEBKIT_FILE_CHOOSER_REQUEST(req), files);
}
void pluto_wk_file_chooser_cancel(void *req) {
    webkit_file_chooser_request_cancel(WEBKIT_FILE_CHOOSER_REQUEST(req));
}
void pluto_wk_script_dialog_respond(void *dlg, bool accept, const char *text) {
    WebKitScriptDialog *d = (WebKitScriptDialog *)dlg;
    WebKitScriptDialogType t = webkit_script_dialog_get_dialog_type(d);
    if (t == WEBKIT_SCRIPT_DIALOG_CONFIRM || t == WEBKIT_SCRIPT_DIALOG_BEFORE_UNLOAD_CONFIRM) {
        webkit_script_dialog_confirm_set_confirmed(d, accept);
    } else if (t == WEBKIT_SCRIPT_DIALOG_PROMPT) {
        webkit_script_dialog_prompt_set_text(d, accept ? text : NULL);
    }
    webkit_script_dialog_close(d);
}

/* ── Downloads ─────────────────────────────────────────────────────────── */

static gboolean on_dl_decide_dest(WebKitDownload *dl, const char *suggested, gpointer ud) {
    int64_t dl_id = (int64_t)(uintptr_t)ud;
    if (g_cb_web) {
        g_cb_web(g_app_ctx, 0, 21, dl_id, 0, suggested ? suggested : "download", (void *)dl);
        return TRUE;
    }
    return FALSE;
}
static void on_dl_data(WebKitDownload *dl, guint64 data_len, gpointer ud) {
    (void)data_len;
    int64_t dl_id = (int64_t)(uintptr_t)ud;
    if (g_cb_web) {
        g_cb_web(g_app_ctx, 0, 22, dl_id, (int64_t)webkit_download_get_received_data_length(dl), "", (void *)dl);
    }
}
static void on_dl_failed(WebKitDownload *dl, GError *err, gpointer ud) {
    (void)dl;
    int64_t dl_id = (int64_t)(uintptr_t)ud;
    bool cancelled = err && g_error_matches(err, WEBKIT_DOWNLOAD_ERROR, WEBKIT_DOWNLOAD_ERROR_CANCELLED_BY_USER);
    if (g_cb_web) g_cb_web(g_app_ctx, 0, 23, dl_id, cancelled ? 1 : 0, err ? err->message : "", NULL);
}
static void on_dl_finished(WebKitDownload *dl, gpointer ud) {
    (void)dl;
    int64_t dl_id = (int64_t)(uintptr_t)ud;
    if (g_cb_web) g_cb_web(g_app_ctx, 0, 24, dl_id, 0, "", NULL);
}

void pluto_wk_download_wire(void *dl, uint32_t dl_id) {
    g_object_ref(dl);
    gpointer id = (gpointer)(uintptr_t)dl_id;
    g_signal_connect(dl, "decide-destination", G_CALLBACK(on_dl_decide_dest), id);
    g_signal_connect(dl, "received-data", G_CALLBACK(on_dl_data), id);
    g_signal_connect(dl, "failed", G_CALLBACK(on_dl_failed), id);
    g_signal_connect(dl, "finished", G_CALLBACK(on_dl_finished), id);
}
void pluto_wk_download_set_dest(void *dl, const char *path) { webkit_download_set_destination(WEBKIT_DOWNLOAD(dl), path); }
void pluto_wk_download_cancel(void *dl) { webkit_download_cancel(WEBKIT_DOWNLOAD(dl)); }
uint64_t pluto_wk_download_received(void *dl) { return (uint64_t)webkit_download_get_received_data_length(WEBKIT_DOWNLOAD(dl)); }
uint64_t pluto_wk_download_total(void *dl) {
    WebKitURIResponse *r = webkit_download_get_response(WEBKIT_DOWNLOAD(dl));
    return r ? (uint64_t)webkit_uri_response_get_content_length(r) : 0;
}
void *pluto_wk_download_webview(void *dl) { return (void *)webkit_download_get_web_view(WEBKIT_DOWNLOAD(dl)); }
void pluto_wk_download_unref(void *dl) { if (dl) g_object_unref(dl); }

/* ── libsoup HTTP GET, SHA-256, Default Browser, Polkit ────────────────── */

typedef struct {
    uint64_t req_id;
    uint64_t max_bytes;
    SoupSession *session;
    SoupMessage *msg;
    GInputStream *stream;
    GByteArray *buf;
    uint8_t chunk[65536];
} HttpCtx;

static void http_finish(HttpCtx *hc, int32_t status, const char *err) {
    if (g_cb_http_done) {
        g_cb_http_done(g_app_ctx, hc->req_id, status,
                       hc->buf ? hc->buf->data : NULL,
                       hc->buf ? hc->buf->len : 0,
                       err ? err : "");
    }
    if (hc->stream) g_object_unref(hc->stream);
    if (hc->msg) g_object_unref(hc->msg);
    if (hc->session) g_object_unref(hc->session);
    if (hc->buf) g_byte_array_free(hc->buf, TRUE);
    free(hc);
}

static void on_http_read(GObject *src, GAsyncResult *res, gpointer ud) {
    HttpCtx *hc = (HttpCtx *)ud;
    GError *err = NULL;
    gssize n = g_input_stream_read_finish(G_INPUT_STREAM(src), res, &err);
    if (n < 0) {
        http_finish(hc, 0, err ? err->message : "read error");
        if (err) g_error_free(err);
        return;
    }
    if (n == 0) {
        http_finish(hc, (int32_t)soup_message_get_status(hc->msg), "");
        return;
    }
    if (hc->buf->len + (guint)n > hc->max_bytes) {
        http_finish(hc, 0, "The update is too large to be right.");
        return;
    }
    g_byte_array_append(hc->buf, hc->chunk, (guint)n);
    if (g_cb_http_progress) g_cb_http_progress(g_app_ctx, hc->req_id, hc->buf->len);
    g_input_stream_read_async(hc->stream, hc->chunk, sizeof(hc->chunk), G_PRIORITY_DEFAULT, NULL, on_http_read, hc);
}

static void on_http_send(GObject *src, GAsyncResult *res, gpointer ud) {
    HttpCtx *hc = (HttpCtx *)ud;
    GError *err = NULL;
    hc->stream = soup_session_send_finish(SOUP_SESSION(src), res, &err);
    if (!hc->stream) {
        http_finish(hc, 0, err ? err->message : "network error");
        if (err) g_error_free(err);
        return;
    }
    g_input_stream_read_async(hc->stream, hc->chunk, sizeof(hc->chunk), G_PRIORITY_DEFAULT, NULL, on_http_read, hc);
}

void pluto_http_get_async(uint64_t req_id, const char *url, uint64_t max_bytes) {
    HttpCtx *hc = (HttpCtx *)calloc(1, sizeof(HttpCtx));
    hc->req_id = req_id;
    hc->max_bytes = max_bytes;
    hc->session = soup_session_new();
    soup_session_set_user_agent(hc->session, "Pluto");
    soup_session_set_timeout(hc->session, 60);
    hc->msg = soup_message_new("GET", url);
    hc->buf = g_byte_array_new();
    if (!hc->msg) {
        http_finish(hc, 0, "Invalid URL");
        return;
    }
    soup_session_send_async(hc->session, hc->msg, G_PRIORITY_DEFAULT, NULL, on_http_send, hc);
}

uint64_t pluto_sha256_hex(const uint8_t *data, uint64_t len, uint8_t *out, uint64_t cap) {
    char *hex = g_compute_checksum_for_data(G_CHECKSUM_SHA256, data, (gsize)len);
    if (!hex) return 0;
    uint64_t n = (uint64_t)strlen(hex);
    if (out && cap > 0) memcpy(out, hex, n < cap ? n : cap);
    g_free(hex);
    return n;
}

/* Default browser helpers */
static GAppInfo *find_pluto_app_info(void) {
    GList *all = g_app_info_get_all_for_type("x-scheme-handler/https");
    GAppInfo *found = NULL;
    for (GList *l = all; l != NULL; l = l->next) {
        GAppInfo *a = G_APP_INFO(l->data);
        const char *id = g_app_info_get_id(a);
        if (id && strcmp(id, "dev.pluto.Browser.desktop") == 0) {
            found = g_object_ref(a);
            break;
        }
    }
    g_list_free_full(all, g_object_unref);
    return found;
}

int32_t pluto_default_browser_state(void) {
    /* 0 = not installed, 1 = installed not default, 2 = already default */
    GAppInfo *installed = find_pluto_app_info();
    if (!installed) return 0;
    g_object_unref(installed);
    GAppInfo *d1 = g_app_info_get_default_for_type("x-scheme-handler/http", FALSE);
    GAppInfo *d2 = g_app_info_get_default_for_type("x-scheme-handler/https", FALSE);
    bool is_def = d1 && d2
        && g_strcmp0(g_app_info_get_id(d1), "dev.pluto.Browser.desktop") == 0
        && g_strcmp0(g_app_info_get_id(d2), "dev.pluto.Browser.desktop") == 0;
    if (d1) g_object_unref(d1);
    if (d2) g_object_unref(d2);
    return is_def ? 2 : 1;
}

bool pluto_set_default_browser(void) {
    GAppInfo *pluto = find_pluto_app_info();
    if (!pluto) return false;
    bool ok = g_app_info_set_as_default_for_type(pluto, "x-scheme-handler/http", NULL)
           && g_app_info_set_as_default_for_type(pluto, "x-scheme-handler/https", NULL);
    g_object_unref(pluto);
    return ok;
}

uint64_t pluto_user_dir(int32_t kind, uint8_t *out, uint64_t cap) {
    /* 0 = data, 1 = cache, 2 = downloads, 3 = home */
    const char *s = NULL;
    if (kind == 0) s = g_get_user_data_dir();
    else if (kind == 1) s = g_get_user_cache_dir();
    else if (kind == 2) s = g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD);
    else s = g_get_home_dir();
    if (!s && kind != 2) s = g_get_home_dir();
    if (!s) return 0;
    uint64_t n = (uint64_t)strlen(s);
    if (out && cap > 0) memcpy(out, s, n < cap ? n : cap);
    return n;
}

static void on_subproc_wait(GObject *src, GAsyncResult *res, gpointer ud) {
    TimerData *td = (TimerData *)ud;
    GSubprocess *sp = G_SUBPROCESS(src);
    GError *err = NULL;
    g_subprocess_wait_finish(sp, res, &err);
    int32_t code = -1;
    if (!err && g_subprocess_get_if_exited(sp)) {
        code = g_subprocess_get_exit_status(sp);
    }
    if (err) g_error_free(err);
    if (g_cb_action) g_cb_action(g_app_ctx, td->tag, code, td->a0, "");
    free(td);
    g_object_unref(sp);
}

void pluto_pkcheck_async(uint64_t tag, int64_t a0) {
    char pid_str[64];
    snprintf(pid_str, sizeof(pid_str), "%d", (int)getpid());
    const char *argv[] = {
        "pkcheck", "--action-id", "dev.pluto.browser.passwords",
        "--process", pid_str, "--allow-user-interaction", NULL
    };
    GError *err = NULL;
    GSubprocess *sp = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, &err);
    if (!sp) {
        if (err) g_error_free(err);
        if (g_cb_action) g_cb_action(g_app_ctx, tag, 127, a0, "");
        return;
    }
    TimerData *td = (TimerData *)malloc(sizeof(TimerData));
    td->tag = tag; td->a0 = a0; td->repeat = false;
    g_subprocess_wait_async(sp, NULL, on_subproc_wait, td);
}

void pluto_pkexec_install_async(const char *deb_path, uint64_t tag) {
    const char *argv[] = { "pkexec", "apt-get", "install", "--yes", deb_path, NULL };
    GError *err = NULL;
    GSubprocess *sp = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_STDOUT_SILENCE, &err);
    if (!sp) {
        if (g_cb_action) g_cb_action(g_app_ctx, tag, 127, 0, err ? err->message : "");
        if (err) g_error_free(err);
        return;
    }
    TimerData *td = (TimerData *)malloc(sizeof(TimerData));
    td->tag = tag; td->a0 = 0; td->repeat = false;
    g_subprocess_wait_async(sp, NULL, on_subproc_wait, td);
}
