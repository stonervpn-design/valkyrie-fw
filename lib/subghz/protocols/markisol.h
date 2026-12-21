#pragma once

#include "base.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SUBGHZ_PROTOCOL_MARKISOL_NAME "Markisol"

typedef struct SubGhzProtocolDecoderMarkisol SubGhzProtocolDecoderMarkisol;
typedef struct SubGhzProtocolEncoderMarkisol SubGhzProtocolEncoderMarkisol;

extern const SubGhzProtocolDecoder subghz_protocol_markisol_decoder;
extern const SubGhzProtocolEncoder subghz_protocol_markisol_encoder;
extern const SubGhzProtocol subghz_protocol_markisol;

void* subghz_protocol_decoder_markisol_alloc(SubGhzEnvironment* environment);
void subghz_protocol_decoder_markisol_free(void* context);
void subghz_protocol_decoder_markisol_reset(void* context);
void subghz_protocol_decoder_markisol_feed(void* context, bool level, uint32_t duration);
uint8_t subghz_protocol_decoder_markisol_get_hash_data(void* context);
SubGhzProtocolStatus subghz_protocol_decoder_markisol_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset);
SubGhzProtocolStatus
    subghz_protocol_decoder_markisol_deserialize(void* context, FlipperFormat* flipper_format);
void subghz_protocol_decoder_markisol_get_string(void* context, FuriString* output);

void* subghz_protocol_encoder_markisol_alloc(SubGhzEnvironment* environment);
void subghz_protocol_encoder_markisol_free(void* context);
SubGhzProtocolStatus
    subghz_protocol_encoder_markisol_deserialize(void* context, FlipperFormat* flipper_format);
void subghz_protocol_encoder_markisol_stop(void* context);
LevelDuration subghz_protocol_encoder_markisol_yield(void* context);

#ifdef __cplusplus
}
#endif
