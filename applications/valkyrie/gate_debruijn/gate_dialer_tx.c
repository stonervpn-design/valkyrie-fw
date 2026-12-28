#include "gate_dialer_tx.h"

#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_subghz.h>
#include <toolbox/level_duration.h>
#include <string.h>
#include "radio_device_loader.h"

#define TAG "GateDialerTx"

extern const uint8_t subghz_device_cc1101_preset_ook_650khz_async_regs[];

struct GateDialerTx {
    GateDialerTxConfig cfg;
    uint32_t space; /* code count = 2^nbits */
    uint32_t te; /* base element time */

    /* current frame, pre-merged into OOK runs */
    GateRun runs[GATE_FRAME_MAX_BITS];
    size_t nruns;
    size_t run_idx;
    bool need_build;
    bool first_frame;

    /* sweep position (written in DMA callback context) */
    volatile uint16_t pass; /* 1..passes; > passes means finished */
    volatile uint32_t code; /* 0..space-1 */
    uint8_t rep; /* 0..repeats-1 */
    volatile uint32_t emitted_codes; /* codes fully sent across all passes */

    const SubGhzDevice* device; /* selected radio (external if present) */
    bool running;
};

static size_t build_frame(GateDialerTx* tx, uint32_t code) {
    if(tx->cfg.kind == GateFrameDip) {
        return gate_frame_dip_runs(
            tx->cfg.enc,
            tx->cfg.k,
            code,
            tx->cfg.npos,
            tx->cfg.te_short,
            tx->cfg.te_long,
            tx->cfg.sync_mult,
            tx->runs,
            GATE_FRAME_MAX_BITS);
    }
    /* Chamberlain: bit array -> run-length merge */
    uint8_t bits[GATE_FRAME_MAX_BITS];
    size_t nb = 0;
    if(tx->cfg.kind == GateFrameChamberlain) {
        nb = gate_frame_chamberlain(code, tx->cfg.nbits, bits, sizeof(bits));
    }
    if(nb == 0) return 0;
    return gate_frame_merge(bits, nb, tx->te, tx->runs, GATE_FRAME_MAX_BITS);
}

/* Total airtime of one frame in microseconds. Every symbol in a given config
 * has identical total duration (PWM: ts+tl; PT2262: 2*(ts+tl)), so building
 * code 0 and summing is exact for all codes. */
static uint64_t frame_us_for(GateDialerTx* tx) {
    size_t nr = build_frame(tx, 0);
    uint64_t us = 0;
    for(size_t i = 0; i < nr; i++) us += tx->runs[i].duration_us;
    /* leave tx->runs ready for the first yield (run_idx starts at 0) */
    return us;
}

uint32_t gate_dialer_tx_codes(const GateDialerTx* tx) {
    return tx ? tx->space : 0;
}

uint32_t gate_dialer_tx_airtime_ms(const GateDialerTx* tx) {
    if(!tx) return 0;
    uint64_t frame_us = frame_us_for((GateDialerTx*)tx);
    uint64_t total = frame_us * tx->cfg.repeats * tx->space * tx->cfg.passes;
    return (uint32_t)(total / 1000u);
}

GateDialerTx* gate_dialer_tx_alloc(const GateDialerTxConfig* cfg) {
    if(!cfg) return NULL;
    uint32_t space = 0;
    uint32_t te = 0;
    if(cfg->kind == GateFrameChamberlain) {
        space = gate_frame_chamberlain_space(cfg->nbits);
        te = GATE_FRAME_CHAMBERLAIN_TE;
    } else if(cfg->kind == GateFrameDip) {
        space = gate_frame_dip_space(cfg->enc, cfg->k, cfg->npos);
        te = cfg->te_short; /* base element; DIP runs carry explicit durations */
    }
    if(space == 0 || te == 0) return NULL;
    if(cfg->repeats == 0 || cfg->passes == 0) return NULL;

    GateDialerTx* tx = malloc(sizeof(GateDialerTx));
    memset(tx, 0, sizeof(GateDialerTx));
    tx->cfg = *cfg;
    tx->space = space;
    tx->te = te;
    tx->pass = 1;
    tx->code = 0;
    tx->rep = 0;
    tx->need_build = true;
    tx->first_frame = true;
    return tx;
}

void gate_dialer_tx_free(GateDialerTx* tx) {
    if(!tx) return;
    gate_dialer_tx_stop(tx);
    free(tx);
}

