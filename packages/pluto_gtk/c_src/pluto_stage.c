#include "pluto_gtk_internal.h"
#include <math.h>
#include <stdlib.h>

typedef struct {
    GtkWidget *widget;
    float radius;
} GlassItem;

typedef struct {
    GtkWidget *widget;
    GlassItem *glass;
    uint32_t glass_count;
    double at;
    bool open;
    double seconds;
} StageLayer;

struct _PlutoStage {
    GtkWidget parent_instance;
    GtkWidget *page;
    GArray *layers; /* StageLayer */
    bool ticking;
    int64_t last_frame;
};

G_DEFINE_FINAL_TYPE(PlutoStage, pluto_stage, GTK_TYPE_WIDGET)

static void draw_glass(GtkSnapshot *snapshot, GskRenderNode *page,
                       const graphene_rect_t *bounds, float radius) {
    const float insets[2] = { 0.0f, 3.0f };
    const double blurs[2] = { 3.0, 16.0 };

    const float s = 1.5f;
    const float r = 0.213f * (1.0f - s);
    const float g = 0.715f * (1.0f - s);
    const float b = 0.072f * (1.0f - s);
    float mat_data[16] = {
        r + s, r,     r,     0.0f,
        g,     g + s, g,     0.0f,
        b,     b,     b + s, 0.0f,
        0.0f,  0.0f,  0.0f,  1.0f
    };
    graphene_matrix_t sat;
    graphene_matrix_init_from_float(&sat, mat_data);
    graphene_vec4_t zero;
    graphene_vec4_init(&zero, 0.0f, 0.0f, 0.0f, 0.0f);
    GdkRGBA bg = { 0.12f, 0.13f, 0.33f, 1.0f };

    for (int i = 0; i < 2; i++) {
        graphene_rect_t area = *bounds;
        graphene_rect_inset(&area, insets[i], insets[i]);
        float rad = radius - insets[i];
        if (rad < 0.0f) rad = 0.0f;
        GskRoundedRect round;
        gsk_rounded_rect_init_from_rect(&round, &area, rad);

        gtk_snapshot_push_rounded_clip(snapshot, &round);
        gtk_snapshot_push_color_matrix(snapshot, &sat, &zero);
        gtk_snapshot_push_blur(snapshot, blurs[i]);

        graphene_rect_t source = area;
        float expand = (float)(-2.0 * blurs[i]);
        graphene_rect_inset(&source, expand, expand);
        gtk_snapshot_append_color(snapshot, &bg, &source);
        gtk_snapshot_push_clip(snapshot, &source);
        gtk_snapshot_append_node(snapshot, page);
        gtk_snapshot_pop(snapshot);
        gtk_snapshot_pop(snapshot);
        gtk_snapshot_pop(snapshot);
        gtk_snapshot_pop(snapshot);
    }
}

static void pluto_stage_dispose(GObject *object) {
    PlutoStage *self = PLUTO_STAGE(object);
    if (self->layers) {
        for (guint i = 0; i < self->layers->len; i++) {
            StageLayer *l = &g_array_index(self->layers, StageLayer, i);
            free(l->glass);
            l->glass = NULL;
        }
        g_array_free(self->layers, TRUE);
        self->layers = NULL;
    }
    self->page = NULL;
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(GTK_WIDGET(self))) != NULL) {
        gtk_widget_unparent(child);
    }
    G_OBJECT_CLASS(pluto_stage_parent_class)->dispose(object);
}

static void pluto_stage_measure(GtkWidget *widget, GtkOrientation orientation,
                                int for_size, int *minimum, int *natural,
                                int *minimum_baseline, int *natural_baseline) {
    (void)for_size;
    int least = (orientation == GTK_ORIENTATION_HORIZONTAL) ? 420 : 240;
    for (GtkWidget *c = gtk_widget_get_first_child(widget); c != NULL;
         c = gtk_widget_get_next_sibling(c)) {
        int m = 0, n = 0;
        gtk_widget_measure(c, orientation, -1, &m, &n, NULL, NULL);
    }
    if (minimum) *minimum = least;
    if (natural) *natural = least;
    if (minimum_baseline) *minimum_baseline = -1;
    if (natural_baseline) *natural_baseline = -1;
}

static void pluto_stage_size_allocate(GtkWidget *widget, int width, int height, int baseline) {
    (void)baseline;
    for (GtkWidget *c = gtk_widget_get_first_child(widget); c != NULL;
         c = gtk_widget_get_next_sibling(c)) {
        if (gtk_widget_should_layout(c)) {
            gtk_widget_allocate(c, width, height, -1, NULL);
        }
    }
}

