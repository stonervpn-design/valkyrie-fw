/* decode_ford_v2.fal : SD get_string for ford_v2 (auto-split v5). Valkyrie2.0 2026-10-21. */
#include "subghz_decode_plugin_desc.h"
#include <string.h>
#include <lib/subghz/protocols/ford_v2.h>
#include <lib/subghz/blocks/custom_btn_i.h>
#include <lib/subghz/blocks/generic.h>
#include <furi.h>
#include <string.h>

#define FORD_V2_DATA_BYTES             13U

typedef struct SubGhzProtocolDecoderFordV2 {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    ManchesterState manchester_state;
    uint16_t preamble_count;

    uint8_t raw_bytes[FORD_V2_DATA_BYTES];
    uint8_t byte_count;

    uint16_t sync_shift;
    uint8_t sync_bit_count;

    uint64_t extra_data;
    uint16_t counter16;
    uint32_t tail31;
    bool structure_ok;
} SubGhzProtocolDecoderFordV2;

static const char* ford_v2_button_name(uint8_t btn);
static uint8_t ford_v2_ui_button(uint8_t custom, uint8_t original_btn);

/* Map a pressed D-pad direction to the Ford V2 button code for the on-screen
 * preview. Must match the enc_ford_v2 encoder switch and the custom_btn_labels
 * row { "Ford V2", up=Unlock, down=Trunk, left=Panic, right=Start } so the
 * displayed name tracks what will actually transmit. */
static uint8_t ford_v2_ui_button(uint8_t custom, uint8_t original_btn) {
    switch(custom) {
    case SUBGHZ_CUSTOM_BTN_UP:
        return 0x11U; /* Unlock */
    case SUBGHZ_CUSTOM_BTN_DOWN:
        return 0x13U; /* Trunk */
    case SUBGHZ_CUSTOM_BTN_LEFT:
        return 0x14U; /* Panic */
    case SUBGHZ_CUSTOM_BTN_RIGHT:
        return 0x15U; /* Start */
    case SUBGHZ_CUSTOM_BTN_OK:
    default:
        return original_btn;
    }
}

static const char* ford_v2_button_name(uint8_t btn) {
    switch(btn) {
    case 0x10:
        return "Lock";
    case 0x11:
        return "Unlock";
    case 0x13:
        return "Trunk";
    case 0x14:
        return "Panic";
    case 0x15:
        return "RemoteStart";
    default:
        return "Unknown";
    }
}

static void ford_v2_decode(const SubGhzDecodeInput* input, FuriString* output) {
    if(!input || !input->decoder) return;
    SubGhzProtocolDecoderFordV2* instance = input->decoder;

    /* Hold-to-roll: advertise rolling counter so the TX re-arm loop engages. */
    subghz_block_generic_global.cnt_is_available = true;
    subghz_block_generic_global.cnt_length_bit = 16U;
    subghz_block_generic_global.current_cnt = instance->generic.cnt;

    const uint8_t* k = instance->raw_bytes;

    /* Preview the pressed D-pad button on screen: remap the displayed button so
     * the info line changes as the user presses Unlock/Trunk/Panic/Start. */
    subghz_custom_btn_set_max(5);
    uint8_t display_btn = (uint8_t)instance->generic.btn;
    uint8_t custom_btn_id = subghz_custom_btn_get();
    if(custom_btn_id != SUBGHZ_CUSTOM_BTN_OK) {
        display_btn = ford_v2_ui_button(custom_btn_id, (uint8_t)instance->generic.btn);
    }

    furi_string_cat_printf(
        output,
        "%s %dbit\r\n"
        "Key:%02X%02X%02X%02X%02X%02X%02X%02X%02X%02X%02X\r\n"
        "Sn:%08lX Btn:%02X [%s]\r\n"
        "Cnt:%u Struct:%s\r\n"
        "Tail31:%08lX\r\n"
        "TailRaw:%02X%02X%02X%02X%02X\r\n",
        instance->generic.protocol_name,
        (int)instance->generic.data_count_bit,
        k[2],
        k[3],
        k[4],
        k[5],
        k[6],
        k[7],
        k[8],
        k[9],
        k[10],
        k[11],
        k[12],
        (unsigned long)instance->generic.serial,
        display_btn,
        ford_v2_button_name(display_btn),
        (unsigned)instance->counter16,
        instance->structure_ok ? "OK" : "BAD",
        (unsigned long)instance->tail31,
        k[8],
        k[9],
        k[10],
        k[11],
        k[12]);
}

static const SubGhzDecodeEntry ford_v2_items[] = {{.name = "Ford V2", .get_string = ford_v2_decode}};
static const SubGhzDecodeRegistry ford_v2_registry = {.items = ford_v2_items, .size = 1};
static const FlipperAppPluginDescriptor decode_ford_v2_descriptor = {.appid = SUBGHZ_DECODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_DECODE_PLUGIN_API_VERSION, .entry_point = &ford_v2_registry};
const FlipperAppPluginDescriptor* decode_ford_v2_ep(void) { return &decode_ford_v2_descriptor; }
