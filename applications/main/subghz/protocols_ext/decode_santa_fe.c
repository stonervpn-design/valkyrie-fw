/* decode_santa_fe.fal : SD get_string for santa_fe (auto-split v5). Valkyrie2.0 2026-10-21. */
#include "subghz_decode_plugin_desc.h"
#include <string.h>
#include <lib/subghz/protocols/santa_fe.h>
#include <furi.h>
#include <string.h>
#include <lib/subghz/types.h>
#include <lib/subghz/protocols/base.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/blocks/custom_btn_i.h>
#include <lib/toolbox/manchester_decoder.h>
#include <flipper_format/flipper_format.h>
#include <lib/subghz/protocols/pp_auto_common.h>

#define SF_BYTES       10

struct SubGhzProtocolDecoderSantaFe {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    uint8_t data[SF_BYTES];
    uint16_t bit_count;
    uint32_t rolling;
};

static const char* sf_button_name(uint8_t b);
static uint8_t sf_ui_button(uint8_t custom, uint8_t original_btn);

static const char* sf_button_name(uint8_t b) {
    switch(b) {
    case 0x01:
        return "Lock";
    case 0x02:
        return "Unlock";
    case 0x04:
        return "Trunk";
    case 0x08:
        return "Panic";
    default:
        return "Unknown";
    }
}

/* Map a pressed D-pad direction to the Santa Fe button code for the on-screen
 * preview. Must match the enc_santa_fe encoder switch and the custom_btn_labels
 * row { "SantaFe 13-16", up=Lock, down=Unlock, left=Trunk, right=Panic }. */
static uint8_t sf_ui_button(uint8_t custom, uint8_t original_btn) {
    switch(custom) {
    case SUBGHZ_CUSTOM_BTN_UP:
        return 0x01; /* Lock */
    case SUBGHZ_CUSTOM_BTN_DOWN:
        return 0x02; /* Unlock */
    case SUBGHZ_CUSTOM_BTN_LEFT:
        return 0x04; /* Trunk */
    case SUBGHZ_CUSTOM_BTN_RIGHT:
        return 0x08; /* Panic */
    case SUBGHZ_CUSTOM_BTN_OK:
    default:
        return original_btn;
    }
}

static void santa_fe_decode(const SubGhzDecodeInput* input, FuriString* output) {
    if(!input || !input->decoder) return;
    SubGhzProtocolDecoderSantaFe* instance = input->decoder;

    /* Advertise the rolling counter so the transmitter "hold to roll"
     * (fob comfort open/close) re-arm loop engages. */
    subghz_block_generic_global.cnt_is_available = true;
    subghz_block_generic_global.cnt_length_bit = 32U;
    subghz_block_generic_global.current_cnt = (uint32_t)(instance->generic.data >> 32);

    /* Preview the pressed D-pad button on screen: read the active custom button
     * and remap the displayed button so the info line tracks the selection. */
    subghz_custom_btn_set_max(4);
    uint8_t display_btn = (uint8_t)instance->generic.btn;
    uint8_t custom_btn_id = subghz_custom_btn_get();
    if(custom_btn_id != SUBGHZ_CUSTOM_BTN_OK) {
        display_btn = sf_ui_button(custom_btn_id, display_btn);
    }

    furi_string_cat_printf(
        output,
        "%s %dbit\r\n"
        "Roll:%08lX\r\n"
        "Sn:%06lX Cnt:%02X\r\n"
        "Btn:%s\r\n",
        instance->generic.protocol_name,
        instance->generic.data_count_bit,
        (unsigned long)instance->rolling,
        (unsigned long)(instance->generic.serial & 0xFFFFFF),
        (unsigned int)(instance->generic.cnt & 0xFF),
        sf_button_name(display_btn));
}

static const SubGhzDecodeEntry santa_fe_items[] = {{.name = "SantaFe 13-16", .get_string = santa_fe_decode}};
static const SubGhzDecodeRegistry santa_fe_registry = {.items = santa_fe_items, .size = 1};
static const FlipperAppPluginDescriptor decode_santa_fe_descriptor = {.appid = SUBGHZ_DECODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_DECODE_PLUGIN_API_VERSION, .entry_point = &santa_fe_registry};
const FlipperAppPluginDescriptor* decode_santa_fe_ep(void) { return &decode_santa_fe_descriptor; }
