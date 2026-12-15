#pragma once
#include "base.h"

/* Microchip HCS362 KeeLoq code-hopping remote (PWM + G.E.Thomas Manchester).
 *
 * Ported from KAT (C:\Users\stone\KAT-src\src\protocols\microchip_hcs362.rs,
 * a port of rtl_433 hcs362.c) with a WORKING DECODER and ENCODER.
 *
 * 69-bit wire frame, LSB-first fields:
 *   hop32 | serial28 | btn4 | VLOW1 | CRC0 CRC1 | QUEUE0 QUEUE1
 *   fix   = (btn << 28) | (serial & 0x0FFFFFFF)
 *   plain = (btn << 28) | ((serial & 0x3FF) << 16) | counter16
 *   hop   = KeeLoq_encrypt(plain, learning(fix, manufacturer_key))
 *   2-bit CRC (datasheet Eq. 3-1, hcs362_crc) over the first 65 bits.
 *
 * Reuses Valkyrie's KeeLoq engine (keeloq_common.c). Crypto is NOT reimplemented.
 */

#define SUBGHZ_PROTOCOL_MICROCHIP_HCS362_NAME "HCS362"

typedef struct SubGhzProtocolDecoderMicrochipHcs362 SubGhzProtocolDecoderMicrochipHcs362;
typedef struct SubGhzProtocolEncoderMicrochipHcs362 SubGhzProtocolEncoderMicrochipHcs362;

extern const SubGhzProtocolDecoder subghz_protocol_microchip_hcs362_decoder;
extern const SubGhzProtocolEncoder subghz_protocol_microchip_hcs362_encoder;
extern const SubGhzProtocol subghz_protocol_microchip_hcs362;

bool subghz_protocol_microchip_hcs362_create_data(
    void* context,
    FlipperFormat* flipper_format,
    uint32_t serial,
    uint8_t btn,
    uint16_t cnt,
    const char* manufacture_name,
    SubGhzRadioPreset* preset);

void* subghz_protocol_encoder_microchip_hcs362_alloc(SubGhzEnvironment* environment);
void subghz_protocol_encoder_microchip_hcs362_free(void* context);
SubGhzProtocolStatus subghz_protocol_encoder_microchip_hcs362_deserialize(
    void* context,
    FlipperFormat* flipper_format);
void subghz_protocol_encoder_microchip_hcs362_stop(void* context);
LevelDuration subghz_protocol_encoder_microchip_hcs362_yield(void* context);

void* subghz_protocol_decoder_microchip_hcs362_alloc(SubGhzEnvironment* environment);
void subghz_protocol_decoder_microchip_hcs362_free(void* context);
void subghz_protocol_decoder_microchip_hcs362_reset(void* context);
void subghz_protocol_decoder_microchip_hcs362_feed(void* context, bool level, uint32_t duration);
uint8_t subghz_protocol_decoder_microchip_hcs362_get_hash_data(void* context);
SubGhzProtocolStatus subghz_protocol_decoder_microchip_hcs362_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset);
SubGhzProtocolStatus subghz_protocol_decoder_microchip_hcs362_deserialize(
    void* context,
    FlipperFormat* flipper_format);
void subghz_protocol_decoder_microchip_hcs362_get_string(void* context, FuriString* output);
