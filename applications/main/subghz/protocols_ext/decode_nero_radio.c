/* decode_nero_radio.fal : SD get_string for nero_radio (auto-split v5). Valkyrie2.0 2026-10-21. */
#include "subghz_decode_plugin_desc.h"
#include <string.h>
#include <lib/subghz/protocols/nero_radio.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>

struct SubGhzProtocolDecoderNeroRadio {
    SubGhzProtocolDecoderBase base;

    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    uint16_t header_count;
};

static void subghz_protocol_nero_radio_parse_data(SubGhzBlockGeneric* instance);

static void subghz_protocol_nero_radio_parse_data(SubGhzBlockGeneric* instance) {

    instance->btn = (instance->data >> 24) & 0xF;
    instance->data_2 = ((instance->data >> 28) << 16) | ((instance->data >> 8) & 0xFFFF);
}

static void nero_radio_decode(const SubGhzDecodeInput* input, FuriString* output) {
    if(!input || !input->decoder) return;
    SubGhzProtocolDecoderNeroRadio* instance = input->decoder;


    uint32_t code_found_hi = instance->generic.data >> 32;
    uint32_t code_found_lo = instance->generic.data & 0x00000000ffffffff;

    uint64_t code_found_reverse = subghz_protocol_blocks_reverse_key(
        instance->generic.data, instance->generic.data_count_bit);

    uint32_t code_found_reverse_hi = code_found_reverse >> 32;
    uint32_t code_found_reverse_lo = code_found_reverse & 0x00000000ffffffff;

    subghz_protocol_nero_radio_parse_data(&instance->generic);

    subghz_block_generic_global.btn_is_available = false;
    subghz_block_generic_global.current_btn = instance->generic.btn;
    subghz_block_generic_global.btn_length_bit = 4;

    furi_string_cat_printf(
        output,
        "%s %dbit\r\n"
        "Key:0x%lX%08lX\r\n"
        "Yek:0x%lX%08lX\r\n"
        "Sn: 0x%llX \r\n"
        "CRC?: 0x%02X\r\n"
        "Btn: %X\r\n",
        instance->generic.protocol_name,
        instance->generic.data_count_bit,
        code_found_hi,
        code_found_lo,
        code_found_reverse_hi,
        code_found_reverse_lo,
        instance->generic.data_2,
        (uint8_t)(instance->generic.data & 0xFF),
        instance->generic.btn);
}

static const SubGhzDecodeEntry nero_radio_items[] = {{.name = "Nero Radio", .get_string = nero_radio_decode}};
static const SubGhzDecodeRegistry nero_radio_registry = {.items = nero_radio_items, .size = 1};
static const FlipperAppPluginDescriptor decode_nero_radio_descriptor = {.appid = SUBGHZ_DECODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_DECODE_PLUGIN_API_VERSION, .entry_point = &nero_radio_registry};
const FlipperAppPluginDescriptor* decode_nero_radio_ep(void) { return &decode_nero_radio_descriptor; }
