#include "apps.h"

#include <gio/gdesktopappinfo.h>
#include <string.h>

struct TmApps
{
    GAppInfoMonitor *monitor;
    GHashTable *by_id;      /* "org.gnome.Nautilus" -> GAppInfo */
    GHashTable *by_exe;     /* "nautilus" -> GAppInfo */
    gboolean stale;
};

/* systemd writes "-" inside a name as "\x2d". */
static char *unescape(const char *text)
{
    GString *out = g_string_new(NULL);

    for (const char *c = text; *c; c++)
    {
        if (c[0] == '\\' && c[1] == 'x' && g_ascii_isxdigit(c[2]) && g_ascii_isxdigit(c[3]))
        {
            g_string_append_c(out, (char) (g_ascii_xdigit_value(c[2]) * 16 + g_ascii_xdigit_value(c[3])));
            c += 3;
        }
        else
        {
            g_string_append_c(out, *c);
        }
    }
    return g_string_free(out, FALSE);
}

/*
 * GNOME, KDE and Flatpak all name units after the systemd desktop rules:
 *   app[-launcher]-ID-random.scope, app[-launcher]-ID@random.service, dbus-:1.2-ID@0.service
 */
char *tm_app_id_from_cgroup(const char *cgroup)
{
    const char *unit = NULL;
    g_autofree char *name = NULL;
    g_auto(GStrv) parts = NULL;
    g_auto(GStrv) levels = g_strsplit(cgroup, "/", -1);
    guint count;
    char *at;

    for (int i = 0; levels[i]; i++)
    {
        if (g_str_has_prefix(levels[i], "app-") || g_str_has_prefix(levels[i], "dbus-"))
        {
            if (!g_str_has_suffix(levels[i], ".slice"))
            {
                unit = levels[i];
            }
        }
    }
    if (!unit)
    {
        return NULL;
    }
    name = g_strdup(unit);
    if (g_str_has_suffix(name, ".service"))
    {
        name[strlen(name) - strlen(".service")] = '\0';
        if ((at = strchr(name, '@')))
        {
            *at = '\0';
        }
    }
    else if (g_str_has_suffix(name, ".scope"))
    {
        if (!(at = strrchr(name, '-')))
        {
            return NULL;
        }
        *at = '\0';
    }
    else
    {
        return NULL;
    }
    parts = g_strsplit(name, "-", -1);
    count = g_strv_length(parts);
    return count > 1 && *parts[count - 1] ? unescape(parts[count - 1]) : NULL;
}

/* These start other programs, so the name says nothing about the app. */
static gboolean is_launcher(const char *exe)
{
    static const char *const names[] =
    {
        "sh", "bash", "env", "flatpak", "gapplication", "python", "python3", "perl", "java", "pkexec", "snap",
        "gjs", "gjs-console", "electron", "xdg-open", "dbus-launch", NULL
    };

    return g_strv_contains(names, exe);
}

static void load(TmApps *self)
{
    GList *all = g_app_info_get_all();

    g_hash_table_remove_all(self->by_id);
    g_hash_table_remove_all(self->by_exe);
    for (GList *l = all; l; l = l->next)
    {
        GAppInfo *app = l->data;
        const char *id = g_app_info_get_id(app);
        const char *exe = g_app_info_get_executable(app);

        if (!id || !g_app_info_should_show(app))
        {
            continue;
        }
        g_hash_table_replace(self->by_id, g_strndup(id, strlen(id) - (g_str_has_suffix(id, ".desktop") ? 8 : 0)),
                             g_object_ref(app));
        if (exe)
        {
            char *base = g_path_get_basename(exe);

            if (is_launcher(base) || g_hash_table_contains(self->by_exe, base))
            {
                g_free(base);
            }
            else
            {
                g_hash_table_insert(self->by_exe, base, g_object_ref(app));
            }
        }
    }
    g_list_free_full(all, g_object_unref);
    self->stale = FALSE;
}

static void on_apps_changed(GAppInfoMonitor *monitor, gpointer data)
{
    (void) monitor;
    ((TmApps *) data)->stale = TRUE;
}

TmApps *tm_apps_new(void)
{
    TmApps *self = g_new0(TmApps, 1);

    self->by_id = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_object_unref);
    self->by_exe = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_object_unref);
    self->monitor = g_app_info_monitor_get();
    g_signal_connect(self->monitor, "changed", G_CALLBACK(on_apps_changed), self);
    load(self);
    return self;
}

void tm_apps_free(TmApps *self)
{
    if (self)
    {
        g_signal_handlers_disconnect_by_data(self->monitor, self);
        g_object_unref(self->monitor);
        g_hash_table_unref(self->by_id);
        g_hash_table_unref(self->by_exe);
        g_free(self);
    }
}

GHashTable *tm_apps_match(TmApps *self, GPtrArray *procs)
{
    GHashTable *found = g_hash_table_new(NULL, NULL);
    GHashTable *by_pid = g_hash_table_new(NULL, NULL);
    GHashTable *direct = g_hash_table_new(NULL, NULL);

    if (self->stale)
    {
        load(self);
    }
    for (guint i = 0; i < procs->len; i++)
    {
        TmProc *proc = g_ptr_array_index(procs, i);
        g_autofree char *id = proc->kernel ? NULL : tm_app_id_from_cgroup(proc->cgroup);
        GAppInfo *app = id ? g_hash_table_lookup(self->by_id, id) : NULL;

        g_hash_table_insert(by_pid, GINT_TO_POINTER(proc->pid), proc);
        if (!app && !proc->kernel && proc->uid >= 1000)
        {
            app = g_hash_table_lookup(self->by_exe, proc->name);
        }
        if (app)
        {
            g_hash_table_insert(direct, GINT_TO_POINTER(proc->pid), app);
        }
    }
    /* What an app starts belongs to it too: a shell in a terminal, a compiler in an editor. */
    for (guint i = 0; i < procs->len; i++)
    {
        TmProc *proc = g_ptr_array_index(procs, i);
        TmProc *at = proc;

        for (int depth = 0; at && at->pid > 1 && depth < 64; depth++)
        {
            GAppInfo *app = g_hash_table_lookup(direct, GINT_TO_POINTER(at->pid));

            if (app)
            {
                g_hash_table_insert(found, GINT_TO_POINTER(proc->pid), app);
                break;
            }
            at = g_hash_table_lookup(by_pid, GINT_TO_POINTER(at->ppid));
        }
    }
    g_hash_table_unref(by_pid);
    g_hash_table_unref(direct);
    return found;
}
