#pragma once

#include <stdbool.h>
#include <stdint.h>

#define VALKYRIE_THEME_FILE  "/int/Valkyrie.cfg"

#ifdef __cplusplus
extern "C" {
#endif

bool valkyrie_theme_is_active(void);
uint8_t valkyrie_theme_get_style(void);
void valkyrie_theme_set(bool active);
void valkyrie_theme_set_style(uint8_t style);

#ifdef __cplusplus
}
#endif
