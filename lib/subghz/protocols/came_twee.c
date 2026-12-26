#include "came_twee.h"

#include "common.h"
#include "../encode_plugin.h"
#include <lib/toolbox/manchester_decoder.h>
#include <lib/toolbox/manchester_encoder.h>
#include "../blocks/const.h"
#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"
#include "../blocks/math.h"

#define TAG "SubGhzProtocolCameTwee"

#define DIP_PATTERN "%c%c%c%c%c%c%c%c%c%c"
#define CNT_TO_DIP(dip)                                                                     \
    (dip & 0x0200 ? '1' : '0'), (dip & 0x0100 ? '1' : '0'), (dip & 0x0080 ? '1' : '0'),     \
        (dip & 0x0040 ? '1' : '0'), (dip & 0x0020 ? '1' : '0'), (dip & 0x0010 ? '1' : '0'), \
        (dip & 0x0008 ? '1' : '0'), (dip & 0x0004 ? '1' : '0'), (dip & 0x0002 ? '1' : '0'), \
        (dip & 0x0001 ? '1' : '0')

#define CAME_TWEE_FRAME_PREFIX      0x3FFF72UL
#define CAME_TWEE_FRAME_PREFIX_BITS 22
#define CAME_TWEE_FRAME_PREFIX_SH   32
#define CAME_TWEE_MIN_BITS          46
#define CAME_TWEE_MAX_BITS          56
#define CAME_TWEE_MAX_TRAIL_BITS    2

static const SubGhzBlockConst subghz_protocol_came_twee_const = {
    .te_short = 500,
    .te_long = 1000,
    .te_delta = 250,
    .min_count_bit_for_found = 54,
};

struct SubGhzProtocolDecoderCameTwee {
    SubGhzProtocolDecoderBase base;

    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;
    ManchesterState manchester_saved_state;
};

struct SubGhzProtocolEncoderCameTwee {
    SubGhzProtocolEncoderBase base;

    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
};

SUBGHZ_ASSERT_DECODER_COMMON_LAYOUT(SubGhzProtocolDecoderCameTwee);
SUBGHZ_ASSERT_ENCODER_GENERIC_LAYOUT(SubGhzProtocolEncoderCameTwee);

typedef enum {
    CameTweeDecoderStepReset = 0,
    CameTweeDecoderStepDecoderData,
} CameTweeDecoderStep;

const SubGhzProtocolDecoder subghz_protocol_came_twee_decoder = {
    .alloc = subghz_protocol_decoder_came_twee_alloc,
    .free = subghz_protocol_decoder_common_free,

    .feed = subghz_protocol_decoder_came_twee_feed,
    .reset = subghz_protocol_decoder_came_twee_reset,

    .get_hash_data = subghz_protocol_decoder_came_twee_get_hash_data,
    .serialize = subghz_protocol_decoder_common_serialize,
    .deserialize = subghz_protocol_decoder_came_twee_deserialize,
    .get_string = subghz_protocol_decoder_common_get_string,
};

static const SubGhzEncoderExternal subghz_protocol_came_twee_encoder_ext = SUBGHZ_ENCODER_EXTERNAL("enc_came_twee");

const SubGhzProtocol subghz_protocol_came_twee = {
    .name = SUBGHZ_PROTOCOL_CAME_TWEE_NAME,
    .type = SubGhzProtocolTypeStatic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_AM | SubGhzProtocolFlag_FM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,

    .decoder = &subghz_protocol_came_twee_decoder,
    .encoder = &subghz_protocol_came_twee_encoder_ext.vtable,
};

void* subghz_protocol_decoder_came_twee_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    return subghz_protocol_decoder_common_alloc(
        sizeof(SubGhzProtocolDecoderCameTwee), &subghz_protocol_came_twee);
}

void subghz_protocol_decoder_came_twee_reset(void* context) {
    furi_assert(context);
    SubGhzProtocolDecoderCameTwee* instance = context;
    instance->decoder.parser_step = CameTweeDecoderStepDecoderData;
    instance->decoder.decode_data = 0;
    instance->decoder.decode_count_bit = 0;
    instance->manchester_saved_state = ManchesterStateStart0;
}

static uint32_t subghz_protocol_came_twee_get_serial(uint32_t parcel) {
    const uint32_t cnt_parcel = parcel & 0xFU;
    const uint32_t magic = (cnt_parcel == 0xFU) ? 0xFFFFFFFFUL :
                                                  (0x0E0E0E00UL + cnt_parcel * 0x0F0F0F11UL);
    return parcel ^ magic;
}

