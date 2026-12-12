#pragma once

#include <stddef.h>
#include "bce_model.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Formats a connected device's GATT map + cached values into human-readable
 * text in `out` (always NUL-terminated, truncated to out_size). Returns the
 * number of bytes written, excluding the NUL. Pure; no furi / storage deps. */
size_t bce_capture_format(const BceDevice* d, const char* profile_name, char* out, size_t out_size);

#ifdef __cplusplus
}
#endif
