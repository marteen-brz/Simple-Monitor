#include "settings.h"

typedef struct
{
    TmConfig *config;
    TmSettingsFunc changed;
    TmSettingsFunc closed;
    gpointer data;
} Settings;

typedef struct
{
    int value;
    const char *label;
} Option;

typedef struct
{
    const char *title;
    const char *note;
    gsize offset;           /* of the field in TmConfig */
    const Option *options;  /* ends with a NULL label */
} Choice;

typedef struct
{
    Settings *settings;
    const Choice *choice;
    GtkWidget *label;
    GtkWidget *popover;
    GtkWidget *checks[8];
} Dropdown;

static const Option THEMES[] =
{
    { TM_THEME_SYSTEM, "System" }, { TM_THEME_LIGHT, "Light" }, { TM_THEME_DARK, "Dark" }, { 0, NULL }
};
static const Option WEIGHTS[] = { { 400, "Regular" }, { 500, "Medium" }, { 0, NULL } };
static const Option SIZES[] =
{
    { 13, "13 px" }, { 14, "14 px" }, { 15, "15 px" }, { 16, "16 px" }, { 17, "17 px" }, { 18, "18 px" },
    { 20, "20 px" }, { 0, NULL }
};
static const Option INTERVALS[] =
{
    { 500, "0.5 seconds" }, { 1000, "1 second" }, { 2000, "2 seconds" }, { 5000, "5 seconds" }, { 0, NULL }
};
static const Option UNITS[] = { { 0, "Celsius" }, { 1, "Fahrenheit" }, { 0, NULL } };

static const Choice THEME = { "Interface theme", "System follows your device", offsetof(TmConfig, theme), THEMES };
static const Choice WEIGHT =
{
    "Font weight", "Medium is slightly bolder than Regular", offsetof(TmConfig, weight), WEIGHTS
};
static const Choice SIZE = { "Text size", "Used in the sidebar and lists", offsetof(TmConfig, text_size), SIZES };
static const Choice INTERVAL =
{
    "Update interval", "How often the readings refresh", offsetof(TmConfig, interval), INTERVALS
};
static const Choice UNIT = { "Temperature unit", "Used for every sensor", offsetof(TmConfig, fahrenheit), UNITS };

static const char *const SHORTCUTS[][2] =
{
    { "Search", "Ctrl F" }, { "Show or hide the sidebar", "Ctrl B" }, { "Switch page", "Alt 1 to 9" },
    { "Settings", "Ctrl ," }, { "Close the window", "Ctrl W" },
};
static const char *const LIST_SHORTCUTS[][2] =
{
    { "Move", "Up and Down" }, { "Open or close a group", "Right and Left" }, { "Pause the readings", "Ctrl P" },
};

static int *field(TmConfig *config, const Choice *choice)
{
    return (int *) ((char *) config + choice->offset);
}

static gboolean is_default(const Choice *choice, int value)
{
    return value == *(const int *) ((const char *) &TM_CONFIG_DEFAULT + choice->offset);
}

static char *option_text(const Choice *choice, const Option *option)
{
    return g_strdup_printf("%s%s", option->label,
                           is_default(choice, option->value)
                               ? " <span weight=\"normal\" alpha=\"65%\">(default)</span>" : "");
}

static void show_choice(Dropdown *dropdown)
{
    const Option *options = dropdown->choice->options;
    int value = *field(dropdown->settings->config, dropdown->choice);

    for (int i = 0; options[i].label; i++)
    {
        gtk_widget_set_opacity(dropdown->checks[i], options[i].value == value ? 1 : 0);
        if (options[i].value == value)
        {
            g_autofree char *text = option_text(dropdown->choice, &options[i]);

            gtk_label_set_markup(GTK_LABEL(dropdown->label), text);
        }
    }
}

/* Opens on the current choice, so the arrow keys start from there. */
static void on_open(Dropdown *dropdown)
{
    const Option *options = dropdown->choice->options;

    for (int i = 0; options[i].label; i++)
    {
        if (options[i].value == *field(dropdown->settings->config, dropdown->choice))
        {
            gtk_widget_grab_focus(gtk_widget_get_ancestor(dropdown->checks[i], GTK_TYPE_BUTTON));
        }
    }
}

