#include "pluto_gtk_internal.h"
#include <string.h>
#include <stdlib.h>

/* Secret Service GDBus bridge (org.freedesktop.secrets) matching linux/app/src/keyring.rs */

#define SS_NAME       "org.freedesktop.secrets"
#define SS_ROOT       "/org/freedesktop/secrets"
#define SS_DEFAULT    "/org/freedesktop/secrets/aliases/default"
#define SS_SERVICE    "org.freedesktop.Secret.Service"
#define SS_ITEM       "org.freedesktop.Secret.Item"
#define SS_COLLECTION "org.freedesktop.Secret.Collection"
#define SS_PROMPT     "org.freedesktop.Secret.Prompt"
#define SS_TIMEOUT_MS 5000

/* Result codes:
 *  0 = OK (data in buffer, or empty if not found on load -> len=0 + code=1)
 *  1 = NotFound (no entry yet)
 * -1 = Locked (PermissionDenied -> caller should unlock)
 * -2 = Unsupported (no keyring running)
 * -3 = Other error (message written to err buffer)
 */

static int classify_dbus_error(GError *err, uint8_t *err_out, uint64_t err_cap) {
    if (!err) return -3;
    char *remote = g_dbus_error_get_remote_error(err);
    int code = -3;
    if (remote && (
        strcmp(remote, "org.freedesktop.Secret.Error.IsLocked") == 0 ||
        strcmp(remote, "org.freedesktop.Secret.Error.NoSuchObject") == 0 ||
        strcmp(remote, "org.freedesktop.DBus.Error.UnknownObject") == 0 ||
        strcmp(remote, "org.freedesktop.DBus.Error.UnknownMethod") == 0)) {
        code = -1;
    } else if (g_error_matches(err, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN) ||
               g_error_matches(err, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER)) {
        code = -2;
    }
    if (err_out && err_cap > 0) {
        const char *msg = code == -1 ? "Your keyring is locked"
                        : code == -2 ? "No keyring is running. Pluto keeps passwords in one, such as GNOME Keyring or KWallet"
                        : (err->message ? err->message : "Keyring error");
        size_t n = strlen(msg);
        if (n >= err_cap) n = err_cap - 1;
        memcpy(err_out, msg, n);
        err_out[n] = '\0';
    }
    g_free(remote);
    return code;
}

static GVariant *dbus_call(GDBusConnection *bus, const char *path, const char *iface,
                           const char *method, GVariant *args, int *code,
                           uint8_t *err_out, uint64_t err_cap) {
    GError *err = NULL;
    GVariant *ret = g_dbus_connection_call_sync(
        bus, SS_NAME, path, iface, method, args, NULL,
        G_DBUS_CALL_FLAGS_NONE, SS_TIMEOUT_MS, NULL, &err);
    if (!ret) {
        *code = classify_dbus_error(err, err_out, err_cap);
        g_error_free(err);
        return NULL;
    }
    *code = 0;
    return ret;
}

static GVariant *build_attrs(const char *profile) {
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE("a{ss}"));
    g_variant_builder_add(&b, "{ss}", "application", "dev.pluto.Browser");
    g_variant_builder_add(&b, "{ss}", "profile", profile);
    return g_variant_builder_end(&b);
}

static char *open_session(GDBusConnection *bus, int *code, uint8_t *err_out, uint64_t err_cap) {
    GVariant *args = g_variant_new("(sv)", "plain", g_variant_new_string(""));
    GVariant *ret = dbus_call(bus, SS_ROOT, SS_SERVICE, "OpenSession", args, code, err_out, err_cap);
    if (!ret) return NULL;
    GVariant *ignored = NULL;
    char *sess = NULL;
    g_variant_get(ret, "(vo)", &ignored, &sess);
    if (ignored) g_variant_unref(ignored);
    g_variant_unref(ret);
    return sess;
}

static char *find_item(GDBusConnection *bus, const char *profile, int *code, uint8_t *err_out, uint64_t err_cap) {
    GVariant *args = g_variant_new("(@a{ss})", build_attrs(profile));
    GVariant *ret = dbus_call(bus, SS_ROOT, SS_SERVICE, "SearchItems", args, code, err_out, err_cap);
    if (!ret) return NULL;
    GVariantIter *open_it = NULL;
    GVariantIter *shut_it = NULL;
    g_variant_get(ret, "(aoao)", &open_it, &shut_it);
    char *first = NULL;
    if (g_variant_iter_next(open_it, "o", &first)) {
        *code = 0;
    } else if (g_variant_iter_n_children(shut_it) == 0) {
        *code = 1; /* NotFound */
    } else {
        *code = -1; /* Locked */
        if (err_out && err_cap > 0) snprintf((char *)err_out, err_cap, "Your keyring is locked");
    }
    g_variant_iter_free(open_it);
    g_variant_iter_free(shut_it);
    g_variant_unref(ret);
    return first;
}

