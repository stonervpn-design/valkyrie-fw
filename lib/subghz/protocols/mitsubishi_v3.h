#pragma once

#include "base.h"

/* Mitsubishi V3 — 2-button Mitsubishi RKE clone (Lock/Unlock). 433.92 MHz 2-FSK
 * (Preset2FSKDev476Async). Shares the exact PHY + framing of honda_v0.c / nidec_rke:
 * balanced PULSE-PAIR line code (short pair ~250/250 = bit 0, long pair ~500/500 =
 * bit 1), preamble = a run of >=16 short pairs, 60-bit frame = 4-bit header 0xF +
 * 56-bit payload, long-HIGH (~1000us) terminator.
 *
 *   payload (MSB-first): [0:8] byte0 (fixed model/prefix, observed 0x12) ·
 *   [8:16] 8-bit counter (cleartext, +1 every press, shared across buttons) ·
 *   [16:40] 24-bit serial (fixed) · [40:48] byte5 (lo-nibble = button: 3 Lock,
 *   4 Unlock; hi-nibble 0) · [48:56] byte6 = CRC-8 authenticator.
 *
 * AUTHENTICATOR (reverse-engineered 2026-12-16 from 5x Lock + 5x Unlock captures,
 * device 0x75E7EC): byte6 = CRC-8, poly 0x7F, init 0x00, MSB-first, NO reflection,
 * computed over the six payload bytes [byte0, ctr, ser2, ser1, ser0, byte5]. This is
 * a KEYLESS checksum, not a cipher: every valid code is fully computable, verified
 * bit-exact on all 10 captured frames. The CRC check is this decoder's discriminator
 * (honda_v0.c does not validate byte6, so it also matches these frames; Mitsubishi V3
 * accepts only frames whose byte6 is the correct CRC).
 *
 * ENCODER (real rolling, NOT replay): roll counter +1, recompute the CRC byte6,
 * preserve byte0/serial/button, emit a code the fob has never sent. OTA acceptance by
 * a real car receiver is UNVERIFIED (no bench/RF test). */
#define SUBGHZ_PROTOCOL_MITSUBISHI_V3_NAME "Mitsubishi V3"

typedef struct SubGhzProtocolDecoderMitsubishiV3 SubGhzProtocolDecoderMitsubishiV3;
typedef struct SubGhzProtocolEncoderMitsubishiV3 SubGhzProtocolEncoderMitsubishiV3;

extern const SubGhzProtocol subghz_protocol_mitsubishi_v3;

void* subghz_protocol_decoder_mitsubishi_v3_alloc(SubGhzEnvironment* environment);
void subghz_protocol_decoder_mitsubishi_v3_free(void* context);
void subghz_protocol_decoder_mitsubishi_v3_reset(void* context);
void subghz_protocol_decoder_mitsubishi_v3_feed(void* context, bool level, uint32_t duration);
uint8_t subghz_protocol_decoder_mitsubishi_v3_get_hash_data(void* context);
SubGhzProtocolStatus subghz_protocol_decoder_mitsubishi_v3_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset);
SubGhzProtocolStatus
    subghz_protocol_decoder_mitsubishi_v3_deserialize(void* context, FlipperFormat* flipper_format);
void subghz_protocol_decoder_mitsubishi_v3_get_string(void* context, FuriString* output);

void* subghz_protocol_encoder_mitsubishi_v3_alloc(SubGhzEnvironment* environment);
void subghz_protocol_encoder_mitsubishi_v3_free(void* context);
SubGhzProtocolStatus
    subghz_protocol_encoder_mitsubishi_v3_deserialize(void* context, FlipperFormat* flipper_format);
void subghz_protocol_encoder_mitsubishi_v3_stop(void* context);
LevelDuration subghz_protocol_encoder_mitsubishi_v3_yield(void* context);
