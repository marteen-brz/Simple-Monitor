#pragma once

#include <gtk/gtk.h>

#include "config.h"

typedef void (*TmSettingsFunc)(gpointer data);

/* The settings card. It changes config itself and then calls changed. */
GtkWidget *tm_settings_new(TmConfig *config, TmSettingsFunc changed, TmSettingsFunc closed, gpointer data);
