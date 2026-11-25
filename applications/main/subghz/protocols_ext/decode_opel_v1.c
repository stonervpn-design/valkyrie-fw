/* decode_opel_v1.fal : SD get_string for opel_v1. Generic-only split (layout-safe:
 * reads input->generic, not a mirrored decoder struct). Valkyrie 2026-11-25.
 * The lib get_string calls opel_v1_parse() then this plugin; format matches the
 * prior in-firmware formatter exactly. */
#include "subghz_decode_plugin_desc.h"
#include <lib/subghz/blocks/generic.h>

#define OPEL_V1_BTN_UNLOCK 0xA
#define OPEL_V1_BTN_LOCK   0xB

static const char* opel_v1_btn_name(uint8_t btn) {
    switch(btn) {
    case OPEL_V1_BTN_UNLOCK:
        return "Unlock";
    case OPEL_V1_BTN_LOCK:
        return "Lock";
    default:
        return "Unknown";
    }
}

static void opel_v1_decode(const SubGhzDecodeInput* input, FuriString* output) {
    if(!input || !input->generic) return;
    const SubGhzBlockGeneric* g = input->generic;

    furi_string_cat_printf(
        output,
        "%s %dbit\r\n"
        "Key:%015llX\r\n"
        "Sn:%06lX Btn:%X [%s]\r\n"
        "Hop:%08lX",
        g->protocol_name,
        g->data_count_bit,
        (unsigned long long)g->data,
        (unsigned long)g->serial,
        g->btn,
        opel_v1_btn_name(g->btn),
        (unsigned long)(g->data & 0xFFFFFFFF));
}

static const SubGhzDecodeEntry opel_v1_items[] = {{.name = "Opel V1", .get_string = opel_v1_decode}};
static const SubGhzDecodeRegistry opel_v1_registry = {.items = opel_v1_items, .size = 1};
static const FlipperAppPluginDescriptor decode_opel_v1_descriptor = {.appid = SUBGHZ_DECODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_DECODE_PLUGIN_API_VERSION, .entry_point = &opel_v1_registry};
const FlipperAppPluginDescriptor* decode_opel_v1_ep(void) { return &decode_opel_v1_descriptor; }
