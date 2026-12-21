#pragma once

#include "base.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SUBGHZ_PROTOCOL_HT680_NAME "HT680"

typedef struct SubGhzProtocolDecoderHt680 SubGhzProtocolDecoderHt680;
typedef struct SubGhzProtocolEncoderHt680 SubGhzProtocolEncoderHt680;

extern const SubGhzProtocolDecoder subghz_protocol_ht680_decoder;
extern const SubGhzProtocolEncoder subghz_protocol_ht680_encoder;
extern const SubGhzProtocol subghz_protocol_ht680;

void* subghz_protocol_decoder_ht680_alloc(SubGhzEnvironment* environment);
void subghz_protocol_decoder_ht680_free(void* context);
void subghz_protocol_decoder_ht680_reset(void* context);
void subghz_protocol_decoder_ht680_feed(void* context, bool level, uint32_t duration);
uint8_t subghz_protocol_decoder_ht680_get_hash_data(void* context);
SubGhzProtocolStatus subghz_protocol_decoder_ht680_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset);
SubGhzProtocolStatus
    subghz_protocol_decoder_ht680_deserialize(void* context, FlipperFormat* flipper_format);
void subghz_protocol_decoder_ht680_get_string(void* context, FuriString* output);

void* subghz_protocol_encoder_ht680_alloc(SubGhzEnvironment* environment);
void subghz_protocol_encoder_ht680_free(void* context);
SubGhzProtocolStatus
    subghz_protocol_encoder_ht680_deserialize(void* context, FlipperFormat* flipper_format);
void subghz_protocol_encoder_ht680_stop(void* context);
LevelDuration subghz_protocol_encoder_ht680_yield(void* context);

#ifdef __cplusplus
}
#endif