static void
    subghz_protocol_decoder_came_twee_check_frame(SubGhzProtocolDecoderCameTwee* instance) {
    for(uint8_t trail = 0; trail <= CAME_TWEE_MAX_TRAIL_BITS; trail++) {
        if(instance->decoder.decode_count_bit < (CAME_TWEE_MIN_BITS + trail)) {
            break;
        }
        const uint8_t bits = instance->decoder.decode_count_bit - trail;
        if(bits > CAME_TWEE_MAX_BITS) {
            continue;
        }
        const uint64_t shifted = instance->decoder.decode_data >> trail;
        uint8_t prefix_bits = bits - CAME_TWEE_FRAME_PREFIX_SH;
        if(prefix_bits > CAME_TWEE_FRAME_PREFIX_BITS) {
            prefix_bits = CAME_TWEE_FRAME_PREFIX_BITS;
        }
        const uint32_t prefix_mask = (1UL << prefix_bits) - 1UL;
        if(((shifted >> CAME_TWEE_FRAME_PREFIX_SH) & prefix_mask) ==
           (CAME_TWEE_FRAME_PREFIX & prefix_mask)) {
            const uint32_t lo = (uint32_t)(shifted & 0xFFFFFFFFULL);
            const uint32_t serial = subghz_protocol_came_twee_get_serial(lo);
            if((serial >> 28) != 0U) {
                continue;
            }
            instance->generic.data =
                ((uint64_t)CAME_TWEE_FRAME_PREFIX << CAME_TWEE_FRAME_PREFIX_SH) | lo;
            instance->generic.data_count_bit =
                subghz_protocol_came_twee_const.min_count_bit_for_found;

            if(instance->base.callback) {
                instance->base.callback(&instance->base, instance->base.context);
            }
            return;
        }
    }
}

void subghz_protocol_decoder_came_twee_feed(void* context, bool level, uint32_t duration) {
    furi_assert(context);
    SubGhzProtocolDecoderCameTwee* instance = context;
    if(instance->decoder.parser_step == CameTweeDecoderStepReset) {
        subghz_protocol_decoder_came_twee_reset(instance);
    }

    ManchesterEvent event = ManchesterEventReset;
    if(!level) {
        if(DURATION_DIFF(duration, subghz_protocol_came_twee_const.te_short) <=
           subghz_protocol_came_twee_const.te_delta) {
            event = ManchesterEventShortLow;
        } else if(
            DURATION_DIFF(duration, subghz_protocol_came_twee_const.te_long) <=
            subghz_protocol_came_twee_const.te_delta) {
            event = ManchesterEventLongLow;
        } else {
            subghz_protocol_decoder_came_twee_check_frame(instance);
            instance->decoder.decode_data = 0;
            instance->decoder.decode_count_bit = 0;
            instance->manchester_saved_state = ManchesterStateStart0;
            return;
        }
    } else {
        if(DURATION_DIFF(duration, subghz_protocol_came_twee_const.te_short) <=
           subghz_protocol_came_twee_const.te_delta) {
            event = ManchesterEventShortHigh;
        } else if(
            DURATION_DIFF(duration, subghz_protocol_came_twee_const.te_long) <=
            subghz_protocol_came_twee_const.te_delta) {
            event = ManchesterEventLongHigh;
        } else {
            subghz_protocol_decoder_came_twee_check_frame(instance);
            if(duration > (uint32_t)(subghz_protocol_came_twee_const.te_long +
                                     subghz_protocol_came_twee_const.te_delta)) {
                instance->decoder.decode_data = 1;
                instance->decoder.decode_count_bit = 1;
                instance->manchester_saved_state = ManchesterStateMid0;
            } else {
                instance->decoder.decode_data = 0;
                instance->decoder.decode_count_bit = 0;
                instance->manchester_saved_state = ManchesterStateStart0;
            }
            return;
        }
    }

    bool data;
    if(manchester_advance(
           instance->manchester_saved_state, event, &instance->manchester_saved_state, &data)) {
        instance->decoder.decode_data = (instance->decoder.decode_data << 1) | !data;
        if(instance->decoder.decode_count_bit < 64) {
            instance->decoder.decode_count_bit++;
        }
    } else if(instance->manchester_saved_state == ManchesterStateMid1) {
        subghz_protocol_decoder_came_twee_check_frame(instance);
        if(level) {
            instance->decoder.decode_data = 1;
            instance->decoder.decode_count_bit = 1;
            instance->manchester_saved_state = ManchesterStateMid0;
        } else {
            instance->decoder.decode_data = 0;
            instance->decoder.decode_count_bit = 0;
            instance->manchester_saved_state = ManchesterStateStart0;
        }
    }
}

uint8_t subghz_protocol_decoder_came_twee_get_hash_data(void* context) {
    furi_assert(context);
    SubGhzProtocolDecoderCameTwee* instance = context;
    const uint32_t serial = subghz_protocol_came_twee_get_serial((uint32_t)instance->generic.data);
    return (uint8_t)((serial * 2654435761UL) >> 24);
}

SubGhzProtocolStatus
    subghz_protocol_decoder_came_twee_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_assert(context);
    SubGhzProtocolDecoderCameTwee* instance = context;
    return subghz_block_generic_deserialize_check_count_bit(
        &instance->generic,
        flipper_format,
        subghz_protocol_came_twee_const.min_count_bit_for_found);
}
