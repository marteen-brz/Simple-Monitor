#include "window.h"

#include <string.h>

#include "apps.h"
#include "rows.h"
#include "sampler.h"
#include "settings.h"
#include "theme.h"

/* Column widths at the normal text size of 16; they grow and shrink with it. */
static const int WIDTHS[] = { 88, 100, 108 };

/*
 * A slot is one position in the list, not one process. Slots stay where they are and only
 * change what they show, so an update never moves the scroll position or rebuilds widgets.
 */
#define TM_TYPE_SLOT (tm_slot_get_type())
G_DECLARE_FINAL_TYPE(TmSlot, tm_slot, TM, SLOT, GObject)

struct _TmSlot
{
    GObject parent;
    TmRow *row;     /* borrowed from Window.rows */
};

G_DEFINE_FINAL_TYPE(TmSlot, tm_slot, G_TYPE_OBJECT)

static guint slot_changed;

static void tm_slot_class_init(TmSlotClass *class)
{
    slot_changed = g_signal_new("changed", G_TYPE_FROM_CLASS(class), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                G_TYPE_NONE, 0);
}

static void tm_slot_init(TmSlot *slot)
{
    (void) slot;
}

typedef enum
{
    PAGE_PROCESSES, PAGE_DETAILS, PAGE_ENERGY, PAGE_HISTORY, PAGE_USERS,
    PAGE_SUMMARY, PAGE_CPU, PAGE_MEMORY, PAGE_DISK, PAGE_NETWORK, PAGE_GPU, PAGE_TEMPERATURE,
    PAGE_STARTUP, PAGE_SERVICES, N_PAGES
} Page;

static const struct
{
    const char *title;
    const char *icon;
    const char *heading;    /* shown above this item */
} PAGES[N_PAGES] =
{
    [PAGE_PROCESSES] = { "Processes", "tm-processes-symbolic", NULL },
    [PAGE_DETAILS] = { "Details", "tm-details-symbolic", NULL },
    [PAGE_ENERGY] = { "Energy", "tm-energy-symbolic", NULL },
    [PAGE_HISTORY] = { "App history", "tm-history-symbolic", NULL },
    [PAGE_USERS] = { "Users", "tm-users-symbolic", NULL },
    [PAGE_SUMMARY] = { "Summary", "tm-summary-symbolic", "Resources" },
    [PAGE_CPU] = { "CPU", "tm-cpu-symbolic", NULL },
    [PAGE_MEMORY] = { "Memory", "tm-memory-symbolic", NULL },
    [PAGE_DISK] = { "Disk", "tm-disk-symbolic", NULL },
    [PAGE_NETWORK] = { "Network", "tm-network-symbolic", NULL },
    [PAGE_GPU] = { "GPU", "tm-gpu-symbolic", NULL },
    [PAGE_TEMPERATURE] = { "Temperature", "tm-temperature-symbolic", NULL },
    [PAGE_STARTUP] = { "Startup apps", "tm-startup-symbolic", "System" },
    [PAGE_SERVICES] = { "Services", "tm-services-symbolic", NULL },
};

typedef struct
{
    TmConfig *config;
    GtkWidget *window;
    GtkWidget *settings;        /* the shade over the window with the card on it */
    GtkWidget *settings_card;
    GtkWidget *root;
    GtkWidget *paned;
    GtkWidget *sidebar;
    GtkWidget *sidebar_top;
    GtkWidget *bar;
    GtkWidget *lights;
    GtkWidget *sidebar_button;
    GtkWidget *values[N_PAGES];
    GtkWidget *items[N_PAGES];
    GtkWidget *title;
    GtkWidget *count;
    GtkWidget *stack;
    GtkWidget *find;
    GtkWidget *entry;
    GtkWidget *list;
    GtkWidget *list_stack;
    GtkWidget *headers[4];

    GListStore *store;
    GtkSingleSelection *selection;
    GPtrArray *rows;
    char *selected;             /* key of the selected line */
    gboolean updating;

    TmSampler *sampler;
    TmSnapshot *snapshot;
    TmApps *apps;
    gboolean reading;
    gboolean paused;
    guint timer;
    GCancellable *cancel;

    Page page;
    TmSort sort;
    gboolean descending;
    char *search;
    GHashTable *open;
    GHashTable *hold;
} Window;

static void refresh(Window *self);
static void update_status(Window *self);

/* ---- Text ---- */

static void format_bytes(char *buf, gsize size, double bytes, const char *after)
{
    static const char *const units[] = { "KB", "MB", "GB", "TB" };
    int unit = 0;

    bytes /= 1024;
    while (bytes >= 1000 && unit < 3)
    {
        bytes /= 1024;
        unit++;
    }
    g_snprintf(buf, size, bytes < 9.95 && unit ? "%.1f %s%s" : "%.0f %s%s", bytes, units[unit], after);
}

static void format_bits(char *buf, gsize size, double bits)
{
    if (bits < 1e6)
    {
        g_snprintf(buf, size, "%.0f Kbps", bits / 1e3);
    }
    else
    {
        g_snprintf(buf, size, "%.1f Mbps", bits / 1e6);
    }
}

static void set_text(GtkWidget *label, const char *text)
{
    if (strcmp(gtk_label_get_text(GTK_LABEL(label)), text) != 0)
    {
        gtk_label_set_text(GTK_LABEL(label), text);
    }
}

static void set_class(GtkWidget *widget, const char *name, gboolean on)
{
    if (on)
    {
        gtk_widget_add_css_class(widget, name);
    }
    else
    {
        gtk_widget_remove_css_class(widget, name);
    }
}

