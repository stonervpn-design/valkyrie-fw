#pragma once

#include "base.h"

#define SUBGHZ_PROTOCOL_FREEZER_NAME "Freezer"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct SubGhzProtocolDecoderFreezer SubGhzProtocolDecoderFreezer;
typedef struct SubGhzProtocolEncoderFreezer SubGhzProtocolEncoderFreezer;

extern const SubGhzProtocolDecoder subghz_protocol_freezer_decoder;
extern const SubGhzProtocol subghz_protocol_freezer;

void* subghz_protocol_decoder_freezer_alloc(SubGhzEnvironment* environment);

void subghz_protocol_decoder_freezer_reset(void* context);

void subghz_protocol_decoder_freezer_feed(void* context, bool level, uint32_t duration);

SubGhzProtocolStatus
    subghz_protocol_decoder_freezer_deserialize(void* context, FlipperFormat* flipper_format);

void subghz_protocol_decoder_freezer_get_string(void* context, FuriString* output);

#ifdef __cplusplus
}
#endif
