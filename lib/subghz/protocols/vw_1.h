#pragma once

#include "base.h"

#define SUBGHZ_PROTOCOL_VW_1_NAME "VW-1"

typedef struct SubGhzProtocolDecoderVw1 SubGhzProtocolDecoderVw1;
typedef struct SubGhzProtocolEncoderVw1 SubGhzProtocolEncoderVw1;

extern const SubGhzProtocolDecoder subghz_protocol_vw_1_decoder;
extern const SubGhzProtocol subghz_protocol_vw_1;

void* subghz_protocol_decoder_vw_1_alloc(SubGhzEnvironment* environment);
void subghz_protocol_decoder_vw_1_reset(void* context);
void subghz_protocol_decoder_vw_1_feed(void* context, bool level, uint32_t duration);
SubGhzProtocolStatus subghz_protocol_decoder_vw_1_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset);
SubGhzProtocolStatus
    subghz_protocol_decoder_vw_1_deserialize(void* context, FlipperFormat* flipper_format);
void subghz_protocol_decoder_vw_1_get_string(void* context, FuriString* output);