static GtkWidget *icon_button(const char *icon, const char *label, const char *class)
{
    GtkWidget *button = gtk_button_new_from_icon_name(icon);

    gtk_widget_add_css_class(button, class);
    gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(button, label);
    gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
    return button;
}

static int column_width(const Window *self, int column)
{
    return WIDTHS[column] * self->config->text_size / 16;
}

/* ---- One line of the list ---- */

typedef struct
{
    Window *window;
    GtkListItem *item;
    GtkWidget *box;
    GtkWidget *indent;
    GtkWidget *expander;
    GtkWidget *icon;
    GtkWidget *name;
    GtkWidget *number;
    GtkWidget *cells[3];
    GtkWidget *holders[3];
    GIcon *shown;       /* borrowed, only compared */
} Line;

static void set_cell(GtkWidget *cell, const char *text, double heat, gboolean quiet)
{
    static const char *const levels[] = { "h1", "h2", "h3", "h4" };
    int level = heat < .1 ? -1 : heat < .3 ? 0 : heat < .55 ? 1 : heat < .8 ? 2 : 3;

    set_text(cell, text);
    for (int i = 0; i < 4; i++)
    {
        set_class(cell, levels[i], i == level);
    }
    set_class(cell, "quiet", quiet);
}

static void show_row(Line *line)
{
    TmSlot *slot = gtk_list_item_get_item(line->item);
    TmRow *row = slot ? slot->row : NULL;
    char text[32];
    gboolean section;

    if (!row)
    {
        return;
    }
    section = row->kind == TM_ROW_SECTION;
    set_class(line->box, "section", section);
    set_text(line->name, row->name);
    gtk_widget_set_size_request(line->indent, row->level * 24, -1);
    gtk_widget_set_visible(line->indent, row->level > 0);
    gtk_widget_set_opacity(line->expander, row->expandable ? 1 : 0);
    gtk_widget_set_sensitive(line->expander, row->expandable);
    gtk_button_set_icon_name(GTK_BUTTON(line->expander), row->open ? "tm-collapse-symbolic" : "tm-expand-symbolic");
    gtk_list_item_set_selectable(line->item, !section);

    gtk_widget_set_visible(line->icon, !section);
    if (row->icon != line->shown || !row->icon)
    {
        gboolean found = row->icon && gtk_icon_theme_has_gicon(
            gtk_icon_theme_get_for_display(gtk_widget_get_display(line->icon)), row->icon);

        if (found)
        {
            gtk_image_set_from_gicon(GTK_IMAGE(line->icon), row->icon);
        }
        else
        {
            gtk_image_set_from_icon_name(GTK_IMAGE(line->icon), "tm-process-symbolic");
        }
        set_class(line->icon, "app", found);
        line->shown = row->icon;
    }
    gtk_widget_set_visible(line->number, section);
    for (int i = 0; i < 3; i++)
    {
        gtk_widget_set_visible(line->cells[i], !section);
        gtk_widget_set_size_request(line->holders[i], column_width(line->window, i), -1);
    }
    if (section)
    {
        g_snprintf(text, sizeof text, "%d", row->count);
        set_text(line->number, text);
        return;
    }
    g_snprintf(text, sizeof text, "%.1f %%", row->cpu);
    set_cell(line->cells[0], text, row->cpu / 25, row->cpu < .05);
    if (row->mem)
    {
        format_bytes(text, sizeof text, (double) row->mem, "");
    }
    else
    {
        g_strlcpy(text, "–", sizeof text);
    }
    set_cell(line->cells[1], text, (double) row->mem / (3.0 * 1024 * 1024 * 1024), !row->mem);
    if (row->disk >= 1024)
    {
        format_bytes(text, sizeof text, row->disk, "/s");
    }
    else
    {
        g_strlcpy(text, "–", sizeof text);
    }
    set_cell(line->cells[2], text, row->disk / (20.0 * 1024 * 1024), row->disk < 1024);
    gtk_widget_set_tooltip_text(line->cells[2],
                                row->io_known ? NULL : "Disk use of other users' processes needs administrator rights");
}

static void toggle_row(Window *self, const TmRow *row)
{
    if (!row->expandable || self->search)
    {
        return;
    }
    if (!g_hash_table_remove(self->open, row->key))
    {
        g_hash_table_add(self->open, g_strdup(row->key));
    }
    g_clear_pointer(&self->hold, g_hash_table_unref);
    refresh(self);
}

static void on_expander(GtkButton *button, gpointer data)
{
    Line *line = data;
    TmSlot *slot = gtk_list_item_get_item(line->item);

    (void) button;
    if (slot && slot->row)
    {
        toggle_row(line->window, slot->row);
    }
}

