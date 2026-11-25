/* decode_cardin_s508.fal : SD get_string for cardin_s508. Generic-only. Valkyrie 2026-11-25. */
#include "subghz_decode_plugin_desc.h"
#include <lib/subghz/blocks/generic.h>

static void cardin_s508_decode(const SubGhzDecodeInput* input, FuriString* output) {
    if(!input || !input->generic) return;
    const SubGhzBlockGeneric* g = input->generic;
    furi_string_cat_printf(
        output,
        "%s\r\n"
        "Rolling (AES-128)\r\n"
        "Sync:110011110100\r\n"
        "Key:%08lX%08lX%08lX%08lX\r\n",
        g->protocol_name,
        (uint32_t)(g->data_2 >> 32),
        (uint32_t)(g->data_2 & 0xFFFFFFFF),
        (uint32_t)(g->data >> 32),
        (uint32_t)(g->data & 0xFFFFFFFF));
}

static const SubGhzDecodeEntry cardin_s508_items[] = {{.name = "Cardin S508", .get_string = cardin_s508_decode}};
static const SubGhzDecodeRegistry cardin_s508_registry = {.items = cardin_s508_items, .size = 1};
static const FlipperAppPluginDescriptor decode_cardin_s508_descriptor = {.appid = SUBGHZ_DECODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_DECODE_PLUGIN_API_VERSION, .entry_point = &cardin_s508_registry};
const FlipperAppPluginDescriptor* decode_cardin_s508_ep(void) { return &decode_cardin_s508_descriptor; }
