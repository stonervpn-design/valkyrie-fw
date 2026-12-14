#include "accessid_emu.h"
#include "accessid.h"

#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_rfid.h>
#include <toolbox/pulse_protocols/pulse_glue.h>

#define TAG "AccessidEmu"

#define EMU_BUF 1024u
#define EMU_HALF (EMU_BUF / 2u)
#define FRAME_HALVES 128u /* 64 bits * 2 Manchester halves */

struct AccessidEmu {
    FuriThread* thread;
    volatile bool running;
    volatile bool stop;
    volatile bool done;

    AccessidFormat format;
    uint64_t base;
    uint32_t count;
    uint16_t frames_per_id;

    /* thread-owned sweep state */
    AccessidEm4100Enc enc;
    AccessidHidEnc hid;
    volatile uint32_t cur_k;
    uint32_t half_in_frame;
    uint32_t frame_count;

    uint32_t* duration;
    uint32_t* pulse;
    PulseGlue* pg;
    FuriStreamBuffer* stream;
};

static void emu_load_id(AccessidEmu* e, uint32_t k) {
    if(e->format == ACCESSID_FMT_HID26) {
        uint8_t facility = (uint8_t)((e->base >> 16) & 0xFFu);
        uint16_t card = (uint16_t)((e->base + k) & 0xFFFFu); /* sweep card, facility fixed */
        accessid_hid_enc_init(&e->hid, facility, card);
    } else {
        uint8_t d[ACCESSID_EM4100_DATA_SIZE];
        accessid_em4100_id_to_bytes(e->base + k, d);
        accessid_em4100_enc_init(&e->enc, d, ACCESSID_EM4100_CLOCK);
    }
}

/* Advance the sweep after `frames_per_id` full frames of the current ID. */
static void emu_advance_id(AccessidEmu* e) {
    if(++e->frame_count >= e->frames_per_id) {
        e->frame_count = 0;
        uint32_t k = e->cur_k + 1;
        if(k >= e->count) {
            e->done = true; /* keep emitting the last ID until stopped */
        } else {
            e->cur_k = k;
            emu_load_id(e, k);
        }
    }
}

/* One half-pulse, advancing the sweep at frame boundaries (per-format modulation). */
static void emu_next_half(AccessidEmu* e, bool* lvl, uint32_t* dur) {
    if(e->format == ACCESSID_FMT_HID26) {
        bool frame_done = false;
        accessid_hid_enc_yield(&e->hid, lvl, dur, &frame_done);
        if(frame_done) emu_advance_id(e);
    } else {
        accessid_em4100_enc_yield(&e->enc, lvl, dur);
        if(++e->half_in_frame >= FRAME_HALVES) {
            e->half_in_frame = 0;
            emu_advance_id(e);
        }
    }
}

static void emu_fill(AccessidEmu* e, size_t start) {
    for(size_t i = 0; i < EMU_HALF; i++) {
        bool pop = false;
        while(!pop) {
            bool lvl;
            uint32_t d;
            emu_next_half(e, &lvl, &d);
            pop = pulse_glue_push(e->pg, lvl, d);
        }
        uint32_t duration, pulse;
        pulse_glue_pop(e->pg, &duration, &pulse);
        e->duration[start + i] = duration - 1;
        e->pulse[start + i] = pulse;
    }
}

static void emu_dma_isr(bool half, void* ctx) {
    AccessidEmu* e = ctx;
    uint32_t flag = half ? 0u : 1u; /* 0 = half transfer, 1 = complete */
    furi_stream_buffer_send(e->stream, &flag, sizeof(flag), 0);
}

static int32_t emu_thread(void* ctx) {
    AccessidEmu* e = ctx;

    e->pg = pulse_glue_alloc();
    e->stream = furi_stream_buffer_alloc(sizeof(uint32_t), sizeof(uint32_t));

    e->cur_k = 0;
    e->half_in_frame = 0;
    e->frame_count = 0;
    e->done = false;
    emu_load_id(e, 0);

    emu_fill(e, 0);
    emu_fill(e, EMU_HALF);

    furi_hal_rfid_tim_emulate_dma_start(e->duration, e->pulse, EMU_BUF, emu_dma_isr, e);

    while(!e->stop) {
        uint32_t flag = 0;
        size_t n = furi_stream_buffer_receive(e->stream, &flag, sizeof(flag), 100);
        if(n == sizeof(flag)) {
            emu_fill(e, (flag == 0u) ? 0u : EMU_HALF);
        }
    }

    furi_hal_rfid_tim_emulate_dma_stop();
    pulse_glue_free(e->pg);
    furi_stream_buffer_free(e->stream);
    return 0;
}

AccessidEmu* accessid_emu_alloc(void) {
    AccessidEmu* e = malloc(sizeof(AccessidEmu));
    memset(e, 0, sizeof(AccessidEmu));
    e->duration = malloc(sizeof(uint32_t) * EMU_BUF);
    e->pulse = malloc(sizeof(uint32_t) * EMU_BUF);
    e->thread = furi_thread_alloc_ex(TAG, 2048, emu_thread, e);
    return e;
}

void accessid_emu_free(AccessidEmu* e) {
    if(!e) return;
    accessid_emu_stop(e);
    furi_thread_free(e->thread);
    free(e->duration);
    free(e->pulse);
    free(e);
}

void accessid_emu_start(
    AccessidEmu* e,
    AccessidFormat format,
    uint64_t base_id,
    uint32_t count,
    uint16_t frames_per_id) {
    if(e->running) return;
    e->format = format;
    e->base = base_id;
    e->count = count ? count : 1;
    e->frames_per_id = frames_per_id ? frames_per_id : 4;
    e->stop = false;
    e->done = false;
    e->cur_k = 0;
    furi_thread_start(e->thread);
    e->running = true;
}

void accessid_emu_stop(AccessidEmu* e) {
    if(!e || !e->running) return;
    e->stop = true;
    furi_thread_join(e->thread);
    e->running = false;
}

bool accessid_emu_is_running(AccessidEmu* e) {
    return e && e->running;
}
bool accessid_emu_is_done(AccessidEmu* e) {
    return e && e->done;
}
uint32_t accessid_emu_current_index(AccessidEmu* e) {
    return e ? e->cur_k : 0;
}
uint64_t accessid_emu_current_id(AccessidEmu* e) {
    return e ? (e->base + e->cur_k) : 0;
}