int32_t pluto_keyring_load(const char *profile, uint8_t *out, uint64_t cap,
                           uint64_t *out_len, uint8_t *err_out, uint64_t err_cap) {
    GError *err = NULL;
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &err);
    if (!bus) {
        int code = classify_dbus_error(err, err_out, err_cap);
        g_error_free(err);
        return code;
    }
    int code = 0;
    char *item = find_item(bus, profile, &code, err_out, err_cap);
    if (!item) {
        g_object_unref(bus);
        return code;
    }
    char *sess = open_session(bus, &code, err_out, err_cap);
    if (!sess) {
        g_free(item);
        g_object_unref(bus);
        return code;
    }
    GVariant *ret = dbus_call(bus, item, SS_ITEM, "GetSecret", g_variant_new("(o)", sess), &code, err_out, err_cap);
    g_free(sess);
    g_free(item);
    g_object_unref(bus);
    if (!ret) return code;

    GVariant *secret = g_variant_get_child_value(ret, 0);
    GVariant *val = g_variant_get_child_value(secret, 2);
    gsize n = 0;
    const uint8_t *bytes = (const uint8_t *)g_variant_get_fixed_array(val, &n, 1);
    if (out_len) *out_len = (uint64_t)n;
    if (out && cap > 0 && bytes) {
        uint64_t cp = (uint64_t)n < cap ? (uint64_t)n : cap;
        memcpy(out, bytes, cp);
    }
    g_variant_unref(val);
    g_variant_unref(secret);
    g_variant_unref(ret);
    return 0;
}

int32_t pluto_keyring_store(const char *profile, const uint8_t *data, uint64_t len,
                            uint8_t *err_out, uint64_t err_cap) {
    GError *err = NULL;
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &err);
    if (!bus) {
        int code = classify_dbus_error(err, err_out, err_cap);
        g_error_free(err);
        return code;
    }
    int code = 0;
    char *item = find_item(bus, profile, &code, err_out, err_cap);
    if (code < 0) {
        g_object_unref(bus);
        return code;
    }
    char *sess = open_session(bus, &code, err_out, err_cap);
    if (!sess) {
        g_free(item);
        g_object_unref(bus);
        return code;
    }
    GVariant *empty_params = g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, "", 0, 1);
    GVariant *val_bytes = g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, data, (gsize)len, 1);
    GVariant *secret = g_variant_new("(o@ay@ays)", sess, empty_params, val_bytes, "application/json");

    if (item) {
        GVariant *ret = dbus_call(bus, item, SS_ITEM, "SetSecret", g_variant_new("(@(oayays))", secret), &code, err_out, err_cap);
        if (ret) g_variant_unref(ret);
        g_free(item);
        g_free(sess);
        g_object_unref(bus);
        return code;
    }

    GVariantBuilder props;
    g_variant_builder_init(&props, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&props, "{sv}", SS_ITEM ".Label", g_variant_new_string("Pluto passwords"));
    g_variant_builder_add(&props, "{sv}", SS_ITEM ".Attributes", build_attrs(profile));

    GVariant *ret = dbus_call(bus, SS_DEFAULT, SS_COLLECTION, "CreateItem",
                              g_variant_new("(@a{sv}@(oayays)b)", g_variant_builder_end(&props), secret, TRUE),
                              &code, err_out, err_cap);
    g_free(sess);
    g_object_unref(bus);
    if (!ret) return code;

    char *created = NULL;
    char *prompt = NULL;
    g_variant_get(ret, "(oo)", &created, &prompt);
    bool locked = (prompt && strcmp(prompt, "/") != 0);
    g_free(created);
    g_free(prompt);
    g_variant_unref(ret);
    if (locked) {
        if (err_out && err_cap > 0) snprintf((char *)err_out, err_cap, "Your keyring is locked");
        return -1;
    }
    return 0;
}

/* Async keyring unlock via Secret Service Prompt */
typedef void (*CbAction)(uint64_t ctx, uint64_t tag, int64_t a0, int64_t a1, const char *text);
extern void pluto_gtk_idle_once(uint64_t tag, int64_t a0);

static bool g_unlock_asking = false;

typedef struct {
    GDBusConnection *bus;
    guint sub_id;
    uint64_t tag;
    bool done;
} UnlockCtx;

