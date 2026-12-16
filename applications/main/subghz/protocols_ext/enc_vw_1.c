
#define subghz_protocol_vw_1                    enc_vw_1__subghz_protocol_vw_1
#define subghz_protocol_encoder_vw_1_alloc      enc_vw_1__subghz_protocol_encoder_vw_1_alloc
#define subghz_protocol_encoder_vw_1_deserialize enc_vw_1__subghz_protocol_encoder_vw_1_deserialize
#define subghz_protocol_encoder_common_alloc    enc_vw_1__subghz_protocol_encoder_common_alloc
#define subghz_protocol_encoder_common_free     enc_vw_1__subghz_protocol_encoder_common_free
#define subghz_protocol_encoder_common_stop     enc_vw_1__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield    enc_vw_1__subghz_protocol_encoder_common_yield
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/vw_1.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/custom_btn_i.h>
#include <lib/subghz/protocols/common.h>

#define TAG "Vw1"

#define VW_1_UNIT            500U
#define VW_1_FRAME_BITS      60U
#define VW_1_POLY            0x1000087UL
#define VW_1_STEP_TICKS      23U
#define VW_1_UNLOCK          1U
#define VW_1_LOCK            2U
#define VW_1_COPIES          3U
#define VW_1_COPY_GAP_US     10000U
#define VW_1_END_GAP_US      100000U
#define VW_1_UPLOAD_CAPACITY 400U

static const SubGhzBlockConst subghz_protocol_vw_1_const = {
    .te_short = VW_1_UNIT,
    .te_long = 2 * VW_1_UNIT,
    .te_delta = VW_1_UNIT / 2,
    .min_count_bit_for_found = VW_1_FRAME_BITS,
};

struct SubGhzProtocolEncoderVw1 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
};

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

static uint64_t vw_1_build_frame(uint32_t uid, uint32_t state, uint8_t button) {
    const uint8_t s0 = (uint8_t)(state);
    const uint8_t s1 = (uint8_t)(state >> 8);
    const uint8_t s2 = (uint8_t)(state >> 16);
    const uint8_t m = (uint8_t)(s0 ^ s1 ^ s2);
    const uint8_t by[7] = {
        (uint8_t)(((uid >> 24) & 0xFFU) ^ m),
        (uint8_t)(((uid >> 16) & 0xFFU) ^ m),
        (uint8_t)(((uid >> 8) & 0xFFU) ^ m),
        (uint8_t)((uid & 0xFFU) ^ m),
        s0,
        s1,
        s2,
    };
    uint64_t frame = 0;
    for(size_t k = 0; k < 7; k++) {
        frame |= ((uint64_t)by[k]) << (8U * k);
    }
    return frame | (((uint64_t)(button & 0xFU)) << 56);
}

static uint32_t vw_1_tick(uint32_t state) {
    state <<= 1;
    if(state & 0x1000000UL) {
        state ^= VW_1_POLY;
    }
    return state & 0xFFFFFFUL;
}

static uint32_t vw_1_step(uint32_t state) {
    for(uint32_t i = 0; i < VW_1_STEP_TICKS; i++) {
        state = vw_1_tick(state);
    }
    return state;
}

static uint8_t vw_1_get_btn_code(uint8_t original) {
    switch(subghz_custom_btn_get()) {
    case SUBGHZ_CUSTOM_BTN_UP:
        return VW_1_LOCK;
    case SUBGHZ_CUSTOM_BTN_OK:
        return VW_1_UNLOCK;
    default:
        return original;
    }
}

static void vw_1_encoder_apply_button(uint8_t* btn) {
    if(subghz_custom_btn_get_original() == 0) {
        subghz_custom_btn_set_original(*btn);
    }
    *btn = vw_1_get_btn_code(*btn);
    subghz_block_generic_global_button_override_get(btn);
    if(*btn != VW_1_UNLOCK && *btn != VW_1_LOCK) {
        *btn = subghz_custom_btn_get_original();
    }
}

