#pragma once
#include "base.h"

/* Microchip HCS361 KeeLoq code-hopping remote (315 MHz, PWM / PIWM).
 *
 * Ported from KAT (C:\Users\stone\KAT-src\src\protocols\microchip_hcs361.rs,
 * itself a port of rtl_433 hcs361.c) with a WORKING DECODER and ENCODER.
 *
 * 67-bit wire frame, LSB-first fields:
 *   hop32 | serial28 | btn4 | VLOW1 | CRC2
 *   fix   = (btn << 28) | (serial & 0x0FFFFFFF)
 *   plain = (btn << 28) | ((serial & 0x3FF) << 16) | counter16
 *   hop   = KeeLoq_encrypt(plain, learning(fix, manufacturer_key))
 *   2-bit CRC over the first 65 bits (datasheet).
 *
 * Reuses Valkyrie's KeeLoq engine (keeloq_common.c): subghz_protocol_keeloq_common_encrypt,
 * subghz_protocol_keeloq_common_decrypt and the learning helpers
 * (normal / secure / magic_xor_type1 / magic_serial_type1..3). Crypto is NOT reimplemented.
 */

#define SUBGHZ_PROTOCOL_MICROCHIP_HCS361_NAME "HCS361"

typedef struct SubGhzProtocolDecoderMicrochipHcs361 SubGhzProtocolDecoderMicrochipHcs361;
typedef struct SubGhzProtocolEncoderMicrochipHcs361 SubGhzProtocolEncoderMicrochipHcs361;

extern const SubGhzProtocolDecoder subghz_protocol_microchip_hcs361_decoder;
extern const SubGhzProtocolEncoder subghz_protocol_microchip_hcs361_encoder;
extern const SubGhzProtocol subghz_protocol_microchip_hcs361;

/* Build a save-file from explicit fields (serial / btn / cnt + manufacturer name). */
bool subghz_protocol_microchip_hcs361_create_data(
    void* context,
    FlipperFormat* flipper_format,
    uint32_t serial,
    uint8_t btn,
    uint16_t cnt,
    const char* manufacture_name,
    SubGhzRadioPreset* preset);

void* subghz_protocol_encoder_microchip_hcs361_alloc(SubGhzEnvironment* environment);
void subghz_protocol_encoder_microchip_hcs361_free(void* context);
SubGhzProtocolStatus subghz_protocol_encoder_microchip_hcs361_deserialize(
    void* context,
    FlipperFormat* flipper_format);
void subghz_protocol_encoder_microchip_hcs361_stop(void* context);
LevelDuration subghz_protocol_encoder_microchip_hcs361_yield(void* context);

void* subghz_protocol_decoder_microchip_hcs361_alloc(SubGhzEnvironment* environment);
void subghz_protocol_decoder_microchip_hcs361_free(void* context);
void subghz_protocol_decoder_microchip_hcs361_reset(void* context);
void subghz_protocol_decoder_microchip_hcs361_feed(void* context, bool level, uint32_t duration);
uint8_t subghz_protocol_decoder_microchip_hcs361_get_hash_data(void* context);
SubGhzProtocolStatus subghz_protocol_decoder_microchip_hcs361_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset);
SubGhzProtocolStatus subghz_protocol_decoder_microchip_hcs361_deserialize(
    void* context,
    FlipperFormat* flipper_format);
void subghz_protocol_decoder_microchip_hcs361_get_string(void* context, FuriString* output);
