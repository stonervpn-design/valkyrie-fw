#include "../subghz_i.h"
#include "../helpers/subghz_txrx_i.h"
#include <lib/subghz/protocols/fiat_v1.h>
#include <lib/subghz/protocols/hitag2_key_db.h>
#include <flipper_format/flipper_format_i.h>
#include <lib/toolbox/stream/stream.h>
#include <furi.h>
#include <bt/bt_service/bt.h>

/* "Chameleon Ultra Key": the Valkyrie app reads a Fiat fob's 125 kHz Hitag2
 * transponder with a Chameleon Ultra, recovers the 48-bit key, converts it to
 * the Flipper fiat bit order (app-side KeyConvert.pm3Hitag2ToFiat) and PUSHES it
 * here over the BLE custom-data channel. We apply it with zero key entry:
 *   SET_FOB  [0]=0x30 [1..4]=uid (LE) [5]=button [6..11]=key[6]   (12 bytes)
 * On receipt we cache the key by UID (hitag2_key_db, so future sub-GHz captures
 * of this fob decode keyed) and either PATCH the loaded capture (same UID) or
 * SYNTHESIZE a fresh Fiat V1 record (different/no matching UID), then go straight
 * to the transmitter. NOTE: the app flags the key UNVERIFIED until round-tripped
 * against a real car; emulation correctness is unproven until then. */

#define FIAT_CU_MSG_SET_FOB 0x30
#define FIAT_CU_EV_DONE     (0xF3)
#define FIAT_CU_EV_TIMEOUT  (0xF4)
#define FIAT_CU_TIMEOUT_MS  90000U
#define FIAT_CU_PRESET      "FuriHalSubGhzPresetOok650Async"
#define FIAT_CU_FREQ        433920000U
#define FIAT_CU_BIT         102U

typedef enum {
    FiatCuPhaseWait = 0, // BT connected: waiting for the app to push a key
    FiatCuPhaseConnect,  // no BT: Retry screen
    FiatCuPhaseResult,   // key received + applied
} FiatCuPhase;

typedef struct {
    SubGhz* subghz;
    uint8_t phase;
    bool ble_open;
    volatile bool got;
    uint32_t uid;
    uint8_t button;
    uint8_t key[6];
    bool synthesized;
    FuriTimer* timeout;
} FiatCuCtx;

static void fiat_cu_widget_callback(GuiButtonType result, InputType type, void* context) {
    SubGhz* subghz = context;
    if(type == InputTypeShort) {
        view_dispatcher_send_custom_event(subghz->view_dispatcher, result);
    }
}

static void fiat_cu_ble_data_received(uint8_t* data, uint16_t size, void* context) {
    FiatCuCtx* ctx = context;
    if(ctx->got || size < 12 || data[0] != FIAT_CU_MSG_SET_FOB) return;
    ctx->uid = (uint32_t)data[1] | ((uint32_t)data[2] << 8) | ((uint32_t)data[3] << 16) |
               ((uint32_t)data[4] << 24);
    ctx->button = data[5];
    if(ctx->button != 0x1U && ctx->button != 0x2U && ctx->button != 0x4U && ctx->button != 0x8U) {
        ctx->button = 0x1U; // keep enc_fiat_v1 button_valid happy
    }
    memcpy(ctx->key, data + 6, 6);
    ctx->got = true;
    view_dispatcher_send_custom_event(ctx->subghz->view_dispatcher, FIAT_CU_EV_DONE);
}

static void fiat_cu_timeout_cb(void* context) {
    FiatCuCtx* ctx = context;
    if(!ctx->got) view_dispatcher_send_custom_event(ctx->subghz->view_dispatcher, FIAT_CU_EV_TIMEOUT);
}

static void fiat_cu_ble_close(FiatCuCtx* ctx) {
    if(!ctx->ble_open) return;
    Bt* bt = furi_record_open(RECORD_BT);
    bt_set_custom_data_callback(bt, NULL, NULL);
    furi_record_close(RECORD_BT);
    ctx->ble_open = false;
}

static bool fiat_cu_ble_open(FiatCuCtx* ctx) {
    Bt* bt = furi_record_open(RECORD_BT);
    bool connected = bt_is_connected(bt);
    if(connected) bt_set_custom_data_callback(bt, fiat_cu_ble_data_received, ctx);
    furi_record_close(RECORD_BT);
    ctx->ble_open = connected;
    return connected;
}

