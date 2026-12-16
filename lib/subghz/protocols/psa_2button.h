#pragma once

#include "base.h"

#define SUBGHZ_PROTOCOL_PSA_2BUTTON_NAME "PSA 2-Button"

typedef struct SubGhzProtocolDecoderPsa2Btn SubGhzProtocolDecoderPsa2Btn;
typedef struct SubGhzProtocolEncoderPsa2Btn SubGhzProtocolEncoderPsa2Btn;

extern const SubGhzProtocolDecoder subghz_protocol_psa_2button_decoder;
extern const SubGhzProtocol subghz_protocol_psa_2button;

void* subghz_protocol_decoder_psa_2button_alloc(SubGhzEnvironment* environment);
void subghz_protocol_decoder_psa_2button_reset(void* context);
void subghz_protocol_decoder_psa_2button_feed(void* context, bool level, uint32_t duration);
SubGhzProtocolStatus subghz_protocol_decoder_psa_2button_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset);
SubGhzProtocolStatus
    subghz_protocol_decoder_psa_2button_deserialize(void* context, FlipperFormat* flipper_format);
void subghz_protocol_decoder_psa_2button_get_string(void* context, FuriString* output);
