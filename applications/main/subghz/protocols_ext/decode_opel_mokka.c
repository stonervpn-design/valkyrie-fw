/* decode_opel_mokka.fal : SD get_string for opel_mokka. Valkyrie2.0 2026-12-19. */
#include "subghz_decode_plugin_desc.h"
#include <string.h>
#include <lib/subghz/protocols/opel_mokka.h>
#include <lib/subghz/protocols/pp_auto_common.h>

#define OPEL_MOKKA_ROW_BYTES 34U

struct SubGhzProtocolDecoderOpelMokka {
    SubGhzProtocolDecoderBase base;

    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    // NOTE: must mirror the core decoder struct in lib/subghz/protocols/opel_mokka.c
    // exactly — this plugin casts input->decoder to read generic/crc_check.
    int32_t time_since_last;
    bool lead_zero_pending;
    uint16_t row_bits;
    uint8_t row[OPEL_MOKKA_ROW_BYTES];
    bool crc_check;
};

static const char* opel_mokka_get_event_name(uint8_t event) {
    switch(event) {
    case 26:
        return "Lock/Unlock";
    case 3:
        return "Proximity";
    default:
        return "Other";
    }
}

static void opel_mokka_decode(const SubGhzDecodeInput* input, FuriString* output) {
    if(!input || !input->decoder) return;
    SubGhzProtocolDecoderOpelMokka* instance = input->decoder;

    uint8_t event = instance->generic.btn;
    uint32_t extra = instance->generic.cnt & 0x3FFFF; // 18 bits

    furi_string_cat_printf(
        output,
        "%s %dbit\r\n"
        "Key:%03X\r\n"
        "Evt:%02X:%s\r\n"
        "Enc:%016llX\r\n"
        "Tail:%05lX  (rolling, no CRC)\r\n",
        instance->generic.protocol_name,
        instance->generic.data_count_bit,
        (unsigned int)(instance->generic.serial & 0x7FF),
        event,
        opel_mokka_get_event_name(event),
        (unsigned long long)instance->generic.data,
        (unsigned long)extra);
}

static const SubGhzDecodeEntry opel_mokka_items[] = {
    {.name = OPEL_MOKKA_PROTOCOL_NAME, .get_string = opel_mokka_decode}};
static const SubGhzDecodeRegistry opel_mokka_registry = {.items = opel_mokka_items, .size = 1};
static const FlipperAppPluginDescriptor decode_opel_mokka_descriptor = {
    .appid = SUBGHZ_DECODE_PLUGIN_APP_ID,
    .ep_api_version = SUBGHZ_DECODE_PLUGIN_API_VERSION,
    .entry_point = &opel_mokka_registry};
const FlipperAppPluginDescriptor* decode_opel_mokka_ep(void) {
    return &decode_opel_mokka_descriptor;
}
