#include "holtek_ht6p20b.h"

#include "../blocks/const.h"
#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"
#include "../blocks/math.h"
#include "common.h"
#include "decode_plugin.h"
#include "../encode_plugin.h"

#include "../blocks/custom_btn_i.h"

#define TAG "Holtek_HT6P20B"

#define HT6P20B_BITS         28U
#define HT6P20B_ANTI_CODE    0x5U
#define HT6P20B_BTN_MASK     0x3U
#define HT6P20B_WORD_MASK    0xFFFFFFFUL
#define HT6P20B_PILOT_TE     23U
#define HT6P20B_PILOT_TE_MIN 18U
#define HT6P20B_PILOT_TE_MAX 28U
#define HT6P20B_TE_DEFAULT   500U
#define HT6P20B_TE_MIN       270U
#define HT6P20B_TE_MAX       700U
#define HT6P20B_START_MIN    200U
#define HT6P20B_START_MAX    850U
#define HT6P20B_GAP_MIN      4500U
#define HT6P20B_MIN_REPEATS  5U

struct SubGhzProtocolDecoderHoltek_HT6P20B {
    SubGhzProtocolDecoderBase base;

    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    uint32_t te;
    uint32_t guard;
    uint32_t last_data;
    uint8_t repeat_cnt;
};
SUBGHZ_ASSERT_DECODER_TE_LAYOUT(SubGhzProtocolDecoderHoltek_HT6P20B);

typedef enum {
    Holtek_HT6P20BDecoderStepReset = 0,
    Holtek_HT6P20BDecoderStepFoundStartBit,
    Holtek_HT6P20BDecoderStepSaveDuration,
    Holtek_HT6P20BDecoderStepCheckDuration,
} Holtek_HT6P20BDecoderStep;

static void subghz_protocol_decoder_holtek_ht6p20b_reset(void* context);

const SubGhzProtocolDecoder subghz_protocol_holtek_ht6p20b_decoder = {
    .alloc = subghz_protocol_decoder_holtek_ht6p20b_alloc,
    .free = subghz_protocol_decoder_common_free,

    .feed = subghz_protocol_decoder_holtek_ht6p20b_feed,
    .reset = subghz_protocol_decoder_holtek_ht6p20b_reset,

    .get_hash_data = subghz_protocol_decoder_common_get_hash_data,
    .serialize = subghz_protocol_decoder_common_serialize_te,
    .deserialize = subghz_protocol_decoder_holtek_ht6p20b_deserialize,
    .get_string = subghz_protocol_decoder_holtek_ht6p20b_get_string,
};

static const SubGhzEncoderExternal subghz_protocol_holtek_ht6p20b_encoder_ext =
    SUBGHZ_ENCODER_EXTERNAL("enc_holtek_ht6p20b");

const SubGhzProtocol subghz_protocol_holtek_ht6p20b = {
    .name = SUBGHZ_PROTOCOL_HOLTEK_HT6P20B_NAME,
    .type = SubGhzProtocolTypeStatic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,

    .decoder = &subghz_protocol_holtek_ht6p20b_decoder,
    .encoder = &subghz_protocol_holtek_ht6p20b_encoder_ext.vtable,
};

static void subghz_protocol_holtek_ht6p20b_check_remote_controller(SubGhzBlockGeneric* instance) {
    const uint32_t word = (uint32_t)(instance->data & HT6P20B_WORD_MASK);
    instance->serial = (word >> 6) & SUBGHZ_PROTOCOL_HOLTEK_HT6P20B_SERIAL_MASK;
    instance->btn = (uint8_t)((word >> 4) & HT6P20B_BTN_MASK);

    if(subghz_custom_btn_get_original() == 0) {
        subghz_custom_btn_set_original((uint8_t)(instance->btn + 1U));
    }
    subghz_custom_btn_set_max(3);
}

void* subghz_protocol_decoder_holtek_ht6p20b_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderHoltek_HT6P20B* instance = subghz_protocol_decoder_common_alloc(
        sizeof(SubGhzProtocolDecoderHoltek_HT6P20B), &subghz_protocol_holtek_ht6p20b);
    subghz_protocol_decoder_holtek_ht6p20b_reset(instance);
    return instance;
}

static void subghz_protocol_decoder_holtek_ht6p20b_reset(void* context) {
    furi_assert(context);
    SubGhzProtocolDecoderHoltek_HT6P20B* instance = context;
    instance->decoder.parser_step = Holtek_HT6P20BDecoderStepReset;
    instance->guard = 0;
    instance->last_data = 0;
    instance->repeat_cnt = 0;
}

