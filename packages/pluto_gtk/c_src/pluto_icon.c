#include "pluto_gtk_internal.h"

struct _PlutoIcon {
    GtkWidget parent_instance;
    GskPath *path;
};

G_DEFINE_FINAL_TYPE(PlutoIcon, pluto_icon, GTK_TYPE_WIDGET)

static void pluto_icon_dispose(GObject *object) {
    PlutoIcon *self = PLUTO_ICON(object);
    if (self->path) {
        gsk_path_unref(self->path);
        self->path = NULL;
    }
    G_OBJECT_CLASS(pluto_icon_parent_class)->dispose(object);
}

static void pluto_icon_measure(GtkWidget *widget, GtkOrientation orientation,
                               int for_size, int *minimum, int *natural,
                               int *minimum_baseline, int *natural_baseline) {
    (void)widget;
    (void)orientation;
    (void)for_size;
    if (minimum) *minimum = 16;
    if (natural) *natural = 16;
    if (minimum_baseline) *minimum_baseline = -1;
    if (natural_baseline) *natural_baseline = -1;
}

static void pluto_icon_snapshot(GtkWidget *widget, GtkSnapshot *snapshot) {
    PlutoIcon *self = PLUTO_ICON(widget);
    if (!self->path) return;
    float w = (float)gtk_widget_get_width(widget);
    float h = (float)gtk_widget_get_height(widget);
    float m = w < h ? w : h;
    float scale = m / 16.0f;
    graphene_point_t pt = GRAPHENE_POINT_INIT((w - 16.0f * scale) / 2.0f, (h - 16.0f * scale) / 2.0f);
    gtk_snapshot_translate(snapshot, &pt);
    gtk_snapshot_scale(snapshot, scale, scale);
    GskStroke *stroke = gsk_stroke_new(1.6f);
    gsk_stroke_set_line_cap(stroke, GSK_LINE_CAP_ROUND);
    gsk_stroke_set_line_join(stroke, GSK_LINE_JOIN_ROUND);
    GdkRGBA color;
    gtk_widget_get_color(widget, &color);
    gtk_snapshot_append_stroke(snapshot, self->path, stroke, &color);
    gsk_stroke_free(stroke);
}

static void pluto_icon_class_init(PlutoIconClass *klass) {
    G_OBJECT_CLASS(klass)->dispose = pluto_icon_dispose;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    wc->measure = pluto_icon_measure;
    wc->snapshot = pluto_icon_snapshot;
    gtk_widget_class_set_accessible_role(wc, GTK_ACCESSIBLE_ROLE_PRESENTATION);
    gtk_widget_class_set_css_name(wc, "lineicon");
}

static void pluto_icon_init(PlutoIcon *self) {
    self->path = NULL;
}

GtkWidget *pluto_icon_new(const char *path_str) {
    PlutoIcon *icon = g_object_new(PLUTO_TYPE_ICON, NULL);
    gtk_widget_set_halign(GTK_WIDGET(icon), GTK_ALIGN_CENTER);
    gtk_widget_set_valign(GTK_WIDGET(icon), GTK_ALIGN_CENTER);
    pluto_icon_set_path(icon, path_str);
    return GTK_WIDGET(icon);
}

void pluto_icon_set_path(PlutoIcon *self, const char *path_str) {
    if (self->path) {
        gsk_path_unref(self->path);
        self->path = NULL;
    }
    if (path_str && path_str[0] != '\0') {
        self->path = gsk_path_parse(path_str);
    }
    gtk_widget_queue_draw(GTK_WIDGET(self));
}
