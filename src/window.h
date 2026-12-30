#pragma once

#include <gtk/gtk.h>

#include "config.h"

GtkWidget *tm_window_new(GtkApplication *app, TmConfig *config);
