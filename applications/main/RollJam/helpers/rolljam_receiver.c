#include "rolljam_receiver.h"
#include "rolljam_radio_loader.h"
#include "rolljam_cc1101_ext.h"
#include <furi_hal_subghz.h>
#include <furi_hal_rtc.h>
#include <lib/subghz/devices/devices.h>
#include <toolbox/stream/stream.h>
#include <toolbox/stream/file_stream.h>
#include <stdlib.h>

#define CC_IOCFG0   0x02
#define CC_FIFOTHR  0x03
#define CC_MDMCFG4  0x10
#define CC_MDMCFG3  0x11
#define CC_MDMCFG2  0x12
#define CC_MDMCFG1  0x13
#define CC_MDMCFG0  0x14
#define CC_DEVIATN  0x15
#define CC_MCSM0    0x18
#define CC_FOCCFG   0x19
#define CC_AGCCTRL2 0x1B
#define CC_AGCCTRL1 0x1C
#define CC_AGCCTRL0 0x1D
#define CC_FREND0   0x22
#define CC_FSCAL3   0x23
#define CC_FSCAL2   0x24
#define CC_FSCAL1   0x25
#define CC_FSCAL0   0x26

#define CC_PKTCTRL0  0x08
#define CC_PKTCTRL1  0x07
#define CC_FSCTRL1   0x0B
#define CC_WORCTRL   0x20
#define CC_FREND1    0x21