void subghz_protocol_decoder_holtek_ht6p20b_feed(void* context, bool level, uint32_t duration) {
    furi_assert(context);
    SubGhzProtocolDecoderHoltek_HT6P20B* instance = context;

    if((!level) && (duration >= HT6P20B_GAP_MIN)) {
        if((instance->decoder.parser_step == Holtek_HT6P20BDecoderStepSaveDuration) &&
           (instance->decoder.decode_count_bit == HT6P20B_BITS)) {
            const uint32_t word = (uint32_t)(instance->decoder.decode_data & HT6P20B_WORD_MASK);
            const uint32_t te = instance->te / (HT6P20B_BITS * 3U + 1U);
            const uint32_t gap_min = te * HT6P20B_PILOT_TE_MIN;
            const uint32_t gap_max = te * HT6P20B_PILOT_TE_MAX;
            const bool open_exact = (instance->guard >= gap_min) && (instance->guard <= gap_max);
            const bool close_exact = (duration >= gap_min) && (duration <= gap_max);

            if((te >= HT6P20B_TE_MIN) && (te <= HT6P20B_TE_MAX) &&
               ((word & 0xFU) == HT6P20B_ANTI_CODE) && (instance->guard >= gap_min) &&
               (duration >= gap_min) && (open_exact || close_exact)) {
                if((instance->repeat_cnt > 0) && (word == instance->last_data)) {
                    if(instance->repeat_cnt < UINT8_MAX) {
                        instance->repeat_cnt++;
                    }
                } else {
                    instance->last_data = word;
                    instance->repeat_cnt = 1;
                }

                if(instance->repeat_cnt >= HT6P20B_MIN_REPEATS) {
                    instance->te = te;
                    instance->generic.data = word;
                    instance->generic.data_count_bit = HT6P20B_BITS;

                    if(instance->base.callback) {
                        instance->base.callback(&instance->base, instance->base.context);
                    }
                }

                if(duration > gap_max) {
                    instance->repeat_cnt = 0;
                }
            } else {
                instance->repeat_cnt = 0;
            }
        } else {
            instance->repeat_cnt = 0;
        }

        instance->guard = duration;
        instance->decoder.parser_step = Holtek_HT6P20BDecoderStepFoundStartBit;
        return;
    }

    switch(instance->decoder.parser_step) {
    case Holtek_HT6P20BDecoderStepReset:
        break;

    case Holtek_HT6P20BDecoderStepFoundStartBit:
        if(level && (duration >= HT6P20B_START_MIN) && (duration <= HT6P20B_START_MAX)) {
            instance->decoder.decode_data = 0;
            instance->decoder.decode_count_bit = 0;
            instance->te = duration;
            instance->decoder.parser_step = Holtek_HT6P20BDecoderStepSaveDuration;
        } else {
            instance->decoder.parser_step = Holtek_HT6P20BDecoderStepReset;
            instance->repeat_cnt = 0;
        }
        break;

    case Holtek_HT6P20BDecoderStepSaveDuration:
        if((!level) && (instance->decoder.decode_count_bit < HT6P20B_BITS)) {
            instance->decoder.te_last = duration;
            instance->decoder.parser_step = Holtek_HT6P20BDecoderStepCheckDuration;
        } else {
            instance->decoder.parser_step = Holtek_HT6P20BDecoderStepReset;
            instance->repeat_cnt = 0;
        }
        break;

    case Holtek_HT6P20BDecoderStepCheckDuration:
        if(level) {
            const uint32_t low = instance->decoder.te_last;
            const uint32_t period = low + duration;
            bool period_ok = (period >= HT6P20B_TE_MIN * 3U) && (period <= HT6P20B_TE_MAX * 3U);

            if(period_ok && (instance->decoder.decode_count_bit > 0)) {
                const uint32_t ticks = instance->decoder.decode_count_bit * 3U + 1U;
                const uint32_t ref_x3 = instance->te * 3U;
                if(DURATION_DIFF(period * ticks, ref_x3) * 4U >= ref_x3) {
                    period_ok = false;
                }
            }

            if(period_ok && (low * 5U >= period) && (low * 5U <= period * 2U)) {
                subghz_protocol_blocks_add_bit(&instance->decoder, 0);
                instance->te += period;
                instance->decoder.parser_step = Holtek_HT6P20BDecoderStepSaveDuration;
            } else if(period_ok && (low * 5U >= period * 3U) && (low * 5U <= period * 4U)) {
                subghz_protocol_blocks_add_bit(&instance->decoder, 1);
                instance->te += period;
                instance->decoder.parser_step = Holtek_HT6P20BDecoderStepSaveDuration;
            } else {
                instance->decoder.parser_step = Holtek_HT6P20BDecoderStepReset;
                instance->repeat_cnt = 0;
            }
        } else {
            instance->decoder.parser_step = Holtek_HT6P20BDecoderStepReset;
            instance->repeat_cnt = 0;
        }
        break;
    }
}

SubGhzProtocolStatus subghz_protocol_decoder_holtek_ht6p20b_deserialize(
    void* context,
    FlipperFormat* flipper_format) {
    return subghz_protocol_decoder_common_deserialize_te(context, flipper_format, HT6P20B_BITS);
}

void subghz_protocol_decoder_holtek_ht6p20b_get_string(void* context, FuriString* output) {
    furi_assert(context);
    SubGhzProtocolDecoderHoltek_HT6P20B* instance = context;

    subghz_protocol_holtek_ht6p20b_check_remote_controller(&instance->generic);

    subghz_block_generic_global.btn_is_available = true;
    subghz_block_generic_global.current_btn = instance->generic.btn;
    subghz_block_generic_global.btn_length_bit = 2;

    const SubGhzDecodeInput input = {
        .decoder = context,
        .generic = &instance->generic,
        .extra = NULL,
        .extra_count = 0,
        .aux = NULL,
    };
    subghz_decode_plugin_get_string(instance->generic.protocol_name, &input, output);
}
