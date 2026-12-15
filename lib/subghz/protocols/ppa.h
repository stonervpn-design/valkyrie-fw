#pragma once

#include "base.h"

#define SUBGHZ_PROTOCOL_PPA_NAME "PPA"

typedef struct SubGhzProtocolDecoderPpa SubGhzProtocolDecoderPpa;
typedef struct SubGhzProtocolEncoderPpa SubGhzProtocolEncoderPpa;

extern const SubGhzProtocolDecoder subghz_protocol_ppa_decoder;
extern const SubGhzProtocolEncoder subghz_protocol_ppa_encoder;
extern const SubGhzProtocol subghz_protocol_ppa;

void* subghz_protocol_encoder_ppa_alloc(SubGhzEnvironment* environment);
void subghz_protocol_encoder_ppa_free(void* context);
SubGhzProtocolStatus
    subghz_protocol_encoder_ppa_deserialize(void* context, FlipperFormat* flipper_format);
void subghz_protocol_encoder_ppa_stop(void* context);
LevelDuration subghz_protocol_encoder_ppa_yield(void* context);

void* subghz_protocol_decoder_ppa_alloc(SubGhzEnvironment* environment);
void subghz_protocol_decoder_ppa_free(void* context);
void subghz_protocol_decoder_ppa_reset(void* context);
void subghz_protocol_decoder_ppa_feed(void* context, bool level, uint32_t duration);
uint8_t subghz_protocol_decoder_ppa_get_hash_data(void* context);
SubGhzProtocolStatus subghz_protocol_decoder_ppa_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset);
SubGhzProtocolStatus
    subghz_protocol_decoder_ppa_deserialize(void* context, FlipperFormat* flipper_format);
void subghz_protocol_decoder_ppa_get_string(void* context, FuriString* output);
