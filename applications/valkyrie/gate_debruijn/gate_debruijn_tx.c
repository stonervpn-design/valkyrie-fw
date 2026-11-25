#include "gate_debruijn_tx.h"
#include "debruijn.h"

#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_subghz.h>
#include <toolbox/level_duration.h>

#define TAG "GateDebruijnTx"

/* Exported OOK async preset from lib/subghz/devices/cc1101_configs. */
extern const uint8_t subghz_device_cc1101_preset_ook_650khz_async_regs[];

/* Protect the heap: largest unrolled sequence we will allocate (symbols). */
#define GATE_DEBRUIJN_MAX_SYMBOLS 70000u

/* PT2262 symbol geometry: 4 level-durations per symbol (H,L,H,L), widths in te. */
#define SYM_STEPS 4u
/* Sync gap after each pass: H(1te) then L(SYNC_LOW_TE * te). */
#define SYNC_LOW_TE 31u

struct GateDebruijnTx {
    GateDebruijnTxConfig cfg;
    uint8_t* buf; /* De Bruijn symbols, one per byte */
    size_t sym_per_pass; /* unrolled length (k^n + n-1) */
    size_t codes; /* k^n */

    /* async-TX state (written in DMA callback context) */
    volatile uint16_t pass; /* 1..passes; > passes means finished */
    size_t sym_idx; /* symbol within current pass */
    uint8_t sub; /* 0..3 within the current symbol */
    bool in_sync; /* emitting the inter-pass sync gap */
    uint8_t sync_sub; /* 0 = high tick, 1 = long low */
    volatile uint32_t emitted; /* completed symbols across all passes */

    bool running;
};

size_t gate_debruijn_tx_symbols_per_pass(const GateDebruijnTx* tx) {
    return tx ? tx->sym_per_pass : 0;
}

size_t gate_debruijn_tx_codes(const GateDebruijnTx* tx) {
    return tx ? tx->codes : 0;
}

uint32_t gate_debruijn_tx_airtime_ms(const GateDebruijnTx* tx) {
    if(!tx) return 0;
    /* Each symbol is 8te of airtime (4 elements averaging 2te), plus a
     * 32te sync per pass. */
    uint64_t per_pass_us = (uint64_t)tx->sym_per_pass * 8u * tx->cfg.te_us +
                           (uint64_t)(1u + SYNC_LOW_TE) * tx->cfg.te_us;
    uint64_t total_us = per_pass_us * tx->cfg.passes;
    return (uint32_t)(total_us / 1000u);
}

GateDebruijnTx* gate_debruijn_tx_alloc(const GateDebruijnTxConfig* cfg) {
    if(!cfg) return NULL;
    if(cfg->k < DEBRUIJN_MIN_K || cfg->k > DEBRUIJN_MAX_K) return NULL;
    if(cfg->n < DEBRUIJN_MIN_N || cfg->n > DEBRUIJN_MAX_N) return NULL;
    if(cfg->te_us == 0 || cfg->passes == 0) return NULL;

    size_t need = debruijn_unrolled_len(cfg->k, cfg->n);
    if(need == 0 || need > GATE_DEBRUIJN_MAX_SYMBOLS) {
        FURI_LOG_E(TAG, "sequence too large: %u symbols", (unsigned)need);
        return NULL;
    }

    GateDebruijnTx* tx = malloc(sizeof(GateDebruijnTx));
    memset(tx, 0, sizeof(GateDebruijnTx));
    tx->cfg = *cfg;
    tx->buf = malloc(need);
    size_t got = debruijn_generate(cfg->k, cfg->n, true, tx->buf, need);
    if(got != need) {
        FURI_LOG_E(TAG, "generate failed (%u/%u)", (unsigned)got, (unsigned)need);
        free(tx->buf);
        free(tx);
        return NULL;
    }
    tx->sym_per_pass = need;
    tx->codes = debruijn_core_len(cfg->k, cfg->n);
    tx->pass = 1;
    return tx;
}

void gate_debruijn_tx_free(GateDebruijnTx* tx) {
    if(!tx) return;
    gate_debruijn_tx_stop(tx);
    free(tx->buf);
    free(tx);
}

