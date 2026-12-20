#pragma once

#include "base.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SUBGHZ_PROTOCOL_RENAULT_ONE_BUTTON_NAME "Renault 1Btn"

typedef struct SubGhzProtocolDecoderRenaultOneButton SubGhzProtocolDecoderRenaultOneButton;
typedef struct SubGhzProtocolEncoderRenaultOneButton SubGhzProtocolEncoderRenaultOneButton;

extern const SubGhzProtocolDecoder subghz_protocol_renault_one_button_decoder;
extern const SubGhzProtocolEncoder subghz_protocol_renault_one_button_encoder;
extern const SubGhzProtocol subghz_protocol_renault_one_button;

void* subghz_protocol_decoder_renault_one_button_alloc(SubGhzEnvironment* environment);
void subghz_protocol_decoder_renault_one_button_free(void* context);
void subghz_protocol_decoder_renault_one_button_reset(void* context);
void subghz_protocol_decoder_renault_one_button_feed(void* context, bool level, uint32_t duration);
uint8_t subghz_protocol_decoder_renault_one_button_get_hash_data(void* context);
SubGhzProtocolStatus subghz_protocol_decoder_renault_one_button_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset);
SubGhzProtocolStatus subghz_protocol_decoder_renault_one_button_deserialize(
    void* context,
    FlipperFormat* flipper_format);
void subghz_protocol_decoder_renault_one_button_get_string(void* context, FuriString* output);

void* subghz_protocol_encoder_renault_one_button_alloc(SubGhzEnvironment* environment);
void subghz_protocol_encoder_renault_one_button_free(void* context);
SubGhzProtocolStatus subghz_protocol_encoder_renault_one_button_deserialize(
    void* context,
    FlipperFormat* flipper_format);
void subghz_protocol_encoder_renault_one_button_stop(void* context);
LevelDuration subghz_protocol_encoder_renault_one_button_yield(void* context);

#ifdef __cplusplus
}
#endif
