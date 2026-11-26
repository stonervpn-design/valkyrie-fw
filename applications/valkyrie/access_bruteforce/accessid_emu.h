/**
 * EM4100 ID-sweep emulator. Runs its own thread driving the 125 kHz RFID DMA
 * (replicating the lfrfid worker's double-buffered emulate), advancing through a
 * range of IDs: `count` consecutive IDs from `base`, each emulated for
 * `frames_per_id` full EM4100 frames before moving on.
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct AccessidEmu AccessidEmu;

AccessidEmu* accessid_emu_alloc(void);
void accessid_emu_free(AccessidEmu* emu);

void accessid_emu_start(AccessidEmu* emu, uint64_t base_id, uint32_t count, uint16_t frames_per_id);
void accessid_emu_stop(AccessidEmu* emu);

bool accessid_emu_is_running(AccessidEmu* emu);
bool accessid_emu_is_done(AccessidEmu* emu);
uint32_t accessid_emu_current_index(AccessidEmu* emu); /* IDs completed so far */
uint64_t accessid_emu_current_id(AccessidEmu* emu);

#ifdef __cplusplus
}
#endif
