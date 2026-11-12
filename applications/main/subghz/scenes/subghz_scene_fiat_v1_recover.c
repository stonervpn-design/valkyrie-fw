#include "../subghz_i.h"
#include "../helpers/subghz_txrx_i.h"
#include <lib/subghz/protocols/fiat_v1.h>
#include <lib/subghz/protocols/hitag2_key_db.h>
#include <bt/bt_service/bt.h>

#define FIAT_V1_RECOVER_EV_DONE   (0xF1)
#define FIAT_V1_RECOVER_EV_L2_OK  (0xF2)

// ESP32 companion Fiat key-sweep offload (opcodes distinct from KeeLoq 0x10-0x13).
#define FIAT_BF_MSG_REQUEST  0x20
#define FIAT_BF_MSG_PROGRESS 0x21
#define FIAT_BF_MSG_RESULT   0x22
#define FIAT_BF_MSG_CANCEL   0x23

typedef enum {
    FiatPhaseL1 = 0,     // sweeping the first 8 keys on-device
    FiatPhaseL2Info = 1, // info screen shown, waiting for OK (no ESP32)
    FiatPhaseL2Local = 2, // sweeping keys [8,95) on-device
    FiatPhaseL2Esp32 = 3, // sweeping keys [8,95) over the ESP32
    FiatPhaseResult = 4,  // result widget shown
} FiatRecoverPhase;

typedef struct {
    SubGhz* subghz;
    FuriThread* thread;
    volatile bool cancel;
    uint32_t start_tick;

    uint32_t uid;
    uint8_t button;
    uint16_t control;
    uint32_t hop;

    uint8_t phase;
    uint8_t key_start;
    uint8_t key_end;
    uint32_t total; // combos in the current sweep (for progress/ETA)
    bool ble_offload;

    bool success;
    uint8_t found_key[6];
    uint32_t found_epoch;
} FiatV1RecoverCtx;

// --- progress callback shared by L1 + L2 local worker threads ---
static bool fiat_v1_recover_progress_cb(uint8_t progress, uint32_t combos_tested, void* context) {
    FiatV1RecoverCtx* ctx = context;
    if(ctx->cancel) return false;

    uint32_t elapsed_ms = furi_get_tick() - ctx->start_tick;
    uint32_t elapsed_sec = elapsed_ms / 1000;
    uint32_t combos_per_sec =
        (elapsed_ms > 0) ? (uint32_t)((uint64_t)combos_tested * 1000 / elapsed_ms) : 0;
    uint32_t total = ctx->total ? ctx->total : 1U;
    uint32_t remaining = (combos_tested < total) ? (total - combos_tested) : 0;
    uint32_t eta_sec = (combos_per_sec > 0) ? (remaining / combos_per_sec) : 0;

    subghz_view_fiat_v1_recover_update_stats(
        ctx->subghz->subghz_fiat_v1_recover,
        progress,
        combos_tested,
        combos_per_sec,
        elapsed_sec,
        eta_sec);
    return true;
}

static int32_t fiat_v1_recover_thread(void* context) {
    FiatV1RecoverCtx* ctx = context;
    ctx->success = fiat_v1_hitag2_recover_range(
        ctx->uid,
        ctx->button,
        ctx->control,
        ctx->hop,
        ctx->key_start,
        ctx->key_end,
        ctx->found_key,
        &ctx->found_epoch,
        fiat_v1_recover_progress_cb,
        ctx);
    view_dispatcher_send_custom_event(ctx->subghz->view_dispatcher, FIAT_V1_RECOVER_EV_DONE);
    return 0;
}

static void fiat_v1_recover_start_worker(FiatV1RecoverCtx* ctx, uint8_t key_start, uint8_t key_end) {
    ctx->key_start = key_start;
    ctx->key_end = key_end;
    ctx->total = fiat_v1_hitag2_recovery_total_range(key_start, key_end);
    ctx->cancel = false;
    ctx->start_tick = furi_get_tick();
    subghz_view_fiat_v1_recover_reset(ctx->subghz->subghz_fiat_v1_recover);
    view_dispatcher_switch_to_view(ctx->subghz->view_dispatcher, SubGhzViewIdFiatV1Recover);
    ctx->thread = furi_thread_alloc_ex("FiatV1Recover", 2048, fiat_v1_recover_thread, ctx);
    furi_thread_start(ctx->thread);
}