static void on_line_setup(GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data)
{
    Line *line = g_new0(Line, 1);
    GtkWidget *name = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);

    (void) factory;
    line->window = data;
    line->item = item;
    line->box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(line->box, "line");
    line->indent = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_append(GTK_BOX(line->box), line->indent);

    gtk_widget_add_css_class(name, "name");
    gtk_widget_set_hexpand(name, TRUE);
    line->expander = gtk_button_new_from_icon_name("tm-expand-symbolic");
    gtk_widget_add_css_class(line->expander, "expander");
    gtk_widget_set_valign(line->expander, GTK_ALIGN_CENTER);
    gtk_widget_set_focusable(line->expander, FALSE);
    g_signal_connect(line->expander, "clicked", G_CALLBACK(on_expander), line);
    line->icon = gtk_image_new_from_icon_name("tm-process-symbolic");
    gtk_widget_add_css_class(line->icon, "icon");
    gtk_widget_set_size_request(line->icon, 22, -1);
    line->name = gtk_label_new("");
    gtk_widget_add_css_class(line->name, "label");
    gtk_label_set_ellipsize(GTK_LABEL(line->name), PANGO_ELLIPSIZE_END);
    gtk_label_set_xalign(GTK_LABEL(line->name), 0);
    line->number = gtk_label_new("");
    gtk_widget_add_css_class(line->number, "number");
    gtk_box_append(GTK_BOX(name), line->expander);
    gtk_box_append(GTK_BOX(name), line->icon);
    gtk_box_append(GTK_BOX(name), line->name);
    gtk_box_append(GTK_BOX(name), line->number);
    gtk_box_append(GTK_BOX(line->box), name);

    for (int i = 0; i < 3; i++)
    {
        GtkWidget *holder = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);

        line->cells[i] = gtk_label_new("");
        gtk_widget_add_css_class(line->cells[i], "cell");
        gtk_widget_set_halign(line->cells[i], GTK_ALIGN_END);
        gtk_widget_set_valign(line->cells[i], GTK_ALIGN_CENTER);
        gtk_widget_set_hexpand(line->cells[i], TRUE);
        gtk_widget_set_hexpand(holder, FALSE);
        line->holders[i] = holder;
        gtk_box_append(GTK_BOX(holder), line->cells[i]);
        gtk_box_append(GTK_BOX(line->box), holder);
    }
    gtk_list_item_set_child(item, line->box);
    g_object_set_data_full(G_OBJECT(item), "line", line, g_free);
}

static void on_line_bind(GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data)
{
    Line *line = g_object_get_data(G_OBJECT(item), "line");

    (void) factory;
    (void) data;
    g_signal_connect_swapped(gtk_list_item_get_item(item), "changed", G_CALLBACK(show_row), line);
    show_row(line);
}

static void on_line_unbind(GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data)
{
    (void) factory;
    (void) data;
    g_signal_handlers_disconnect_by_data(gtk_list_item_get_item(item), g_object_get_data(G_OBJECT(item), "line"));
}

/* ---- Showing a reading ---- */

static void show_list(Window *self)
{
    TmRowOptions options = { self->sort, self->descending, self->search, self->open, self->hold };
    GPtrArray *rows = tm_rows_build(self->snapshot, self->apps, &options);
    GPtrArray *old = self->rows;
    guint have = g_list_model_get_n_items(G_LIST_MODEL(self->store));
    guint selected = GTK_INVALID_LIST_POSITION;

    self->updating = TRUE;
    self->rows = rows;
    for (guint i = 0; i < MIN(have, rows->len); i++)
    {
        g_autoptr(TmSlot) slot = g_list_model_get_item(G_LIST_MODEL(self->store), i);

        slot->row = g_ptr_array_index(rows, i);
        g_signal_emit(slot, slot_changed, 0);
    }
    if (have > rows->len)
    {
        g_list_store_splice(self->store, rows->len, have - rows->len, NULL, 0);
    }
    for (guint i = have; i < rows->len; i++)
    {
        g_autoptr(TmSlot) slot = g_object_new(TM_TYPE_SLOT, NULL);

        slot->row = g_ptr_array_index(rows, i);
        g_list_store_append(self->store, slot);
    }
    for (guint i = 0; self->selected && i < rows->len; i++)
    {
        if (g_str_equal(((TmRow *) g_ptr_array_index(rows, i))->key, self->selected))
        {
            selected = i;
            break;
        }
    }
    gtk_single_selection_set_selected(self->selection, selected);
    gtk_stack_set_visible_child_name(GTK_STACK(self->list_stack), rows->len ? "list" : "empty");
    self->updating = FALSE;
    g_clear_pointer(&old, g_ptr_array_unref);
}

static void show_values(Window *self)
{
    const TmSnapshot *now = self->snapshot;
    char text[32];

    g_snprintf(text, sizeof text, "%u", now->procs->len);
    set_text(self->values[PAGE_PROCESSES], text);
    g_snprintf(text, sizeof text, "%.0f%%", now->cpu);
    set_text(self->values[PAGE_CPU], text);
    g_snprintf(text, sizeof text, "%.0f%%", now->mem_total ? 100.0 * (double) now->mem_used / (double) now->mem_total : 0);
    set_text(self->values[PAGE_MEMORY], text);
    format_bytes(text, sizeof text, now->disk, "/s");
    set_text(self->values[PAGE_DISK], text);
    format_bits(text, sizeof text, now->net);
    set_text(self->values[PAGE_NETWORK], text);
    if (now->gpu >= 0)
    {
        g_snprintf(text, sizeof text, "%.0f%%", now->gpu);
        set_text(self->values[PAGE_GPU], text);
    }
    if (now->temp > 0)
    {
        g_snprintf(text, sizeof text, "%.0f °%c", self->config->fahrenheit ? now->temp * 1.8 + 32 : now->temp,
                   self->config->fahrenheit ? 'F' : 'C');
        set_text(self->values[PAGE_TEMPERATURE], text);
        set_class(self->values[PAGE_TEMPERATURE], "warm", now->temp >= 72 && now->temp < 88);
        set_class(self->values[PAGE_TEMPERATURE], "hot", now->temp >= 88);
    }
}

static void update_status(Window *self)
{
    char text[64] = "";

    if (self->paused)
    {
        g_strlcpy(text, "Paused", sizeof text);
    }
    else if (self->page == PAGE_PROCESSES && self->hold && self->sort != TM_SORT_NAME)
    {
        g_strlcpy(text, "Order held while pointing", sizeof text);
    }
    else if (self->page == PAGE_PROCESSES && self->snapshot)
    {
        g_snprintf(text, sizeof text, "%u processes", self->snapshot->procs->len);
    }
    set_text(self->count, text);
}

