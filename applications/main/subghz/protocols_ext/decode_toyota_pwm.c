/* decode_toyota_pwm.fal : SD get_string for toyota_pwm. Generic-only split (reads input->generic,
 * including data_2). Format matches the prior in-firmware formatter. Valkyrie 2026-11-25. */
#include "subghz_decode_plugin_desc.h"
#include <lib/subghz/blocks/generic.h>

static void toyota_pwm_decode(const SubGhzDecodeInput* input, FuriString* output) {
    if(!input || !input->generic) return;
    const SubGhzBlockGeneric* g = input->generic;
    uint64_t data = g->data;
    uint16_t d2 = (uint16_t)g->data_2;

    furi_string_cat_printf(
        output,
        "%s %dbit\r\n"
        "Key:%016llX%04X\r\n"
        "(encrypted rolling)",
        g->protocol_name,
        g->data_count_bit,
        (unsigned long long)data,
        d2);
}

static const SubGhzDecodeEntry toyota_pwm_items[] = {{.name = "Toyota PWM", .get_string = toyota_pwm_decode}};
static const SubGhzDecodeRegistry toyota_pwm_registry = {.items = toyota_pwm_items, .size = 1};
static const FlipperAppPluginDescriptor decode_toyota_pwm_descriptor = {.appid = SUBGHZ_DECODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_DECODE_PLUGIN_API_VERSION, .entry_point = &toyota_pwm_registry};
const FlipperAppPluginDescriptor* decode_toyota_pwm_ep(void) { return &decode_toyota_pwm_descriptor; }
