
#define subghz_protocol_holtek_ht6p20b enc_holtek_ht6p20b__subghz_protocol_holtek_ht6p20b
#define subghz_protocol_encoder_holtek_ht6p20b_alloc \
    enc_holtek_ht6p20b__subghz_protocol_encoder_holtek_ht6p20b_alloc
#define subghz_protocol_encoder_holtek_ht6p20b_deserialize \
    enc_holtek_ht6p20b__subghz_protocol_encoder_holtek_ht6p20b_deserialize
#define subghz_protocol_encoder_common_alloc enc_holtek_ht6p20b__subghz_protocol_encoder_common_alloc
#define subghz_protocol_encoder_common_free enc_holtek_ht6p20b__subghz_protocol_encoder_common_free
#define subghz_protocol_encoder_common_stop enc_holtek_ht6p20b__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_holtek_ht6p20b__subghz_protocol_encoder_common_yield
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/holtek_ht6p20b.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/blocks/custom_btn_i.h>
#include <lib/subghz/protocols/common.h>

#define TAG "Holtek_HT6P20B"

#define HT6P20B_BITS        28U
#define HT6P20B_ANTI_CODE   0x5U
#define HT6P20B_BTN_MASK    0x3U
#define HT6P20B_WORD_MASK   0xFFFFFFFUL
#define HT6P20B_PILOT_TE    23U
#define HT6P20B_TE_DEFAULT  500U
#define HT6P20B_TE_MIN      270U
#define HT6P20B_TE_MAX      700U
#define HT6P20B_TX_REPEATS  8U
#define HT6P20B_UPLOAD_SIZE (2U + HT6P20B_BITS * 2U)

struct SubGhzProtocolEncoderHoltek_HT6P20B {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
    uint32_t te;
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

static uint8_t subghz_protocol_holtek_ht6p20b_get_btn_code(uint8_t fallback_btn) {
    const uint8_t saved = subghz_custom_btn_get_original();
    const uint8_t orig = (saved != 0) ? (uint8_t)((saved - 1U) & HT6P20B_BTN_MASK) :
                                        (uint8_t)(fallback_btn & HT6P20B_BTN_MASK);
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

static bool subghz_protocol_encoder_holtek_ht6p20b_get_upload(
    SubGhzProtocolEncoderHoltek_HT6P20B* instance) {
    furi_assert(instance);

    subghz_protocol_holtek_ht6p20b_check_remote_controller(&instance->generic);

    uint8_t btn = subghz_protocol_holtek_ht6p20b_get_btn_code(instance->generic.btn);
    if(subghz_block_generic_global_button_override_get(&btn)) {
        btn &= HT6P20B_BTN_MASK;
        FURI_LOG_D(TAG, "Button changed to 0x%X", btn);
    }

    instance->generic.btn = btn;
    instance->generic.data =
        ((uint64_t)(instance->generic.serial & SUBGHZ_PROTOCOL_HOLTEK_HT6P20B_SERIAL_MASK) << 6) |
        ((uint64_t)btn << 4) | HT6P20B_ANTI_CODE;

    size_t index = 0;
    const uint32_t te = instance->te;

    instance->encoder.upload[index++] = level_duration_make(false, te * HT6P20B_PILOT_TE);
    instance->encoder.upload[index++] = level_duration_make(true, te);

    for(uint8_t i = HT6P20B_BITS; i > 0; i--) {
        if(bit_read(instance->generic.data, i - 1U)) {
            instance->encoder.upload[index++] = level_duration_make(false, te * 2U);
            instance->encoder.upload[index++] = level_duration_make(true, te);
        } else {
            instance->encoder.upload[index++] = level_duration_make(false, te);
            instance->encoder.upload[index++] = level_duration_make(true, te * 2U);
        }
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

void* subghz_protocol_encoder_holtek_ht6p20b_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    return subghz_protocol_encoder_common_alloc(
        sizeof(SubGhzProtocolEncoderHoltek_HT6P20B),
        &subghz_protocol_holtek_ht6p20b,
        HT6P20B_TX_REPEATS,
        HT6P20B_UPLOAD_SIZE);
}

SubGhzProtocolStatus subghz_protocol_encoder_holtek_ht6p20b_deserialize(
    void* context,
    FlipperFormat* flipper_format) {
    furi_assert(context);
    SubGhzProtocolEncoderHoltek_HT6P20B* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;
    do {
        instance->encoder.repeat = HT6P20B_TX_REPEATS;
        instance->encoder.front = 0;

        ret = subghz_block_generic_deserialize_check_count_bit(
            &instance->generic, flipper_format, HT6P20B_BITS);
        if(ret != SubGhzProtocolStatusOk) {
            break;
        }

        uint32_t te = 0;
        instance->te = HT6P20B_TE_DEFAULT;
        if(flipper_format_rewind(flipper_format) &&
           flipper_format_read_uint32(flipper_format, "TE", &te, 1) && (te >= HT6P20B_TE_MIN) &&
           (te <= HT6P20B_TE_MAX)) {
            instance->te = te;
        }

        flipper_format_read_uint32(
            flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1);

        if(!subghz_protocol_encoder_holtek_ht6p20b_get_upload(instance)) {
            ret = SubGhzProtocolStatusErrorEncoderGetUpload;
            break;
        }

        if(!flipper_format_rewind(flipper_format)) {
            FURI_LOG_E(TAG, "Rewind error");
            ret = SubGhzProtocolStatusErrorParserOthers;
            break;
        }

        uint8_t key_data[sizeof(uint64_t)] = {0};
        for(size_t i = 0; i < sizeof(uint64_t); i++) {
            key_data[sizeof(uint64_t) - i - 1] = (instance->generic.data >> (i * 8)) & 0xFFU;
        }
        if(!flipper_format_update_hex(flipper_format, "Key", key_data, sizeof(uint64_t))) {
            FURI_LOG_E(TAG, "Unable to update Key");
            ret = SubGhzProtocolStatusErrorParserKey;
            break;
        }

        instance->encoder.is_running = true;
    } while(false);

    return ret;
}

static const SubGhzProtocolEncoder enc_holtek_ht6p20b_vt = {
    .alloc = subghz_protocol_encoder_holtek_ht6p20b_alloc,
    .free = subghz_protocol_encoder_common_free,
    .deserialize = subghz_protocol_encoder_holtek_ht6p20b_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

const SubGhzProtocol subghz_protocol_holtek_ht6p20b = {
    .name = SUBGHZ_PROTOCOL_HOLTEK_HT6P20B_NAME,
    .type = SubGhzProtocolTypeStatic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_holtek_ht6p20b_vt,
};

static const SubGhzEncodePluginEntry enc_holtek_ht6p20b_entry = {
    .name = SUBGHZ_PROTOCOL_HOLTEK_HT6P20B_NAME,
    .encoder = &enc_holtek_ht6p20b_vt};
static const FlipperAppPluginDescriptor enc_holtek_ht6p20b_descriptor = {
    .appid = SUBGHZ_ENCODE_PLUGIN_APP_ID,
    .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION,
    .entry_point = &enc_holtek_ht6p20b_entry};
const FlipperAppPluginDescriptor* enc_holtek_ht6p20b_ep(void) {
    return &enc_holtek_ht6p20b_descriptor;
}
