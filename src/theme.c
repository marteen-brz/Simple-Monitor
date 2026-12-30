#include "theme.h"

#include <fontconfig/fontconfig.h>
#include <gtk/gtk.h>

/* Above user styles, so that a GTK theme in the home folder cannot change the app. */
#define PRIORITY (GTK_STYLE_PROVIDER_PRIORITY_USER + 1)

static GtkCssProvider *colors;
static GtkCssProvider *prefs;       /* text size and weight */
static TmThemeMode mode;
static gboolean desktop_dark;

/* Must run before GTK starts, while no text has been measured yet. */
void tm_theme_load_font(void)
{
    const char *dir = g_getenv("SIMPLE_MONITOR_DATA");
    g_autofree char *path = g_build_filename(dir ? dir : TM_DATA_DIR, "fonts", "InterVariable.ttf", NULL);

    if (!FcConfigAppFontAddFile(NULL, (const FcChar8 *) path))
    {
        g_message("Font not found at %s; using the Inter installed on this computer, if there is one", path);
    }
}

static void use_colors(void)
{
    const char *forced = g_getenv("SIMPLE_MONITOR_THEME");  /* "light" or "dark", for testing */
    gboolean dark = forced ? g_str_equal(forced, "dark") : mode == TM_THEME_SYSTEM ? desktop_dark : mode == TM_THEME_DARK;

    gtk_css_provider_load_from_resource(colors, dark ? "/simplemonitor/dark.css" : "/simplemonitor/light.css");
}

/* 1 means dark, 2 light, 0 no preference. GNOME, KDE and COSMIC all answer here. */
static void on_setting(GDBusConnection *bus, const char *sender, const char *path, const char *interface,
                       const char *signal, GVariant *args, gpointer data)
{
    const char *space, *key;
    g_autoptr(GVariant) value = NULL;

    (void) bus;
    (void) sender;
    (void) path;
    (void) interface;
    (void) signal;
    (void) data;
    g_variant_get(args, "(&s&sv)", &space, &key, &value);
    if (g_str_equal(space, "org.freedesktop.appearance") && g_str_equal(key, "color-scheme")
        && g_variant_is_of_type(value, G_VARIANT_TYPE_UINT32))
    {
        desktop_dark = g_variant_get_uint32(value) == 1;
        use_colors();
    }
}

static gboolean desktop_is_dark(GDBusConnection *bus)
{
    g_autoptr(GVariant) reply = NULL;
    g_autoptr(GVariant) outer = NULL;
    g_autoptr(GVariant) inner = NULL;
    gboolean dark = FALSE;

    if (bus)
    {
        reply = g_dbus_connection_call_sync(bus, "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
                                            "org.freedesktop.portal.Settings", "Read",
                                            g_variant_new("(ss)", "org.freedesktop.appearance", "color-scheme"),
                                            G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 500, NULL, NULL);
    }
    if (!reply)
    {
        g_object_get(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", &dark, NULL);
        return dark;
    }
    g_variant_get(reply, "(v)", &outer);
    inner = g_variant_is_of_type(outer, G_VARIANT_TYPE_VARIANT) ? g_variant_get_variant(outer) : g_variant_ref(outer);
    return g_variant_is_of_type(inner, G_VARIANT_TYPE_UINT32) && g_variant_get_uint32(inner) == 1;
}

void tm_theme_apply(const TmConfig *config)
{
    g_autofree char *css = g_strdup_printf(
        "window { font-size: %dpx; font-weight: %d; }"
        ".nav .value, .nav .heading, .columns button, .line .number, .line.section .label { font-size: %dpx; }",
        config->text_size, config->weight, config->text_size - 2);

    mode = (TmThemeMode) config->theme;
    use_colors();
    gtk_css_provider_load_from_string(prefs, css);
}

void tm_theme_start(const TmConfig *config)
{
    GdkDisplay *display = gdk_display_get_default();
    GtkCssProvider *style = gtk_css_provider_new();
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);

    colors = gtk_css_provider_new();
    prefs = gtk_css_provider_new();
    gtk_icon_theme_add_resource_path(gtk_icon_theme_get_for_display(display), "/simplemonitor/icons");
    desktop_dark = desktop_is_dark(bus);
    tm_theme_apply(config);
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(colors), PRIORITY);
    gtk_css_provider_load_from_resource(style, "/simplemonitor/style.css");
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(style), PRIORITY);
    g_object_unref(style);
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(prefs), PRIORITY + 1);
    if (bus)
    {
        g_dbus_connection_signal_subscribe(bus, "org.freedesktop.portal.Desktop", "org.freedesktop.portal.Settings",
                                           "SettingChanged", "/org/freedesktop/portal/desktop",
                                           "org.freedesktop.appearance", G_DBUS_SIGNAL_FLAGS_NONE, on_setting, NULL,
                                           NULL);
    }
}
