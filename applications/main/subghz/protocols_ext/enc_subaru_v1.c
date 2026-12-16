
#define subghz_protocol_subaru_v1 enc_subaru_v1__subghz_protocol_subaru_v1
#define subghz_protocol_encoder_subaru_v1_alloc \
    enc_subaru_v1__subghz_protocol_encoder_subaru_v1_alloc
#define subghz_protocol_encoder_subaru_v1_deserialize \
    enc_subaru_v1__subghz_protocol_encoder_subaru_v1_deserialize
#define subghz_protocol_encoder_common_alloc enc_subaru_v1__subghz_protocol_encoder_common_alloc
#define subghz_protocol_encoder_common_free  enc_subaru_v1__subghz_protocol_encoder_common_free
#define subghz_protocol_encoder_common_stop  enc_subaru_v1__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_subaru_v1__subghz_protocol_encoder_common_yield
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/subaru_v1.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/custom_btn_i.h>
#include <lib/subghz/protocols/common.h>

#define TAG "SubaruV1"

#define SUBARU_V1_TE_HALF         122U
#define SUBARU_V1_TE_PREAMBLE     244U
#define SUBARU_V1_GAP_US          1340U
#define SUBARU_V1_FRAME_BITS      57U
#define SUBARU_V1_HALVES          (2U * SUBARU_V1_FRAME_BITS)
#define SUBARU_V1_DATA_BITS       56U
#define SUBARU_V1_COUNTER_MASK    0xFFFFFUL
#define SUBARU_V1_PRE_FIRST       527U
#define SUBARU_V1_PRE_REPEAT      63U
#define SUBARU_V1_COPIES          3U
#define SUBARU_V1_UPLOAD_CAPACITY 1024U

static const SubGhzBlockConst subghz_protocol_subaru_v1_const = {
    .te_short = SUBARU_V1_TE_HALF,
    .te_long = SUBARU_V1_TE_PREAMBLE,
    .te_delta = 60,
    .min_count_bit_for_found = SUBARU_V1_DATA_BITS,
};

struct SubGhzProtocolEncoderSubaruV1 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;

    uint64_t data;
    uint32_t serial;
    uint8_t btn;
    uint32_t cnt;
};

static void subaru_v1_bytes_of(uint64_t data, uint8_t b[7]) {
    for(size_t i = 0; i < 7; i++) {
        b[i] = (uint8_t)((data >> ((6U - i) * 8U)) & 0xFFU);
    }
}

static uint64_t subaru_v1_data_of(const uint8_t b[7]) {
    uint64_t data = 0;
    for(size_t i = 0; i < 7; i++) {
        data = (data << 8U) | b[i];
    }
    return data;
}

