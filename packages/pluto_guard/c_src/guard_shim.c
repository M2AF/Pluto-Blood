#define _GNU_SOURCE
#include <webkit/webkit-web-process-extension.h>
#include <libsoup/soup.h>
#include <dlfcn.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdlib.h>

typedef void (*CbGuardSettings)(bool enabled, const char *exceptions_nl);
typedef bool (*CbGuardPageCreated)(void);
typedef bool (*CbGuardSendRequest)(const char *url, const char *page_url,
                                   const char *dest, const char *mode,
                                   const char *accept, const char *referer);

static CbGuardSettings    g_cb_settings = NULL;
static CbGuardPageCreated g_cb_page_created = NULL;
static CbGuardSendRequest g_cb_send_request = NULL;
static uint64_t           g_guard_box = 0;

void pluto_guard_set_box(uint64_t id) { g_guard_box = id; }
uint64_t pluto_guard_get_box(void) { return g_guard_box; }

static void parse_and_apply_variant(GVariant *v) {
    if (!v || !g_cb_settings) return;
    if (!g_variant_is_of_type(v, G_VARIANT_TYPE("(bas)"))) return;
    gboolean enabled = TRUE;
    GVariantIter *it = NULL;
    g_variant_get(v, "(bas)", &enabled, &it);
    GString *sites = g_string_new("");
    char *s = NULL;
    while (g_variant_iter_next(it, "s", &s)) {
        if (sites->len > 0) g_string_append_c(sites, '\n');
        g_string_append(sites, s);
        g_free(s);
    }
    g_variant_iter_free(it);
    g_cb_settings((bool)enabled, sites->str);
    g_string_free(sites, TRUE);
}

static void tell_view_bool(WebKitWebPage *page, const char *name, bool val) {
    WebKitUserMessage *msg = webkit_user_message_new(name, g_variant_new_boolean(val ? TRUE : FALSE));
    webkit_web_page_send_message_to_view(page, msg, NULL, NULL, NULL);
}

static void tell_view_str(WebKitWebPage *page, const char *name, const char *val) {
    WebKitUserMessage *msg = webkit_user_message_new(name, g_variant_new_string(val ? val : ""));
    webkit_web_page_send_message_to_view(page, msg, NULL, NULL, NULL);
}

static gboolean on_send_request(WebKitWebPage *page, WebKitURIRequest *req,
                                WebKitURIResponse *redirected, gpointer ud) {
    (void)redirected; (void)ud;
    if (!g_cb_send_request) return FALSE;
    const char *url = webkit_uri_request_get_uri(req);
    const char *page_url = webkit_web_page_get_uri(page);
    SoupMessageHeaders *hdrs = webkit_uri_request_get_http_headers(req);
    const char *dest = hdrs ? soup_message_headers_get_one(hdrs, "Sec-Fetch-Dest") : NULL;
    const char *mode = hdrs ? soup_message_headers_get_one(hdrs, "Sec-Fetch-Mode") : NULL;
    const char *accept = hdrs ? soup_message_headers_get_one(hdrs, "Accept") : NULL;
    const char *referer = hdrs ? soup_message_headers_get_one(hdrs, "Referer") : NULL;

    bool block = g_cb_send_request(
        url ? url : "",
        page_url ? page_url : "",
        dest ? dest : "",
        mode ? mode : "",
        accept ? accept : "",
        referer ? referer : ""
    );
    if (block) {
        tell_view_str(page, "blocked", url ? url : "");
        return TRUE;
    }
    return FALSE;
}

static void on_page_created(WebKitWebProcessExtension *ext, WebKitWebPage *page, gpointer ud) {
    (void)ext; (void)ud;
    g_signal_connect(page, "send-request", G_CALLBACK(on_send_request), NULL);
    bool ready = g_cb_page_created ? g_cb_page_created() : false;
    tell_view_bool(page, "guard-ready", ready);
}

static void on_user_message(WebKitWebProcessExtension *ext, WebKitUserMessage *msg, gpointer ud) {
    (void)ext; (void)ud;
    GVariant *p = webkit_user_message_get_parameters(msg);
    if (p) parse_and_apply_variant(p);
}

void pluto_guard_init_hooks(void *extension, void *settings_variant,
                            CbGuardSettings on_settings,
                            CbGuardPageCreated on_page,
                            CbGuardSendRequest on_req) {
    g_cb_settings = on_settings;
    g_cb_page_created = on_page;
    g_cb_send_request = on_req;
    if (settings_variant) {
        parse_and_apply_variant((GVariant *)settings_variant);
    }
    if (extension) {
        g_signal_connect(extension, "page-created", G_CALLBACK(on_page_created), NULL);
        g_signal_connect(extension, "user-message-received", G_CALLBACK(on_user_message), NULL);
    }
}

uint64_t pluto_guard_self_dir(uint8_t *out, uint64_t cap) {
    Dl_info info;
    if (dladdr((void *)&pluto_guard_self_dir, &info) == 0 || !info.dli_fname) {
        return 0;
    }
    char *dir = g_path_get_dirname(info.dli_fname);
    if (!dir) return 0;
    uint64_t n = (uint64_t)strlen(dir);
    if (out && cap > 0) memcpy(out, dir, n < cap ? n : cap);
    g_free(dir);
    return n;
}
