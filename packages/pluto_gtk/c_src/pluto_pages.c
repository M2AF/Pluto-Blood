#include "pluto_gtk_internal.h"
#include <stdlib.h>

typedef struct {
    int32_t w;
    int32_t h;
} PageSize;

struct _PlutoPages {
    GtkWidget parent_instance;
    GtkWidget *shown;
    GPtrArray *working;
    GHashTable *sizes; /* GtkWidget* -> PageSize* */
};

G_DEFINE_FINAL_TYPE(PlutoPages, pluto_pages, GTK_TYPE_WIDGET)

static void pluto_pages_constructed(GObject *object) {
    G_OBJECT_CLASS(pluto_pages_parent_class)->constructed(object);
    gtk_widget_set_overflow(GTK_WIDGET(object), GTK_OVERFLOW_HIDDEN);
}

static void pluto_pages_dispose(GObject *object) {
    PlutoPages *self = PLUTO_PAGES(object);
    self->shown = NULL;
    if (self->working) {
        g_ptr_array_free(self->working, TRUE);
        self->working = NULL;
    }
    if (self->sizes) {
        g_hash_table_destroy(self->sizes);
        self->sizes = NULL;
    }
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(GTK_WIDGET(self))) != NULL) {
        gtk_widget_unparent(child);
    }
    G_OBJECT_CLASS(pluto_pages_parent_class)->dispose(object);
}

static void pluto_pages_size_allocate(GtkWidget *widget, int width, int height, int baseline) {
    (void)baseline;
    PlutoPages *self = PLUTO_PAGES(widget);
    for (GtkWidget *c = gtk_widget_get_first_child(widget); c != NULL;
         c = gtk_widget_get_next_sibling(c)) {
        if (gtk_widget_should_layout(c)) {
            int w = width;
            int h = height;
            if (self->sizes) {
                PageSize *ps = (PageSize *)g_hash_table_lookup(self->sizes, c);
                if (ps) {
                    w = ps->w;
                    h = ps->h;
                }
            }
            int m = 0, n = 0;
            gtk_widget_measure(c, GTK_ORIENTATION_HORIZONTAL, -1, &m, &n, NULL, NULL);
            gtk_widget_allocate(c, w, h, -1, NULL);
        }
    }
}

static void pluto_pages_snapshot(GtkWidget *widget, GtkSnapshot *snapshot) {
    PlutoPages *self = PLUTO_PAGES(widget);
    if (self->working && self->working->len > 0) {
        GtkSnapshot *unseen = gtk_snapshot_new();
        for (guint i = 0; i < self->working->len; i++) {
            GtkWidget *p = (GtkWidget *)g_ptr_array_index(self->working, i);
            if (p != self->shown) {
                gtk_widget_snapshot_child(widget, p, unseen);
            }
        }
        GskRenderNode *discard = gtk_snapshot_free_to_node(unseen);
        if (discard) gsk_render_node_unref(discard);
    }
    if (self->shown) {
        gtk_widget_snapshot_child(widget, self->shown, snapshot);
    }
}

static void pluto_pages_class_init(PlutoPagesClass *klass) {
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->constructed = pluto_pages_constructed;
    oc->dispose = pluto_pages_dispose;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    wc->size_allocate = pluto_pages_size_allocate;
    wc->snapshot = pluto_pages_snapshot;
}

static void pluto_pages_init(PlutoPages *self) {
    self->shown = NULL;
    self->working = g_ptr_array_new();
    self->sizes = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, free);
}

static bool is_working(PlutoPages *self, GtkWidget *page) {
    if (!self->working) return false;
    for (guint i = 0; i < self->working->len; i++) {
        if (g_ptr_array_index(self->working, i) == page) return true;
    }
    return false;
}

static void refresh_page(PlutoPages *self, GtkWidget *page) {
    bool shown = (self->shown == page);
    bool working = is_working(self, page);
    gtk_widget_set_child_visible(page, shown || working);
    gtk_widget_set_can_target(page, shown);
    gtk_widget_queue_allocate(GTK_WIDGET(self));
    gtk_widget_queue_draw(GTK_WIDGET(self));
}

GtkWidget *pluto_pages_new(void) {
    return GTK_WIDGET(g_object_new(PLUTO_TYPE_PAGES, NULL));
}

void pluto_pages_add(PlutoPages *self, GtkWidget *page) {
    gtk_widget_set_child_visible(page, FALSE);
    gtk_widget_set_can_target(page, FALSE);
    gtk_widget_set_parent(page, GTK_WIDGET(self));
}

void pluto_pages_remove(PlutoPages *self, GtkWidget *page) {
    if (self->shown == page) self->shown = NULL;
    if (self->working) g_ptr_array_remove(self->working, page);
    if (self->sizes) g_hash_table_remove(self->sizes, page);
    gtk_widget_unparent(page);
}

void pluto_pages_show(PlutoPages *self, GtkWidget *page) {
    GtkWidget *old = self->shown;
    self->shown = page;
    if (old) refresh_page(self, old);
    if (page) refresh_page(self, page);
}

void pluto_pages_set_working(PlutoPages *self, GtkWidget *page, bool on) {
    if (!self->working) return;
    g_ptr_array_remove(self->working, page);
    if (on) {
        g_ptr_array_add(self->working, page);
    }
    refresh_page(self, page);
}

void pluto_pages_set_page_size(PlutoPages *self, GtkWidget *page, int32_t w, int32_t h) {
    if (!self->sizes) return;
    if (w > 0 && h > 0) {
        PageSize *ps = (PageSize *)malloc(sizeof(PageSize));
        ps->w = w;
        ps->h = h;
        g_hash_table_replace(self->sizes, page, ps);
    } else {
        g_hash_table_remove(self->sizes, page);
    }
    gtk_widget_queue_allocate(GTK_WIDGET(self));
}