static void on_prompt_completed(GDBusConnection *conn, const gchar *sender,
                                const gchar *obj_path, const gchar *iface,
                                const gchar *sig_name, GVariant *params, gpointer ud) {
    (void)conn; (void)sender; (void)obj_path; (void)iface; (void)sig_name;
    UnlockCtx *uc = (UnlockCtx *)ud;
    if (uc->done) return;
    uc->done = true;
    gboolean dismissed = TRUE;
    GVariant *res = NULL;
    g_variant_get(params, "(bv)", &dismissed, &res);
    if (res) g_variant_unref(res);
    g_dbus_connection_signal_unsubscribe(uc->bus, uc->sub_id);
    g_object_unref(uc->bus);
    g_unlock_asking = false;
    pluto_gtk_idle_once(uc->tag, dismissed ? 0 : 1);
    free(uc);
}

void pluto_keyring_unlock_async(const char *profile, uint64_t tag) {
    if (g_unlock_asking) return;
    g_unlock_asking = true;
    GError *err = NULL;
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &err);
    if (!bus) {
        if (err) g_error_free(err);
        g_unlock_asking = false;
        pluto_gtk_idle_once(tag, 0);
        return;
    }
    int code = 0;
    GVariant *search = dbus_call(bus, SS_ROOT, SS_SERVICE, "SearchItems",
                                 g_variant_new("(@a{ss})", build_attrs(profile)), &code, NULL, 0);
    GVariant *alias = dbus_call(bus, SS_ROOT, SS_SERVICE, "ReadAlias",
                                g_variant_new("(s)", "default"), &code, NULL, 0);
    if (!search || !alias) {
        if (search) g_variant_unref(search);
        if (alias) g_variant_unref(alias);
        g_object_unref(bus);
        g_unlock_asking = false;
        pluto_gtk_idle_once(tag, 0);
        return;
    }
    GVariantIter *open_it = NULL, *shut_it = NULL;
    g_variant_get(search, "(aoao)", &open_it, &shut_it);
    char *def_path = NULL;
    g_variant_get(alias, "(o)", &def_path);

    char *prompt_path = NULL;
    if (g_variant_iter_n_children(shut_it) == 0 && strcmp(def_path, "/") == 0) {
        GVariantBuilder props;
        g_variant_builder_init(&props, G_VARIANT_TYPE("a{sv}"));
        g_variant_builder_add(&props, "{sv}", SS_COLLECTION ".Label", g_variant_new_string("Login"));
        GVariant *cr = dbus_call(bus, SS_ROOT, SS_SERVICE, "CreateCollection",
                                 g_variant_new("(@a{sv}s)", g_variant_builder_end(&props), "default"), &code, NULL, 0);
        if (cr) {
            char *col = NULL;
            g_variant_get(cr, "(oo)", &col, &prompt_path);
            g_free(col);
            g_variant_unref(cr);
        }
    } else {
        GVariantBuilder objs;
        g_variant_builder_init(&objs, G_VARIANT_TYPE("ao"));
        char *p = NULL;
        bool any = false;
        while (g_variant_iter_next(shut_it, "o", &p)) {
            g_variant_builder_add(&objs, "o", p);
            g_free(p);
            any = true;
        }
        if (!any && strcmp(def_path, "/") != 0) {
            g_variant_builder_add(&objs, "o", def_path);
        }
        GVariant *ur = dbus_call(bus, SS_ROOT, SS_SERVICE, "Unlock",
                                 g_variant_new("(@ao)", g_variant_builder_end(&objs)), &code, NULL, 0);
        if (ur) {
            GVariant *unlocked = NULL;
            g_variant_get(ur, "(@aoo)", &unlocked, &prompt_path);
            if (unlocked) g_variant_unref(unlocked);
            g_variant_unref(ur);
        }
    }
    g_variant_iter_free(open_it);
    g_variant_iter_free(shut_it);
    g_free(def_path);
    g_variant_unref(search);
    g_variant_unref(alias);

    if (!prompt_path || strcmp(prompt_path, "/") == 0) {
        g_free(prompt_path);
        g_object_unref(bus);
        g_unlock_asking = false;
        pluto_gtk_idle_once(tag, 1);
        return;
    }

    UnlockCtx *uc = (UnlockCtx *)calloc(1, sizeof(UnlockCtx));
    uc->bus = bus;
    uc->tag = tag;
    uc->sub_id = g_dbus_connection_signal_subscribe(
        bus, SS_NAME, SS_PROMPT, "Completed", prompt_path, NULL,
        G_DBUS_SIGNAL_FLAGS_NONE, on_prompt_completed, uc, NULL);
    g_dbus_connection_call(bus, SS_NAME, prompt_path, SS_PROMPT, "Prompt",
                           g_variant_new("(s)", ""), NULL,
                           G_DBUS_CALL_FLAGS_NONE, SS_TIMEOUT_MS, NULL, NULL, NULL);
    g_free(prompt_path);
}
