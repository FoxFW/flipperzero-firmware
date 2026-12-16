#include "vw_1.h"
#include "common.h"
#include "decode_plugin.h"
#include "../encode_plugin.h"

#include "../blocks/const.h"
#include "../blocks/custom_btn_i.h"
#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"
#include "../blocks/math.h"

#define TAG "Vw1"

#define VW_1_UNIT       500U
#define VW_1_FRAME_BITS 60U
#define VW_1_UNLOCK     1U
#define VW_1_LOCK       2U
#define VW_1_GAP_MIN_US 2500U

static const SubGhzBlockConst subghz_protocol_vw_1_const = {
    .te_short = VW_1_UNIT,
    .te_long = 2 * VW_1_UNIT,
    .te_delta = VW_1_UNIT / 2,
    .min_count_bit_for_found = VW_1_FRAME_BITS,
};

typedef enum {
    Vw1DecoderStepIdle = 0,
    Vw1DecoderStepStartLow,
    Vw1DecoderStepBitHigh,
    Vw1DecoderStepBitLow,
    Vw1DecoderStepStop,
    Vw1DecoderStepGap,
} Vw1DecoderStep;

struct SubGhzProtocolDecoderVw1 {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    uint64_t frame;
    uint8_t bit_count;
    bool high_long;
};
SUBGHZ_ASSERT_DECODER_COMMON_LAYOUT(SubGhzProtocolDecoderVw1);

static bool vw_1_is_short(uint32_t d) {
    return d >= 250U && d <= 750U;
}

static bool vw_1_is_long(uint32_t d) {
    return d >= 751U && d <= 1250U;
}

static bool vw_1_is_start(uint32_t d) {
    return d >= 1251U && d <= 2200U;
}

static bool vw_1_parse(uint64_t frame, uint32_t* uid, uint32_t* state, uint8_t* button) {
    const uint8_t s0 = (uint8_t)((frame >> 32) & 0xFFU);
    const uint8_t s1 = (uint8_t)((frame >> 40) & 0xFFU);
    const uint8_t s2 = (uint8_t)((frame >> 48) & 0xFFU);
    const uint32_t st = (uint32_t)s0 | ((uint32_t)s1 << 8) | ((uint32_t)s2 << 16);
    const uint8_t btn = (uint8_t)((frame >> 56) & 0xFU);
    if(st == 0U || (btn != VW_1_UNLOCK && btn != VW_1_LOCK)) {
        return false;
    }
    const uint8_t m = (uint8_t)(s0 ^ s1 ^ s2);
    const uint32_t id = ((uint32_t)(((frame >> 0) & 0xFFU) ^ m) << 24) |
                        ((uint32_t)(((frame >> 8) & 0xFFU) ^ m) << 16) |
                        ((uint32_t)(((frame >> 16) & 0xFFU) ^ m) << 8) |
                        ((uint32_t)(((frame >> 24) & 0xFFU) ^ m));
    if(uid) *uid = id;
    if(state) *state = st;
    if(button) *button = btn;
    return true;
}

static const char* vw_1_button_name(uint8_t button) {
    switch(button) {
    case VW_1_UNLOCK:
        return "Unlock";
    case VW_1_LOCK:
        return "Lock";
    default:
        return "Unknown";
    }
}

static void vw_1_fill_generic(SubGhzBlockGeneric* generic, uint64_t frame) {
    uint32_t uid = 0;
    uint32_t state = 0;
    uint8_t btn = 0;
    if(!vw_1_parse(frame, &uid, &state, &btn)) {
        return;
    }
    generic->data = frame;
    generic->data_count_bit = VW_1_FRAME_BITS;
    generic->serial = uid;
    generic->btn = btn;
    generic->cnt = state;
}

static uint8_t subghz_protocol_decoder_vw_1_get_hash_data(void* context);

