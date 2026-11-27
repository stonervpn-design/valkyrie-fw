#pragma once

#include "base.h"

#define SUBGHZ_PROTOCOL_SUPERROLLO_NAME "Superrollo"

typedef struct SubGhzProtocolDecoderSuperrollo SubGhzProtocolDecoderSuperrollo;
typedef struct SubGhzProtocolEncoderSuperrollo SubGhzProtocolEncoderSuperrollo;

extern const SubGhzProtocolDecoder subghz_protocol_superrollo_decoder;
extern const SubGhzProtocolEncoder subghz_protocol_superrollo_encoder;
extern const SubGhzProtocol subghz_protocol_superrollo;

void* subghz_protocol_decoder_superrollo_alloc(SubGhzEnvironment* environment);
void subghz_protocol_decoder_superrollo_feed(void* context, bool level, uint32_t duration);
SubGhzProtocolStatus
    subghz_protocol_decoder_superrollo_deserialize(void* context, FlipperFormat* flipper_format);

void* subghz_protocol_encoder_superrollo_alloc(SubGhzEnvironment* environment);
void subghz_protocol_encoder_superrollo_free(void* context);
SubGhzProtocolStatus
    subghz_protocol_encoder_superrollo_deserialize(void* context, FlipperFormat* flipper_format);
void subghz_protocol_encoder_superrollo_stop(void* context);
LevelDuration subghz_protocol_encoder_superrollo_yield(void* context);
