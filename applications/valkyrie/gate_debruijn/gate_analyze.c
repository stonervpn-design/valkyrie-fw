#include "gate_analyze.h"

/* Absolute difference of two durations. */
static uint32_t dur_diff(uint32_t a, uint32_t b) {
    return (a > b) ? (a - b) : (b - a);
}

/*
 * PWM decode from HIGH pulses only.
 *
 * A PWM symbol is H(short)L(long) for '0' or H(long)L(short) for '1'. The HIGH
 * element alone disambiguates the bit, so we classify each high as short/long
 * and ignore the lows. This is robust to the common capture artifact where the
 * final data low merges into the long inter-frame gap.
 */
bool gate_analyze(const GatePulse* pulses, size_t count, GateAnalysis* out) {
    if(!pulses || !out || count < 8) return false;

    /* te estimates from the HIGH pulses (data highs; gaps are low only). */
    uint32_t te_short = 0, te_long = 0;
    bool any_high = false;
    for(size_t i = 0; i < count; i++) {
        if(!pulses[i].level) continue;
        uint32_t d = pulses[i].duration;
        if(!any_high) {
            te_short = te_long = d;
            any_high = true;
        } else {
            if(d < te_short) te_short = d;
            if(d > te_long) te_long = d;
        }
    }
    if(!any_high || te_short == 0) return false;
    /* need two clearly distinct high widths */
    if(te_long < (te_short + (te_short / 2))) return false; /* te_long < 1.5*te_short */

    uint32_t gap_threshold = te_long * 2u; /* a low longer than this ends the frame */

    /* Decode the first frame: start at the first high, read bits from highs,
     * stop at the first inter-frame gap. */
    uint8_t n = 0;
    bool started = false;
    for(size_t i = 0; i < count; i++) {
        const GatePulse* p = &pulses[i];
        if(p->level) {
            if(n >= GATE_ANALYZE_MAX_SYMBOLS) return false; /* frame too long */
            started = true;
            /* classify high as short(0) or long(1) by nearest cluster */
            uint8_t bit = (dur_diff(p->duration, te_short) <= dur_diff(p->duration, te_long)) ? 0 : 1;
            out->symbols[n++] = bit;
        } else {
            if(started && p->duration > gap_threshold) break; /* end of frame */
        }
    }

    if(n < 4) return false;

    out->valid = true;
    out->encoding = GateEncPwm;
    out->k = 2;
    out->te_short = te_short;
    out->te_long = te_long;
    out->n = n;
    return true;
}

size_t gate_next_frame_start(const GatePulse* pulses, size_t count, size_t from) {
    if(!pulses || from >= count) return count;

    /* te_long = widest high across the whole capture; gap = low > 2*te_long. */
    uint32_t te_long = 0;
    for(size_t i = 0; i < count; i++)
        if(pulses[i].level && pulses[i].duration > te_long) te_long = pulses[i].duration;
    if(te_long == 0) return count;
    uint32_t gap_threshold = te_long * 2u;

    /* find next gap at/after `from` */
    size_t i = from;
    bool gap_seen = false;
    for(; i < count; i++) {
        if(!pulses[i].level && pulses[i].duration > gap_threshold) {
            gap_seen = true;
            i++;
            break;
        }
    }
    if(!gap_seen) return count;
    /* skip to the next high (start of the following frame) */
    for(; i < count; i++)
        if(pulses[i].level) return i;
    return count;
}

bool gate_analysis_codes_equal(const GateAnalysis* a, const GateAnalysis* b) {
    if(!a || !b || !a->valid || !b->valid) return false;
    if(a->encoding != b->encoding || a->k != b->k || a->n != b->n) return false;
    for(uint8_t i = 0; i < a->n; i++)
        if(a->symbols[i] != b->symbols[i]) return false;
    return true;
}
