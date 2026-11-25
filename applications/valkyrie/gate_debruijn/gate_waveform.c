#include "gate_waveform.h"

uint8_t gate_waveform_elements(GateEncoding enc) {
    return (enc == GateEncPt2262) ? 4u : 2u;
}

void gate_waveform_element(
    GateEncoding enc,
    uint8_t symbol,
    uint8_t sub,
    uint32_t te_short_us,
    uint32_t te_long_us,
    bool* out_level,
    uint32_t* out_duration_us) {
    /* Elements alternate high/low starting high. */
    bool level = ((sub & 1u) == 0u);
    uint32_t dur = te_short_us;

    if(enc == GateEncPwm) {
        /* 2 elements: H then L. '1' = long/short, '0' = short/long. */
        if(symbol == 1u) {
            dur = (sub == 0u) ? te_long_us : te_short_us;
        } else {
            dur = (sub == 0u) ? te_short_us : te_long_us;
        }
    } else {
        /* PT2262, 4 elements H,L,H,L. */
        switch(symbol) {
        case 0: /* '0' : s l s l */
            dur = (sub == 0u) ? te_short_us :
                  (sub == 1u) ? te_long_us :
                  (sub == 2u) ? te_short_us :
                                te_long_us;
            break;
        case 1: /* '1' : l s l s */
            dur = (sub == 0u) ? te_long_us :
                  (sub == 1u) ? te_short_us :
                  (sub == 2u) ? te_long_us :
                                te_short_us;
            break;
        default: /* 'F' : s l l s */
            dur = (sub == 0u) ? te_short_us :
                  (sub == 1u) ? te_long_us :
                  (sub == 2u) ? te_long_us :
                                te_short_us;
            break;
        }
    }

    if(out_level) *out_level = level;
    if(out_duration_us) *out_duration_us = dur;
}