const SubGhzProtocolDecoder subghz_protocol_vw_1_decoder = {
    .alloc = subghz_protocol_decoder_vw_1_alloc,
    .free = subghz_protocol_decoder_common_free,
    .feed = subghz_protocol_decoder_vw_1_feed,
    .reset = subghz_protocol_decoder_vw_1_reset,
    .get_hash_data = subghz_protocol_decoder_vw_1_get_hash_data,
    .serialize = subghz_protocol_decoder_vw_1_serialize,
    .deserialize = subghz_protocol_decoder_vw_1_deserialize,
    .get_string = subghz_protocol_decoder_vw_1_get_string,
};

static const SubGhzEncoderExternal subghz_protocol_vw_1_encoder_ext =
    SUBGHZ_ENCODER_EXTERNAL("enc_vw_1");

const SubGhzProtocol subghz_protocol_vw_1 = {
    .name = SUBGHZ_PROTOCOL_VW_1_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_AM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,
    .decoder = &subghz_protocol_vw_1_decoder,
    .encoder = &subghz_protocol_vw_1_encoder_ext.vtable,
};

void* subghz_protocol_decoder_vw_1_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderVw1* instance =
        subghz_protocol_decoder_common_alloc(sizeof(SubGhzProtocolDecoderVw1), &subghz_protocol_vw_1);
    instance->frame = 0;
    instance->bit_count = 0;
    instance->high_long = false;
    return instance;
}

void subghz_protocol_decoder_vw_1_reset(void* context) {
    furi_check(context);
    SubGhzProtocolDecoderVw1* instance = context;
    instance->decoder.parser_step = Vw1DecoderStepIdle;
    instance->frame = 0;
    instance->bit_count = 0;
    instance->high_long = false;
}

static void vw_1_restart(SubGhzProtocolDecoderVw1* instance, bool level, uint32_t duration) {
    if(level && vw_1_is_start(duration)) {
        instance->decoder.parser_step = Vw1DecoderStepStartLow;
    } else {
        instance->decoder.parser_step = Vw1DecoderStepIdle;
    }
    instance->frame = 0;
    instance->bit_count = 0;
}

static void vw_1_commit(SubGhzProtocolDecoderVw1* instance) {
    uint32_t uid = 0;
    uint32_t state = 0;
    uint8_t btn = 0;
    if(!vw_1_parse(instance->frame, &uid, &state, &btn)) {
        return;
    }

    instance->generic.data = instance->frame;
    instance->generic.data_count_bit = VW_1_FRAME_BITS;
    instance->generic.serial = uid;
    instance->generic.btn = btn;
    instance->generic.cnt = state;
    instance->decoder.decode_data = instance->frame;
    instance->decoder.decode_count_bit = VW_1_FRAME_BITS;

    if(instance->base.callback) {
        instance->base.callback(&instance->base, instance->base.context);
    }
}