static void vw_1_encoder_apply_state(uint32_t* state) {
    uint32_t steps = 1;
    if(subghz_block_generic_global_counter_override_get(state)) {
        *state &= 0xFFFFFFUL;
        if(*state == 0U) *state = 1U;
        return;
    }
    const int32_t mult = furi_hal_subghz_get_rolling_counter_mult();
    if(mult > 0) {
        steps = (uint32_t)mult;
    }
    for(uint32_t i = 0; i < steps; i++) {
        *state = vw_1_step(*state);
    }
}

static size_t vw_1_emit(LevelDuration* up, size_t index, size_t cap, bool level, uint32_t us) {
    if(index < cap) {
        up[index++] = level_duration_make(level, us);
    }
    return index;
}

static void subghz_protocol_encoder_vw_1_get_upload(SubGhzProtocolEncoderVw1* instance) {
    LevelDuration* up = instance->encoder.upload;
    size_t index = 0;
    const uint64_t frame = instance->generic.data;

    for(uint32_t copy = 0; copy < VW_1_COPIES; copy++) {
        index = vw_1_emit(up, index, VW_1_UPLOAD_CAPACITY, true, 3U * VW_1_UNIT);
        index = vw_1_emit(up, index, VW_1_UPLOAD_CAPACITY, false, 3U * VW_1_UNIT);
        for(uint32_t i = 0; i < VW_1_FRAME_BITS; i++) {
            const bool one = ((frame >> i) & 1U) != 0;
            index =
                vw_1_emit(up, index, VW_1_UPLOAD_CAPACITY, true, one ? (2U * VW_1_UNIT) : VW_1_UNIT);
            index =
                vw_1_emit(up, index, VW_1_UPLOAD_CAPACITY, false, one ? VW_1_UNIT : (2U * VW_1_UNIT));
        }
        index = vw_1_emit(up, index, VW_1_UPLOAD_CAPACITY, true, 2U * VW_1_UNIT);
        index = vw_1_emit(
            up,
            index,
            VW_1_UPLOAD_CAPACITY,
            false,
            (copy + 1U < VW_1_COPIES) ? VW_1_COPY_GAP_US : VW_1_END_GAP_US);
    }

    instance->encoder.size_upload = index;
    instance->encoder.front = 0;
}

void subghz_protocol_encoder_common_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderCommon* instance = context;
    free(instance->encoder.upload);
    free(instance);
}
void subghz_protocol_encoder_common_stop(void* context) {
    SubGhzProtocolEncoderCommon* instance = context;
    instance->encoder.is_running = false;
}
LevelDuration subghz_protocol_encoder_common_yield(void* context) {
    SubGhzProtocolEncoderCommon* instance = context;
    if(instance->encoder.repeat == 0 || !instance->encoder.is_running) {
        instance->encoder.is_running = false;
        return level_duration_reset();
    }
    LevelDuration ret = instance->encoder.upload[instance->encoder.front];
    if(++instance->encoder.front == instance->encoder.size_upload) {
        if(!subghz_block_generic_global.endless_tx) instance->encoder.repeat--;
        instance->encoder.front = 0;
    }
    return ret;
}
void* subghz_protocol_encoder_common_alloc(
    size_t instance_size,
    const SubGhzProtocol* protocol,
    size_t repeat,
    size_t size_upload) {
    SubGhzProtocolEncoderCommonGeneric* instance = malloc(instance_size);
    instance->common.base.protocol = protocol;
    instance->generic.protocol_name = protocol->name;
    instance->common.encoder.repeat = repeat;
    instance->common.encoder.size_upload = size_upload;
    instance->common.encoder.upload = malloc(size_upload * sizeof(LevelDuration));
    instance->common.encoder.is_running = false;
    return instance;
}

