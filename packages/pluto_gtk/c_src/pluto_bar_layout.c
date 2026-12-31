#include "pluto_gtk_internal.h"

#define PLUTO_STRIP 58
#define PLUTO_EDGE 10
#define PLUTO_ISLAND 40
#define PLUTO_GAP 10

struct _PlutoBarLayout {
    GtkLayoutManager parent_instance;
};

G_DEFINE_FINAL_TYPE(PlutoBarLayout, pluto_bar_layout, GTK_TYPE_LAYOUT_MANAGER)

static void pluto_bar_layout_measure(GtkLayoutManager *layout, GtkWidget *widget,
                                     GtkOrientation orientation, int for_size,
                                     int *minimum, int *natural,
                                     int *minimum_baseline, int *natural_baseline) {
    (void)layout;
    (void)widget;
    (void)for_size;
    int v = (orientation == GTK_ORIENTATION_VERTICAL) ? PLUTO_STRIP : 0;
    if (minimum) *minimum = v;
    if (natural) *natural = v;
    if (minimum_baseline) *minimum_baseline = -1;
    if (natural_baseline) *natural_baseline = -1;
}

static void pluto_bar_layout_allocate(GtkLayoutManager *layout, GtkWidget *bar,
                                      int width, int height, int baseline) {
    (void)layout;
    (void)height;
    (void)baseline;
    GtkWidget *parts[3] = { NULL, NULL, NULL };
    int count = 0;
    for (GtkWidget *c = gtk_widget_get_first_child(bar); c != NULL && count < 3;
         c = gtk_widget_get_next_sibling(c)) {
        parts[count++] = c;
    }
    if (count != 3) return;
    GtkWidget *left = parts[0];
    GtkWidget *center = parts[1];
    GtkWidget *right = parts[2];

    int l_min = 0, l = 0, r_min = 0, r = 0, least = 0, c_nat = 0;
    gtk_widget_measure(left, GTK_ORIENTATION_HORIZONTAL, -1, &l_min, &l, NULL, NULL);
    gtk_widget_measure(right, GTK_ORIENTATION_HORIZONTAL, -1, &r_min, &r, NULL, NULL);
    gtk_widget_measure(center, GTK_ORIENTATION_HORIZONTAL, -1, &least, &c_nat, NULL, NULL);

    int side = (l > r ? l : r) + PLUTO_EDGE + PLUTO_GAP;
    int min_center = least > 360 ? least : 360;
    int x, w;
    if (width - 2 * side >= min_center) {
        w = width - 2 * side;
        if (w > 720) w = 720;
        x = (width - w) / 2;
    } else {
        x = l + PLUTO_EDGE + PLUTO_GAP;
        w = width - x - r - PLUTO_EDGE - PLUTO_GAP;
        if (w < least) w = least;
    }
    GdkRectangle rl = { PLUTO_EDGE, PLUTO_EDGE, l, PLUTO_ISLAND };
    GdkRectangle rc = { x, PLUTO_EDGE, w, PLUTO_ISLAND };
    int rx = width - PLUTO_EDGE - r;
    if (rx < x + w + PLUTO_GAP) rx = x + w + PLUTO_GAP;
    GdkRectangle rr = { rx, PLUTO_EDGE, r, PLUTO_ISLAND };

    gtk_widget_size_allocate(left, &rl, -1);
    gtk_widget_size_allocate(center, &rc, -1);
    gtk_widget_size_allocate(right, &rr, -1);
}

static void pluto_bar_layout_class_init(PlutoBarLayoutClass *klass) {
    GtkLayoutManagerClass *lc = GTK_LAYOUT_MANAGER_CLASS(klass);
    lc->measure = pluto_bar_layout_measure;
    lc->allocate = pluto_bar_layout_allocate;
}

static void pluto_bar_layout_init(PlutoBarLayout *self) {
    (void)self;
}

GtkLayoutManager *pluto_bar_layout_new(void) {
    return GTK_LAYOUT_MANAGER(g_object_new(PLUTO_TYPE_BAR_LAYOUT, NULL));
}
