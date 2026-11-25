/* decode_keyfob1.fal : SD get_string for keyfob1. Generic-only. Valkyrie 2026-11-25. */
#include "subghz_decode_plugin_desc.h"
#include <lib/subghz/blocks/generic.h>

static const char* kf1_btn_name(uint8_t btn) {
    switch(btn & 0xF) {
    case 0xD:
        return "btnD";
    case 0xB:
        return "btnB";
    case 0x7:
        return "btn7";
    case 0xE:
        return "btn0";
    default:
        return "btn?";
    }
}

static void keyfob1_decode(const SubGhzDecodeInput* input, FuriString* output) {
    if(!input || !input->generic) return;
    const SubGhzBlockGeneric* g = input->generic;
    uint64_t data = g->data;
    uint32_t data2 = (uint32_t)g->data_2;
    uint64_t serial = (data >> 27) & 0x1FFFFFFFFULL; // 37-bit
    uint8_t btn = (uint8_t)((data >> 23) & 0xF);
    uint32_t cnt = (uint32_t)((data >> 13) & 0x3FF);
    uint64_t auth = (((uint64_t)(data & 0x1FFF)) << 29) | data2; // 42-bit

    furi_string_cat_printf(
        output,
        "%s %dbit\r\n"
        "Sn:%09llX (37b)\r\n"
        "Btn:%X [%s]  Cnt:%03lX\r\n"
        "Auth:%011llX (42b, keyed)",
        g->protocol_name,
        g->data_count_bit,
        (unsigned long long)serial,
        btn,
        kf1_btn_name(btn),
        (unsigned long)cnt,
        (unsigned long long)auth);
}

static const SubGhzDecodeEntry keyfob1_items[] = {{.name = "KeyFob1", .get_string = keyfob1_decode}};
static const SubGhzDecodeRegistry keyfob1_registry = {.items = keyfob1_items, .size = 1};
static const FlipperAppPluginDescriptor decode_keyfob1_descriptor = {.appid = SUBGHZ_DECODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_DECODE_PLUGIN_API_VERSION, .entry_point = &keyfob1_registry};
const FlipperAppPluginDescriptor* decode_keyfob1_ep(void) { return &decode_keyfob1_descriptor; }