void subghz_protocol_decoder_vw_1_feed(void* context, bool level, uint32_t duration) {
    furi_check(context);
    SubGhzProtocolDecoderVw1* instance = context;

    switch(instance->decoder.parser_step) {
    case Vw1DecoderStepIdle:
        if(level && vw_1_is_start(duration)) {
            instance->decoder.parser_step = Vw1DecoderStepStartLow;
        }
        break;

    case Vw1DecoderStepStartLow:
        if(!level && vw_1_is_start(duration)) {
            instance->frame = 0;
            instance->bit_count = 0;
            instance->decoder.parser_step = Vw1DecoderStepBitHigh;
        } else {
            vw_1_restart(instance, level, duration);
        }
        break;

    case Vw1DecoderStepBitHigh:
        if(level && vw_1_is_short(duration)) {
            instance->high_long = false;
            instance->decoder.parser_step = Vw1DecoderStepBitLow;
        } else if(level && vw_1_is_long(duration)) {
            instance->high_long = true;
            instance->decoder.parser_step = Vw1DecoderStepBitLow;
        } else {
            vw_1_restart(instance, level, duration);
        }
        break;

    case Vw1DecoderStepBitLow: {
        bool bit_ok = false;
        bool bit = false;
        if(!level && !instance->high_long && vw_1_is_long(duration)) {
            bit = false;
            bit_ok = true;
        } else if(!level && instance->high_long && vw_1_is_short(duration)) {
            bit = true;
            bit_ok = true;
        }
        if(!bit_ok) {
            vw_1_restart(instance, level, duration);
            break;
        }
        instance->frame |= ((uint64_t)(bit ? 1U : 0U)) << instance->bit_count;
        instance->bit_count++;
        if(instance->bit_count == VW_1_FRAME_BITS) {
            instance->decoder.parser_step = Vw1DecoderStepStop;
        } else {
            instance->decoder.parser_step = Vw1DecoderStepBitHigh;
        }
        break;
    }

    case Vw1DecoderStepStop:
        if(level && (vw_1_is_long(duration) || vw_1_is_start(duration))) {
            instance->decoder.parser_step = Vw1DecoderStepGap;
        } else {
            vw_1_restart(instance, level, duration);
        }
        break;

    case Vw1DecoderStepGap:
        if(!level && duration >= VW_1_GAP_MIN_US) {
            vw_1_commit(instance);
            instance->decoder.parser_step = Vw1DecoderStepIdle;
            instance->frame = 0;
            instance->bit_count = 0;
        } else {
            vw_1_restart(instance, level, duration);
        }
        break;

    default:
        instance->decoder.parser_step = Vw1DecoderStepIdle;
        break;
    }
}

static uint8_t subghz_protocol_decoder_vw_1_get_hash_data(void* context) {
    SubGhzProtocolDecoderVw1* instance = context;
    return subghz_protocol_blocks_get_hash_data(
        &instance->decoder, (instance->decoder.decode_count_bit / 8U) + 1U);
}

SubGhzProtocolStatus subghz_protocol_decoder_vw_1_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_check(context);
    SubGhzProtocolDecoderVw1* instance = context;

    vw_1_fill_generic(&instance->generic, instance->generic.data);

    return subghz_protocol_decoder_common_serialize_named(
        &instance->generic, flipper_format, preset, "State", vw_1_button_name);
}

SubGhzProtocolStatus
    subghz_protocol_decoder_vw_1_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolDecoderVw1* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize_check_count_bit(
        &instance->generic, flipper_format, subghz_protocol_vw_1_const.min_count_bit_for_found);
    if(ret != SubGhzProtocolStatusOk) {
        return ret;
    }
    if(!vw_1_parse(instance->generic.data, NULL, NULL, NULL)) {
        return SubGhzProtocolStatusErrorValueBitCount;
    }
    vw_1_fill_generic(&instance->generic, instance->generic.data);
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_decoder_vw_1_get_string(void* context, FuriString* output) {
    furi_check(context);
    SubGhzProtocolDecoderVw1* instance = context;

    vw_1_fill_generic(&instance->generic, instance->generic.data);

    subghz_block_generic_global.btn_is_available = true;
    subghz_block_generic_global.cnt_is_available = true;
    subghz_block_generic_global.btn_length_bit = 4;
    subghz_block_generic_global.cnt_length_bit = 24;
    subghz_block_generic_global.current_btn = instance->generic.btn;
    subghz_block_generic_global.current_cnt = instance->generic.cnt;
    if(subghz_custom_btn_get_original() == 0) {
        subghz_custom_btn_set_original(instance->generic.btn);
    }
    subghz_custom_btn_set_max(2);

    const SubGhzDecodeInput input = {
        .decoder = context,
        .generic = &instance->generic,
        .extra = NULL,
        .extra_count = 0,
        .aux = NULL,
    };
    subghz_decode_plugin_get_string(instance->generic.protocol_name, &input, output);
}
