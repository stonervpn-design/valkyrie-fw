#pragma once

#include "base.h"

/* Honda V0 — Nidec / Honda / KIA pulse-pair RKE family, aftermarket CLONE variant
 * (xHorse/KD-class). 433.92 MHz 2-FSK (Preset2FSKDev476Async). Balanced PULSE-PAIR
 * line code (NOT Manchester): each cell is an equal-width HIGH+LOW pair — short pair
 * (~250/250) = bit 0, long pair (~500/500) = bit 1 (proven: 0 mixed S,L pairs in the
 * clean frames). te_short 250, te_long 500.
 *
 * Framing: preamble = a run of >=16 short pairs, then the frame begins on the first
 * long pair; 60-bit frame = 4-bit header 0xF (the tail of the Nidec 0xFFFFFFF0 sync)
 * + 56-bit payload; a long-HIGH pulse (~1000us) terminates the frame.
 *   payload (MSB-first): [0:8] cmd/button byte · [8:16] 8-bit counter (cleartext,
 *   +1/press) · [16:40] 24-bit serial (fixed) · [40:48] byte5 (keyed; lo-nibble =
 *   button) · [48:56] byte6 (keyed authenticator).
 *
 * Shares the exact PHY+framing of nidec_rke.c, but this clone's byte5 high nibble is
 * not the OEM constant 0x5, so stock nidec_rke.c (and kia_v0.c CRC, mitsubishi_v0.c
 * mixed-pair) all REJECT it — which is why it previously decoded to nothing. The
 * preamble-immediately-before gate rejects noise-latched false frames that a bare
 * 0xFFFFFFF0 sync-hunt would admit; validated folder-wide (21 family accepts, 0
 * unrelated false positives).
 *
 * ENCODER (real rolling, NOT replay): cryptanalysis of captured frames (incl. OEM
 * 300-press counter sweeps) proved the security byte is a LINEAR GF(2^8) counter
 * whitening, not a strong cipher: byte6 = gfmul(0x52, counter) XOR K, field poly
 * x^8+x^5+1. K is keyless on OEM/xHorse (= gfmul(0x21, button)) and a single
 * per-device constant on this clone — recoverable from ONE frame as
 * K = byte6 XOR gfmul(0x52, counter). The encoder self-calibrates K from the loaded
 * frame, rolls the counter +1, recomputes byte6, and emits a valid code the fob has
 * never sent (a genuine rolling code, not replay). byte5-hi is set to the OEM
 * canonical 0x5 (not part of the authenticator). Verified bit-exact against the
 * captures (reproduce 18/18 + leave-one-out); OTA acceptance by a real car receiver
 * is UNVERIFIED (no bench/RF test). */
#define SUBGHZ_PROTOCOL_HONDA_V0_NAME "Honda V0"

typedef struct SubGhzProtocolDecoderHondaV0 SubGhzProtocolDecoderHondaV0;
typedef struct SubGhzProtocolEncoderHondaV0 SubGhzProtocolEncoderHondaV0;

extern const SubGhzProtocol subghz_protocol_honda_v0;

void* subghz_protocol_decoder_honda_v0_alloc(SubGhzEnvironment* environment);
void subghz_protocol_decoder_honda_v0_free(void* context);
void subghz_protocol_decoder_honda_v0_reset(void* context);
void subghz_protocol_decoder_honda_v0_feed(void* context, bool level, uint32_t duration);
uint8_t subghz_protocol_decoder_honda_v0_get_hash_data(void* context);
SubGhzProtocolStatus subghz_protocol_decoder_honda_v0_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset);
SubGhzProtocolStatus
    subghz_protocol_decoder_honda_v0_deserialize(void* context, FlipperFormat* flipper_format);
void subghz_protocol_decoder_honda_v0_get_string(void* context, FuriString* output);

void* subghz_protocol_encoder_honda_v0_alloc(SubGhzEnvironment* environment);
void subghz_protocol_encoder_honda_v0_free(void* context);
SubGhzProtocolStatus
    subghz_protocol_encoder_honda_v0_deserialize(void* context, FlipperFormat* flipper_format);
void subghz_protocol_encoder_honda_v0_stop(void* context);
LevelDuration subghz_protocol_encoder_honda_v0_yield(void* context);