/* Build a fresh, transmittable Fiat V1 record in txrx->fff_data from (uid,button,key).
 * The encoder recomputes Hop/Raw from the Hitag2 key+epoch, so Cnt/epoch start at 0. */
static void fiat_cu_synth(SubGhzTxRx* txrx, uint32_t uid, uint8_t button, const uint8_t key[6]) {
    subghz_txrx_set_preset(txrx, FIAT_CU_PRESET, FIAT_CU_FREQ, NULL, 0);
    FlipperFormat* fff = subghz_txrx_get_fff_data(txrx);
    Stream* s = flipper_format_get_raw_stream(fff);
    stream_clean(s);
    flipper_format_write_header_cstr(fff, "Flipper SubGhz Key File", 1);
    uint32_t v32 = FIAT_CU_FREQ;
    flipper_format_write_uint32(fff, "Frequency", &v32, 1);
    flipper_format_write_string_cstr(fff, "Preset", FIAT_CU_PRESET);
    flipper_format_write_string_cstr(fff, "Protocol", FIAT_V1_PROTOCOL_NAME);
    v32 = FIAT_CU_BIT;
    flipper_format_write_uint32(fff, "Bit", &v32, 1);
    uint8_t keygen[8] = {
        (uint8_t)(uid >> 24), (uint8_t)(uid >> 16), (uint8_t)(uid >> 8), (uint8_t)uid, 0, 0, 0, 0};
    flipper_format_write_hex(fff, "Key", keygen, 8);
    v32 = uid;
    flipper_format_write_uint32(fff, "Serial", &v32, 1);
    v32 = button;
    flipper_format_write_uint32(fff, "Btn", &v32, 1);
    v32 = 0;
    flipper_format_write_uint32(fff, "Cnt", &v32, 1);
    flipper_format_write_hex(fff, FIAT_V1_HITAG2_KEY_FIELD, key, 6);
    v32 = 0;
    flipper_format_write_uint32(fff, FIAT_V1_HITAG2_EPOCH_FIELD, &v32, 1);
}

static void fiat_cu_apply(SubGhz* subghz, FiatCuCtx* ctx) {
    hitag2_key_db_save_key(ctx->uid, ctx->key, 0U);

    FlipperFormat* fff = subghz_txrx_get_fff_data(subghz->txrx);
    uint32_t loaded_serial = 0;
    if(fff) {
        flipper_format_rewind(fff);
        flipper_format_read_uint32(fff, "Serial", &loaded_serial, 1);
    }

    if(fff && loaded_serial == ctx->uid) {
        // Patch the loaded capture of this very fob, keep its counter/template, persist.
        uint32_t epoch = 0;
        flipper_format_insert_or_update_hex(fff, FIAT_V1_HITAG2_KEY_FIELD, ctx->key, 6);
        flipper_format_insert_or_update_uint32(fff, FIAT_V1_HITAG2_EPOCH_FIELD, &epoch, 1);
        subghz_save_protocol_to_file(subghz, fff, furi_string_get_cstr(subghz->file_path));
        ctx->synthesized = false;
    } else {
        // No matching capture: synthesize a fresh fob from the pushed fields.
        fiat_cu_synth(subghz->txrx, ctx->uid, ctx->button, ctx->key);
        ctx->synthesized = true;
    }
}

static void fiat_cu_draw_wait(SubGhz* subghz) {
    widget_reset(subghz->widget);
    widget_add_text_box_element(
        subghz->widget,
        0,
        0,
        128,
        44,
        AlignCenter,
        AlignTop,
        "\e#Waiting for CU Key\e#\nRead the fob in the Valkyrie\napp, then Send to Flipper.",
        true);
    widget_add_button_element(
        subghz->widget, GuiButtonTypeCenter, "Cancel", fiat_cu_widget_callback, subghz);
    view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdWidget);
}

static void fiat_cu_draw_connect_error(SubGhz* subghz) {
    widget_reset(subghz->widget);
    widget_add_text_box_element(
        subghz->widget,
        0,
        0,
        128,
        44,
        AlignCenter,
        AlignTop,
        "\e#No BT Companion\e#\nPair the Valkyrie app over\nBluetooth, then Retry.",
        true);
    widget_add_button_element(
        subghz->widget, GuiButtonTypeCenter, "Retry", fiat_cu_widget_callback, subghz);
    view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdWidget);
}

