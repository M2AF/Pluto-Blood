#ifndef PLUTO_GTK_INTERNAL_H
#define PLUTO_GTK_INTERNAL_H

#include <gtk/gtk.h>
#include <webkit/webkit.h>
#include <libsoup/soup.h>
#include <stdint.h>
#include <stdbool.h>

/* Custom GTK4 widget types matching upstream Pluto Linux */

#define PLUTO_TYPE_STAGE (pluto_stage_get_type())
G_DECLARE_FINAL_TYPE(PlutoStage, pluto_stage, PLUTO, STAGE, GtkWidget)

GtkWidget *pluto_stage_new(GtkWidget *page);
uint32_t pluto_stage_add_layer(PlutoStage *self, GtkWidget *widget,
                               GtkWidget **glass_widgets, const float *radii,
                               uint32_t glass_count, double seconds);
void pluto_stage_set_open(PlutoStage *self, uint32_t layer_id, bool open);
bool pluto_stage_is_open(PlutoStage *self, uint32_t layer_id);

#define PLUTO_TYPE_PAGES (pluto_pages_get_type())
G_DECLARE_FINAL_TYPE(PlutoPages, pluto_pages, PLUTO, PAGES, GtkWidget)

GtkWidget *pluto_pages_new(void);
void pluto_pages_add(PlutoPages *self, GtkWidget *page);
void pluto_pages_remove(PlutoPages *self, GtkWidget *page);
void pluto_pages_show(PlutoPages *self, GtkWidget *page);
void pluto_pages_set_working(PlutoPages *self, GtkWidget *page, bool on);
void pluto_pages_set_page_size(PlutoPages *self, GtkWidget *page, int32_t w, int32_t h);

#define PLUTO_TYPE_BAR_LAYOUT (pluto_bar_layout_get_type())
G_DECLARE_FINAL_TYPE(PlutoBarLayout, pluto_bar_layout, PLUTO, BAR_LAYOUT, GtkLayoutManager)

GtkLayoutManager *pluto_bar_layout_new(void);

#define PLUTO_TYPE_ICON (pluto_icon_get_type())
G_DECLARE_FINAL_TYPE(PlutoIcon, pluto_icon, PLUTO, ICON, GtkWidget)

GtkWidget *pluto_icon_new(const char *path_str);
void pluto_icon_set_path(PlutoIcon *self, const char *path_str);

#endif
