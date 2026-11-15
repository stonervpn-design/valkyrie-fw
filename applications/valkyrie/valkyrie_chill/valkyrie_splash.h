#pragma once

#include <gui/view.h>
#include <gui/icon.h>
#include <furi.h>

typedef struct ValkyrieSplash ValkyrieSplash;

typedef void (*ValkyrieSplashDoneCallback)(void* context);

ValkyrieSplash* valkyrie_splash_alloc(
    const Icon* icon,
    uint32_t hold_ms,
    uint32_t fade_ms,
    ValkyrieSplashDoneCallback done_cb,
    void* done_context);
void valkyrie_splash_free(ValkyrieSplash* splash);

View* valkyrie_splash_get_view(ValkyrieSplash* splash);

void valkyrie_splash_start(ValkyrieSplash* splash);