static void fiat_cu_draw_result(SubGhz* subghz, FiatCuCtx* ctx) {
    widget_reset(subghz->widget);
    FuriString* str = furi_string_alloc();
    furi_string_printf(
        str,
        "\e#Key Set (unverified)\e#\n"
        "UID %08lX %s\n"
        "%02X%02X%02X%02X%02X%02X",
        (unsigned long)ctx->uid,
        ctx->synthesized ? "new" : "patched",
        ctx->key[0],
        ctx->key[1],
        ctx->key[2],
        ctx->key[3],
        ctx->key[4],
        ctx->key[5]);
    widget_add_text_box_element(
        subghz->widget, 0, 0, 128, 42, AlignCenter, AlignTop, furi_string_get_cstr(str), true);
    furi_string_free(str);
    widget_add_button_element(
        subghz->widget, GuiButtonTypeCenter, "Emulate", fiat_cu_widget_callback, subghz);
    view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdWidget);
}

static void fiat_cu_start_wait(SubGhz* subghz, FiatCuCtx* ctx) {
    if(fiat_cu_ble_open(ctx)) {
        ctx->phase = FiatCuPhaseWait;
        ctx->got = false;
        furi_timer_start(ctx->timeout, FIAT_CU_TIMEOUT_MS);
        fiat_cu_draw_wait(subghz);
    } else {
        ctx->phase = FiatCuPhaseConnect;
        fiat_cu_draw_connect_error(subghz);
    }
}

void subghz_scene_fiat_v1_from_cu_on_enter(void* context) {
    SubGhz* subghz = context;
    FiatCuCtx* ctx = malloc(sizeof(FiatCuCtx));
    furi_check(ctx);
    memset(ctx, 0, sizeof(FiatCuCtx));
    ctx->subghz = subghz;
    ctx->timeout = furi_timer_alloc(fiat_cu_timeout_cb, FuriTimerTypeOnce, ctx);
    scene_manager_set_scene_state(
        subghz->scene_manager, SubGhzSceneFiatV1FromCu, (uint32_t)(uintptr_t)ctx);
    fiat_cu_start_wait(subghz, ctx);
}

bool subghz_scene_fiat_v1_from_cu_on_event(void* context, SceneManagerEvent event) {
    SubGhz* subghz = context;
    FiatCuCtx* ctx = (FiatCuCtx*)(uintptr_t)
        scene_manager_get_scene_state(subghz->scene_manager, SubGhzSceneFiatV1FromCu);
    if(!ctx) return false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == FIAT_CU_EV_DONE) {
            furi_timer_stop(ctx->timeout);
            fiat_cu_ble_close(ctx);
            fiat_cu_apply(subghz, ctx);
            ctx->phase = FiatCuPhaseResult;
            fiat_cu_draw_result(subghz, ctx);
            return true;
        } else if(event.event == FIAT_CU_EV_TIMEOUT && ctx->phase == FiatCuPhaseWait) {
            fiat_cu_ble_close(ctx);
            ctx->phase = FiatCuPhaseConnect;
            fiat_cu_draw_connect_error(subghz);
            return true;
        } else if(event.event == GuiButtonTypeCenter) {
            if(ctx->phase == FiatCuPhaseResult) {
                scene_manager_next_scene(subghz->scene_manager, SubGhzSceneTransmitter);
                return true;
            } else if(ctx->phase == FiatCuPhaseConnect) {
                fiat_cu_start_wait(subghz, ctx);
                return true;
            } else if(ctx->phase == FiatCuPhaseWait) {
                scene_manager_previous_scene(subghz->scene_manager);
                return true;
            }
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        scene_manager_previous_scene(subghz->scene_manager);
        return true;
    }
    return false;
}

void subghz_scene_fiat_v1_from_cu_on_exit(void* context) {
    SubGhz* subghz = context;
    FiatCuCtx* ctx = (FiatCuCtx*)(uintptr_t)
        scene_manager_get_scene_state(subghz->scene_manager, SubGhzSceneFiatV1FromCu);
    if(ctx) {
        if(ctx->timeout) {
            furi_timer_stop(ctx->timeout);
            furi_timer_free(ctx->timeout);
        }
        fiat_cu_ble_close(ctx);
        free(ctx);
        scene_manager_set_scene_state(subghz->scene_manager, SubGhzSceneFiatV1FromCu, 0);
    }
    widget_reset(subghz->widget);
}
