/* decode_mitsubishi_v3.fal : SD get_string for mitsubishi_v3. Generic-only split
 * (layout-safe: reads input->generic). Previews the pressed D-pad button so the
 * displayed name tracks what will transmit. Valkyrie 2026-12-16. */
#include "subghz_decode_plugin_desc.h"
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/custom_btn_i.h>

#define MV3_BTN_LOCK   0x3
#define MV3_BTN_UNLOCK 0x4

static const char* mv3_btn_name(uint8_t btn) {
    switch(btn) {
    case MV3_BTN_LOCK:
        return "Lock";
    case MV3_BTN_UNLOCK:
        return "Unlock";
    default:
        return "?";
    }
}

/* Mirrors the encoder D-pad switch: Up = Lock, Down = Unlock; else keep captured.
 * custom_btn_labels row { "Mitsubishi V3", up=Lock, down=Unlock }. */
static uint8_t mv3_ui_button(uint8_t custom, uint8_t original_btn) {
    switch(custom) {
    case SUBGHZ_CUSTOM_BTN_UP:
        return MV3_BTN_LOCK;
    case SUBGHZ_CUSTOM_BTN_DOWN:
        return MV3_BTN_UNLOCK;
    case SUBGHZ_CUSTOM_BTN_OK:
    default:
        return original_btn;
    }
}

static void mitsubishi_v3_decode(const SubGhzDecodeInput* input, FuriString* output) {
    if(!input || !input->generic) return;
    const SubGhzBlockGeneric* g = input->generic;
    uint64_t val = g->data;
    uint32_t id = (uint32_t)((val >> 16) & 0xFFFFFF);
    uint8_t ctr = (uint8_t)((val >> 40) & 0xFF);
    uint8_t byte6 = (uint8_t)(val & 0xFF);

    subghz_custom_btn_set_max(2);
    uint8_t display_btn = (uint8_t)(g->btn & 0x0F);
    uint8_t custom_btn_id = subghz_custom_btn_get();
    if(custom_btn_id != SUBGHZ_CUSTOM_BTN_OK) {
        display_btn = mv3_ui_button(custom_btn_id, display_btn);
    }

    furi_string_cat_printf(
        output,
        "%s %dbit\r\n"
        "Sn:%06lX  Btn:%X [%s]\r\n"
        "Cnt:%02X  Crc:%02X",
        g->protocol_name,
        g->data_count_bit,
        (unsigned long)id,
        display_btn,
        mv3_btn_name(display_btn),
        ctr,
        byte6);
}

static const SubGhzDecodeEntry mitsubishi_v3_items[] = {
    {.name = "Mitsubishi V3", .get_string = mitsubishi_v3_decode}};
static const SubGhzDecodeRegistry mitsubishi_v3_registry = {
    .items = mitsubishi_v3_items,
    .size = 1};
static const FlipperAppPluginDescriptor decode_mitsubishi_v3_descriptor = {
    .appid = SUBGHZ_DECODE_PLUGIN_APP_ID,
    .ep_api_version = SUBGHZ_DECODE_PLUGIN_API_VERSION,
    .entry_point = &mitsubishi_v3_registry};
const FlipperAppPluginDescriptor* decode_mitsubishi_v3_ep(void) {
    return &decode_mitsubishi_v3_descriptor;
}