/* Width (in te units) of element `sub` (0..3) for a PT2262-style symbol. */
static uint32_t symbol_width_te(uint8_t symbol, uint8_t sub) {
    /* element order: H, L, H, L */
    switch(symbol) {
    case 0: /* '0' : H1 L3 H1 L3 */
        return (sub == 0) ? 1 : (sub == 1) ? 3 : (sub == 2) ? 1 : 3;
    case 1: /* '1' : H3 L1 H3 L1 */
        return (sub == 0) ? 3 : (sub == 1) ? 1 : (sub == 2) ? 3 : 1;
    default: /* 'F' : H1 L3 H3 L1 */
        return (sub == 0) ? 1 : (sub == 1) ? 3 : (sub == 2) ? 3 : 1;
    }
}

static LevelDuration gate_debruijn_tx_yield(void* context) {
    GateDebruijnTx* tx = context;

    /* All passes done. */
    if(tx->pass > tx->cfg.passes) {
        return level_duration_reset();
    }

    /* Inter-pass sync gap. */
    if(tx->in_sync) {
        if(tx->sync_sub == 0) {
            tx->sync_sub = 1;
            return level_duration_make(true, tx->cfg.te_us);
        }
        /* long low, then advance to next pass */
        tx->in_sync = false;
        tx->sync_sub = 0;
        tx->pass++;
        tx->sym_idx = 0;
        tx->sub = 0;
        return level_duration_make(false, tx->cfg.te_us * SYNC_LOW_TE);
    }

    /* End of this pass -> begin sync gap (emit its first element now). */
    if(tx->sym_idx >= tx->sym_per_pass) {
        tx->in_sync = true;
        tx->sync_sub = 1;
        return level_duration_make(true, tx->cfg.te_us);
    }

    /* Emit one element of the current symbol. */
    uint8_t symbol = tx->buf[tx->sym_idx];
    bool level = (tx->sub == 0) || (tx->sub == 2); /* H on even elements */
    uint32_t dur = tx->cfg.te_us * symbol_width_te(symbol, tx->sub);

    tx->sub++;
    if(tx->sub >= SYM_STEPS) {
        tx->sub = 0;
        tx->sym_idx++;
        tx->emitted++;
    }
    return level_duration_make(level, dur);
}

bool gate_debruijn_tx_start(GateDebruijnTx* tx) {
    if(!tx || tx->running) return false;

    if(!furi_hal_subghz_is_frequency_valid(tx->cfg.frequency)) {
        FURI_LOG_E(TAG, "invalid frequency %lu", tx->cfg.frequency);
        return false;
    }

    furi_hal_subghz_reset();
    furi_hal_subghz_idle();
    furi_hal_subghz_load_custom_preset(subghz_device_cc1101_preset_ook_650khz_async_regs);
    furi_hal_subghz_set_frequency_and_path(tx->cfg.frequency);

    if(!furi_hal_subghz_is_tx_allowed(tx->cfg.frequency)) {
        FURI_LOG_W(TAG, "TX not allowed on %lu", tx->cfg.frequency);
        furi_hal_subghz_idle();
        furi_hal_subghz_sleep();
        return false;
    }

    furi_hal_subghz_flush_tx();

    /* reset run state */
    tx->pass = 1;
    tx->sym_idx = 0;
    tx->sub = 0;
    tx->in_sync = false;
    tx->sync_sub = 0;
    tx->emitted = 0;

    bool ok = furi_hal_subghz_start_async_tx(gate_debruijn_tx_yield, tx);
    if(!ok) {
        FURI_LOG_E(TAG, "start_async_tx failed");
        furi_hal_subghz_idle();
        furi_hal_subghz_sleep();
        return false;
    }
    tx->running = true;
    return true;
}

bool gate_debruijn_tx_is_complete(GateDebruijnTx* tx) {
    if(!tx || !tx->running) return false;
    return furi_hal_subghz_is_async_tx_complete();
}

float gate_debruijn_tx_progress(GateDebruijnTx* tx) {
    if(!tx) return 0.0f;
    uint32_t total = (uint32_t)tx->sym_per_pass * tx->cfg.passes;
    if(total == 0) return 1.0f;
    float p = (float)tx->emitted / (float)total;
    return (p > 1.0f) ? 1.0f : p;
}

uint16_t gate_debruijn_tx_current_pass(GateDebruijnTx* tx) {
    if(!tx) return 0;
    uint16_t p = tx->pass;
    return (p > tx->cfg.passes) ? tx->cfg.passes : p;
}

void gate_debruijn_tx_stop(GateDebruijnTx* tx) {
    if(!tx || !tx->running) return;
    furi_hal_subghz_stop_async_tx();
    furi_hal_subghz_idle();
    furi_hal_subghz_sleep();
    tx->running = false;
}
