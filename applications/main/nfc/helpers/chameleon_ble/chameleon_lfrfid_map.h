#pragma once
#include <stdint.h>
#include <stddef.h>

// Maps a Flipper LFRFID protocol name (the "Key type" field of a saved ".rfid"
// file) to the ChameleonUltra LF tag type used by the Chameleon read->slot push
// path. This is the "clone bus": a tag the Flipper read on its own front-end
// (including EM4100 tags the CU reader cannot lock onto) becomes a CU emulation
// slot.
//
// Returns the CU tag type (CU_TAG_TYPE_*), or 0 if the protocol has no CU
// emulator and cannot be cloned to a slot. On a non-zero return, *data_len (when
// non-NULL) is set to the exact number of Flipper "Data" bytes the CU emulator
// loader expects, so the caller can reject a malformed file before pushing.
uint16_t chameleon_lfrfid_cu_type(const char* key_type, size_t* data_len);
