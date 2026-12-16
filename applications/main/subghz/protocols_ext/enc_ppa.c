
#define subghz_protocol_ppa                   enc_ppa__subghz_protocol_ppa
#define subghz_protocol_encoder_ppa_alloc     enc_ppa__subghz_protocol_encoder_ppa_alloc
#define subghz_protocol_encoder_ppa_deserialize enc_ppa__subghz_protocol_encoder_ppa_deserialize
#define subghz_protocol_encoder_common_alloc  enc_ppa__subghz_protocol_encoder_common_alloc
#define subghz_protocol_encoder_common_free   enc_ppa__subghz_protocol_encoder_common_free
#define subghz_protocol_encoder_common_stop   enc_ppa__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield  enc_ppa__subghz_protocol_encoder_common_yield
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/ppa.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/blocks/custom_btn_i.h>
#include <lib/subghz/protocols/common.h>

#define TAG "PPA"

#define PPA_FRAME_BITS   28U
#define PPA_ROLLING_BITS 56U
#define PPA_TE_SLOW      500U
#define PPA_TE_FAST      250U
#define PPA_GAP_SLOW     12260U
#define PPA_GAP_FAST     6280U
#define PPA_SLOW_REPEATS 4U
#define PPA_FAST_REPEATS 3U
#define PPA_FRAME_LEVELS (2U + PPA_FRAME_BITS * 2U)
#define PPA_UPLOAD_SIZE  ((PPA_SLOW_REPEATS + PPA_FAST_REPEATS) * PPA_FRAME_LEVELS)
#define PPA_ANTI_SLOW      0x5U
#define PPA_ANTI_FAST      0x8U
#define PPA_BTN_MASK       0x3U
#define PPA_BASIS_BITS     12U
#define PPA_CNT_MASK       0xFFFU
#define PPA_PAYLOAD_MASK   0xFFFFFFUL
#define PPA_WORD_MASK      0xFFFFFFFUL
#define PPA_FACTORY_ORIGIN 0x173279UL

static const uint32_t ppa_v_basis[PPA_BASIS_BITS] = {
    0xCCA3E6UL, 0xA7E18CUL, 0x8258B9UL, 0xC1ACDCUL, 0xB17E11UL, 0x0997F7UL,
    0x4D6305UL, 0x7F81FCUL, 0xFE7001UL, 0x2E10FFUL, 0x9788FFUL, 0x1A6C00UL,
};

struct SubGhzProtocolEncoderPPA {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
};

static uint32_t ppa_linear_mask(uint16_t cnt) {
    uint32_t mask = 0;
    for(uint8_t i = 0; i < PPA_BASIS_BITS; i++) {
        if((cnt >> i) & 1U) {
            mask ^= ppa_v_basis[i];
        }
    }
    return mask;
}

static uint16_t ppa_solve_counter(uint32_t diff) {
    static const uint16_t ppa_v_inv[PPA_BASIS_BITS] = {
        0x025CU, 0x012EU, 0x01EEU, 0x018EU, 0x03E2U, 0x02D4U,
        0x016AU, 0x01CCU, 0x0139U, 0x0FB0U, 0x0F3AU, 0x04B8U,
    };
    uint16_t cnt = 0;
    const uint16_t low16 = (uint16_t)(diff & 0xFFFFU);
    for(uint8_t i = 0; i < PPA_BASIS_BITS; i++) {
        if(__builtin_parity((unsigned)(low16 & ppa_v_inv[i]))) {
            cnt |= (uint16_t)(1U << i);
        }
    }
    return cnt;
}

static uint32_t ppa_pack_slow(uint32_t serial, uint8_t btn) {
    return ((serial & SUBGHZ_PROTOCOL_PPA_SERIAL_MASK) << 6) |
           ((uint32_t)(btn & PPA_BTN_MASK) << 4) | PPA_ANTI_SLOW;
}

static uint64_t ppa_pack_rolling(uint32_t serial, uint8_t btn, uint32_t payload) {
    const uint32_t slow = ppa_pack_slow(serial, btn);
    const uint32_t fast = ((payload & PPA_PAYLOAD_MASK) << 4) | PPA_ANTI_FAST;
    return ((uint64_t)slow << PPA_FRAME_BITS) | (uint64_t)fast;
}

