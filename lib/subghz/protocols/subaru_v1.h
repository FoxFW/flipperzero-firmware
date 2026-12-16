#pragma once

#include "base.h"

#define SUBGHZ_PROTOCOL_SUBARU_V1_NAME "Subaru V1"

typedef struct SubGhzProtocolDecoderSubaruV1 SubGhzProtocolDecoderSubaruV1;
typedef struct SubGhzProtocolEncoderSubaruV1 SubGhzProtocolEncoderSubaruV1;

extern const SubGhzProtocolDecoder subghz_protocol_subaru_v1_decoder;
extern const SubGhzProtocol subghz_protocol_subaru_v1;

void* subghz_protocol_decoder_subaru_v1_alloc(SubGhzEnvironment* environment);
void subghz_protocol_decoder_subaru_v1_reset(void* context);
void subghz_protocol_decoder_subaru_v1_feed(void* context, bool level, uint32_t duration);
SubGhzProtocolStatus subghz_protocol_decoder_subaru_v1_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset);
SubGhzProtocolStatus
    subghz_protocol_decoder_subaru_v1_deserialize(void* context, FlipperFormat* flipper_format);
void subghz_protocol_decoder_subaru_v1_get_string(void* context, FuriString* output);