static void refresh(Window *self)
{
    if (self->snapshot)
    {
        show_values(self);
        show_list(self);
    }
    update_status(self);
}

/* The reading runs in its own thread, so a slow /proc never makes the window stutter. */
static void read_in_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void) source;
    (void) cancel;
    g_task_return_pointer(task, tm_sampler_read(data), (GDestroyNotify) tm_snapshot_free);
}

static void on_read(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GError) error = NULL;
    TmSnapshot *snapshot = g_task_propagate_pointer(G_TASK(result), &error);
    Window *self = data;

    (void) source;
    if (!snapshot)
    {
        return;     /* cancelled: the window is gone */
    }
    self->reading = FALSE;
    g_clear_pointer(&self->snapshot, tm_snapshot_free);
    self->snapshot = snapshot;
    refresh(self);
}

static gboolean on_tick(gpointer data)
{
    Window *self = data;

    if (!self->paused && !self->reading)
    {
        g_autoptr(GTask) task = g_task_new(NULL, self->cancel, on_read, self);

        self->reading = TRUE;
        g_task_set_task_data(task, self->sampler, NULL);
        g_task_run_in_thread(task, read_in_thread);
    }
    return G_SOURCE_CONTINUE;
}

static void start_timer(Window *self)
{
    g_clear_handle_id(&self->timer, g_source_remove);
    self->timer = g_timeout_add((guint) self->config->interval, on_tick, self);
}

/* ---- Settings ---- */

static void on_settings_changed(gpointer data)
{
    Window *self = data;

    tm_theme_apply(self->config);
    for (int i = 0; i < 3; i++)
    {
        gtk_widget_set_size_request(self->headers[i + 1], column_width(self, i), -1);
    }
    start_timer(self);
    refresh(self);
}

static void show_settings(Window *self, gboolean show)
{
    gtk_widget_set_visible(self->settings, show);
    /* what lies under the shade must not react while the settings are open */
    gtk_widget_set_can_focus(self->paned, !show);
    gtk_widget_set_can_target(self->paned, !show);
    if (show)
    {
        gtk_widget_child_focus(self->settings_card, GTK_DIR_TAB_FORWARD);
        gtk_window_set_focus_visible(GTK_WINDOW(self->window), FALSE);
    }
    else
    {
        gtk_widget_grab_focus(self->list);
    }
}

static void on_settings_closed(gpointer data)
{
    show_settings(data, FALSE);
}

static void on_settings_clicked(Window *self)
{
    show_settings(self, TRUE);
}

/* A click on the shade, beside the card, closes the settings. */
static void on_shade(GtkGestureClick *click, int count, double x, double y, gpointer data)
{
    Window *self = data;
    GtkWidget *hit = gtk_widget_pick(self->settings, x, y, GTK_PICK_DEFAULT);

    (void) click;
    (void) count;
    if (!hit || !(hit == self->settings_card || gtk_widget_is_ancestor(hit, self->settings_card)))
    {
        show_settings(self, FALSE);
    }
}

/* Keeps the card within 900 x 660 and 24 pixels away from the window's edges. */
static gboolean place_card(GtkOverlay *overlay, GtkWidget *widget, GdkRectangle *at, gpointer data)
{
    int width = gtk_widget_get_width(GTK_WIDGET(overlay));
    int height = gtk_widget_get_height(GTK_WIDGET(overlay));

    (void) data;
    if (!gtk_widget_has_css_class(widget, "settings"))
    {
        return FALSE;
    }
    at->width = MIN(900, width - 48);
    at->height = MIN(660, height - 48);
    at->x = (width - at->width) / 2;
    at->y = (height - at->height) / 2;
    return TRUE;
}

static GtkWidget *build_settings(Window *self)
{
    GtkWidget *shade = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    GtkGesture *click = gtk_gesture_click_new();

    self->settings = gtk_overlay_new();
    gtk_widget_add_css_class(shade, "scrim");
    gtk_overlay_set_child(GTK_OVERLAY(self->settings), shade);
    self->settings_card = tm_settings_new(self->config, on_settings_changed, on_settings_closed, self);
    gtk_overlay_add_overlay(GTK_OVERLAY(self->settings), self->settings_card);
    g_signal_connect(self->settings, "get-child-position", G_CALLBACK(place_card), NULL);
    g_signal_connect(click, "pressed", G_CALLBACK(on_shade), self);
    gtk_widget_add_controller(self->settings, GTK_EVENT_CONTROLLER(click));
    gtk_widget_set_visible(self->settings, FALSE);
    return self->settings;
}

/* ---- List: selecting, sorting, keyboard ---- */

static void on_selected(Window *self)
{
    TmSlot *slot;

    if (self->updating)
    {
        return;
    }
    slot = gtk_single_selection_get_selected_item(self->selection);
    g_free(self->selected);
    self->selected = slot && slot->row ? g_strdup(slot->row->key) : NULL;
}

static void on_activate(GtkListView *list, guint position, gpointer data)
{
    Window *self = data;

    (void) list;
    if (position < self->rows->len)
    {
        toggle_row(self, g_ptr_array_index(self->rows, position));
    }
}

static void show_sorting(Window *self)
{
    for (int i = 0; i < 4; i++)
    {
        GtkWidget *image = g_object_get_data(G_OBJECT(self->headers[i]), "image");
        gboolean on = i == (int) self->sort;

        set_class(self->headers[i], "sorted", on);
        gtk_widget_set_visible(image, on);
        gtk_image_set_from_icon_name(GTK_IMAGE(image), self->descending ? "tm-down-symbolic" : "tm-up-symbolic");
    }
}