static void on_option(GtkButton *button, gpointer data)
{
    Dropdown *dropdown = data;
    Settings *settings = dropdown->settings;

    *field(settings->config, dropdown->choice) = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "value"));
    show_choice(dropdown);
    gtk_popover_popdown(GTK_POPOVER(dropdown->popover));
    tm_config_save(settings->config);
    settings->changed(settings->data);
}

static GtkWidget *build_dropdown(Settings *settings, const Choice *choice)
{
    Dropdown *dropdown = g_new0(Dropdown, 1);
    GtkWidget *button = gtk_menu_button_new();
    GtkWidget *inner = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *menu = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    dropdown->settings = settings;
    dropdown->choice = choice;
    dropdown->label = gtk_label_new("");
    dropdown->popover = gtk_popover_new();
    gtk_box_append(GTK_BOX(inner), dropdown->label);
    gtk_box_append(GTK_BOX(inner), gtk_image_new_from_icon_name("tm-down-symbolic"));
    for (int i = 0; choice->options[i].label; i++)
    {
        GtkWidget *item = gtk_button_new();
        GtkWidget *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
        GtkWidget *label = gtk_label_new("");
        g_autofree char *text = option_text(choice, &choice->options[i]);

        gtk_label_set_markup(GTK_LABEL(label), text);
        gtk_label_set_xalign(GTK_LABEL(label), 0);
        gtk_widget_set_hexpand(label, TRUE);
        dropdown->checks[i] = gtk_image_new_from_icon_name("tm-check-symbolic");
        gtk_box_append(GTK_BOX(line), label);
        gtk_box_append(GTK_BOX(line), dropdown->checks[i]);
        gtk_button_set_child(GTK_BUTTON(item), line);
        g_object_set_data(G_OBJECT(item), "value", GINT_TO_POINTER(choice->options[i].value));
        g_signal_connect(item, "clicked", G_CALLBACK(on_option), dropdown);
        gtk_box_append(GTK_BOX(menu), item);
    }
    gtk_popover_set_child(GTK_POPOVER(dropdown->popover), menu);
    gtk_popover_set_has_arrow(GTK_POPOVER(dropdown->popover), FALSE);
    gtk_widget_set_halign(dropdown->popover, GTK_ALIGN_END);
    g_signal_connect_data(dropdown->popover, "map", G_CALLBACK(on_open), dropdown, NULL,
                          G_CONNECT_SWAPPED | G_CONNECT_AFTER);
    gtk_menu_button_set_child(GTK_MENU_BUTTON(button), inner);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(button), dropdown->popover);
    gtk_widget_add_css_class(button, "dropdown");
    gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
    gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL, choice->title, -1);
    g_object_set_data_full(G_OBJECT(button), "dropdown", dropdown, g_free);
    show_choice(dropdown);
    return button;
}

static GtkWidget *text(const char *content, const char *class)
{
    GtkWidget *label = gtk_label_new(content);

    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_widget_add_css_class(label, class);
    return label;
}

static GtkWidget *add_card(GtkWidget *page, const char *heading)
{
    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    if (heading)
    {
        gtk_box_append(GTK_BOX(page), text(heading, "heading"));
    }
    gtk_widget_add_css_class(card, "card");
    gtk_box_append(GTK_BOX(page), card);
    return card;
}

static void add_choice(Settings *settings, GtkWidget *card, const Choice *choice)
{
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    GtkWidget *words = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    gtk_widget_add_css_class(row, "row");
    gtk_widget_set_hexpand(words, TRUE);
    gtk_widget_set_valign(words, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(words), text(choice->title, "name"));
    gtk_box_append(GTK_BOX(words), text(choice->note, "note"));
    gtk_box_append(GTK_BOX(row), words);
    gtk_box_append(GTK_BOX(row), build_dropdown(settings, choice));
    gtk_box_append(GTK_BOX(card), row);
}

static void add_shortcuts(GtkWidget *card, const char *const (*list)[2], gsize count)
{
    for (gsize i = 0; i < count; i++)
    {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
        GtkWidget *name = text(list[i][0], "shortcut");

        gtk_widget_add_css_class(row, "row");
        gtk_widget_add_css_class(row, "short");
        gtk_widget_set_hexpand(name, TRUE);
        gtk_box_append(GTK_BOX(row), name);
        gtk_box_append(GTK_BOX(row), text(list[i][1], "note"));
        gtk_box_append(GTK_BOX(card), row);
    }
}

