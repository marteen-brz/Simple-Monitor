/* Turns a reading into the lines of the process list: grouped, filtered and sorted. */
#pragma once

#include <gio/gio.h>

#include "apps.h"
#include "sampler.h"

typedef enum { TM_ROW_SECTION, TM_ROW_APP, TM_ROW_PROCESS } TmRowKind;
typedef enum { TM_SORT_NAME, TM_SORT_CPU, TM_SORT_MEMORY, TM_SORT_DISK } TmSort;

typedef struct
{
    TmRowKind kind;
    char *key;          /* stays the same between readings */
    char *name;
    GIcon *icon;
    int level;
    int count;          /* processes under it */
    gboolean expandable;
    gboolean open;
    pid_t pid;
    double cpu;
    guint64 mem;
    double disk;
    gboolean io_known;
} TmRow;

typedef struct
{
    TmSort sort;
    gboolean descending;
    const char *search;
    GHashTable *open;   /* keys of open lines */
    GHashTable *hold;   /* key -> index + 1; keeps the order while the pointer is on the list */
} TmRowOptions;

GPtrArray *tm_rows_build(TmSnapshot *snapshot, TmApps *apps, const TmRowOptions *options);
void tm_row_free(TmRow *row);