static void on_header(GtkButton *button, gpointer data)
{
    Window *self = data;
    TmSort sort = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "sort"));

    self->descending = sort == self->sort ? !self->descending : sort != TM_SORT_NAME;
    self->sort = sort;
    g_clear_pointer(&self->hold, g_hash_table_unref);
    show_sorting(self);
    refresh(self);
}

/* While the pointer is on the list, lines keep their place, so a click lands where it was aimed. */
static void on_pointer_enter(GtkEventControllerMotion *motion, double x, double y, gpointer data)
{
    Window *self = data;

    (void) motion;
    (void) x;
    (void) y;
    g_clear_pointer(&self->hold, g_hash_table_unref);
    if (self->rows)
    {
        self->hold = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
        for (guint i = 0; i < self->rows->len; i++)
        {
            TmRow *row = g_ptr_array_index(self->rows, i);

            g_hash_table_insert(self->hold, g_strdup(row->key), GINT_TO_POINTER((int) i + 1));
        }
    }
    update_status(self);
}

static void on_pointer_leave(GtkEventControllerMotion *motion, gpointer data)
{
    Window *self = data;

    (void) motion;
    g_clear_pointer(&self->hold, g_hash_table_unref);
    refresh(self);
}

static int selected_position(Window *self)
{
    guint at = gtk_single_selection_get_selected(self->selection);

    return at == GTK_INVALID_LIST_POSITION ? -1 : (int) at;
}

static gboolean move_selection(Window *self, int step)
{
    int at = selected_position(self);

    if (!self->rows)
    {
        return FALSE;
    }
    if (at < 0 && step < 0)
    {
        at = (int) self->rows->len;
    }
    for (at += step; at >= 0 && at < (int) self->rows->len; at += step)
    {
        if (((TmRow *) g_ptr_array_index(self->rows, at))->kind != TM_ROW_SECTION)
        {
            gtk_list_view_scroll_to(GTK_LIST_VIEW(self->list), (guint) at,
                                    GTK_LIST_SCROLL_FOCUS | GTK_LIST_SCROLL_SELECT, NULL);
            break;
        }
    }
    return TRUE;
}

static gboolean on_list_key(GtkEventControllerKey *keys, guint key, guint code, GdkModifierType state, gpointer data)
{
    Window *self = data;
    int at = selected_position(self);
    const TmRow *row = at >= 0 && self->rows ? g_ptr_array_index(self->rows, at) : NULL;

    (void) keys;
    (void) code;
    if (state & (GDK_CONTROL_MASK | GDK_ALT_MASK))
    {
        return FALSE;
    }
    switch (key)
    {
        case GDK_KEY_Down:
            return move_selection(self, 1);
        case GDK_KEY_Up:
            return move_selection(self, -1);
        case GDK_KEY_Right:
        case GDK_KEY_Left:
            if (row && row->expandable && row->open == (key == GDK_KEY_Left))
            {
                toggle_row(self, row);
            }
            return TRUE;
        default:
            return FALSE;
    }
}

/* ---- Window actions ---- */

static void set_page(Window *self, Page page)
{
    self->page = page;
    set_text(self->title, PAGES[page].title);
    gtk_stack_set_visible_child_name(GTK_STACK(self->stack), page == PAGE_PROCESSES ? "processes" : "later");
    if (!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(self->items[page])))
    {
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(self->items[page]), TRUE);
    }
    update_status(self);
}

static void on_item(GtkToggleButton *button, gpointer data)
{
    if (gtk_toggle_button_get_active(button))
    {
        set_page(data, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "page")));
    }
}