static void subghz_protocol_ppa_check_remote_controller(
    SubGhzBlockGeneric* instance,
    uint32_t* origin_out) {
    const uint32_t slow = (uint32_t)((instance->data >> PPA_FRAME_BITS) & PPA_WORD_MASK);
    const uint32_t fast = (uint32_t)(instance->data & PPA_WORD_MASK);
    const uint32_t payload = (fast >> 4) & PPA_PAYLOAD_MASK;

    instance->serial = (slow >> 6) & SUBGHZ_PROTOCOL_PPA_SERIAL_MASK;
    instance->btn = (uint8_t)((slow >> 4) & PPA_BTN_MASK);
    instance->cnt &= PPA_CNT_MASK;

    if(origin_out) {
        *origin_out = (payload ^ ppa_linear_mask((uint16_t)instance->cnt)) & PPA_PAYLOAD_MASK;
    }

    if(subghz_custom_btn_get_original() == 0) {
        subghz_custom_btn_set_original((uint8_t)(instance->btn + 1U));
    }
    subghz_custom_btn_set_max(3);
}

static uint8_t subghz_protocol_ppa_get_btn_code(void) {
    const uint8_t saved = subghz_custom_btn_get_original();
    const uint8_t orig = (saved != 0) ? (uint8_t)((saved - 1U) & PPA_BTN_MASK) : 0x1U;
    const uint8_t custom_btn_id = subghz_custom_btn_get();

    if(custom_btn_id == SUBGHZ_CUSTOM_BTN_OK) {
        return orig;
    }

    static const uint8_t btn_map[4][3] = {
        {0x1U, 0x2U, 0x3U},
        {0x2U, 0x3U, 0x0U},
        {0x1U, 0x3U, 0x0U},
        {0x1U, 0x2U, 0x0U},
    };
    if(custom_btn_id <= SUBGHZ_CUSTOM_BTN_LEFT) {
        return btn_map[orig][custom_btn_id - 1U];
    }
    return orig;
}

static SubGhzProtocolStatus subghz_protocol_ppa_deserialize_key(
    SubGhzBlockGeneric* generic,
    FlipperFormat* flipper_format) {
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize_check_count_bit(
        generic, flipper_format, PPA_ROLLING_BITS);
    if(ret != SubGhzProtocolStatusOk) {
        return ret;
    }

    const uint32_t slow = (uint32_t)((generic->data >> PPA_FRAME_BITS) & PPA_WORD_MASK);
    const uint32_t fast = (uint32_t)(generic->data & PPA_WORD_MASK);
    const uint32_t payload = (fast >> 4) & PPA_PAYLOAD_MASK;

    generic->serial = (slow >> 6) & SUBGHZ_PROTOCOL_PPA_SERIAL_MASK;
    generic->btn = (uint8_t)((slow >> 4) & PPA_BTN_MASK);

    uint32_t file_cnt = 0;
    if(flipper_format_rewind(flipper_format) &&
       flipper_format_read_uint32(flipper_format, "Cnt", &file_cnt, 1)) {
        generic->cnt = file_cnt & PPA_CNT_MASK;
    } else {
        generic->cnt = ppa_solve_counter(payload ^ PPA_FACTORY_ORIGIN);
    }
    return SubGhzProtocolStatusOk;
}

static SubGhzProtocolStatus
    subghz_protocol_ppa_append_cnt(SubGhzBlockGeneric* generic, FlipperFormat* flipper_format) {
    if(!flipper_format_rewind(flipper_format)) {
        return SubGhzProtocolStatusErrorParserOthers;
    }
    const uint32_t cnt = generic->cnt & PPA_CNT_MASK;
    if(!flipper_format_insert_or_update_uint32(flipper_format, "Cnt", &cnt, 1)) {
        return SubGhzProtocolStatusErrorParserOthers;
    }
    return SubGhzProtocolStatusOk;
}

static void subghz_protocol_ppa_append_frame(
    LevelDuration* upload,
    size_t* index,
    uint32_t word,
    uint32_t te,
    uint32_t gap) {
    size_t idx = *index;
    upload[idx++] = level_duration_make(false, gap);
    upload[idx++] = level_duration_make(true, te);

    for(uint8_t bit = PPA_FRAME_BITS; bit > 0; bit--) {
        if(bit_read(word, bit - 1U)) {
            upload[idx++] = level_duration_make(false, te * 2U);
            upload[idx++] = level_duration_make(true, te);
        } else {
            upload[idx++] = level_duration_make(false, te);
            upload[idx++] = level_duration_make(true, te * 2U);
        }
    }
    *index = idx;
}