static LevelDuration gate_dialer_tx_yield(void* context) {
    GateDialerTx* tx = context;

    if(tx->pass > tx->cfg.passes) {
        return level_duration_reset();
    }

    /* Need a frame (first one, or the previous frame is exhausted). */
    if(tx->run_idx >= tx->nruns) {
        if(!tx->first_frame) {
            /* advance rep -> code -> pass */
            tx->rep++;
            if(tx->rep >= tx->cfg.repeats) {
                tx->rep = 0;
                tx->code++;
                tx->emitted_codes++;
                if(tx->code >= tx->space) {
                    tx->code = 0;
                    tx->pass++;
                    if(tx->pass > tx->cfg.passes) {
                        return level_duration_reset();
                    }
                }
            }
        }
        tx->first_frame = false;
        tx->nruns = build_frame(tx, tx->code);
        tx->run_idx = 0;
        if(tx->nruns == 0) {
            /* should not happen; bail cleanly */
            tx->pass = tx->cfg.passes + 1;
            return level_duration_reset();
        }
    }

    GateRun* r = &tx->runs[tx->run_idx++];
    return level_duration_make(r->level, r->duration_us);
}

bool gate_dialer_tx_start(GateDialerTx* tx) {
    if(!tx || tx->running) return false;

    /* Frequency validity is device-independent. */
    if(!furi_hal_subghz_is_frequency_valid(tx->cfg.frequency)) {
        FURI_LOG_E(TAG, "invalid frequency %lu", tx->cfg.frequency);
        return false;
    }

    /* Auto-select external CC1101 when present, else internal. */
    tx->device = radio_device_loader_set(NULL, SubGhzRadioDeviceTypeExternalCC1101);
    if(!tx->device) {
        FURI_LOG_E(TAG, "no radio device");
        return false;
    }

    subghz_devices_reset(tx->device);
    subghz_devices_idle(tx->device);
    subghz_devices_load_preset(
        tx->device,
        FuriHalSubGhzPresetCustom,
        (uint8_t*)subghz_device_cc1101_preset_ook_650khz_async_regs);
    subghz_devices_set_frequency(tx->device, tx->cfg.frequency);

    if(!furi_hal_subghz_is_tx_allowed(tx->cfg.frequency)) {
        FURI_LOG_W(TAG, "TX not allowed on %lu", tx->cfg.frequency);
        subghz_devices_idle(tx->device);
        subghz_devices_sleep(tx->device);
        radio_device_loader_end(tx->device);
        tx->device = NULL;
        return false;
    }

    subghz_devices_flush_tx(tx->device);

    tx->pass = 1;
    tx->code = 0;
    tx->rep = 0;
    tx->run_idx = 0;
    tx->nruns = 0;
    tx->need_build = true;
    tx->first_frame = true;
    tx->emitted_codes = 0;

    bool ok = subghz_devices_set_tx(tx->device) &&
              subghz_devices_start_async_tx(tx->device, gate_dialer_tx_yield, tx);
    if(!ok) {
        FURI_LOG_E(TAG, "start_async_tx failed");
        subghz_devices_idle(tx->device);
        subghz_devices_sleep(tx->device);
        radio_device_loader_end(tx->device);
        tx->device = NULL;
        return false;
    }
    tx->running = true;
    return true;
}

bool gate_dialer_tx_is_complete(GateDialerTx* tx) {
    if(!tx || !tx->running) return false;
    return subghz_devices_is_async_complete_tx(tx->device);
}

float gate_dialer_tx_progress(GateDialerTx* tx) {
    if(!tx) return 0.0f;
    uint32_t total = tx->space * tx->cfg.passes;
    if(total == 0) return 1.0f;
    float p = (float)tx->emitted_codes / (float)total;
    return (p > 1.0f) ? 1.0f : p;
}

uint16_t gate_dialer_tx_current_pass(GateDialerTx* tx) {
    if(!tx) return 0;
    uint16_t p = tx->pass;
    return (p > tx->cfg.passes) ? tx->cfg.passes : p;
}

uint32_t gate_dialer_tx_current_code(GateDialerTx* tx) {
    return tx ? tx->code : 0;
}

void gate_dialer_tx_stop(GateDialerTx* tx) {
    if(!tx || !tx->running) return;
    subghz_devices_stop_async_tx(tx->device);
    subghz_devices_idle(tx->device);
    subghz_devices_sleep(tx->device);
    radio_device_loader_end(tx->device);
    tx->device = NULL;
    tx->running = false;
}
