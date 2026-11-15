#pragma once

#include "esp_at.h"
#include <gui/gui.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct ValkyrierCompanion ValkyrierCompanion;

#define VALKYRIER_LOG_LINES     6
#define VALKYRIER_LOG_LINE_MAX  40

ValkyrierCompanion* valkyrier_companion_alloc(EspAt* esp_at, Gui* gui, volatile bool* restart_pending_flag);

void valkyrier_companion_free(ValkyrierCompanion* companion);

void valkyrier_companion_dispatch(void* context, const EspAtMsg* msg);

uint32_t valkyrier_companion_log_version(ValkyrierCompanion* companion);
void valkyrier_companion_log_snapshot(
    ValkyrierCompanion* companion,
    char out[VALKYRIER_LOG_LINES][VALKYRIER_LOG_LINE_MAX],
    size_t* out_count);
