#include "chameleon_lfrfid_map.h"
#include "chameleon_cmd.h"
#include <string.h>

uint16_t chameleon_lfrfid_cu_type(const char* key_type, size_t* data_len) {
    if(key_type == NULL) return 0;

    // EM4100 and its read-clock variants ("EM4100", "EM4100/16", "EM4100/32")
    // all store the same 5-byte ID in the file's Data field, which is exactly
    // the payload CU_CMD_EM410X_SET_EMU_ID loads. This is the proven case: an
    // EM4100 the CU front-end cannot decode, but the Flipper reads natively.
    if(strncmp(key_type, "EM4100", 6) == 0) {
        if(data_len) *data_len = 5;
        return CU_TAG_TYPE_EM410X;
    }

    // Other LF protocols the CU can emulate (FDX-B, PAC, Viking, Jablotron, HID,
    // ioProx, Indala) store their Data in layouts that are not yet verified byte
    // -for-byte against the CU SET_EMU_ID loaders; pushing unverified bytes would
    // emulate silently wrong. They are added here only once their layout is
    // confirmed against the cu-build firmware. Until then the caller treats a 0
    // return as "this type cannot be cloned to the CU yet".
    return 0;
}
