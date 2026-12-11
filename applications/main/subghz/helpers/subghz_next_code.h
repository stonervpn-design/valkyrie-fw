#pragma once
/*
 * Rolling-code "Next Code" counter stepping — single source of truth.
 *
 * Pure (no furi/HAL deps) so it is shared verbatim between the SubGhz scene
 * (subghz_scene_receiver_info.c) and the host round-trip test
 * (test/next_code/). Given the captured counter (anchor), a step N >= 1, and
 * the counter field width that decode published (cnt_length_bit), return the
 * exact counter value to force via the one-shot counter override.
 *
 * Widths map to protocol families by the value decode publishes:
 *   16  -> KeeLoq family: plain modular wrap within the 16-bit field.
 *   28  -> Security+ 2.0: counter is confined to the window
 *          [0x0E500000, 0x0FFFFFFE] and wraps back to the 0x0E500000 floor
 *          (mirrors secplus_v2.c:228-236; the encoder short-circuits its own
 *          wrap when the override is set, so we must reproduce the window).
 *   else -> mask to the field width (modular wrap); width 0 -> 0 (no counter).
 */
#include <stdint.h>

#define SUBGHZ_NEXT_CODE_SECPLUS2_LEN 28u
#define SUBGHZ_NEXT_CODE_SECPLUS2_LO 0x0E500000u
#define SUBGHZ_NEXT_CODE_SECPLUS2_HI 0x0FFFFFFEu

static inline uint32_t
    subghz_next_code_step(uint32_t anchor, uint32_t step, uint8_t cnt_length_bit) {
    if(cnt_length_bit == SUBGHZ_NEXT_CODE_SECPLUS2_LEN) {
        uint32_t lo = SUBGHZ_NEXT_CODE_SECPLUS2_LO;
        uint32_t hi = SUBGHZ_NEXT_CODE_SECPLUS2_HI;
        uint32_t span = hi - lo + 1u;
        uint32_t base = (anchor >= lo && anchor <= hi) ? anchor : lo;
        return lo + (((base - lo) + step) % span);
    }
    uint32_t mask = cnt_length_bit ? (0xFFFFFFFFUL >> (32 - cnt_length_bit)) : 0u;
    return (anchor + step) & mask;
}
