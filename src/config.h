/* The user's choices, kept in ~/.config/simple-monitor/settings.ini */
#pragma once

#include <glib.h>

typedef enum { TM_THEME_SYSTEM, TM_THEME_LIGHT, TM_THEME_DARK } TmThemeMode;

typedef struct
{
    int theme;          /* TmThemeMode */
    int weight;         /* 400 or 500 */
    int text_size;      /* pixels */
    int interval;       /* milliseconds */
    int fahrenheit;     /* 0 or 1 */
} TmConfig;

extern const TmConfig TM_CONFIG_DEFAULT;

TmConfig *tm_config_load(void);
void tm_config_save(const TmConfig *config);