static void toggle_sidebar(Window *self)
{
    gboolean show = !gtk_widget_get_visible(self->sidebar);
    GtkWidget *from = gtk_widget_get_parent(self->lights);
    GtkWidget *to = show ? self->sidebar_top : self->bar;
    const char *label = show ? "Hide sidebar (Ctrl+B)" : "Show sidebar (Ctrl+B)";

    /* The lights and this button must stay reachable, so they move to the panel's own bar. */
    g_object_ref(self->lights);
    g_object_ref(self->sidebar_button);
    gtk_box_remove(GTK_BOX(from), self->lights);
    gtk_box_remove(GTK_BOX(from), self->sidebar_button);
    gtk_box_prepend(GTK_BOX(to), self->sidebar_button);
    gtk_box_prepend(GTK_BOX(to), self->lights);
    g_object_unref(self->lights);
    g_object_unref(self->sidebar_button);
    gtk_widget_set_visible(self->sidebar, show);
    set_class(self->root, "wide", !show);
    set_class(self->sidebar_button, "on", show);
    gtk_widget_set_margin_end(self->sidebar_button, show ? 0 : 8);
    gtk_widget_set_tooltip_text(self->sidebar_button, label);
    gtk_accessible_update_property(GTK_ACCESSIBLE(self->sidebar_button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
}

/* Ctrl+P. The title bar says "Paused" while it is on. */
static void toggle_pause(Window *self)
{
    self->paused = !self->paused;
    set_class(self->count, "warn", self->paused);
    update_status(self);
}

static void show_find(Window *self, gboolean show)
{
    if (show)
    {
        set_page(self, PAGE_PROCESSES);
        gtk_widget_set_visible(self->find, TRUE);
        gtk_widget_grab_focus(self->entry);
    }
    else
    {
        gtk_editable_set_text(GTK_EDITABLE(self->entry), "");
        gtk_widget_set_visible(self->find, FALSE);
        gtk_widget_grab_focus(self->list);
    }
}

static void on_search(GtkEditable *entry, gpointer data)
{
    Window *self = data;
    g_autofree char *text = g_strstrip(g_strdup(gtk_editable_get_text(entry)));

    g_clear_pointer(&self->search, g_free);
    g_clear_pointer(&self->hold, g_hash_table_unref);
    if (*text)
    {
        self->search = g_steal_pointer(&text);
    }
    refresh(self);
}

static gboolean on_window_key(GtkEventControllerKey *keys, guint key, guint code, GdkModifierType state, gpointer data)
{
    Window *self = data;

    (void) keys;
    (void) code;
    if (gtk_widget_get_visible(self->settings) && !((state & GDK_CONTROL_MASK) && (key == GDK_KEY_w || key == GDK_KEY_q)))
    {
        if (key == GDK_KEY_Escape)
        {
            show_settings(self, FALSE);
            return TRUE;
        }
        return FALSE;
    }
    if (state & GDK_CONTROL_MASK)
    {
        switch (key)
        {
            case GDK_KEY_f:
                show_find(self, TRUE);
                return TRUE;
            case GDK_KEY_b:
                toggle_sidebar(self);
                return TRUE;
            case GDK_KEY_comma:
                show_settings(self, TRUE);
                return TRUE;
            case GDK_KEY_p:
                toggle_pause(self);
                return TRUE;
            case GDK_KEY_w:
            case GDK_KEY_q:
                gtk_window_close(GTK_WINDOW(self->window));
                return TRUE;
            default:
                return FALSE;
        }
    }
    if ((state & GDK_ALT_MASK) && key >= GDK_KEY_1 && key <= GDK_KEY_9)
    {
        set_page(self, (Page) (key - GDK_KEY_1));
        return TRUE;
    }
    if (key == GDK_KEY_Escape && gtk_widget_get_visible(self->find))
    {
        show_find(self, FALSE);
        return TRUE;
    }
    return FALSE;
}

static void on_close(Window *self)
{
    gtk_window_close(GTK_WINDOW(self->window));
}

static void on_minimize(Window *self)
{
    gtk_window_minimize(GTK_WINDOW(self->window));
}

static void on_maximize(Window *self)
{
    if (gtk_window_is_maximized(GTK_WINDOW(self->window)))
    {
        gtk_window_unmaximize(GTK_WINDOW(self->window));
    }
    else
    {
        gtk_window_maximize(GTK_WINDOW(self->window));
    }
}

static void on_find_clicked(Window *self)
{
    show_find(self, !gtk_widget_get_visible(self->find));
}

static void on_clear(Window *self)
{
    gtk_editable_set_text(GTK_EDITABLE(self->entry), "");
    gtk_widget_grab_focus(self->entry);
}

/* ---- Building the window ---- */

static GtkWidget *build_lights(Window *self)
{
    static const struct
    {
        const char *icon;
        const char *label;
        const char *class;
        void (*action)(Window *);
    } parts[] =
    {
        { "tm-close-symbolic", "Close", "close", on_close },
        { "tm-minimize-symbolic", "Minimize", "minimize", on_minimize },
        { "tm-maximize-symbolic", "Maximize", "maximize", on_maximize },
    };
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);

    gtk_widget_add_css_class(box, "lights");
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
    for (gsize i = 0; i < G_N_ELEMENTS(parts); i++)
    {
        GtkWidget *button = icon_button(parts[i].icon, parts[i].label, "light");

        gtk_widget_add_css_class(button, parts[i].class);
        g_signal_connect_swapped(button, "clicked", G_CALLBACK(parts[i].action), self);
        gtk_box_append(GTK_BOX(box), button);
    }
    return box;
}

static GtkWidget *build_nav(Window *self)
{
    GtkWidget *scroller = gtk_scrolled_window_new();
    GtkWidget *nav = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    gtk_widget_add_css_class(nav, "nav");
    for (int i = 0; i < N_PAGES; i++)
    {
        GtkWidget *item = gtk_toggle_button_new();
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        GtkWidget *label = gtk_label_new(PAGES[i].title);

        if (PAGES[i].heading)
        {
            GtkWidget *heading = gtk_label_new(PAGES[i].heading);

            gtk_widget_add_css_class(heading, "heading");
            gtk_widget_set_halign(heading, GTK_ALIGN_START);
            gtk_box_append(GTK_BOX(nav), heading);
        }
        self->items[i] = item;
        self->values[i] = gtk_label_new("");
        gtk_widget_add_css_class(self->values[i], "value");
        gtk_label_set_xalign(GTK_LABEL(label), 0);
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
        gtk_widget_set_hexpand(label, TRUE);
        gtk_box_append(GTK_BOX(box), gtk_image_new_from_icon_name(PAGES[i].icon));
        gtk_box_append(GTK_BOX(box), label);
        gtk_box_append(GTK_BOX(box), self->values[i]);
        gtk_button_set_child(GTK_BUTTON(item), box);
        gtk_widget_add_css_class(item, "item");
        g_object_set_data(G_OBJECT(item), "page", GINT_TO_POINTER(i));
        if (i)
        {
            gtk_toggle_button_set_group(GTK_TOGGLE_BUTTON(item), GTK_TOGGLE_BUTTON(self->items[0]));
        }
        g_signal_connect(item, "toggled", G_CALLBACK(on_item), self);
        gtk_box_append(GTK_BOX(nav), item);
    }
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), nav);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroller, TRUE);
    return scroller;
}

