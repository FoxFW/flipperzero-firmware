#pragma once

#include "base.h"

#define SUBGHZ_PROTOCOL_HOLTEK_HT6P20B_NAME        "Holtek_HT6P20B"
#define SUBGHZ_PROTOCOL_HOLTEK_HT6P20B_SERIAL_MASK 0x3FFFFFUL

typedef struct SubGhzProtocolDecoderHoltek_HT6P20B SubGhzProtocolDecoderHoltek_HT6P20B;
typedef struct SubGhzProtocolEncoderHoltek_HT6P20B SubGhzProtocolEncoderHoltek_HT6P20B;

extern const SubGhzProtocolDecoder subghz_protocol_holtek_ht6p20b_decoder;
extern const SubGhzProtocol subghz_protocol_holtek_ht6p20b;

void* subghz_protocol_decoder_holtek_ht6p20b_alloc(SubGhzEnvironment* environment);

void subghz_protocol_decoder_holtek_ht6p20b_feed(void* context, bool level, uint32_t duration);

SubGhzProtocolStatus subghz_protocol_decoder_holtek_ht6p20b_deserialize(
    void* context,
    FlipperFormat* flipper_format);

void subghz_protocol_decoder_holtek_ht6p20b_get_string(void* context, FuriString* output);