static bool subghz_protocol_encoder_ppa_get_upload(SubGhzProtocolEncoderPPA* instance) {
    furi_assert(instance);

    uint32_t origin = 0;
    subghz_protocol_ppa_check_remote_controller(&instance->generic, &origin);

    instance->generic.btn = subghz_protocol_ppa_get_btn_code();
    if(subghz_block_generic_global_button_override_get(&instance->generic.btn)) {
        instance->generic.btn &= PPA_BTN_MASK;
        FURI_LOG_D(TAG, "Button changed to 0x%X", instance->generic.btn);
    }

    size_t index = 0;

    if(furi_hal_subghz_get_rolling_counter_mult() != -0x7FFFFFFF) {
        if(!subghz_block_generic_global_counter_override_get(&instance->generic.cnt)) {
            instance->generic.cnt += furi_hal_subghz_get_rolling_counter_mult();
        }
    } else {
        instance->generic.cnt += 1U;
    }
    instance->generic.cnt &= PPA_CNT_MASK;

    const uint32_t payload =
        (origin ^ ppa_linear_mask((uint16_t)instance->generic.cnt)) & PPA_PAYLOAD_MASK;
    instance->generic.data =
        ppa_pack_rolling(instance->generic.serial, instance->generic.btn, payload);

    const uint32_t slow = (uint32_t)((instance->generic.data >> PPA_FRAME_BITS) & PPA_WORD_MASK);
    const uint32_t fast = (uint32_t)(instance->generic.data & PPA_WORD_MASK);

    for(uint8_t i = 0; i < PPA_SLOW_REPEATS; i++) {
        subghz_protocol_ppa_append_frame(
            instance->encoder.upload, &index, slow, PPA_TE_SLOW, PPA_GAP_SLOW);
    }
    for(uint8_t i = 0; i < PPA_FAST_REPEATS; i++) {
        subghz_protocol_ppa_append_frame(
            instance->encoder.upload, &index, fast, PPA_TE_FAST, PPA_GAP_FAST);
    }

    instance->encoder.size_upload = index;
    return true;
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

void* subghz_protocol_encoder_ppa_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    return subghz_protocol_encoder_common_alloc(
        sizeof(SubGhzProtocolEncoderPPA), &subghz_protocol_ppa, 1, PPA_UPLOAD_SIZE);
}

SubGhzProtocolStatus
    subghz_protocol_encoder_ppa_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_assert(context);
    SubGhzProtocolEncoderPPA* instance = context;
    SubGhzProtocolStatus res = SubGhzProtocolStatusError;
    do {
        instance->encoder.repeat = 1;
        instance->encoder.front = 0;

        res = subghz_protocol_ppa_deserialize_key(&instance->generic, flipper_format);
        if(res != SubGhzProtocolStatusOk) {
            break;
        }

        flipper_format_rewind(flipper_format);
        flipper_format_read_uint32(
            flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1);

        if(!subghz_protocol_encoder_ppa_get_upload(instance)) {
            res = SubGhzProtocolStatusErrorEncoderGetUpload;
            break;
        }

        if(!flipper_format_rewind(flipper_format)) {
            FURI_LOG_E(TAG, "Rewind error");
            res = SubGhzProtocolStatusErrorParserOthers;
            break;
        }

        uint8_t key_data[sizeof(uint64_t)] = {0};
        for(size_t i = 0; i < sizeof(uint64_t); i++) {
            key_data[sizeof(uint64_t) - i - 1] = (instance->generic.data >> (i * 8)) & 0xFFU;
        }
        if(!flipper_format_update_hex(flipper_format, "Key", key_data, sizeof(uint64_t))) {
            FURI_LOG_E(TAG, "Unable to update Key");
            res = SubGhzProtocolStatusErrorParserKey;
            break;
        }
        res = subghz_protocol_ppa_append_cnt(&instance->generic, flipper_format);
        if(res != SubGhzProtocolStatusOk) {
            break;
        }

        instance->encoder.is_running = true;
    } while(false);

    return res;
}

static const SubGhzProtocolEncoder enc_ppa_vt = {
    .alloc = subghz_protocol_encoder_ppa_alloc,
    .free = subghz_protocol_encoder_common_free,
    .deserialize = subghz_protocol_encoder_ppa_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

const SubGhzProtocol subghz_protocol_ppa = {
    .name = SUBGHZ_PROTOCOL_PPA_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_AM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_ppa_vt,
};

static const SubGhzEncodePluginEntry enc_ppa_entry = {
    .name = SUBGHZ_PROTOCOL_PPA_NAME,
    .encoder = &enc_ppa_vt};
static const FlipperAppPluginDescriptor enc_ppa_descriptor = {
    .appid = SUBGHZ_ENCODE_PLUGIN_APP_ID,
    .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION,
    .entry_point = &enc_ppa_entry};
const FlipperAppPluginDescriptor* enc_ppa_ep(void) {
    return &enc_ppa_descriptor;
}
