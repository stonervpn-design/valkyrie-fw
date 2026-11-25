/* decode_honda_v0.fal : SD get_string for honda_v0. Generic-only split (layout-safe:
 * reads input->generic). Format matches the prior in-firmware formatter. Valkyrie 2026-11-25. */
#include "subghz_decode_plugin_desc.h"
#include <lib/subghz/blocks/generic.h>

static const char* hv0_btn_name(uint8_t btn) {
    switch(btn) {
    case 0x3:
        return "A";
    case 0xB:
        return "B";
    default:
        return "?";
    }
}

static void honda_v0_decode(const SubGhzDecodeInput* input, FuriString* output) {
    if(!input || !input->generic) return;
    const SubGhzBlockGeneric* g = input->generic;
    uint64_t val = g->data;
    uint32_t seq = (uint32_t)((val >> 40) & 0xFFFF);
    uint32_t id = (uint32_t)((val >> 16) & 0xFFFFFF);
    uint8_t byte5 = (uint8_t)((val >> 8) & 0xFF);
    uint8_t byte6 = (uint8_t)(val & 0xFF);
    uint8_t btn = byte5 & 0x0F;

    furi_string_cat_printf(
        output,
        "%s %dbit\r\n"
        "Sn:%06lX  Btn:%X [%s]\r\n"
        "Cmd:%02lX Cnt:%02lX\r\n"
        "Hop:%02X%02X (keyed)",
        g->protocol_name,
        g->data_count_bit,
        (unsigned long)id,
        btn,
        hv0_btn_name(btn),
        (unsigned long)(seq >> 8),
        (unsigned long)(seq & 0xFF),
        byte5,
        byte6);
}

static const SubGhzDecodeEntry honda_v0_items[] = {{.name = "Honda V0", .get_string = honda_v0_decode}};
static const SubGhzDecodeRegistry honda_v0_registry = {.items = honda_v0_items, .size = 1};
static const FlipperAppPluginDescriptor decode_honda_v0_descriptor = {.appid = SUBGHZ_DECODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_DECODE_PLUGIN_API_VERSION, .entry_point = &honda_v0_registry};
const FlipperAppPluginDescriptor* decode_honda_v0_ep(void) { return &decode_honda_v0_descriptor; }
