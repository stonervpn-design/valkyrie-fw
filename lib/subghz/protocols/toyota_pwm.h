#pragma once

#include "base.h"

/* Toyota PWM V0 — Toyota RKE fob family (CRUISER06 / PT_), 433.889 MHz
 * OOK650 (AM), constant-period PWM: one bit per symbol carried by the MARK width
 * (short ~300us = 0, long ~600us = 1), ~4030us period, inter-symbol gap ~3700us,
 * 15.6ms sync gap between blocks. 80-bit frame, sent twice per press.
 *
 * Shares its physical layer with chrysler.c (ChryslerV0) — which is exactly why
 * these fobs mis-decode as "Chrysler": the Chrysler cipher mangles this payload.
 * This decoder reuses the same PWM timing but DROPS the cipher and surfaces the
 * raw 80-bit block, gated structurally (there is no cleartext serial/button/CRC).
 *
 * The 80-bit payload is a FULLY ENCRYPTED rolling code (proven: over 273 distinct
 * presses no bit position is fixed; no serial/button/counter is in the OTA bits).
 * Its one structural invariant is a 24-bit block R repeated 32 bits apart
 * (canonical X(24) | R(24) | mid(8) | R(24)). DECODE-ONLY: a rolling code cannot
 * be forged without the paired key; a captured frame is replayable via RAW send.
 */
#define SUBGHZ_PROTOCOL_TOYOTA_PWM_NAME "Toyota PWM"

typedef struct SubGhzProtocolDecoderToyotaPwm SubGhzProtocolDecoderToyotaPwm;

extern const SubGhzProtocol subghz_protocol_toyota_pwm;

void* subghz_protocol_decoder_toyota_pwm_alloc(SubGhzEnvironment* environment);
void subghz_protocol_decoder_toyota_pwm_free(void* context);
void subghz_protocol_decoder_toyota_pwm_reset(void* context);
void subghz_protocol_decoder_toyota_pwm_feed(void* context, bool level, uint32_t duration);
uint8_t subghz_protocol_decoder_toyota_pwm_get_hash_data(void* context);
SubGhzProtocolStatus subghz_protocol_decoder_toyota_pwm_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset);
SubGhzProtocolStatus
    subghz_protocol_decoder_toyota_pwm_deserialize(void* context, FlipperFormat* flipper_format);
void subghz_protocol_decoder_toyota_pwm_get_string(void* context, FuriString* output);