static const uint8_t preset_ook_650_async[] = {
    CC_IOCFG0,   0x0D,
    CC_FIFOTHR,  0x07,
    CC_PKTCTRL0, 0x32,
    CC_FSCTRL1,  0x06,
    CC_MDMCFG0,  0x00,
    CC_MDMCFG1,  0x00,
    CC_MDMCFG2,  0x30,
    CC_MDMCFG3,  0x32,
    CC_MDMCFG4,  0x17,
    CC_MCSM0,    0x18,
    CC_FOCCFG,   0x18,
    CC_AGCCTRL0, 0x91,
    CC_AGCCTRL1, 0x00,
    CC_AGCCTRL2, 0x07,
    CC_WORCTRL,  0xFB,
    CC_FREND0,   0x11,
    CC_FREND1,   0xB6,
    0x00,        0x00,
    0x00, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

static const uint8_t preset_ook_270_async[] = {
    CC_IOCFG0,   0x0D,
    CC_FIFOTHR,  0x47,
    CC_PKTCTRL0, 0x32,
    CC_FSCTRL1,  0x06,
    CC_MDMCFG0,  0x00,
    CC_MDMCFG1,  0x00,
    CC_MDMCFG2,  0x30,
    CC_MDMCFG3,  0x32,
    CC_MDMCFG4,  0x67,
    CC_MCSM0,    0x18,
    CC_FOCCFG,   0x18,
    CC_AGCCTRL0, 0x40,
    CC_AGCCTRL1, 0x00,
    CC_AGCCTRL2, 0x03,
    CC_WORCTRL,  0xFB,
    CC_FREND0,   0x11,
    CC_FREND1,   0xB6,
    0x00,        0x00,
    0x00, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

static const uint8_t preset_2fsk_238_async[] = {
    CC_IOCFG0,   0x0D,
    CC_FIFOTHR,  0x47,
    CC_PKTCTRL0, 0x32,
    CC_FSCTRL1,  0x06,
    CC_MDMCFG0,  0x00,
    CC_MDMCFG1,  0x00,
    CC_MDMCFG2,  0x00,
    CC_MDMCFG3,  0x75,
    CC_MDMCFG4,  0x57,
    CC_DEVIATN,  0x15,
    CC_MCSM0,    0x18,
    CC_FOCCFG,   0x16,
    CC_AGCCTRL0, 0x91,
    CC_AGCCTRL1, 0x00,
    CC_AGCCTRL2, 0x07,
    CC_WORCTRL,  0xFB,
    CC_FREND0,   0x10,
    CC_FREND1,   0xB6,
    0x00,        0x00,
    0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

static const uint8_t preset_2fsk_476_async[] = {
    CC_IOCFG0,   0x0D,
    CC_FIFOTHR,  0x47,
    CC_PKTCTRL0, 0x32,
    CC_FSCTRL1,  0x06,
    CC_MDMCFG0,  0x00,
    CC_MDMCFG1,  0x00,
    CC_MDMCFG2,  0x00,
    CC_MDMCFG3,  0x75,
    CC_MDMCFG4,  0x57,
    CC_DEVIATN,  0x47,
    CC_MCSM0,    0x18,
    CC_FOCCFG,   0x16,
    CC_AGCCTRL0, 0x91,
    CC_AGCCTRL1, 0x00,
    CC_AGCCTRL2, 0x07,
    CC_WORCTRL,  0xFB,
    CC_FREND0,   0x10,
    CC_FREND1,   0xB6,
    0x00,        0x00,
    0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

static const uint8_t preset_ook_tx[] = {
    CC_IOCFG0,   0x0D,
    CC_FIFOTHR,  0x07,
    CC_PKTCTRL0, 0x32,
    CC_FSCTRL1,  0x06,
    CC_MDMCFG0,  0x00,
    CC_MDMCFG1,  0x00,
    CC_MDMCFG2,  0x30,
    CC_MDMCFG3,  0x32,
    CC_MDMCFG4,  0x17,
    CC_MCSM0,    0x18,
    CC_FOCCFG,   0x18,
    CC_AGCCTRL0, 0x91,
    CC_AGCCTRL1, 0x00,
    CC_AGCCTRL2, 0x07,
    CC_WORCTRL,  0xFB,
    CC_FREND0,   0x11,
    CC_FREND1,   0xB6,
    0x00,        0x00,
    0x00, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

static const uint8_t preset_fsk_tx_238[] = {
    CC_IOCFG0,   0x0D,
    CC_FIFOTHR,  0x47,
    CC_PKTCTRL0, 0x32,
    CC_FSCTRL1,  0x06,
    CC_MDMCFG0,  0x00,
    CC_MDMCFG1,  0x00,
    CC_MDMCFG2,  0x00,
    CC_MDMCFG3,  0x75,
    CC_MDMCFG4,  0x57,
    CC_DEVIATN,  0x15,
    CC_MCSM0,    0x18,
    CC_FOCCFG,   0x16,
    CC_AGCCTRL0, 0x91,
    CC_AGCCTRL1, 0x00,
    CC_AGCCTRL2, 0x07,
    CC_WORCTRL,  0xFB,
    CC_FREND0,   0x10,
    CC_FREND1,   0xB6,
    0x00,        0x00,
    0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

static const uint8_t preset_fsk_tx_476[] = {
    CC_IOCFG0,   0x0D,
    CC_FIFOTHR,  0x47,
    CC_PKTCTRL0, 0x32,
    CC_FSCTRL1,  0x06,
    CC_MDMCFG0,  0x00,
    CC_MDMCFG1,  0x00,
    CC_MDMCFG2,  0x00,
    CC_MDMCFG3,  0x75,
    CC_MDMCFG4,  0x57,
    CC_DEVIATN,  0x47,
    CC_MCSM0,    0x18,
    CC_FOCCFG,   0x16,
    CC_AGCCTRL0, 0x91,
    CC_AGCCTRL1, 0x00,
    CC_AGCCTRL2, 0x07,
    CC_WORCTRL,  0xFB,
    CC_FREND0,   0x10,
    CC_FREND1,   0xB6,
    0x00,        0x00,
    0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

#define MIN_PULSE_US           100
#define MAX_PULSE_US           32767
#define SILENCE_GAP_US         50000
#define MIN_FRAME_PULSES       40
#define AUTO_ACCEPT_PULSES     300
#define MAX_CONTINUOUS_SAMPLES 800

// RSSI squelch: a CC1101 in async OOK RX slices noise into clock-quantised edges
// that LOOK like a fob frame (right pulse count, right widths), so timing checks
// alone can't reject them. Signal STRENGTH is the reliable discriminator — a fob
// pressed near the Flipper reads far stronger than the ambient/jammer level.
//
// The squelch tracks a PLATEAU: the RSSI level seen BETWEEN frames (state ==
// CapWaiting), i.e. when no fob is being recorded. A frame is only accepted if
// RSSI rises MARGIN dB above that plateau DURING the frame (per-frame flag, so a
// stale spike can't authorise a later noise frame).
//
// Why a plateau and not the "running minimum floor" it replaced: in RollJam the
// device's OWN jammer (continuous +10 dBm on freq+offset, antenna centimetres
// away) raises and makes spiky the RSSI at the capture radio. A running minimum
// locks onto a misleadingly low value, so floor+MARGIN sits below the jammer's
// own spikes and the jammer's leakage is replayed as "signal". The plateau instead
// sits AT the jammer level (it is literally the between-frames reading, which IS
// the jammer leakage), so only a fob that beats the jammer by MARGIN passes. With
// no jammer (RollingPWN) the plateau is quiet ambient and behaviour is unchanged.
//
// The threshold is seeded ONCE, over the first RJ_SEED_SAMPLES ticks, as the
// PEAK RSSI seen in that window plus MARGIN, then held fixed for the session.
// Peak (not average) because an FSK jammer HOPS between freq+offset and
// freq-offset (~150ms/hop); the seed window must be long enough to catch the
// louder hop, and we gate against that loudest level so a hop spike during a
// later frame can't trip the squelch. The window runs while the jammer is
// already active and before the user presses the fob, so it samples jammer-only
// energy. No frame is accepted until seeding completes.
#define RJ_RSSI_MARGIN_DB      (10.0f)
#define RJ_SEED_SAMPLES        (20)    // ~600ms at a 30ms timer: covers ~4 FSK hops

static bool rolljam_is_jammer_pattern_mod(RawSignal* s, uint8_t mod_index) {
    if(s->size < 20) return false;

    int16_t max_abs = 0;
    int64_t sum = 0;
    for(size_t i = 0; i < s->size; i++) {
        int16_t v = s->data[i] > 0 ? s->data[i] : -s->data[i];
        if(v > max_abs) max_abs = v;
        sum += v;
    }
    int32_t mean = (int32_t)(sum / (int64_t)s->size);

    FURI_LOG_D(TAG, "JamCheck: mod=%d max=%d mean=%ld size=%d",
               mod_index, max_abs, mean, (int)s->size);

    if(mod_index == 2 || mod_index == 3) {
        if((int)s->size < 120) {
            FURI_LOG_W(TAG, "Jammer FSK rechazado: size=%d < 120", (int)s->size);
            return true;
        }
        return false;
    }

    if(max_abs < 25000) {
        FURI_LOG_W(TAG, "Jammer AM650 rechazado: max=%d < 25000", max_abs);
        return true;
    }

    if(mod_index == 1) {
        if(mean < 3000) {
            FURI_LOG_W(TAG, "Jammer AM270 rechazado: mean=%ld < 3000 (max=%d)", mean, max_abs);
            return true;
        }
    }

    return false;
}

#define MIN_VARIANCE 2000

static bool rolljam_has_sufficient_variance(RawSignal* s) {
    if(s->size < 20) return false;

    int64_t sum = 0;
    for(size_t i = 0; i < s->size; i++) {
        int16_t val = s->data[i];
        sum += (val > 0) ? val : -val;
    }
    int32_t mean = (int32_t)(sum / (int64_t)s->size);

    int64_t var_sum = 0;
    for(size_t i = 0; i < s->size; i++) {
        int16_t val = s->data[i];
        int32_t abs_val = (val > 0) ? val : -val;
        int32_t diff = abs_val - mean;
        var_sum += (int64_t)diff * diff;
    }
    int32_t variance = (int32_t)(var_sum / (int64_t)s->size);

    bool has_var = (variance > MIN_VARIANCE);
    FURI_LOG_I(TAG, "Variance: mean=%ld var=%ld %s",
               mean, variance, has_var ? "PASS" : "FAIL");
    return has_var;
}

// --- Noise-vs-fob discriminator -------------------------------------------
// A real OOK/FSK remote quantises its timing into a handful of pulse widths (a
// base "te" and small multiples), so a few width-bins hold most of the pulses.
// Broadband noise (ambient RF or jammer spill-over) spreads its edges across
// many widths. The structural checks above (size/variance/pulse-range) all pass
// on noise because noise IS high-variance with many mid-range edges — that is
// exactly why the old validator replayed noise. This gate rejects any capture
// whose pulse widths do NOT concentrate into a few dominant clusters.
#define RJ_WIDTH_BIN_US    150   // histogram resolution
#define RJ_WIDTH_BINS      160   // covers 0..24000us; wider pulses clamp to last bin
#define RJ_DOMINANT_TOPK   4     // a fob rarely uses more than ~4 distinct widths
#define RJ_DOMINANT_MINPCT 40    // top clusters must cover >=40% of pulses

static bool rolljam_has_dominant_widths(RawSignal* s) {
    if(s->size < (size_t)MIN_FRAME_PULSES) return false;

    uint16_t hist[RJ_WIDTH_BINS];
    for(int b = 0; b < RJ_WIDTH_BINS; b++) hist[b] = 0;

    uint32_t counted = 0;
    for(size_t i = 0; i < s->size; i++) {
        int32_t a = s->data[i] > 0 ? s->data[i] : -s->data[i];
        if(a < MIN_PULSE_US) continue; // sub-threshold glitch
        if(a >= 32767) continue;       // silence end-marker, not a real pulse
        int bin = a / RJ_WIDTH_BIN_US;
        if(bin >= RJ_WIDTH_BINS) bin = RJ_WIDTH_BINS - 1;
        hist[bin]++;
        counted++;
    }
    if(counted < (uint32_t)MIN_FRAME_PULSES) return false;

    // Sum the top-K bins, folding in each winner's two neighbours so a cluster
    // split across a bin boundary still counts as a single dominant width.
    uint32_t topsum = 0;
    for(int k = 0; k < RJ_DOMINANT_TOPK; k++) {
        int best = -1;
        uint16_t bestv = 0;
        for(int b = 0; b < RJ_WIDTH_BINS; b++) {
            if(hist[b] > bestv) { bestv = hist[b]; best = b; }
        }
        if(best < 0 || bestv == 0) break;
        uint32_t clust = hist[best];
        hist[best] = 0;
        if(best > 0) { clust += hist[best - 1]; hist[best - 1] = 0; }
        if(best < RJ_WIDTH_BINS - 1) { clust += hist[best + 1]; hist[best + 1] = 0; }
        topsum += clust;
    }

    int pct = (int)((topsum * 100) / counted);
    FURI_LOG_I(TAG, "DomWidths: top%d=%lu/%lu (%d%%) %s",
               RJ_DOMINANT_TOPK, (unsigned long)topsum, (unsigned long)counted,
               pct, (pct >= RJ_DOMINANT_MINPCT) ? "PASS" : "NOISE");
    return pct >= RJ_DOMINANT_MINPCT;
}

typedef enum {
    CapWaiting,
    CapRecording,
    CapDone,
} CapState;

typedef struct {
    volatile CapState state;
    volatile int      valid_count;
    volatile int      total_count;
    RawSignal*        target;
    volatile uint32_t callback_count;
    volatile uint32_t continuous_count;
    float             rssi_baseline;
    uint8_t           mod_index;
} CapCtx;

static CapCtx g_cap;

static void cap_ctx_reset(CapCtx* c) {
    c->state            = CapWaiting;
    c->valid_count      = 0;
    c->total_count      = 0;
    c->callback_count   = 0;
    c->continuous_count = 0;
}

// Adaptive-squelch RSSI state. Sampled from the scene timer (NOT the RX ISR —
// reading RSSI is an SPI transaction).
//   g_rssi_now       : latest sample, for the live on-screen readout.
//   g_seed_peak      : peak RSSI seen during the seeding window (= loudest jammer
//                      leakage, incl. the louder FSK hop / ambient).
//   g_rssi_threshold : g_seed_peak + MARGIN, fixed after seeding. A frame must
//                      read above this to be accepted. Fixed (not re-tracked) so a
//                      stray fob sample between frames can never inflate the gate.
//   g_frame_strong   : set while a frame is being recorded if RSSI exceeds the
//                      threshold; reset by the RX ISR when a new frame starts.
//   g_rssi_samples   : tick counter for the one-time seeding window.
static volatile float    g_rssi_now       = -127.0f;
static volatile float    g_seed_peak      = -127.0f;
static volatile float    g_rssi_threshold = 0.0f; // 0 dBm = nothing passes pre-seed
static volatile bool     g_frame_strong   = false;
static volatile uint32_t g_rssi_samples   = 0;

// Continuous-capture arming. When false the RX ISR drops every edge (the scene is
// between slots, waiting for the fob to be released) WITHOUT disturbing the
// current target buffer, so the just-captured frame stays intact for decode +
// cleanup. Set true by a fresh capture start and by the scene once release is seen.
static volatile bool     g_capture_armed  = true;

void rolljam_capture_sample_rssi(RollJamApp* app) {
    if(!app->raw_capture_active || !app->radio_device) return;
    float r = subghz_devices_get_rssi(app->radio_device);
    g_rssi_now = r;

    g_rssi_samples++;
    if(g_rssi_samples <= RJ_SEED_SAMPLES) {
        // One-time seeding: hold the PEAK (loudest jammer state) over the window.
        // Accept no frame yet — jammer is already active, user hasn't pressed.
        if(r > g_seed_peak) g_seed_peak = r;
        if(g_rssi_samples == RJ_SEED_SAMPLES)
            g_rssi_threshold = g_seed_peak + RJ_RSSI_MARGIN_DB;
        return;
    }

    // A frame is "strong" if RSSI beats the fixed jammer-peak threshold while a
    // frame is being recorded OR has just completed. Noise / jammer leakage
    // (<= its own measured peak) can't reach it; a fob pressed close, on-freq,
    // does. CapDone is included because a fob frame can be shorter than this
    // ~10ms sampler's interval: the sampler could tick only AFTER the frame
    // closed, and the fob keeps transmitting into that window, so restricting
    // to CapRecording alone false-rejected genuinely strong brief captures.
    // g_frame_strong is reset at each new frame start (RX ISR), so a strong
    // reading can never authorise a LATER frame.
    if((g_cap.state == CapRecording || g_cap.state == CapDone) && r > g_rssi_threshold)
        g_frame_strong = true;
}

float rolljam_capture_get_rssi(void) {
    return g_rssi_now;
}

// True once the one-time jammer-peak seed has completed. Capture scenes hold the
// "PRESS KEYFOB" prompt until this is true, so a fob pressed immediately can't
// land inside the seed window and poison the threshold with its own level.
bool rolljam_capture_seed_ready(void) {
    return g_rssi_samples > (uint32_t)RJ_SEED_SAMPLES;
}

void rolljam_capture_set_armed(bool armed) {
    g_capture_armed = armed;
}

// Point the live RX at a new slot and reset the frame state, WITHOUT restarting
// RX (so the one-time squelch seed persists across the whole N-code sequence).
void rolljam_capture_retarget(RawSignal* target) {
    if(!target) return;
    target->size           = 0;
    target->valid          = false;
    g_cap.target           = target;
    g_cap.state            = CapWaiting;
    g_cap.valid_count      = 0;
    g_cap.total_count      = 0;
    g_cap.continuous_count = 0;
    g_frame_strong         = false;
}

// True while the fob is actively transmitting (RSSI above the seeded squelch).
// The scene polls this to wait for the key to be RELEASED before arming the next
// slot, so one long press can't fill two slots with the same rolling counter.
bool rolljam_capture_signal_present(void) {
    return (g_rssi_samples > (uint32_t)RJ_SEED_SAMPLES) && (g_rssi_now > g_rssi_threshold);
}

static void capture_rx_callback(bool level, uint32_t duration, void* context) {
    RollJamApp* app = context;

    if(!app->raw_capture_active) return;
    if(g_cap.state == CapDone)   return;
    // Disarmed between slots: ignore every edge, leave the current buffer alone.
    if(!g_capture_armed)         return;

    g_cap.callback_count++;

    RawSignal* target = g_cap.target;
    if(!target) return;
    if(target->valid) return;

    uint32_t dur = duration;
    bool is_silence    = (dur > SILENCE_GAP_US);
    bool is_medium_gap = (dur > 5000 && dur <= SILENCE_GAP_US);
    if(dur > 32767) dur = 32767;

    switch(g_cap.state) {
    case CapWaiting:
        g_cap.continuous_count = 0;
        if(dur >= MIN_PULSE_US && dur <= MAX_PULSE_US && !is_silence) {
            target->size        = 0;
            g_cap.valid_count   = 0;
            g_cap.total_count   = 0;
            g_cap.state         = CapRecording;
            g_frame_strong      = false; // this frame hasn't shown a strong signal yet
            int16_t s = level ? (int16_t)dur : -(int16_t)dur;
            target->data[target->size++] = s;
            g_cap.valid_count++;
            g_cap.total_count++;
            g_cap.continuous_count = 1;
        }
        break;

    case CapRecording:
        g_cap.continuous_count++;

        if(g_cap.continuous_count > MAX_CONTINUOUS_SAMPLES && !is_medium_gap && !is_silence) {
            target->size = 0;
            cap_ctx_reset(&g_cap);
            return;
        }

        if(target->size >= RAW_SIGNAL_MAX_SIZE) {
            g_cap.state = (g_cap.valid_count >= MIN_FRAME_PULSES) ? CapDone : CapWaiting;
            if(g_cap.state == CapWaiting) {
                target->size = 0;
                g_cap.valid_count     = 0;
                g_cap.total_count     = 0;
                g_cap.continuous_count = 0;
            }
            return;
        }

        if(is_silence) {
            if(g_cap.valid_count >= MIN_FRAME_PULSES) {
                if(target->size < RAW_SIGNAL_MAX_SIZE)
                    target->data[target->size++] = level ? (int16_t)32767 : -32767;
                g_cap.state = CapDone;
            } else {
                target->size = 0;
                cap_ctx_reset(&g_cap);
            }
            return;
        }

        if(is_medium_gap) g_cap.continuous_count = 0;

        {
            int16_t s = level ? (int16_t)dur : -(int16_t)dur;
            target->data[target->size++] = s;
            g_cap.total_count++;
            if(dur >= MIN_PULSE_US && dur <= MAX_PULSE_US) {
                g_cap.valid_count++;
                if(g_cap.valid_count >= AUTO_ACCEPT_PULSES)
                    g_cap.state = CapDone;
            }
        }
        break;

    case CapDone:
        break;
    }
}

void rolljam_radio_open(RollJamApp* app) {
    if(app->radio_device) return;
    RollJamRadioType type = (app->cap_radio_index == CapRadio_External) ?
                                RollJamRadioExternalCC1101 :
                                RollJamRadioInternal;
    app->radio_device = rolljam_radio_loader_set(NULL, type);
    app->radio_is_external = rolljam_radio_loader_is_external(app->radio_device);
    // Mark whether the attached external module has an MCU-controlled PA (TX_EN on
    // PC3). Flux Capacitor and Horizon 433 Pro both expose the E07-433M20S TX_EN
    // line. This gates the replay-TX amp in rolljam_tx_one for ALL modes (RollJam,
    // RollingPWN, RollBack) — not just the RollJam attack scene, which sets it too.
    rolljam_ext_set_flux_capacitor(
        app->hw_index == HwIndex_FluxCapacitor || app->hw_index == HwIndex_Horizon);
    subghz_devices_reset(app->radio_device);
    subghz_devices_idle(app->radio_device);
    FURI_LOG_I(TAG, "Radio open: %s", app->radio_is_external ? "EXTERNAL" : "INTERNAL");
}

void rolljam_radio_close(RollJamApp* app) {
    if(!app->radio_device) return;
    subghz_devices_idle(app->radio_device);
    subghz_devices_sleep(app->radio_device);
    rolljam_radio_loader_end(app->radio_device);
    app->radio_device = NULL;
    app->radio_is_external = false;
    FURI_LOG_I(TAG, "Radio closed");
}

static const uint8_t* rolljam_rx_preset(uint8_t mod_index) {
    switch(mod_index) {
    case ModIndex_AM270: return preset_ook_270_async;
    case ModIndex_FM238: return preset_2fsk_238_async;
    case ModIndex_FM476: return preset_2fsk_476_async;
    default:             return preset_ook_650_async;
    }
}

// Shared capture core: begins async RX into `target` on the selected radio.
static void rolljam_capture_start_target(RollJamApp* app, RawSignal* target) {
    if(!app->radio_device) rolljam_radio_open(app);

    FURI_LOG_I(TAG, "Capture start: freq=%lu mod=%d (%s)",
               app->frequency, app->mod_index,
               app->radio_is_external ? "ext" : "int");

    const uint8_t* src_preset = rolljam_rx_preset(app->mod_index);

    subghz_devices_idle(app->radio_device);
    subghz_devices_load_preset(
        app->radio_device, FuriHalSubGhzPresetCustom, (uint8_t*)src_preset);
    furi_delay_ms(5);

    uint32_t real_freq = subghz_devices_set_frequency(app->radio_device, app->frequency);
    FURI_LOG_I(TAG, "Capture: freq=%lu (requested %lu)", real_freq, app->frequency);
    furi_delay_ms(5);

    cap_ctx_reset(&g_cap);
    g_rssi_now       = -127.0f;
    g_seed_peak      = -127.0f; // re-seed the jammer-peak threshold for this capture
    g_rssi_threshold = 0.0f;    // nothing passes until seeding completes
    g_frame_strong   = false;
    g_rssi_samples   = 0;
    g_capture_armed  = true;

    target->size  = 0;
    target->valid = false;
    g_cap.target  = target;

    g_cap.mod_index = app->mod_index;
    app->raw_capture_active = true;
    subghz_devices_start_async_rx(app->radio_device, capture_rx_callback, app);
    FURI_LOG_I(TAG, "Capture: RX STARTED");
}

void rolljam_capture_start(RollJamApp* app) {
    RawSignal* target = (!app->signal_first.valid) ? &app->signal_first : &app->signal_second;
    FURI_LOG_I(TAG, "Capture target: %s",
               (target == &app->signal_first) ? "FIRST" : "SECOND");
    rolljam_capture_start_target(app, target);
}

void rolljam_pwn_capture_start(RollJamApp* app, uint8_t slot) {
    if(slot >= ROLLJAM_PWN_MAX) return;
    FURI_LOG_I(TAG, "PWN capture target: slot %d", (int)slot);
    rolljam_capture_start_target(app, &app->pwn_seq[slot]);
}

void rolljam_capture_stop(RollJamApp* app) {
    if(!app->raw_capture_active) {
        FURI_LOG_W(TAG, "Capture stop: was not active");
        return;
    }
    app->raw_capture_active = false;
    if(app->radio_device) {
        subghz_devices_stop_async_rx(app->radio_device);
    }
    g_cap.target = NULL;
    furi_delay_ms(5);
    FURI_LOG_I(TAG, "Capture stopped. cb=%lu state=%d valid=%d total=%d",
               g_cap.callback_count, g_cap.state, g_cap.valid_count, g_cap.total_count);
}

bool rolljam_signal_is_valid(RawSignal* signal) {
    if(g_cap.state != CapDone) {
        static int check_count = 0;
        check_count++;
        if(check_count % 10 == 0)
            FURI_LOG_D(TAG, "Validate: state=%d cb=%lu valid=%d total=%d size=%d",
                       g_cap.state, g_cap.callback_count,
                       g_cap.valid_count, g_cap.total_count, (int)signal->size);
        return false;
    }

    if(signal->size < (size_t)MIN_FRAME_PULSES) return false;

    if(rolljam_is_jammer_pattern_mod(signal, g_cap.mod_index)) {
        signal->size = 0;
        cap_ctx_reset(&g_cap);
        return false;
    }

    if(!rolljam_has_sufficient_variance(signal)) {
        signal->size = 0;
        cap_ctx_reset(&g_cap);
        return false;
    }

    // Reject broadband noise: a real fob's timing clusters into a few widths.
    if(!rolljam_has_dominant_widths(signal)) {
        signal->size = 0;
        cap_ctx_reset(&g_cap);
        return false;
    }

    // Adaptive RSSI squelch: reject unless a signal MARGIN dB above the measured
    // noise floor was present DURING this frame. Stops clock-sliced CC1101 noise
    // (which passes the timing checks), weak distant ambient, and stale spikes.
    if(!g_frame_strong) {
        FURI_LOG_D(TAG, "Signal rejected: weak (jam-peak thr %d dBm, now %d)",
                   (int)g_rssi_threshold, (int)g_rssi_now);
        signal->size = 0;
        cap_ctx_reset(&g_cap);
        return false;
    }

    int good  = 0;
    int total = (int)signal->size;
    for(int i = 0; i < total; i++) {
        int16_t abs_val = signal->data[i] > 0 ? signal->data[i] : -signal->data[i];
        if(abs_val >= MIN_PULSE_US) good++;
    }
    int ratio_pct = (total > 0) ? ((good * 100) / total) : 0;

    if(ratio_pct > 50 && good >= MIN_FRAME_PULSES) {
        FURI_LOG_I(TAG, "Signal VALID: %d/%d (%d%%) size=%d", good, total, ratio_pct, total);
        return true;
    }

    FURI_LOG_D(TAG, "Signal rejected: %d/%d (%d%%)", good, total, ratio_pct);
    signal->size = 0;
    cap_ctx_reset(&g_cap);
    return false;
}

void rolljam_signal_cleanup(RawSignal* signal) {
    if(signal->size < (size_t)MIN_FRAME_PULSES) return;

    int16_t* cleaned = malloc(RAW_SIGNAL_MAX_SIZE * sizeof(int16_t));
    if(!cleaned) return;
    size_t out = 0;

    size_t start = 0;
    while(start < signal->size) {
        int16_t abs_val = signal->data[start] > 0 ? signal->data[start] : -signal->data[start];
        if(abs_val >= MIN_PULSE_US) break;
        start++;
    }

    for(size_t i = start; i < signal->size; i++) {
        int16_t val      = signal->data[i];
        int16_t abs_val  = val > 0 ? val : -val;
        bool is_positive = (val > 0);

        if(abs_val < MIN_PULSE_US) {
            if(out > 0) {
                int16_t prev       = cleaned[out - 1];
                bool prev_positive = (prev > 0);
                int16_t prev_abs   = prev > 0 ? prev : -prev;
                if(prev_positive == is_positive) {
                    int32_t merged = (int32_t)prev_abs + abs_val;
                    if(merged > 32767) merged = 32767;
                    cleaned[out - 1] = prev_positive ? (int16_t)merged : -(int16_t)merged;
                }
            }
            continue;
        }

        int32_t q = ((abs_val + 50) / 100) * 100;
        if(q < MIN_PULSE_US) q = MIN_PULSE_US;
        if(q > 32767) q = 32767;

        if(out < RAW_SIGNAL_MAX_SIZE)
            cleaned[out++] = is_positive ? (int16_t)q : -(int16_t)q;
    }

    while(out > 0) {
        int16_t abs_last = cleaned[out-1] > 0 ? cleaned[out-1] : -cleaned[out-1];
        if(abs_last >= MIN_PULSE_US && abs_last < 32767) break;
        out--;
    }

    if(out >= (size_t)MIN_FRAME_PULSES) {
        size_t orig = signal->size;
        memcpy(signal->data, cleaned, out * sizeof(int16_t));
        signal->size = out;
        FURI_LOG_I(TAG, "Cleanup: %d -> %d samples", (int)orig, (int)out);
    }
    free(cleaned);
}

typedef struct {
    const int16_t*  data;
    size_t          size;
    volatile size_t index;
} TxCtx;

static TxCtx g_tx;

static LevelDuration tx_feed(void* context) {
    UNUSED(context);
    if(g_tx.index >= g_tx.size) return level_duration_reset();
    int16_t sample = g_tx.data[g_tx.index++];
    bool     level = (sample > 0);
    uint32_t dur   = (uint32_t)(sample > 0 ? sample : -sample);
    return level_duration_make(level, dur);
}

static const uint8_t* rolljam_tx_preset(uint8_t mod_index) {
    switch(mod_index) {
    case ModIndex_FM238: return preset_fsk_tx_238;
    case ModIndex_FM476: return preset_fsk_tx_476;
    default:             return preset_ook_tx;
    }
}

// Transmit one raw signal once on the selected radio. Returns true if it ran.
static bool rolljam_tx_one(RollJamApp* app, RawSignal* signal) {
    g_tx.data  = signal->data;
    g_tx.size  = signal->size;
    g_tx.index = 0;

    // Assert the module PA (TX_EN/PC3) only for the external-radio transmit, so an
    // amp-capable module (Flux Cap / Horizon) replays at full power. No-op on the
    // internal radio or a non-amp module.
    if(app->radio_is_external) rolljam_ext_amp_tx(true);

    if(!subghz_devices_start_async_tx(app->radio_device, tx_feed, NULL)) {
        FURI_LOG_E(TAG, "TX: start failed");
        if(app->radio_is_external) rolljam_ext_amp_tx(false);
        subghz_devices_idle(app->radio_device);
        return false;
    }
    uint32_t timeout = 0;
    while(!subghz_devices_is_async_complete_tx(app->radio_device)) {
        furi_delay_ms(5);
        if(++timeout > 2000) {
            FURI_LOG_E(TAG, "TX: timeout");
            break;
        }
    }
    subghz_devices_stop_async_tx(app->radio_device);
    if(app->radio_is_external) rolljam_ext_amp_tx(false);
    return true;
}

static void rolljam_tx_setup(RollJamApp* app) {
    if(!app->radio_device) rolljam_radio_open(app);
    subghz_devices_idle(app->radio_device);
    subghz_devices_load_preset(
        app->radio_device, FuriHalSubGhzPresetCustom, (uint8_t*)rolljam_tx_preset(app->mod_index));
    uint32_t real_freq = subghz_devices_set_frequency(app->radio_device, app->frequency);
    FURI_LOG_I(TAG, "TX setup: freq=%lu (%s)", real_freq, app->radio_is_external ? "ext" : "int");
    subghz_devices_idle(app->radio_device);
    furi_delay_ms(5);
}

void rolljam_transmit_signal(RollJamApp* app, RawSignal* signal) {
    if(!signal->valid || signal->size == 0) {
        FURI_LOG_E(TAG, "TX: no valid signal");
        return;
    }
    uint8_t reps = app->tx_burst ? app->tx_burst : 3;
    FURI_LOG_I(TAG, "TX: %d samples at %lu Hz (%dx)", (int)signal->size, app->frequency, (int)reps);

    rolljam_tx_setup(app);
    for(uint8_t tx_repeat = 0; tx_repeat < reps; tx_repeat++) {
        if(!rolljam_tx_one(app, signal)) break;
        FURI_LOG_I(TAG, "TX: repeat %d/%d done (%d/%d)",
                   (int)(tx_repeat + 1), (int)reps, (int)g_tx.index, (int)signal->size);
        if(tx_repeat + 1 < reps) furi_delay_ms(50);
    }
    subghz_devices_idle(app->radio_device);
    FURI_LOG_I(TAG, "TX: all repeats done");
}

void rolljam_pwn_replay(RollJamApp* app) {
    if(app->pwn_captured == 0) {
        FURI_LOG_E(TAG, "PWN replay: nothing captured");
        return;
    }
    uint8_t  burst = app->tx_burst ? app->tx_burst : 1;
    uint32_t gap   = app->tx_gap_ms ? app->tx_gap_ms : 40;
    FURI_LOG_I(TAG, "PWN replay: %d codes x%d burst, %lums gap",
               (int)app->pwn_captured, (int)burst, (unsigned long)gap);
    rolljam_tx_setup(app);

    // RollingPWN / RollBack: replay the captured consecutive codes back-to-back,
    // in the ORIGINAL order, so the receiver's rolling-counter window re-accepts
    // them. Each code is sent `burst` times (the receiver dedups the repeats on
    // counter, exactly as it does a real fob's redundant frames) so one dropped
    // frame can't break the consecutive run; codes are `gap` ms apart.
    for(uint8_t i = 0; i < app->pwn_captured && i < ROLLJAM_PWN_MAX; i++) {
        RawSignal* s = &app->pwn_seq[i];
        if(!s->valid || s->size == 0) continue;
        for(uint8_t b = 0; b < burst; b++) {
            rolljam_tx_one(app, s);
            if(b + 1 < burst) furi_delay_ms(20);
        }
        FURI_LOG_I(TAG, "PWN replay: sent code %d/%d x%d (%d samples)",
                   (int)(i + 1), (int)app->pwn_captured, (int)burst, (int)s->size);
        if(i + 1 < app->pwn_captured) furi_delay_ms(gap);
    }
    subghz_devices_idle(app->radio_device);
    FURI_LOG_I(TAG, "PWN replay: sequence done");
}

void rolljam_rollback_replay(RollJamApp* app, bool reverse, uint8_t repeat) {
    if(app->pwn_captured == 0) {
        FURI_LOG_E(TAG, "RollBack replay: nothing captured");
        return;
    }
    if(repeat == 0) repeat = 1;
    uint8_t  burst = app->tx_burst ? app->tx_burst : 1;
    uint32_t gap   = app->tx_gap_ms ? app->tx_gap_ms : 40;
    FURI_LOG_I(TAG, "RollBack replay: %d codes x%d pass x%d burst %lums gap (%s)",
               (int)app->pwn_captured, (int)repeat, (int)burst, (unsigned long)gap,
               reverse ? "reverse" : "forward");
    rolljam_tx_setup(app);

    for(uint8_t r = 0; r < repeat; r++) {
        for(uint8_t k = 0; k < app->pwn_captured && k < ROLLJAM_PWN_MAX; k++) {
            uint8_t i = reverse ? (uint8_t)(app->pwn_captured - 1 - k) : k;
            RawSignal* s = &app->pwn_seq[i];
            if(!s->valid || s->size == 0) continue; // skip invalid/empty slots
            for(uint8_t b = 0; b < burst; b++) {
                rolljam_tx_one(app, s);
                if(b + 1 < burst) furi_delay_ms(20);
            }
            FURI_LOG_I(TAG, "RollBack replay: pass %d slot %d x%d (%d samples)",
                       (int)(r + 1), (int)i, (int)burst, (int)s->size);
            if(k + 1 < app->pwn_captured) furi_delay_ms(gap);
        }
        if(r + 1 < repeat) furi_delay_ms(gap + 40);
    }
    subghz_devices_idle(app->radio_device);
    FURI_LOG_I(TAG, "RollBack replay: done");
}

static void rolljam_write_sub(RollJamApp* app, RawSignal* signal, const char* path) {
    FURI_LOG_I(TAG, "Saving: %s", path);

    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_mkdir(storage, "/ext/subghz");
    File* file = storage_file_alloc(storage);

    if(storage_file_open(file, path, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        FuriString* line = furi_string_alloc();

        furi_string_set(line, "Filetype: Flipper SubGhz RAW File\n");
        storage_file_write(file, furi_string_get_cstr(line), furi_string_size(line));
        furi_string_printf(line, "Version: 1\n");
        storage_file_write(file, furi_string_get_cstr(line), furi_string_size(line));
        furi_string_printf(line, "Frequency: %lu\n", app->frequency);
        storage_file_write(file, furi_string_get_cstr(line), furi_string_size(line));

        const char* pname;
        switch(app->mod_index) {
        case ModIndex_AM270: pname = "FuriHalSubGhzPresetOok270Async";     break;
        case ModIndex_FM238: pname = "FuriHalSubGhzPreset2FSKDev238Async"; break;
        case ModIndex_FM476: pname = "FuriHalSubGhzPreset2FSKDev476Async"; break;
        default:             pname = "FuriHalSubGhzPresetOok650Async";     break;
        }
        furi_string_printf(line, "Preset: %s\n", pname);
        storage_file_write(file, furi_string_get_cstr(line), furi_string_size(line));
        furi_string_printf(line, "Protocol: RAW\n");
        storage_file_write(file, furi_string_get_cstr(line), furi_string_size(line));

        size_t i = 0;
        while(i < signal->size) {
            furi_string_set(line, "RAW_Data:");
            size_t end = i + 512;
            if(end > signal->size) end = signal->size;
            for(; i < end; i++)
                furi_string_cat_printf(line, " %d", signal->data[i]);
            furi_string_cat(line, "\n");
            storage_file_write(file, furi_string_get_cstr(line), furi_string_size(line));
        }
        furi_string_free(line);
        FURI_LOG_I(TAG, "Saved: %d samples", (int)signal->size);
    } else {
        FURI_LOG_E(TAG, "Save failed!");
    }

    storage_file_close(file);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
}

void rolljam_save_signal(RollJamApp* app, RawSignal* signal) {
    if(!signal->valid || signal->size == 0) {
        FURI_LOG_E(TAG, "Save: no signal");
        return;
    }

    DateTime dt;
    furi_hal_rtc_get_datetime(&dt);

    FuriString* path = furi_string_alloc_printf(
        "/ext/subghz/RJ_%04d%02d%02d_%02d%02d%02d.sub",
        dt.year, dt.month, dt.day, dt.hour, dt.minute, dt.second);
    rolljam_write_sub(app, signal, furi_string_get_cstr(path));
    furi_string_free(path);
}

void rolljam_pwn_save_all(RollJamApp* app) {
    if(app->pwn_captured == 0) {
        FURI_LOG_E(TAG, "PWN save: nothing captured");
        return;
    }

    DateTime dt;
    furi_hal_rtc_get_datetime(&dt);

    for(uint8_t i = 0; i < app->pwn_captured && i < ROLLJAM_PWN_MAX; i++) {
        RawSignal* s = &app->pwn_seq[i];
        if(!s->valid || s->size == 0) continue;
        FuriString* path = furi_string_alloc_printf(
            "/ext/subghz/RJPWN_%04d%02d%02d_%02d%02d%02d_%d.sub",
            dt.year, dt.month, dt.day, dt.hour, dt.minute, dt.second, (int)(i + 1));
        rolljam_write_sub(app, s, furi_string_get_cstr(path));
        furi_string_free(path);
    }
    FURI_LOG_I(TAG, "PWN save: wrote %d files", (int)app->pwn_captured);
}

void rolljam_rb_save_seq(RollJamApp* app) {
    if(app->pwn_captured == 0) {
        FURI_LOG_E(TAG, "RB save: nothing captured");
        return;
    }

    DateTime dt;
    furi_hal_rtc_get_datetime(&dt);
    FuriString* path = furi_string_alloc_printf(
        "/ext/subghz/RB_%04d%02d%02d_%02d%02d%02d.sub",
        dt.year, dt.month, dt.day, dt.hour, dt.minute, dt.second);

    FURI_LOG_I(TAG, "RB save: %s", furi_string_get_cstr(path));

    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_mkdir(storage, "/ext/subghz");
    File* file = storage_file_alloc(storage);

    if(storage_file_open(file, furi_string_get_cstr(path), FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        FuriString* line = furi_string_alloc();

        furi_string_set(line, "Filetype: Flipper SubGhz RAW File\n");
        storage_file_write(file, furi_string_get_cstr(line), furi_string_size(line));
        furi_string_printf(line, "Version: 1\n");
        storage_file_write(file, furi_string_get_cstr(line), furi_string_size(line));
        furi_string_printf(line, "Frequency: %lu\n", app->frequency);
        storage_file_write(file, furi_string_get_cstr(line), furi_string_size(line));

        const char* pname;
        switch(app->mod_index) {
        case ModIndex_AM270: pname = "FuriHalSubGhzPresetOok270Async";     break;
        case ModIndex_FM238: pname = "FuriHalSubGhzPreset2FSKDev238Async"; break;
        case ModIndex_FM476: pname = "FuriHalSubGhzPreset2FSKDev476Async"; break;
        default:             pname = "FuriHalSubGhzPresetOok650Async";     break;
        }
        furi_string_printf(line, "Preset: %s\n", pname);
        storage_file_write(file, furi_string_get_cstr(line), furi_string_size(line));
        furi_string_printf(line, "Protocol: RAW\n");
        storage_file_write(file, furi_string_get_cstr(line), furi_string_size(line));

        bool first = true;
        for(uint8_t f = 0; f < app->pwn_captured && f < ROLLJAM_PWN_MAX; f++) {
            RawSignal* s = &app->pwn_seq[f];
            if(!s->valid || s->size == 0) continue;

            // Inter-frame delimiter: 30 ms of silence (negative = off level).
            // Our loader splits frames on it; stock Flipper plays it as a gap.
            if(!first) {
                furi_string_printf(line, "RAW_Data: %d\n", -RB_GAP_SENTINEL);
                storage_file_write(file, furi_string_get_cstr(line), furi_string_size(line));
            }
            first = false;

            size_t i = 0;
            while(i < s->size) {
                furi_string_set(line, "RAW_Data:");
                size_t end = i + 512;
                if(end > s->size) end = s->size;
                for(; i < end; i++)
                    furi_string_cat_printf(line, " %d", s->data[i]);
                furi_string_cat(line, "\n");
                storage_file_write(file, furi_string_get_cstr(line), furi_string_size(line));
            }
        }
        furi_string_free(line);
        FURI_LOG_I(TAG, "RB save: wrote %d frames", (int)app->pwn_captured);
    } else {
        FURI_LOG_E(TAG, "RB save: open failed");
    }

    storage_file_close(file);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
    furi_string_free(path);
}

bool rolljam_rb_load_seq(RollJamApp* app, const char* path) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    Stream* stream = file_stream_alloc(storage);

    // Start from a clean sequence buffer.
    for(uint8_t i = 0; i < ROLLJAM_PWN_MAX; i++) {
        memset(&app->pwn_seq[i], 0, sizeof(RawSignal));
    }

    uint8_t frames = 0; // completed frames
    size_t cur = 0; // samples in the frame currently being filled
    bool opened = file_stream_open(stream, path, FSAM_READ, FSOM_OPEN_EXISTING);

    if(opened) {
        FuriString* line = furi_string_alloc();
        while(stream_read_line(stream, line)) {
            const char* c = furi_string_get_cstr(line);

            if(strncmp(c, "Frequency:", 10) == 0) {
                app->frequency = (uint32_t)strtoul(c + 10, NULL, 10);
            } else if(strncmp(c, "Preset:", 7) == 0) {
                if(strstr(c, "Ook270")) {
                    app->mod_index = ModIndex_AM270;
                } else if(strstr(c, "2FSKDev238")) {
                    app->mod_index = ModIndex_FM238;
                } else if(strstr(c, "2FSKDev476")) {
                    app->mod_index = ModIndex_FM476;
                } else {
                    app->mod_index = ModIndex_AM650;
                }
            } else if(strncmp(c, "RAW_Data:", 9) == 0) {
                const char* p = c + 9;

                // A frame boundary is a RAW_Data line holding ONLY the gap
                // sentinel (that is exactly how rolljam_rb_save_seq writes it).
                // A sentinel-magnitude value that appears among real samples on
                // a data line is therefore read as data, not a boundary.
                char* e1;
                long first = strtol(p, &e1, 10);
                bool lone_sentinel = false;
                if(e1 != p && (first == RB_GAP_SENTINEL || first == -RB_GAP_SENTINEL)) {
                    char* e2;
                    strtol(e1, &e2, 10);
                    if(e2 == e1) lone_sentinel = true; // no second token on the line
                }

                if(lone_sentinel) {
                    // Frame boundary: finalise the current frame.
                    if(cur >= 20 && frames < ROLLJAM_PWN_MAX) {
                        app->pwn_seq[frames].size = cur;
                        app->pwn_seq[frames].valid = true;
                        frames++;
                    }
                    cur = 0;
                } else {
                    while(1) {
                        char* endp;
                        long v = strtol(p, &endp, 10);
                        if(endp == p) break; // no more integers on this line
                        p = endp;
                        if(frames >= ROLLJAM_PWN_MAX) continue; // sequence buffer full
                        if(cur < RAW_SIGNAL_MAX_SIZE) { // clamp oversize frames
                            app->pwn_seq[frames].data[cur++] = (int16_t)v;
                        }
                    }
                }
            }
        }
        // Finalise the trailing frame (files have no sentinel after the last).
        if(cur >= 20 && frames < ROLLJAM_PWN_MAX) {
            app->pwn_seq[frames].size = cur;
            app->pwn_seq[frames].valid = true;
            frames++;
        }
        furi_string_free(line);
    } else {
        FURI_LOG_E(TAG, "RB load: open failed %s", path);
    }

    stream_free(stream);
    furi_record_close(RECORD_STORAGE);

    if(frames == 0) {
        FURI_LOG_E(TAG, "RB load: no valid frames in %s", path);
        return false;
    }

    app->pwn_captured = frames;
    app->pwn_target = frames;
    app->rb_hold_slot = frames - 1;
    FURI_LOG_I(TAG, "RB load: %d frames from %s", (int)frames, path);
    return true;
}
