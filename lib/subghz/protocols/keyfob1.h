#pragma once

#include "base.h"

/* KeyFob1 — 433.92 MHz 2-FSK (Dev476) phase-Manchester rolling-code RKE, te 200/400.
 * 109-bit frame = 16b preamble(0xFFFF) + 37b fixed serial + 4b one-cold button +
 * 10b counter + 42b AES-class authenticator. Decode-only: the authenticator is a
 * keyed cipher (no linear/counter relation, ~16.8/42-bit avalanche per counter
 * step), so a counter-advancing encoder is impossible; a captured frame is only
 * RAW-replayable. Make unconfirmed from RF (matches the user's profiled car key). */
#define SUBGHZ_PROTOCOL_KEYFOB1_NAME "KeyFob1"

typedef struct SubGhzProtocolDecoderKeyFob1 SubGhzProtocolDecoderKeyFob1;

extern const SubGhzProtocol subghz_protocol_keyfob1;

void* subghz_protocol_decoder_keyfob1_alloc(SubGhzEnvironment* environment);
void subghz_protocol_decoder_keyfob1_free(void* context);
void subghz_protocol_decoder_keyfob1_reset(void* context);
void subghz_protocol_decoder_keyfob1_feed(void* context, bool level, uint32_t duration);
uint8_t subghz_protocol_decoder_keyfob1_get_hash_data(void* context);
SubGhzProtocolStatus subghz_protocol_decoder_keyfob1_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset);
SubGhzProtocolStatus
    subghz_protocol_decoder_keyfob1_deserialize(void* context, FlipperFormat* flipper_format);
void subghz_protocol_decoder_keyfob1_get_string(void* context, FuriString* output);
