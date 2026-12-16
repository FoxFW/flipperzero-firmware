#include "subaru_v1.h"
#include "common.h"
#include "decode_plugin.h"
#include "../encode_plugin.h"

#include "../blocks/const.h"
#include "../blocks/custom_btn_i.h"
#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"

#define TAG "SubaruV1"

#define SUBARU_V1_TE_HALF      122U
#define SUBARU_V1_TE_PREAMBLE  244U
#define SUBARU_V1_PRE_MIN      185U
#define SUBARU_V1_PRE_MAX      305U
#define SUBARU_V1_HALF_MIN     45U
#define SUBARU_V1_HALF_MAX     185U
#define SUBARU_V1_PREAMBLE_MIN 20U

#define SUBARU_V1_FRAME_BITS   57U
#define SUBARU_V1_HALVES       (2U * SUBARU_V1_FRAME_BITS)
#define SUBARU_V1_DATA_BITS    56U
#define SUBARU_V1_COUNTER_MASK 0xFFFFFUL

static const SubGhzBlockConst subghz_protocol_subaru_v1_const = {
    .te_short = SUBARU_V1_TE_HALF,
    .te_long = SUBARU_V1_TE_PREAMBLE,
    .te_delta = 60,
    .min_count_bit_for_found = SUBARU_V1_DATA_BITS,
};

typedef enum {
    SubaruV1DecoderStepReset = 0,
    SubaruV1DecoderStepPreamble,
    SubaruV1DecoderStepData,
} SubaruV1DecoderStep;

struct SubGhzProtocolDecoderSubaruV1 {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    SubaruV1DecoderStep step;
    uint16_t preamble;
    uint16_t halves;
    bool pending_first;
    uint64_t data;

    uint32_t serial;
    uint8_t btn;
    uint32_t cnt;
};
SUBGHZ_ASSERT_DECODER_COMMON_LAYOUT(SubGhzProtocolDecoderSubaruV1);

static void subaru_v1_bytes_of(uint64_t data, uint8_t b[7]) {
    for(size_t i = 0; i < 7; i++) {
        b[i] = (uint8_t)((data >> ((6U - i) * 8U)) & 0xFFU);
    }
}

static uint8_t subaru_v1_check_byte(const uint8_t b[7]) {
    uint8_t acc = 0;
    for(size_t i = 0; i < 6; i++) {
        acc ^= b[i];
    }
    return (uint8_t)(acc + 1U);
}

static bool subaru_v1_crc_valid(uint64_t data) {
    uint8_t b[7];
    subaru_v1_bytes_of(data, b);
    return subaru_v1_check_byte(b) == b[6];
}

static void subaru_v1_decode_fields(
    uint64_t data,
    uint32_t* out_serial,
    uint8_t* out_btn,
    uint32_t* out_cnt) {
    uint8_t b[7];
    subaru_v1_bytes_of(data, b);
    *out_serial = ((uint32_t)b[0] << 16) | ((uint32_t)b[1] << 8) | b[2];
    *out_btn = (uint8_t)(b[3] >> 4);
    *out_cnt = (((uint32_t)(b[3] & 0x0F)) << 16) | ((uint32_t)b[4] << 8) | b[5];
}

static uint8_t subghz_protocol_decoder_subaru_v1_get_hash_data(void* context);

const SubGhzProtocolDecoder subghz_protocol_subaru_v1_decoder = {
    .alloc = subghz_protocol_decoder_subaru_v1_alloc,
    .free = subghz_protocol_decoder_common_free,
    .feed = subghz_protocol_decoder_subaru_v1_feed,
    .reset = subghz_protocol_decoder_subaru_v1_reset,
    .get_hash_data = subghz_protocol_decoder_subaru_v1_get_hash_data,
    .serialize = subghz_protocol_decoder_subaru_v1_serialize,
    .deserialize = subghz_protocol_decoder_subaru_v1_deserialize,
    .get_string = subghz_protocol_decoder_subaru_v1_get_string,
};