// --- ESP32 BLE offload for L2 ---
static void fiat_v1_ble_data_received(uint8_t* data, uint16_t size, void* context) {
    FiatV1RecoverCtx* ctx = context;
    if(size < 1 || ctx->cancel) return;

    if(data[0] == FIAT_BF_MSG_PROGRESS && size >= 6) {
        uint8_t pct = data[1];
        uint32_t tested = 0;
        memcpy(&tested, data + 2, 4);
        uint32_t elapsed_sec = (furi_get_tick() - ctx->start_tick) / 1000;
        uint32_t total = ctx->total ? ctx->total : 1U;
        uint32_t kps = (elapsed_sec > 0) ? (tested / elapsed_sec) : 0;
        uint32_t remaining = (tested < total) ? (total - tested) : 0;
        uint32_t eta = (kps > 0) ? (remaining / kps) : 0;
        subghz_view_fiat_v1_recover_update_stats(
            ctx->subghz->subghz_fiat_v1_recover, pct, tested, kps, elapsed_sec, eta);
    } else if(data[0] == FIAT_BF_MSG_RESULT && size >= 12) {
        uint8_t found = data[1];
        if(found == 1) {
            memcpy(ctx->found_key, data + 2, 6);
            memcpy(&ctx->found_epoch, data + 8, 4);
            ctx->success = true;
        } else {
            ctx->success = false;
        }
        view_dispatcher_send_custom_event(
            ctx->subghz->view_dispatcher, FIAT_V1_RECOVER_EV_DONE);
    }
}

static bool fiat_v1_ble_start_offload(FiatV1RecoverCtx* ctx) {
    Bt* bt = furi_record_open(RECORD_BT);
    if(!bt_is_connected(bt)) {
        furi_record_close(RECORD_BT);
        return false;
    }
    bt_set_custom_data_callback(bt, fiat_v1_ble_data_received, ctx);

    uint8_t req[14];
    req[0] = FIAT_BF_MSG_REQUEST;
    memcpy(req + 1, &ctx->uid, 4);
    req[5] = ctx->button;
    memcpy(req + 6, &ctx->control, 2);
    memcpy(req + 8, &ctx->hop, 4);
    req[12] = FIAT_V1_DEEP_SWEEP_KEY_COUNT; // key_start = 8
    req[13] = FIAT_V1_KNOWN_KEY_COUNT;      // key_end   = 95
    bt_custom_data_tx(bt, req, sizeof(req));
    furi_record_close(RECORD_BT);

    ctx->ble_offload = true;
    ctx->total = fiat_v1_hitag2_recovery_total_range(
        FIAT_V1_DEEP_SWEEP_KEY_COUNT, FIAT_V1_KNOWN_KEY_COUNT);
    ctx->start_tick = furi_get_tick();
    subghz_view_fiat_v1_recover_reset(ctx->subghz->subghz_fiat_v1_recover);
    view_dispatcher_switch_to_view(ctx->subghz->view_dispatcher, SubGhzViewIdFiatV1Recover);
    return true;
}

static void fiat_v1_ble_cleanup(FiatV1RecoverCtx* ctx) {
    if(!ctx->ble_offload) return;
    Bt* bt = furi_record_open(RECORD_BT);
    uint8_t cancel = FIAT_BF_MSG_CANCEL;
    bt_custom_data_tx(bt, &cancel, 1);
    bt_set_custom_data_callback(bt, NULL, NULL);
    furi_record_close(RECORD_BT);
    ctx->ble_offload = false;
}

static void fiat_v1_recover_stop_local(FiatV1RecoverCtx* ctx) {
    if(ctx->thread) {
        ctx->cancel = true;
        furi_thread_join(ctx->thread);
        furi_thread_free(ctx->thread);
        ctx->thread = NULL;
    }
}

static void fiat_v1_recover_view_callback(SubGhzCustomEvent event, void* context) {
    SubGhz* subghz = context;
    view_dispatcher_send_custom_event(subghz->view_dispatcher, event);
}

static void fiat_v1_recover_widget_callback(GuiButtonType result, InputType type, void* context) {
    SubGhz* subghz = context;
    if(type == InputTypeShort) {
        view_dispatcher_send_custom_event(subghz->view_dispatcher, result);
    }
}

// Info screen shown only when no ESP32 is connected before the slow on-device L2.
static void fiat_v1_recover_draw_l2_info(SubGhz* subghz) {
    widget_reset(subghz->widget);
    widget_add_text_box_element(
        subghz->widget,
        0,
        0,
        128,
        44,
        AlignCenter,
        AlignTop,
        "\e#L2 Sweep\e#\nL2 is SLOW without\nESP32 connected\n(~15 min on-device).",
        true);
    widget_add_button_element(
        subghz->widget, GuiButtonTypeCenter, "OK", fiat_v1_recover_widget_callback, subghz);
    view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdWidget);
}