void* subghz_protocol_encoder_vw_1_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    return subghz_protocol_encoder_common_alloc(
        sizeof(SubGhzProtocolEncoderVw1), &subghz_protocol_vw_1, 1, VW_1_UPLOAD_CAPACITY);
}

SubGhzProtocolStatus
    subghz_protocol_encoder_vw_1_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolEncoderVw1* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    instance->encoder.is_running = false;
    instance->encoder.front = 0;

    do {
        ret = subghz_block_generic_deserialize_check_count_bit(
            &instance->generic, flipper_format, subghz_protocol_vw_1_const.min_count_bit_for_found);
        if(ret != SubGhzProtocolStatusOk) {
            break;
        }

        uint32_t uid = 0;
        uint32_t state = 0;
        uint8_t btn = 0;
        if(!vw_1_parse(instance->generic.data, &uid, &state, &btn)) {
            ret = SubGhzProtocolStatusErrorValueBitCount;
            break;
        }

        uint32_t state_u32 = 0;
        flipper_format_rewind(flipper_format);
        if(flipper_format_read_uint32(flipper_format, "State", &state_u32, 1)) {
            state = state_u32 & 0xFFFFFFUL;
            if(state == 0U) {
                ret = SubGhzProtocolStatusErrorValueBitCount;
                break;
            }
        }

        vw_1_encoder_apply_button(&btn);
        vw_1_encoder_apply_state(&state);

        instance->generic.data = vw_1_build_frame(uid, state, btn);
        instance->generic.data_count_bit = VW_1_FRAME_BITS;
        instance->generic.serial = uid;
        instance->generic.btn = btn;
        instance->generic.cnt = state;
        subghz_block_generic_global.current_cnt = state;

        flipper_format_rewind(flipper_format);
        if(!flipper_format_read_uint32(
               flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1)) {
            instance->encoder.repeat = 1;
        }

        subghz_protocol_encoder_vw_1_get_upload(instance);

        uint8_t key_data[sizeof(uint64_t)] = {0};
        for(size_t i = 0; i < sizeof(uint64_t); i++) {
            key_data[sizeof(uint64_t) - i - 1] = (instance->generic.data >> (i * 8)) & 0xFF;
        }
        flipper_format_rewind(flipper_format);
        if(!flipper_format_update_hex(flipper_format, "Key", key_data, sizeof(uint64_t))) {
            FURI_LOG_E(TAG, "Unable to update Key");
            break;
        }
        flipper_format_rewind(flipper_format);
        flipper_format_insert_or_update_uint32(flipper_format, "State", &state, 1);
        {
            uint32_t btn_u32 = btn;
            flipper_format_rewind(flipper_format);
            flipper_format_insert_or_update_uint32(flipper_format, "Btn", &btn_u32, 1);
        }
        flipper_format_rewind(flipper_format);
        flipper_format_insert_or_update_uint32(flipper_format, "Serial", &uid, 1);

        instance->encoder.is_running = true;
        ret = SubGhzProtocolStatusOk;
    } while(false);

    return ret;
}

static const SubGhzProtocolEncoder enc_vw_1_vt = {
    .alloc = subghz_protocol_encoder_vw_1_alloc,
    .free = subghz_protocol_encoder_common_free,
    .deserialize = subghz_protocol_encoder_vw_1_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

const SubGhzProtocol subghz_protocol_vw_1 = {
    .name = SUBGHZ_PROTOCOL_VW_1_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_AM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_vw_1_vt,
};

static const SubGhzEncodePluginEntry enc_vw_1_entry = {
    .name = SUBGHZ_PROTOCOL_VW_1_NAME,
    .encoder = &enc_vw_1_vt};
static const FlipperAppPluginDescriptor enc_vw_1_descriptor = {
    .appid = SUBGHZ_ENCODE_PLUGIN_APP_ID,
    .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION,
    .entry_point = &enc_vw_1_entry};
const FlipperAppPluginDescriptor* enc_vw_1_ep(void) {
    return &enc_vw_1_descriptor;
}