static GtkWidget *build_sidebar(Window *self)
{
    GtkWidget *side = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *handle = gtk_window_handle_new();
    GtkWidget *space = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    GtkWidget *low = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    GtkWidget *search = icon_button("tm-search-symbolic", "Search (Ctrl+F)", "tool");
    GtkWidget *settings = icon_button("tm-settings-symbolic", "Settings (Ctrl+,)", "tool");

    self->sidebar_top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(self->sidebar_top, "top");
    gtk_widget_set_hexpand(space, TRUE);
    self->lights = build_lights(self);
    self->sidebar_button = icon_button("tm-sidebar-symbolic", "Hide sidebar (Ctrl+B)", "tool");
    gtk_widget_add_css_class(self->sidebar_button, "on");
    g_signal_connect_swapped(self->sidebar_button, "clicked", G_CALLBACK(toggle_sidebar), self);
    g_signal_connect_swapped(search, "clicked", G_CALLBACK(on_find_clicked), self);
    gtk_box_append(GTK_BOX(self->sidebar_top), self->lights);
    gtk_box_append(GTK_BOX(self->sidebar_top), self->sidebar_button);
    gtk_box_append(GTK_BOX(self->sidebar_top), space);
    gtk_box_append(GTK_BOX(self->sidebar_top), search);
    gtk_window_handle_set_child(GTK_WINDOW_HANDLE(handle), self->sidebar_top);
    gtk_box_append(GTK_BOX(side), handle);
    gtk_box_append(GTK_BOX(side), build_nav(self));
    gtk_widget_add_css_class(low, "low");
    gtk_box_append(GTK_BOX(low), settings);
    g_signal_connect_swapped(settings, "clicked", G_CALLBACK(on_settings_clicked), self);
    gtk_box_append(GTK_BOX(side), low);
    gtk_widget_set_size_request(side, 212, -1);
    return side;
}

static GtkWidget *build_columns(Window *self)
{
    static const char *const titles[] = { "Name", "CPU", "Memory", "Disk" };
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);

    gtk_widget_add_css_class(box, "columns");
    for (int i = 0; i < 4; i++)
    {
        GtkWidget *button = gtk_button_new();
        GtkWidget *inner = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        GtkWidget *image = gtk_image_new();

        gtk_box_append(GTK_BOX(inner), gtk_label_new(titles[i]));
        gtk_box_append(GTK_BOX(inner), image);
        gtk_widget_set_halign(inner, i ? GTK_ALIGN_END : GTK_ALIGN_START);
        gtk_button_set_child(GTK_BUTTON(button), inner);
        gtk_widget_set_hexpand(button, i == 0);
        gtk_widget_set_size_request(button, i ? column_width(self, i - 1) : -1, -1);
        g_object_set_data(G_OBJECT(button), "sort", GINT_TO_POINTER(i));
        g_object_set_data(G_OBJECT(button), "image", image);
        g_signal_connect(button, "clicked", G_CALLBACK(on_header), self);
        self->headers[i] = button;
        gtk_box_append(GTK_BOX(box), button);
    }
    show_sorting(self);
    return box;
}

static GtkWidget *build_empty(Window *self)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkWidget *title = gtk_label_new("No matches");
    GtkWidget *clear = gtk_button_new_with_label("Clear search");

    gtk_widget_add_css_class(box, "empty");
    gtk_widget_add_css_class(title, "title");
    gtk_widget_add_css_class(clear, "item");
    gtk_widget_set_halign(clear, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
    g_signal_connect_swapped(clear, "clicked", G_CALLBACK(on_clear), self);
    gtk_box_append(GTK_BOX(box), title);
    gtk_box_append(GTK_BOX(box), gtk_label_new("Search looks at names, PIDs and users."));
    gtk_box_append(GTK_BOX(box), clear);
    return box;
}

static GtkWidget *build_processes(Window *self)
{
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *scroller = gtk_scrolled_window_new();
    GtkListItemFactory *factory = gtk_signal_list_item_factory_new();
    GtkEventController *motion = gtk_event_controller_motion_new();
    GtkEventController *keys = gtk_event_controller_key_new();

    self->find = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    self->entry = gtk_entry_new();
    gtk_widget_add_css_class(self->find, "find");
    gtk_widget_set_hexpand(self->entry, TRUE);
    gtk_entry_set_placeholder_text(GTK_ENTRY(self->entry), "Search by name, PID or user");
    gtk_entry_set_icon_from_icon_name(GTK_ENTRY(self->entry), GTK_ENTRY_ICON_PRIMARY, "tm-search-symbolic");
    gtk_entry_set_icon_activatable(GTK_ENTRY(self->entry), GTK_ENTRY_ICON_PRIMARY, FALSE);
    gtk_box_append(GTK_BOX(self->find), self->entry);
    gtk_widget_set_visible(self->find, FALSE);
    g_signal_connect(self->entry, "changed", G_CALLBACK(on_search), self);

    self->store = g_list_store_new(TM_TYPE_SLOT);
    self->selection = gtk_single_selection_new(G_LIST_MODEL(self->store));
    gtk_single_selection_set_autoselect(self->selection, FALSE);
    gtk_single_selection_set_can_unselect(self->selection, TRUE);
    g_signal_connect_swapped(self->selection, "notify::selected", G_CALLBACK(on_selected), self);
    g_signal_connect(factory, "setup", G_CALLBACK(on_line_setup), self);
    g_signal_connect(factory, "bind", G_CALLBACK(on_line_bind), self);
    g_signal_connect(factory, "unbind", G_CALLBACK(on_line_unbind), self);
    self->list = gtk_list_view_new(GTK_SELECTION_MODEL(self->selection), factory);
    gtk_accessible_update_property(GTK_ACCESSIBLE(self->list), GTK_ACCESSIBLE_PROPERTY_LABEL, "Processes", -1);
    g_signal_connect(self->list, "activate", G_CALLBACK(on_activate), self);
    g_signal_connect(motion, "enter", G_CALLBACK(on_pointer_enter), self);
    g_signal_connect(motion, "leave", G_CALLBACK(on_pointer_leave), self);
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_list_key), self);
    gtk_widget_add_controller(scroller, motion);
    gtk_widget_add_controller(self->list, keys);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), self->list);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);

    self->list_stack = gtk_stack_new();
    gtk_widget_set_vexpand(self->list_stack, TRUE);
    gtk_stack_add_named(GTK_STACK(self->list_stack), scroller, "list");
    gtk_stack_add_named(GTK_STACK(self->list_stack), build_empty(self), "empty");

    gtk_box_append(GTK_BOX(page), self->find);
    gtk_box_append(GTK_BOX(page), build_columns(self));
    gtk_box_append(GTK_BOX(page), self->list_stack);
    return page;
}