static void fiat_v1_recover_draw_result(SubGhz* subghz, FiatV1RecoverCtx* ctx) {
    widget_reset(subghz->widget);

    if(ctx->success) {
        FuriString* str = furi_string_alloc();
        furi_string_printf(
            str,
            "\e#Key Recovered!\e#\n"
            "%02X %02X %02X %02X %02X %02X\n"
            "Epoch: 0x%05lX",
            ctx->found_key[0],
            ctx->found_key[1],
            ctx->found_key[2],
            ctx->found_key[3],
            ctx->found_key[4],
            ctx->found_key[5],
            ctx->found_epoch);
        widget_add_text_box_element(
            subghz->widget, 0, 0, 128, 42, AlignCenter, AlignTop, furi_string_get_cstr(str), true);
        furi_string_free(str);
        widget_add_button_element(
            subghz->widget, GuiButtonTypeLeft, "Apply", fiat_v1_recover_widget_callback, subghz);
        widget_add_button_element(
            subghz->widget, GuiButtonTypeRight, "CBF", fiat_v1_recover_widget_callback, subghz);
    } else {
        widget_add_text_box_element(
            subghz->widget,
            0,
            0,
            128,
            44,
            AlignCenter,
            AlignTop,
            "\e#No Key Found\e#\nNot in the key set.\nFull recovery needs\na PC.",
            true);
        widget_add_button_element(
            subghz->widget,
            GuiButtonTypeLeft,
            "Send Raw",
            fiat_v1_recover_widget_callback,
            subghz);
        widget_add_button_element(
            subghz->widget,
            GuiButtonTypeRight,
            "Manual",
            fiat_v1_recover_widget_callback,
            subghz);
    }
    view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdWidget);
}

static void fiat_v1_recover_apply_and_save(SubGhz* subghz, FiatV1RecoverCtx* ctx) {
    // Cache the recovered key by UID (Doctor-ported hitag2_key_db) so every future
    // capture of this fob — and live frames — decode instantly, not just this .sub.
    hitag2_key_db_save_key(ctx->uid, ctx->found_key, ctx->found_epoch);
    FlipperFormat* fff = subghz_txrx_get_fff_data(subghz->txrx);
    if(fff) {
        flipper_format_insert_or_update_hex(
            fff, FIAT_V1_HITAG2_KEY_FIELD, ctx->found_key, sizeof(ctx->found_key));
        flipper_format_insert_or_update_uint32(
            fff, FIAT_V1_HITAG2_EPOCH_FIELD, &ctx->found_epoch, 1U);
        subghz_save_protocol_to_file(subghz, fff, furi_string_get_cstr(subghz->file_path));
    }
}

void subghz_scene_fiat_v1_recover_on_enter(void* context) {
    SubGhz* subghz = context;

    FiatV1RecoverCtx* ctx = malloc(sizeof(FiatV1RecoverCtx));
    memset(ctx, 0, sizeof(FiatV1RecoverCtx));
    ctx->subghz = subghz;

    FlipperFormat* fff = subghz_txrx_get_fff_data(subghz->txrx);
    uint32_t value = 0;
    flipper_format_rewind(fff);
    flipper_format_read_uint32(fff, "Serial", &value, 1);
    ctx->uid = value;
    flipper_format_rewind(fff);
    flipper_format_read_uint32(fff, "Btn", &value, 1);
    ctx->button = (uint8_t)value;
    flipper_format_rewind(fff);
    flipper_format_read_uint32(fff, "Cnt", &value, 1);
    ctx->control = (uint16_t)value;
    flipper_format_rewind(fff);
    flipper_format_read_uint32(fff, "Hop", &value, 1);
    ctx->hop = value;

    scene_manager_set_scene_state(
        subghz->scene_manager, SubGhzSceneFiatV1Recover, (uint32_t)(uintptr_t)ctx);

    subghz_view_fiat_v1_recover_set_callback(
        subghz->subghz_fiat_v1_recover, fiat_v1_recover_view_callback, subghz);

    // L1: first 8 keys, on-device (fast).
    ctx->phase = FiatPhaseL1;
    fiat_v1_recover_start_worker(ctx, 0U, FIAT_V1_DEEP_SWEEP_KEY_COUNT);
}

