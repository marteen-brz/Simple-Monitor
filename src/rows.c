#include "rows.h"

#include <pwd.h>
#include <string.h>

typedef struct
{
    TmRow *row;
    GPtrArray *children;    /* TmRow */
} Group;

void tm_row_free(TmRow *row)
{
    if (row)
    {
        g_free(row->key);
        g_free(row->name);
        g_clear_object(&row->icon);
        g_free(row);
    }
}

static void group_free(Group *group)
{
    /* rows move to the result, so only the containers go */
    g_ptr_array_unref(group->children);
    g_free(group);
}

static const char *user_name(uid_t uid)
{
    static GHashTable *names;
    char *name;

    if (!names)
    {
        names = g_hash_table_new(NULL, NULL);
    }
    name = g_hash_table_lookup(names, GUINT_TO_POINTER(uid));
    if (!name)
    {
        struct passwd *entry = getpwuid(uid);

        name = entry ? g_strdup(entry->pw_name) : g_strdup_printf("%u", uid);
        g_hash_table_insert(names, GUINT_TO_POINTER(uid), name);
    }
    return name;
}

static gboolean contains(const char *text, const char *needle)
{
    g_autofree char *folded = g_utf8_casefold(text, -1);

    return strstr(folded, needle) != NULL;
}

static gboolean matches(const TmProc *proc, const char *needle)
{
    char pid[16];

    if (!needle)
    {
        return TRUE;
    }
    g_snprintf(pid, sizeof pid, "%d", proc->pid);
    return contains(proc->name, needle) || contains(user_name(proc->uid), needle) || strstr(pid, needle);
}

static int compare(gconstpointer a, gconstpointer b, gpointer data)
{
    const TmRow *x = *(TmRow *const *) a;
    const TmRow *y = *(TmRow *const *) b;
    const TmRowOptions *options = data;
    int order = 0;

    if (options->hold)
    {
        int i = GPOINTER_TO_INT(g_hash_table_lookup(options->hold, x->key));
        int j = GPOINTER_TO_INT(g_hash_table_lookup(options->hold, y->key));

        if (i && j)
        {
            return i - j;
        }
    }
    switch (options->sort)
    {
        case TM_SORT_CPU:
            order = (x->cpu > y->cpu) - (x->cpu < y->cpu);
            break;
        case TM_SORT_MEMORY:
            order = (x->mem > y->mem) - (x->mem < y->mem);
            break;
        case TM_SORT_DISK:
            order = (x->disk > y->disk) - (x->disk < y->disk);
            break;
        case TM_SORT_NAME:
            order = g_utf8_collate(x->name, y->name);
            break;
    }
    if (options->descending)
    {
        order = -order;
    }
    if (!order)
    {
        order = g_utf8_collate(x->name, y->name);
    }
    return order ? order : x->pid - y->pid;
}

static void add_up(TmRow *sum, const TmProc *proc)
{
    sum->count++;
    sum->cpu += proc->cpu;
    sum->mem += proc->mem;
    sum->disk += proc->disk;
    sum->io_known |= proc->io_known;
}

static TmRow *process_row(const TmProc *proc, int level)
{
    TmRow *row = g_new0(TmRow, 1);

    row->kind = TM_ROW_PROCESS;
    row->key = g_strdup_printf("p:%d:%" G_GUINT64_FORMAT, proc->pid, proc->start);
    row->name = g_strdup(proc->name);
    row->level = level;
    row->pid = proc->pid;
    add_up(row, proc);
    return row;
}

static gboolean is_open(const TmRowOptions *options, const char *key)
{
    return options->search || g_hash_table_contains(options->open, key);
}