static void pluto_stage_snapshot(GtkWidget *widget, GtkSnapshot *snapshot) {
    PlutoStage *self = PLUTO_STAGE(widget);
    if (!self->page) return;

    GtkSnapshot *drawing = gtk_snapshot_new();
    gtk_widget_snapshot_child(widget, self->page, drawing);
    GskRenderNode *page_node = gtk_snapshot_free_to_node(drawing);
    if (page_node) {
        gtk_snapshot_append_node(snapshot, page_node);
    }

    if (self->layers) {
        for (guint i = 0; i < self->layers->len; i++) {
            StageLayer *layer = &g_array_index(self->layers, StageLayer, i);
            if (layer->at <= 0.0 || !gtk_widget_get_visible(layer->widget)) {
                continue;
            }
            double inv = 1.0 - layer->at;
            double eased = 1.0 - inv * inv * inv;
            gtk_snapshot_save(snapshot);
            graphene_point_t pt = GRAPHENE_POINT_INIT(0.0f, (float)(-8.0 * (1.0 - eased)));
            gtk_snapshot_translate(snapshot, &pt);
            gtk_snapshot_push_opacity(snapshot, eased);
            if (page_node) {
                for (uint32_t j = 0; j < layer->glass_count; j++) {
                    GtkWidget *gw = layer->glass[j].widget;
                    graphene_rect_t b;
                    if (gtk_widget_get_mapped(gw) && gtk_widget_compute_bounds(gw, widget, &b)) {
                        draw_glass(snapshot, page_node, &b, layer->glass[j].radius);
                    }
                }
            }
            gtk_widget_snapshot_child(widget, layer->widget, snapshot);
            gtk_snapshot_pop(snapshot);
            gtk_snapshot_restore(snapshot);
        }
    }
    if (page_node) {
        gsk_render_node_unref(page_node);
    }
}

static void pluto_stage_class_init(PlutoStageClass *klass) {
    G_OBJECT_CLASS(klass)->dispose = pluto_stage_dispose;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    wc->measure = pluto_stage_measure;
    wc->size_allocate = pluto_stage_size_allocate;
    wc->snapshot = pluto_stage_snapshot;
}

static void pluto_stage_init(PlutoStage *self) {
    self->layers = g_array_new(FALSE, TRUE, sizeof(StageLayer));
    self->page = NULL;
    self->ticking = false;
    self->last_frame = 0;
}

static gboolean pluto_stage_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer user_data) {
    (void)user_data;
    PlutoStage *self = PLUTO_STAGE(widget);
    int64_t now = gdk_frame_clock_get_frame_time(clock);
    int64_t last = self->last_frame;
    self->last_frame = now;
    double passed = 0.0;
    if (last != 0) {
        passed = (double)(now - last) / 1e6;
        if (passed > 0.05) passed = 0.05;
        if (passed < 0.0) passed = 0.0;
    }
    bool moving = false;
    if (self->layers) {
        for (guint i = 0; i < self->layers->len; i++) {
            StageLayer *layer = &g_array_index(self->layers, StageLayer, i);
            double to = layer->open ? 1.0 : 0.0;
            double at = layer->at;
            if (at == to) {
                gtk_widget_set_visible(layer->widget, layer->open);
                continue;
            }
            double step = (layer->seconds > 0.0) ? (passed / layer->seconds) : 1.0;
            double next = (to > at) ? fmin(at + step, 1.0) : fmax(at - step, 0.0);
            layer->at = next;
            if (next == to) {
                gtk_widget_set_visible(layer->widget, layer->open);
            } else {
                moving = true;
            }
        }
    }
    gtk_widget_queue_draw(widget);
    if (moving) {
        return G_SOURCE_CONTINUE;
    }
    self->ticking = false;
    return G_SOURCE_REMOVE;
}

GtkWidget *pluto_stage_new(GtkWidget *page) {
    PlutoStage *self = g_object_new(PLUTO_TYPE_STAGE, NULL);
    self->page = page;
    gtk_widget_set_parent(page, GTK_WIDGET(self));
    return GTK_WIDGET(self);
}

uint32_t pluto_stage_add_layer(PlutoStage *self, GtkWidget *widget,
                               GtkWidget **glass_widgets, const float *radii,
                               uint32_t glass_count, double seconds) {
    gtk_widget_set_visible(widget, FALSE);
    gtk_widget_set_parent(widget, GTK_WIDGET(self));
    StageLayer layer;
    layer.widget = widget;
    layer.glass_count = glass_count;
    layer.glass = NULL;
    if (glass_count > 0) {
        layer.glass = (GlassItem *)malloc(sizeof(GlassItem) * glass_count);
        for (uint32_t i = 0; i < glass_count; i++) {
            layer.glass[i].widget = glass_widgets[i];
            layer.glass[i].radius = radii[i];
        }
    }
    layer.at = 0.0;
    layer.open = false;
    layer.seconds = seconds;
    uint32_t id = (uint32_t)self->layers->len;
    g_array_append_val(self->layers, layer);
    return id;
}

void pluto_stage_set_open(PlutoStage *self, uint32_t layer_id, bool open) {
    if (!self->layers || layer_id >= self->layers->len) return;
    StageLayer *layer = &g_array_index(self->layers, StageLayer, layer_id);
    if (layer->open == open) return;
    layer->open = open;
    gtk_widget_set_can_target(layer->widget, open);
    if (open) {
        gtk_widget_set_visible(layer->widget, TRUE);
    }
    GtkSettings *settings = gtk_settings_get_default();
    gboolean animate = TRUE;
    if (settings) {
        g_object_get(settings, "gtk-enable-animations", &animate, NULL);
    }
    if (!animate || !gtk_widget_get_mapped(GTK_WIDGET(self))) {
        layer->at = open ? 1.0 : 0.0;
        gtk_widget_set_visible(layer->widget, open);
        gtk_widget_queue_draw(GTK_WIDGET(self));
        return;
    }
    if (!self->ticking) {
        self->ticking = true;
        self->last_frame = 0;
        gtk_widget_add_tick_callback(GTK_WIDGET(self), pluto_stage_tick, NULL, NULL);
    }
}

bool pluto_stage_is_open(PlutoStage *self, uint32_t layer_id) {
    if (!self->layers || layer_id >= self->layers->len) return false;
    StageLayer *layer = &g_array_index(self->layers, StageLayer, layer_id);
    return layer->open;
}
