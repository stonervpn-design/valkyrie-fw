#pragma once

#include "base.h"

#define SUBGHZ_PROTOCOL_VW_1_NAME "VW-1"

typedef struct SubGhzProtocolDecoderVw1 SubGhzProtocolDecoderVw1;
typedef struct SubGhzProtocolEncoderVw1 SubGhzProtocolEncoderVw1;

extern const SubGhzProtocolDecoder subghz_protocol_vw_1_decoder;
extern const SubGhzProtocolEncoder subghz_protocol_vw_1_encoder;
extern const SubGhzProtocol subghz_protocol_vw_1;

void* subghz_protocol_encoder_vw_1_alloc(SubGhzEnvironment* environment);
void subghz_protocol_encoder_vw_1_free(void* context);
SubGhzProtocolStatus
    subghz_protocol_encoder_vw_1_deserialize(void* context, FlipperFormat* flipper_format);
void subghz_protocol_encoder_vw_1_stop(void* context);
LevelDuration subghz_protocol_encoder_vw_1_yield(void* context);

void* subghz_protocol_decoder_vw_1_alloc(SubGhzEnvironment* environment);
void subghz_protocol_decoder_vw_1_free(void* context);
void subghz_protocol_decoder_vw_1_reset(void* context);
void subghz_protocol_decoder_vw_1_feed(void* context, bool level, uint32_t duration);
uint8_t subghz_protocol_decoder_vw_1_get_hash_data(void* context);
SubGhzProtocolStatus subghz_protocol_decoder_vw_1_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset);
SubGhzProtocolStatus
    subghz_protocol_decoder_vw_1_deserialize(void* context, FlipperFormat* flipper_format);
void subghz_protocol_decoder_vw_1_get_string(void* context, FuriString* output);