static void add_section(GPtrArray *out, const char *key, const char *name, GPtrArray *lines,
                        GHashTable *groups, const TmRowOptions *options)
{
    TmRow *head;

    if (!lines->len)
    {
        return;
    }
    head = g_new0(TmRow, 1);
    head->kind = TM_ROW_SECTION;
    head->key = g_strdup(key);
    head->name = g_strdup(name);
    head->count = (int) lines->len;
    head->expandable = TRUE;
    head->open = is_open(options, key);
    g_ptr_array_add(out, head);

    g_ptr_array_sort_with_data(lines, compare, (gpointer) options);
    for (guint i = 0; i < lines->len; i++)
    {
        TmRow *row = g_ptr_array_index(lines, i);
        Group *group = groups ? g_hash_table_lookup(groups, row->key) : NULL;
        gboolean show_children = FALSE;

        if (!head->open)
        {
            if (group)
            {
                g_ptr_array_foreach(group->children, (GFunc) (void (*)(void)) tm_row_free, NULL);
            }
            tm_row_free(row);
            continue;
        }
        g_ptr_array_add(out, row);
        if (!group)
        {
            continue;
        }
        row->expandable = group->children->len > 1;
        show_children = row->expandable && is_open(options, row->key);
        row->open = show_children;
        g_ptr_array_sort_with_data(group->children, compare, (gpointer) options);
        for (guint j = 0; j < group->children->len; j++)
        {
            if (show_children)
            {
                g_ptr_array_add(out, g_ptr_array_index(group->children, j));
            }
            else
            {
                tm_row_free(g_ptr_array_index(group->children, j));
            }
        }
    }
}

GPtrArray *tm_rows_build(TmSnapshot *snapshot, TmApps *apps, const TmRowOptions *options)
{
    GPtrArray *out = g_ptr_array_new_with_free_func((GDestroyNotify) tm_row_free);
    g_autoptr(GPtrArray) app_rows = g_ptr_array_new();
    g_autoptr(GPtrArray) background = g_ptr_array_new();
    g_autoptr(GPtrArray) kernel = g_ptr_array_new();
    g_autoptr(GHashTable) owner = tm_apps_match(apps, snapshot->procs);
    g_autoptr(GHashTable) groups =
        g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify) group_free);
    g_autofree char *needle = options->search ? g_utf8_casefold(options->search, -1) : NULL;

    for (guint i = 0; i < snapshot->procs->len; i++)
    {
        TmProc *proc = g_ptr_array_index(snapshot->procs, i);
        GAppInfo *app = g_hash_table_lookup(owner, GINT_TO_POINTER(proc->pid));
        gboolean app_hit = app && needle && contains(g_app_info_get_display_name(app), needle);
        g_autofree char *key = NULL;
        Group *group;

        if (!app_hit && !matches(proc, needle))
        {
            continue;
        }
        if (!app)
        {
            g_ptr_array_add(proc->kernel ? kernel : background, process_row(proc, 0));
            continue;
        }
        key = g_strconcat("a:", g_app_info_get_id(app), NULL);
        group = g_hash_table_lookup(groups, key);
        if (!group)
        {
            group = g_new0(Group, 1);
            group->children = g_ptr_array_new();
            group->row = g_new0(TmRow, 1);
            group->row->kind = TM_ROW_APP;
            group->row->key = g_strdup(key);
            group->row->name = g_strdup(g_app_info_get_display_name(app));
            group->row->icon = g_app_info_get_icon(app) ? g_object_ref(g_app_info_get_icon(app)) : NULL;
            group->row->pid = proc->pid;
            g_hash_table_insert(groups, g_strdup(key), group);
            g_ptr_array_add(app_rows, group->row);
        }
        add_up(group->row, proc);
        group->row->pid = MIN(group->row->pid, proc->pid);
        g_ptr_array_add(group->children, process_row(proc, 1));
    }
    add_section(out, "s:apps", "Apps", app_rows, groups, options);
    add_section(out, "s:background", "Background processes", background, NULL, options);
    add_section(out, "s:kernel", "Kernel threads", kernel, NULL, options);
    return out;
}
