#include <gtk/gtk.h>

#include "config.h"
#include "theme.h"
#include "window.h"

static void on_startup(GApplication *app, gpointer data)
{
    (void) app;
    tm_theme_start(data);
    gtk_window_set_default_icon_name(TM_APP_ID);
}

static void on_activate(GtkApplication *app, gpointer data)
{
    GtkWindow *window = gtk_application_get_active_window(app);

    if (!window)
    {
        window = GTK_WINDOW(tm_window_new(app, data));
    }
    gtk_window_present(window);
}

int main(int argc, char **argv)
{
    g_autoptr(GtkApplication) app = NULL;
    g_autofree TmConfig *config = tm_config_load();

    tm_theme_load_font();
    app = gtk_application_new(TM_APP_ID, G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "startup", G_CALLBACK(on_startup), config);
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), config);
    return g_application_run(G_APPLICATION(app), argc, argv);
}