static uint8_t subaru_v1_check_byte(const uint8_t b[7]) {
    uint8_t acc = 0;
    for(size_t i = 0; i < 6; i++) {
        acc ^= b[i];
    }
    return (uint8_t)(acc + 1U);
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

static uint64_t subaru_v1_build_data(uint32_t serial, uint8_t btn, uint32_t cnt) {
    uint8_t b[7];
    cnt &= SUBARU_V1_COUNTER_MASK;
    b[0] = (uint8_t)(serial >> 16);
    b[1] = (uint8_t)(serial >> 8);
    b[2] = (uint8_t)(serial);
    b[3] = (uint8_t)(((btn & 0x0F) << 4) | ((cnt >> 16) & 0x0F));
    b[4] = (uint8_t)(cnt >> 8);
    b[5] = (uint8_t)(cnt);
    b[6] = subaru_v1_check_byte(b);
    return subaru_v1_data_of(b);
}

static uint8_t subaru_v1_get_btn_code(void) {
    switch(subghz_custom_btn_get()) {
    case SUBGHZ_CUSTOM_BTN_UP:
        return 0x1;
    case SUBGHZ_CUSTOM_BTN_OK:
        return 0x2;
    case SUBGHZ_CUSTOM_BTN_DOWN:
        return 0xB;
    case SUBGHZ_CUSTOM_BTN_LEFT:
        return 0xA;
    default:
        return subghz_custom_btn_get_original();
    }
}

static inline void subaru_v1_encoder_apply_button(uint8_t* btn) {
    if(subghz_custom_btn_get_original() == 0) {
        subghz_custom_btn_set_original(*btn);
    }
    *btn = subaru_v1_get_btn_code();
    subghz_block_generic_global_button_override_get(btn);
}

static inline void subaru_v1_encoder_apply_counter(uint32_t* cnt) {
    if(!subghz_block_generic_global_counter_override_get(cnt)) {
        *cnt += furi_hal_subghz_get_rolling_counter_mult();
    }
    *cnt &= SUBARU_V1_COUNTER_MASK;
}

static void subaru_v1_frame_halves(uint64_t data, bool halves[SUBARU_V1_HALVES]) {
    halves[0] = false;
    halves[1] = true;
    for(uint32_t i = 0; i < SUBARU_V1_DATA_BITS; i++) {
        bool one = ((data >> (SUBARU_V1_DATA_BITS - 1U - i)) & 1U) != 0;
        halves[2U + 2U * i] = one;
        halves[2U + 2U * i + 1U] = !one;
    }
}

static size_t subaru_v1_emit_copy(
    LevelDuration* up,
    size_t index,
    size_t cap,
    uint16_t preamble_count,
    const bool halves[SUBARU_V1_HALVES]) {
    for(uint16_t p = 0; p < preamble_count; p++) {
        if(index < cap) up[index++] = level_duration_make((p % 2U) == 0U, SUBARU_V1_TE_PREAMBLE);
    }
    uint32_t i = 0;
    while(i < SUBARU_V1_HALVES) {
        uint32_t run = 1;
        while((i + run) < SUBARU_V1_HALVES && halves[i + run] == halves[i]) {
            run++;
        }
        uint32_t d = run * SUBARU_V1_TE_HALF;
        if((i + run) == SUBARU_V1_HALVES && !halves[i]) {
            d += SUBARU_V1_GAP_US;
        }
        if(index < cap) up[index++] = level_duration_make(halves[i], d);
        i += run;
    }
    if(halves[SUBARU_V1_HALVES - 1U]) {
        if(index < cap) up[index++] = level_duration_make(false, SUBARU_V1_GAP_US);
    }
    return index;
}

static void subghz_protocol_encoder_subaru_v1_get_upload(SubGhzProtocolEncoderSubaruV1* instance) {
    furi_check(instance);

    bool halves[SUBARU_V1_HALVES];
    subaru_v1_frame_halves(instance->data, halves);

    LevelDuration* up = instance->encoder.upload;
    size_t index = 0;
    for(uint32_t copy = 0; copy < SUBARU_V1_COPIES; copy++) {
        uint16_t pre = (copy == 0) ? SUBARU_V1_PRE_FIRST : SUBARU_V1_PRE_REPEAT;
        index = subaru_v1_emit_copy(up, index, SUBARU_V1_UPLOAD_CAPACITY, pre, halves);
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

void* subghz_protocol_encoder_subaru_v1_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    return subghz_protocol_encoder_common_alloc(
        sizeof(SubGhzProtocolEncoderSubaruV1),
        &subghz_protocol_subaru_v1,
        1,
        SUBARU_V1_UPLOAD_CAPACITY);
}

SubGhzProtocolStatus
    subghz_protocol_encoder_subaru_v1_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolEncoderSubaruV1* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    instance->encoder.is_running = false;
    instance->encoder.front = 0;

    do {
        ret = subghz_block_generic_deserialize_check_count_bit(
            &instance->generic,
            flipper_format,
            subghz_protocol_subaru_v1_const.min_count_bit_for_found);
        if(ret != SubGhzProtocolStatusOk) {
            break;
        }

        uint32_t serial = 0;
        uint8_t btn = 0;
        uint32_t cnt = 0;
        subaru_v1_decode_fields(instance->generic.data, &serial, &btn, &cnt);

        uint8_t btn_cur = btn;
        subaru_v1_encoder_apply_button(&btn_cur);
        subaru_v1_encoder_apply_counter(&cnt);

        instance->serial = serial & 0xFFFFFFUL;
        instance->btn = (uint8_t)(btn_cur & 0x0F);
        instance->cnt = cnt & SUBARU_V1_COUNTER_MASK;
        instance->data = subaru_v1_build_data(instance->serial, instance->btn, instance->cnt);

        instance->generic.data = instance->data;
        instance->generic.data_count_bit = SUBARU_V1_DATA_BITS;
        instance->generic.serial = instance->serial;
        instance->generic.btn = instance->btn;
        instance->generic.cnt = instance->cnt;
        subghz_block_generic_global.current_cnt = instance->cnt;

        flipper_format_rewind(flipper_format);
        if(!flipper_format_read_uint32(
               flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1)) {
            instance->encoder.repeat = 1;
        }

        subghz_protocol_encoder_subaru_v1_get_upload(instance);
        instance->encoder.is_running = true;
        ret = SubGhzProtocolStatusOk;
    } while(false);

    return ret;
}

static const SubGhzProtocolEncoder enc_subaru_v1_vt = {
    .alloc = subghz_protocol_encoder_subaru_v1_alloc,
    .free = subghz_protocol_encoder_common_free,
    .deserialize = subghz_protocol_encoder_subaru_v1_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

const SubGhzProtocol subghz_protocol_subaru_v1 = {
    .name = SUBGHZ_PROTOCOL_SUBARU_V1_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_subaru_v1_vt,
};

static const SubGhzEncodePluginEntry enc_subaru_v1_entry = {
    .name = SUBGHZ_PROTOCOL_SUBARU_V1_NAME,
    .encoder = &enc_subaru_v1_vt};
static const FlipperAppPluginDescriptor enc_subaru_v1_descriptor = {
    .appid = SUBGHZ_ENCODE_PLUGIN_APP_ID,
    .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION,
    .entry_point = &enc_subaru_v1_entry};
const FlipperAppPluginDescriptor* enc_subaru_v1_ep(void) {
    return &enc_subaru_v1_descriptor;
}
