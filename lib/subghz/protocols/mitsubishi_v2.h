#pragma once

#include "base.h"

/* Mitsubishi RKE, 2-FSK 433.92 MHz, phase-Manchester te 200/400, 16-bit sync
 * 0x8930, 96-bit frame (serial 24 + button 8 + counter 8 + 40-bit encrypted hop).
 * This is the arke-reference "Mitsubishi V0" (sync 0x8930) that the firmware's
 * existing mitsubishi_v0.c (250/500 byte-invert, sync-less) does NOT decode. Named
 * V2 to avoid colliding with the existing V0/V0a/V1 names.
 *
 * DECODE-ONLY. A 4-angle cryptanalysis of 61 captured frames (KeeLoq / Hitag2 /
 * structural / source) proved the 40-bit hop is a strong keyed nonlinear cipher,
 * NOT KeeLoq and NOT Hitag2: the fob (FCC ID CWTWB1G767) uses an NXP PCF7961M =
 * HITAG-AES (ID4A, AES-128) secure element. Of the 40 bits only 6 are structural
 * (5 framing + a counter-leak that makes the counter effectively 9-bit, with the
 * button byte's LSB = counter bit 8) and 8 are a linear checksum; the remaining
 * ~26 are AES-class and unforgeable without the per-device key (which lives in the
 * fob + paired car, never on air). A rolling encoder is therefore cryptographically
 * impossible; a captured frame is re-transmittable via the built-in RAW send. The
 * public "Mitsubishi V0" ciphers (ProtoPirate/KAT/ARF) are a DIFFERENT protocol
 * (868 MHz PWM 250/500, or a Kia-V0 frame), not this fob. */
#define SUBGHZ_PROTOCOL_MITSUBISHI_V2_NAME "Mitsubishi V2"

typedef struct SubGhzProtocolDecoderMitsubishiV2 SubGhzProtocolDecoderMitsubishiV2;

extern const SubGhzProtocol subghz_protocol_mitsubishi_v2;

void* subghz_protocol_decoder_mitsubishi_v2_alloc(SubGhzEnvironment* environment);
void subghz_protocol_decoder_mitsubishi_v2_free(void* context);
void subghz_protocol_decoder_mitsubishi_v2_reset(void* context);
void subghz_protocol_decoder_mitsubishi_v2_feed(void* context, bool level, uint32_t duration);
uint8_t subghz_protocol_decoder_mitsubishi_v2_get_hash_data(void* context);
SubGhzProtocolStatus subghz_protocol_decoder_mitsubishi_v2_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset);
SubGhzProtocolStatus
    subghz_protocol_decoder_mitsubishi_v2_deserialize(void* context, FlipperFormat* flipper_format);
void subghz_protocol_decoder_mitsubishi_v2_get_string(void* context, FuriString* output);
