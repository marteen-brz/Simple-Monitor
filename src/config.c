#include "config.h"

#include <stddef.h>

#define GROUP "Settings"

const TmConfig TM_CONFIG_DEFAULT = { TM_THEME_SYSTEM, 500, 16, 1000, 0 };

static const struct
{
    const char *key;
    gsize offset;
    int least;
    int most;
} FIELDS[] =
{
    { "Theme", offsetof(TmConfig, theme), TM_THEME_SYSTEM, TM_THEME_DARK },
    { "FontWeight", offsetof(TmConfig, weight), 400, 500 },
    { "TextSize", offsetof(TmConfig, text_size), 13, 20 },
    { "UpdateInterval", offsetof(TmConfig, interval), 500, 5000 },
    { "Fahrenheit", offsetof(TmConfig, fahrenheit), 0, 1 },
};

static char *config_path(void)
{
    return g_build_filename(g_get_user_config_dir(), "simple-monitor", "settings.ini", NULL);
}

/* A missing file, a missing key or a value out of range all fall back to the default. */
TmConfig *tm_config_load(void)
{
    TmConfig *config = g_new(TmConfig, 1);
    g_autoptr(GKeyFile) file = g_key_file_new();
    g_autofree char *path = config_path();

    *config = TM_CONFIG_DEFAULT;
    if (g_key_file_load_from_file(file, path, G_KEY_FILE_NONE, NULL))
    {
        for (gsize i = 0; i < G_N_ELEMENTS(FIELDS); i++)
        {
            g_autoptr(GError) error = NULL;
            int value = g_key_file_get_integer(file, GROUP, FIELDS[i].key, &error);

            if (!error && value >= FIELDS[i].least && value <= FIELDS[i].most)
            {
                *(int *) ((char *) config + FIELDS[i].offset) = value;
            }
        }
    }
    return config;
}

void tm_config_save(const TmConfig *config)
{
    g_autoptr(GKeyFile) file = g_key_file_new();
    g_autoptr(GError) error = NULL;
    g_autofree char *path = config_path();
    g_autofree char *dir = g_path_get_dirname(path);

    for (gsize i = 0; i < G_N_ELEMENTS(FIELDS); i++)
    {
        g_key_file_set_integer(file, GROUP, FIELDS[i].key, *(const int *) ((const char *) config + FIELDS[i].offset));
    }
    g_mkdir_with_parents(dir, 0700);
    if (!g_key_file_save_to_file(file, path, &error))
    {
        g_warning("Could not save the settings: %s", error->message);
    }
}