static GtkWidget *build_panel(Window *self)
{
    GtkWidget *panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *handle = gtk_window_handle_new();
    GtkWidget *later = gtk_label_new("This page is not built yet");

    gtk_widget_add_css_class(panel, "panel");
    gtk_widget_set_overflow(panel, GTK_OVERFLOW_HIDDEN);
    self->bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(self->bar, "bar");
    self->title = gtk_label_new("");
    self->count = gtk_label_new("");
    gtk_widget_add_css_class(self->count, "count");
    gtk_label_set_ellipsize(GTK_LABEL(self->count), PANGO_ELLIPSIZE_END);
    gtk_box_append(GTK_BOX(self->bar), self->title);
    gtk_box_append(GTK_BOX(self->bar), self->count);
    gtk_window_handle_set_child(GTK_WINDOW_HANDLE(handle), self->bar);

    self->stack = gtk_stack_new();
    gtk_widget_add_css_class(later, "empty");
    gtk_stack_add_named(GTK_STACK(self->stack), build_processes(self), "processes");
    gtk_stack_add_named(GTK_STACK(self->stack), later, "later");
    gtk_box_append(GTK_BOX(panel), handle);
    gtk_box_append(GTK_BOX(panel), self->stack);
    gtk_widget_set_size_request(panel, 460, -1);
    return panel;
}

static void window_free(gpointer data)
{
    Window *self = data;

    g_clear_handle_id(&self->timer, g_source_remove);
    tm_snapshot_free(self->snapshot);
    g_clear_pointer(&self->rows, g_ptr_array_unref);
    tm_apps_free(self->apps);
    g_clear_pointer(&self->hold, g_hash_table_unref);
    g_hash_table_unref(self->open);
    g_clear_object(&self->cancel);
    g_free(self->selected);
    g_free(self->search);
    /* The sampler may still be in use by a last reading, and the program is ending: leave it. */
    g_free(self);
}

static void on_destroy(Window *self)
{
    g_cancellable_cancel(self->cancel);
    self->updating = TRUE;
    g_clear_handle_id(&self->timer, g_source_remove);
}

GtkWidget *tm_window_new(GtkApplication *app, TmConfig *config)
{
    Window *self = g_new0(Window, 1);
    GtkWidget *no_titlebar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    GtkEventController *keys = gtk_event_controller_key_new();

    self->config = config;
    self->window = gtk_application_window_new(app);
    self->sampler = tm_sampler_new();
    self->apps = tm_apps_new();
    self->cancel = g_cancellable_new();
    self->open = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    g_hash_table_add(self->open, g_strdup("s:apps"));
    g_hash_table_add(self->open, g_strdup("s:background"));

    /* An own, hidden title bar tells the desktop that this window draws its frame itself. */
    gtk_widget_set_visible(no_titlebar, FALSE);
    gtk_window_set_titlebar(GTK_WINDOW(self->window), no_titlebar);
    gtk_window_set_title(GTK_WINDOW(self->window), "Simple Monitor");
    gtk_window_set_default_size(GTK_WINDOW(self->window), 1120, 760);

    self->root = gtk_overlay_new();
    gtk_widget_add_css_class(self->root, "root");
    gtk_widget_set_overflow(self->root, GTK_OVERFLOW_HIDDEN);
    self->paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    self->sidebar = build_sidebar(self);
    gtk_paned_set_start_child(GTK_PANED(self->paned), self->sidebar);
    gtk_paned_set_end_child(GTK_PANED(self->paned), build_panel(self));
    gtk_paned_set_resize_start_child(GTK_PANED(self->paned), FALSE);
    gtk_paned_set_shrink_start_child(GTK_PANED(self->paned), FALSE);
    gtk_paned_set_shrink_end_child(GTK_PANED(self->paned), FALSE);
    gtk_paned_set_position(GTK_PANED(self->paned), 236);
    gtk_widget_set_hexpand(self->paned, TRUE);
    gtk_overlay_set_child(GTK_OVERLAY(self->root), self->paned);
    gtk_overlay_add_overlay(GTK_OVERLAY(self->root), build_settings(self));
    gtk_window_set_child(GTK_WINDOW(self->window), self->root);

    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_window_key), self);
    gtk_widget_add_controller(self->window, keys);
    g_signal_connect_swapped(self->window, "destroy", G_CALLBACK(on_destroy), self);
    g_object_set_data_full(G_OBJECT(self->window), "self", self, window_free);

    set_page(self, PAGE_PROCESSES);
    gtk_widget_grab_focus(self->list);
    on_tick(self);
    start_timer(self);
    return self->window;
}
