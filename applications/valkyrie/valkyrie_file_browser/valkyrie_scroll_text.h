#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <gui/canvas.h>

typedef struct {
    int32_t tick;
} ValkyrieScrollText;

void valkyrie_scroll_text_reset(ValkyrieScrollText* state);

void valkyrie_scroll_text_tick(ValkyrieScrollText* state);

void valkyrie_scroll_text_draw(
    Canvas*        canvas,
    int            bx,
    int            by,
    int            bw,
    int            bh,
    int            text_y,
    int            margin,
    bool           selected,
    const char*    text,
    ValkyrieScrollText* state);