static const SubGhzEncoderExternal subghz_protocol_subaru_v1_encoder_ext =
    SUBGHZ_ENCODER_EXTERNAL("enc_subaru_v1");

const SubGhzProtocol subghz_protocol_subaru_v1 = {
    .name = SUBGHZ_PROTOCOL_SUBARU_V1_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,
    .decoder = &subghz_protocol_subaru_v1_decoder,
    .encoder = &subghz_protocol_subaru_v1_encoder_ext.vtable,
};

void* subghz_protocol_decoder_subaru_v1_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderSubaruV1* instance = subghz_protocol_decoder_common_alloc(
        sizeof(SubGhzProtocolDecoderSubaruV1), &subghz_protocol_subaru_v1);
    subghz_protocol_decoder_subaru_v1_reset(instance);
    return instance;
}

void subghz_protocol_decoder_subaru_v1_reset(void* context) {
    furi_check(context);
    SubGhzProtocolDecoderSubaruV1* instance = context;
    instance->step = SubaruV1DecoderStepReset;
    instance->preamble = 0;
    instance->halves = 0;
    instance->pending_first = false;
    instance->data = 0;
}

static bool subaru_v1_push_half(SubGhzProtocolDecoderSubaruV1* instance, bool level) {
    if(instance->halves >= SUBARU_V1_HALVES) {
        return false;
    }
    if((instance->halves & 1U) == 0U) {
        instance->pending_first = level;
        instance->halves++;
        return true;
    }
    bool first = instance->pending_first;
    instance->halves++;
    bool valid = (first != level) && ((instance->halves != 2U) || level);
    if(valid) {
        uint16_t pair_index = (uint16_t)((instance->halves / 2U) - 1U);
        if(pair_index >= 1U) {
            instance->data = (instance->data << 1U) | (first ? 1U : 0U);
        }
    }
    return valid;
}

static void subaru_v1_report(SubGhzProtocolDecoderSubaruV1* instance) {
    if(instance->halves != SUBARU_V1_HALVES) {
        return;
    }
    if(!subaru_v1_crc_valid(instance->data)) {
        return;
    }

    instance->generic.data = instance->data;
    instance->generic.data_count_bit = SUBARU_V1_DATA_BITS;
    subaru_v1_decode_fields(instance->data, &instance->serial, &instance->btn, &instance->cnt);
    instance->generic.serial = instance->serial;
    instance->generic.btn = instance->btn;
    instance->generic.cnt = instance->cnt;

    instance->decoder.decode_data = instance->data;
    instance->decoder.decode_count_bit = SUBARU_V1_DATA_BITS;

    if(instance->base.callback) {
        instance->base.callback(&instance->base, instance->base.context);
    }
}

void subghz_protocol_decoder_subaru_v1_feed(void* context, bool level, uint32_t duration) {
    furi_check(context);
    SubGhzProtocolDecoderSubaruV1* instance = context;

    bool is_pre = (duration >= SUBARU_V1_PRE_MIN) && (duration < SUBARU_V1_PRE_MAX);
    bool is_half = (duration >= SUBARU_V1_HALF_MIN) && (duration < SUBARU_V1_HALF_MAX);

    switch(instance->step) {
    case SubaruV1DecoderStepReset:
        if(is_pre) {
            instance->preamble = 1;
            instance->step = SubaruV1DecoderStepPreamble;
        }
        break;

    case SubaruV1DecoderStepPreamble:
        if(is_pre) {
            if(instance->preamble < 0xFFFF) instance->preamble++;
        } else if(instance->preamble >= SUBARU_V1_PREAMBLE_MIN && !level && is_half) {
            instance->halves = 0;
            instance->pending_first = false;
            instance->data = 0;
            instance->step = SubaruV1DecoderStepData;
            subaru_v1_push_half(instance, false);
        } else {
            subghz_protocol_decoder_subaru_v1_reset(instance);
        }
        break;

    case SubaruV1DecoderStepData:
        if(duration >= SUBARU_V1_PRE_MAX) {
            if(subaru_v1_push_half(instance, level)) {
                subaru_v1_report(instance);
            }
            subghz_protocol_decoder_subaru_v1_reset(instance);
            return;
        } else if(is_half) {
            if(!subaru_v1_push_half(instance, level)) {
                subghz_protocol_decoder_subaru_v1_reset(instance);
                return;
            }
        } else if(is_pre) {
            if(!(subaru_v1_push_half(instance, level) && subaru_v1_push_half(instance, level))) {
                subghz_protocol_decoder_subaru_v1_reset(instance);
                return;
            }
        } else {
            subghz_protocol_decoder_subaru_v1_reset(instance);
            return;
        }

        if(instance->halves == SUBARU_V1_HALVES) {
            subaru_v1_report(instance);
            subghz_protocol_decoder_subaru_v1_reset(instance);
        }
        break;
    }
}

