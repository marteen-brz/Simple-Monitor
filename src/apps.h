/* Works out which desktop app a process belongs to. */
#pragma once

#include <gio/gio.h>

#include "sampler.h"

typedef struct TmApps TmApps;

TmApps *tm_apps_new(void);
void tm_apps_free(TmApps *apps);

/* Returns pid -> GAppInfo (borrowed). Processes of no app are left out. */
GHashTable *tm_apps_match(TmApps *apps, GPtrArray *procs);

/* "…/app-gnome-org.gnome.Nautilus-1234.scope" -> "org.gnome.Nautilus", or NULL. */
char *tm_app_id_from_cgroup(const char *cgroup);