bool subghz_scene_fiat_v1_recover_on_event(void* context, SceneManagerEvent event) {
    SubGhz* subghz = context;
    FiatV1RecoverCtx* ctx = (FiatV1RecoverCtx*)(uintptr_t)
        scene_manager_get_scene_state(subghz->scene_manager, SubGhzSceneFiatV1Recover);
    if(!ctx) return false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == FIAT_V1_RECOVER_EV_DONE) {
            // A local worker finishing, or an ESP32 result arriving.
            if(ctx->thread) {
                furi_thread_join(ctx->thread);
                furi_thread_free(ctx->thread);
                ctx->thread = NULL;
            }
            if(ctx->ble_offload) fiat_v1_ble_cleanup(ctx);

            if(ctx->success) {
                fiat_v1_recover_apply_and_save(subghz, ctx);
                ctx->phase = FiatPhaseResult;
                fiat_v1_recover_draw_result(subghz, ctx);
                return true;
            }

            // Not found yet.
            if(ctx->phase == FiatPhaseL1) {
                // Escalate to L2: ESP32 if connected, else the info screen.
                if(fiat_v1_ble_start_offload(ctx)) {
                    ctx->phase = FiatPhaseL2Esp32;
                } else {
                    ctx->phase = FiatPhaseL2Info;
                    fiat_v1_recover_draw_l2_info(subghz);
                }
                return true;
            }

            // L2 finished without a key.
            ctx->phase = FiatPhaseResult;
            fiat_v1_recover_draw_result(subghz, ctx);
            return true;

        } else if(event.event == GuiButtonTypeCenter && ctx->phase == FiatPhaseL2Info) {
            // OK on the info screen -> run L2 on-device.
            ctx->phase = FiatPhaseL2Local;
            fiat_v1_recover_start_worker(ctx, FIAT_V1_DEEP_SWEEP_KEY_COUNT, FIAT_V1_KNOWN_KEY_COUNT);
            return true;

        } else if(event.event == SubGhzCustomEventViewTransmitterBack) {
            fiat_v1_recover_stop_local(ctx);
            fiat_v1_ble_cleanup(ctx);
            free(ctx);
            scene_manager_set_scene_state(subghz->scene_manager, SubGhzSceneFiatV1Recover, 0);
            scene_manager_previous_scene(subghz->scene_manager);
            return true;

        } else if(event.event == GuiButtonTypeLeft) {
            fiat_v1_recover_stop_local(ctx);
            fiat_v1_ble_cleanup(ctx);
            free(ctx);
            scene_manager_set_scene_state(subghz->scene_manager, SubGhzSceneFiatV1Recover, 0);
            scene_manager_next_scene(subghz->scene_manager, SubGhzSceneTransmitter);
            return true;

        } else if(event.event == GuiButtonTypeRight) {
            bool was_success = ctx->success;
            fiat_v1_recover_stop_local(ctx);
            fiat_v1_ble_cleanup(ctx);
            free(ctx);
            scene_manager_set_scene_state(subghz->scene_manager, SubGhzSceneFiatV1Recover, 0);
            scene_manager_next_scene(
                subghz->scene_manager,
                was_success ? SubGhzSceneCounterBf : SubGhzSceneFiatV1Key);
            return true;
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        // Block Back while a sweep is running; allow it on info/result screens.
        if(ctx->phase == FiatPhaseL1 || ctx->phase == FiatPhaseL2Local ||
           ctx->phase == FiatPhaseL2Esp32) {
            return true;
        }
        fiat_v1_recover_stop_local(ctx);
        fiat_v1_ble_cleanup(ctx);
        free(ctx);
        scene_manager_set_scene_state(subghz->scene_manager, SubGhzSceneFiatV1Recover, 0);
        scene_manager_previous_scene(subghz->scene_manager);
        return true;
    }
    return false;
}

void subghz_scene_fiat_v1_recover_on_exit(void* context) {
    SubGhz* subghz = context;
    FiatV1RecoverCtx* ctx = (FiatV1RecoverCtx*)(uintptr_t)
        scene_manager_get_scene_state(subghz->scene_manager, SubGhzSceneFiatV1Recover);

    if(ctx) {
        fiat_v1_recover_stop_local(ctx);
        fiat_v1_ble_cleanup(ctx);
        free(ctx);
        scene_manager_set_scene_state(subghz->scene_manager, SubGhzSceneFiatV1Recover, 0);
    }
    widget_reset(subghz->widget);
}
