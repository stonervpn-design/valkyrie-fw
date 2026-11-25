/* decode_mitsubishi_v2.fal : SD get_string for mitsubishi_v2. Generic-only. Valkyrie 2026-11-25. */
#include "subghz_decode_plugin_desc.h"
#include <lib/subghz/blocks/generic.h>

static const char* mv2_btn_name(uint8_t btn) {
    switch(btn & 0xFE) {
    case 0x16:
        return "Lock";
    case 0x46:
        return "Unlock";
    case 0x26:
        return "Btn3";
    default:
        return "Unknown";
    }
}

static void mitsubishi_v2_decode(const SubGhzDecodeInput* input, FuriString* output) {
    if(!input || !input->generic) return;
    const SubGhzBlockGeneric* g = input->generic;
    uint8_t btn = (uint8_t)((g->data >> 16) & 0xFF);
    uint64_t hop = (((uint64_t)(g->data & 0xFF)) << 32) | (uint32_t)g->data_2;
    furi_string_cat_printf(
        output,
        "%s %dbit\r\n"
        "Key:%012llX%03lX\r\n"
        "Sn:%06lX Btn:%02X [%s]\r\n"
        "Cnt:%02lX Hop:%010llX",
        g->protocol_name,
        g->data_count_bit,
        (unsigned long long)g->data,
        (unsigned long)((uint32_t)g->data_2 >> 20),
        (unsigned long)g->serial,
        btn,
        mv2_btn_name(btn),
        (unsigned long)(g->cnt & 0xFF),
        (unsigned long long)hop);
}

static const SubGhzDecodeEntry mitsubishi_v2_items[] = {{.name = "Mitsubishi V2", .get_string = mitsubishi_v2_decode}};
static const SubGhzDecodeRegistry mitsubishi_v2_registry = {.items = mitsubishi_v2_items, .size = 1};
static const FlipperAppPluginDescriptor decode_mitsubishi_v2_descriptor = {.appid = SUBGHZ_DECODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_DECODE_PLUGIN_API_VERSION, .entry_point = &mitsubishi_v2_registry};
const FlipperAppPluginDescriptor* decode_mitsubishi_v2_ep(void) { return &decode_mitsubishi_v2_descriptor; }