static GtkWidget *add_page(GtkWidget *stack, const char *title)
{
    GtkWidget *scroller = gtk_scrolled_window_new();
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    gtk_widget_add_css_class(page, "page");
    gtk_box_append(GTK_BOX(page), text(title, "title"));
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), page);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_stack_add_named(GTK_STACK(stack), scroller, title);
    return page;
}

static void on_tab(GtkToggleButton *button, gpointer stack)
{
    if (gtk_toggle_button_get_active(button))
    {
        gtk_stack_set_visible_child_name(stack, g_object_get_data(G_OBJECT(button), "page"));
    }
}

static void on_close(Settings *settings)
{
    settings->closed(settings->data);
}

GtkWidget *tm_settings_new(TmConfig *config, TmSettingsFunc changed, TmSettingsFunc closed, gpointer data)
{
    static const char *const tabs[][2] =
    {
        { "Appearance", "tm-theme-symbolic" }, { "Readings", "tm-timer-symbolic" }, { "Shortcuts", "tm-keyboard-symbolic" }
    };
    Settings *settings = g_new(Settings, 1);
    GtkWidget *root = gtk_overlay_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    GtkWidget *nav = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
    GtkWidget *stack = gtk_stack_new();
    GtkWidget *close = gtk_button_new_from_icon_name("tm-close-symbolic");
    GtkWidget *page, *card, *first = NULL;

    *settings = (Settings) { config, changed, closed, data };
    gtk_widget_add_css_class(root, "settings");
    gtk_widget_set_overflow(root, GTK_OVERFLOW_HIDDEN);
    gtk_widget_add_css_class(nav, "tabs");
    gtk_widget_set_size_request(nav, 200, -1);
    gtk_widget_set_hexpand(stack, TRUE);
    for (gsize i = 0; i < G_N_ELEMENTS(tabs); i++)
    {
        GtkWidget *tab = gtk_toggle_button_new();
        GtkWidget *inner = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);

        gtk_box_append(GTK_BOX(inner), gtk_image_new_from_icon_name(tabs[i][1]));
        gtk_box_append(GTK_BOX(inner), gtk_label_new(tabs[i][0]));
        gtk_button_set_child(GTK_BUTTON(tab), inner);
        g_object_set_data(G_OBJECT(tab), "page", (gpointer) tabs[i][0]);
        if (first)
        {
            gtk_toggle_button_set_group(GTK_TOGGLE_BUTTON(tab), GTK_TOGGLE_BUTTON(first));
        }
        else
        {
            first = tab;
        }
        g_signal_connect(tab, "toggled", G_CALLBACK(on_tab), stack);
        gtk_box_append(GTK_BOX(nav), tab);
    }

    page = add_page(stack, "Appearance");
    card = add_card(page, NULL);
    add_choice(settings, card, &THEME);
    add_choice(settings, card, &WEIGHT);
    card = add_card(page, "Panels");
    add_choice(settings, card, &SIZE);

    page = add_page(stack, "Readings");
    card = add_card(page, NULL);
    add_choice(settings, card, &INTERVAL);
    add_choice(settings, card, &UNIT);

    page = add_page(stack, "Shortcuts");
    add_shortcuts(add_card(page, NULL), SHORTCUTS, G_N_ELEMENTS(SHORTCUTS));
    add_shortcuts(add_card(page, "Processes"), LIST_SHORTCUTS, G_N_ELEMENTS(LIST_SHORTCUTS));

    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(first), TRUE);
    gtk_widget_add_css_class(close, "tool");
    gtk_widget_set_tooltip_text(close, "Close settings");
    gtk_accessible_update_property(GTK_ACCESSIBLE(close), GTK_ACCESSIBLE_PROPERTY_LABEL, "Close settings", -1);
    gtk_widget_set_halign(close, GTK_ALIGN_END);
    gtk_widget_set_valign(close, GTK_ALIGN_START);
    gtk_widget_set_margin_top(close, 12);
    gtk_widget_set_margin_end(close, 12);
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(on_close), settings);

    gtk_box_append(GTK_BOX(box), nav);
    gtk_box_append(GTK_BOX(box), stack);
    gtk_overlay_set_child(GTK_OVERLAY(root), box);
    gtk_overlay_add_overlay(GTK_OVERLAY(root), close);
    g_object_set_data_full(G_OBJECT(root), "settings", settings, g_free);
    return root;
}