static uint8_t subghz_protocol_decoder_subaru_v1_get_hash_data(void* context) {
    furi_check(context);
    SubGhzProtocolDecoderSubaruV1* instance = context;
    uint8_t b[7];
    subaru_v1_bytes_of(instance->generic.data, b);
    uint8_t hash = 0;
    for(size_t i = 0; i < 7; i++) {
        hash ^= b[i];
    }
    return hash;
}

static const char* subaru_v1_button_name(uint8_t btn) {
    switch(btn & 0x0F) {
    case 0x1:
        return "Lock";
    case 0x2:
        return "Unlock";
    case 0xB:
        return "Trunk";
    case 0xA:
        return "Panic";
    default:
        return "Unknown";
    }
}

SubGhzProtocolStatus subghz_protocol_decoder_subaru_v1_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_check(context);
    SubGhzProtocolDecoderSubaruV1* instance = context;

    subaru_v1_decode_fields(
        instance->generic.data, &instance->serial, &instance->btn, &instance->cnt);
    instance->generic.serial = instance->serial;
    instance->generic.btn = instance->btn;
    instance->generic.cnt = instance->cnt;

    return subghz_protocol_decoder_common_serialize_named(
        &instance->generic, flipper_format, preset, "Cnt", subaru_v1_button_name);
}

SubGhzProtocolStatus
    subghz_protocol_decoder_subaru_v1_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolDecoderSubaruV1* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize_check_count_bit(
        &instance->generic,
        flipper_format,
        subghz_protocol_subaru_v1_const.min_count_bit_for_found);
    if(ret != SubGhzProtocolStatusOk) {
        return ret;
    }
    if(!subaru_v1_crc_valid(instance->generic.data)) {
        return SubGhzProtocolStatusErrorValueBitCount;
    }
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_decoder_subaru_v1_get_string(void* context, FuriString* output) {
    furi_check(context);
    SubGhzProtocolDecoderSubaruV1* instance = context;

    subghz_block_generic_global.btn_is_available = true;
    subghz_block_generic_global.cnt_is_available = true;
    subghz_block_generic_global.btn_length_bit = 4;
    subghz_block_generic_global.cnt_length_bit = 20;

    subaru_v1_decode_fields(
        instance->generic.data, &instance->serial, &instance->btn, &instance->cnt);
    instance->generic.serial = instance->serial;
    instance->generic.btn = instance->btn;
    instance->generic.cnt = instance->cnt;

    subghz_block_generic_global.current_btn = instance->generic.btn;
    subghz_block_generic_global.current_cnt = instance->generic.cnt;
    if(subghz_custom_btn_get_original() == 0) {
        subghz_custom_btn_set_original(instance->generic.btn);
    }
    subghz_custom_btn_set_max(4);

    const SubGhzDecodeInput input = {
        .decoder = context,
        .generic = &instance->generic,
        .extra = NULL,
        .extra_count = 0,
        .aux = NULL,
    };
    subghz_decode_plugin_get_string(instance->generic.protocol_name, &input, output);
}
