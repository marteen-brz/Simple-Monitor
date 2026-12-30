#pragma once

#include "config.h"

/* Loads the font and the style sheets and follows the desktop's light or dark setting. */
void tm_theme_load_font(void);
void tm_theme_start(const TmConfig *config);

/* Call again after the settings change. */
void tm_theme_apply(const TmConfig *config);
