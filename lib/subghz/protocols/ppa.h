#pragma once

#include "base.h"

#define SUBGHZ_PROTOCOL_PPA_NAME        "PPA"
#define SUBGHZ_PROTOCOL_PPA_SERIAL_MASK 0x3FFFFFUL

typedef struct SubGhzProtocolDecoderPPA SubGhzProtocolDecoderPPA;
typedef struct SubGhzProtocolEncoderPPA SubGhzProtocolEncoderPPA;

extern const SubGhzProtocolDecoder subghz_protocol_ppa_decoder;
extern const SubGhzProtocol subghz_protocol_ppa;

void* subghz_protocol_decoder_ppa_alloc(SubGhzEnvironment* environment);

void subghz_protocol_decoder_ppa_reset(void* context);

void subghz_protocol_decoder_ppa_feed(void* context, bool level, uint32_t duration);

uint8_t subghz_protocol_decoder_ppa_get_hash_data(void* context);

SubGhzProtocolStatus
    subghz_protocol_decoder_ppa_deserialize(void* context, FlipperFormat* flipper_format);

void subghz_protocol_decoder_ppa_get_string(void* context, FuriString* output);
