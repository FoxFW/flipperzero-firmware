
#define subghz_protocol_psa_2button enc_psa_2button__subghz_protocol_psa_2button
#define subghz_protocol_encoder_psa_2button_alloc \
    enc_psa_2button__subghz_protocol_encoder_psa_2button_alloc
#define subghz_protocol_encoder_psa_2button_deserialize \
    enc_psa_2button__subghz_protocol_encoder_psa_2button_deserialize
#define subghz_protocol_encoder_common_alloc enc_psa_2button__subghz_protocol_encoder_common_alloc
#define subghz_protocol_encoder_common_free  enc_psa_2button__subghz_protocol_encoder_common_free
#define subghz_protocol_encoder_common_stop  enc_psa_2button__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_psa_2button__subghz_protocol_encoder_common_yield
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/psa_2button.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/custom_btn_i.h>
#include <lib/subghz/protocols/common.h>

#define TAG "PSA2Button"

#define PSA_2BTN_TE              207U
#define PSA_2BTN_FRAME_BITS      76U
#define PSA_2BTN_PAUSE_US        6900U
#define PSA_2BTN_END_US          2500U
#define PSA_2BTN_LEADIN_US       78000U
#define PSA_2BTN_TX_COPIES       3U
#define PSA_2BTN_UPLOAD_CAPACITY 512U

static const SubGhzBlockConst subghz_protocol_psa_2button_const = {
    .te_short = PSA_2BTN_TE,
    .te_long = 2U * PSA_2BTN_TE,
    .te_delta = PSA_2BTN_TE / 2U,
    .min_count_bit_for_found = PSA_2BTN_FRAME_BITS,
};

struct SubGhzProtocolEncoderPsa2Btn {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;

    uint64_t code;
    uint8_t serial;
    uint8_t btn;
    uint16_t cnt;
    bool crc_valid;
};

static const uint8_t psa_2btn_table[16] = {
    0x00,
    0x00,
    0x00,
    0x00,
    0x2D,
    0x55,
    0x3A,
    0xCB,
    0x67,
    0x84,
    0xDC,
    0x09,
    0x81,
    0x6B,
    0x4B,
    0xBB,
};

static void psa_2btn_u64_to_be(uint64_t v, uint8_t out[8]) {
    for(size_t i = 0; i < 8; i++) {
        out[i] = (uint8_t)((v >> ((7U - i) * 8U)) & 0xFFU);
    }
}

static uint64_t psa_2btn_be_to_u64(const uint8_t in[8]) {
    uint64_t v = 0;
    for(size_t i = 0; i < 8; i++) {
        v = (v << 8U) | in[i];
    }
    return v;
}

static uint32_t psa_2btn_rotation(const uint8_t t[8]) {
    uint32_t bits = 0;
    for(size_t i = 0; i < 8; i++) {
        bits += (uint32_t)__builtin_popcount((unsigned int)t[i]);
    }
    uint8_t b = (uint8_t)bits;
    return (b & 7U) == 0U ? 1U : (uint32_t)b;
}

static void psa_2btn_mix(const uint8_t b[8], const size_t ki[4], uint8_t out[8]) {
    out[0] = (uint8_t)(b[0] ^ b[2] ^ psa_2btn_table[ki[0]]);
    out[1] = (uint8_t)(b[1] ^ b[3] ^ psa_2btn_table[ki[1]]);
    out[2] = b[0];
    out[3] = b[1];
    out[4] = (uint8_t)(b[4] ^ b[6] ^ psa_2btn_table[ki[2]]);
    out[5] = (uint8_t)(b[5] ^ b[7] ^ psa_2btn_table[ki[3]]);
    out[6] = b[4];
    out[7] = b[5];
}

static void psa_2btn_key_indices(size_t r, size_t ki[4]) {
    size_t base = 12U - 4U * r;
    ki[0] = base;
    ki[1] = base + 1U;
    ki[2] = base + 2U;
    ki[3] = base + 3U;
}

static void psa_2btn_decrypt(const uint8_t block[8], uint8_t out[8]) {
    uint8_t b[8];
    memcpy(b, block, 8);
    for(size_t r = 0; r < 4; r++) {
        size_t ki[4];
        psa_2btn_key_indices(r, ki);
        uint8_t t[8];
        psa_2btn_mix(b, ki, t);
        if(r < 3) {
            uint32_t rot = psa_2btn_rotation(t);
            for(size_t i = 0; i < 8; i++) {
                b[i] = t[(i + rot) % 8U];
            }
        } else {
            memcpy(b, t, 8);
        }
    }
    memcpy(out, b, 8);
}

static void psa_2btn_encrypt(const uint8_t pt[8], uint8_t out[8]) {
    uint8_t b[8];
    memcpy(b, pt, 8);
    for(int rr = 3; rr >= 0; rr--) {
        size_t r = (size_t)rr;
        uint8_t t[8];
        if(r < 3) {
            uint32_t rot = psa_2btn_rotation(b);
            for(size_t i = 0; i < 8; i++) {
                t[(i + rot) % 8U] = b[i];
            }
        } else {
            memcpy(t, b, 8);
        }
        size_t ki[4];
        psa_2btn_key_indices(r, ki);
        b[0] = t[2];
        b[1] = t[3];
        b[2] = (uint8_t)(t[0] ^ t[2] ^ psa_2btn_table[ki[0]]);
        b[3] = (uint8_t)(t[1] ^ t[3] ^ psa_2btn_table[ki[1]]);
        b[4] = t[6];
        b[5] = t[7];
        b[6] = (uint8_t)(t[4] ^ t[6] ^ psa_2btn_table[ki[2]]);
        b[7] = (uint8_t)(t[5] ^ t[7] ^ psa_2btn_table[ki[3]]);
    }
    memcpy(out, b, 8);
}

static uint8_t psa_2btn_check_byte(const uint8_t pt[8]) {
    uint8_t sum = 0;
    for(size_t i = 0; i < 6; i++) {
        sum = (uint8_t)(sum + pt[i]);
    }
    uint8_t h =
        (uint8_t)(((uint8_t)(pt[3] << 3)) ^ (uint8_t)(((uint8_t)(0U - (sum >> 2))) & 0x3FU));
    return h == 0U ? 0xFFU : h;
}

static bool psa_2btn_cipher_decode(uint64_t code, uint16_t* counter_out) {
    uint8_t block[8];
    psa_2btn_u64_to_be(code, block);
    uint8_t pt[8];
    psa_2btn_decrypt(block, pt);
    uint16_t counter = (uint16_t)(((uint16_t)pt[2] << 8U) | pt[3]);
    if(pt[6] == pt[7] && pt[6] == psa_2btn_check_byte(pt)) {
        if(counter_out) *counter_out = counter;
        return true;
    }
    return false;
}

static bool psa_2btn_cipher_next_code(uint64_t code, uint64_t* next_out) {
    uint8_t block[8];
    psa_2btn_u64_to_be(code, block);
    uint8_t pt[8];
    psa_2btn_decrypt(block, pt);
    if(!(pt[6] == pt[7] && pt[6] == psa_2btn_check_byte(pt))) {
        return false;
    }
    uint16_t next = (uint16_t)((((uint16_t)pt[2] << 8U) | pt[3]) + 1U);
    pt[2] = (uint8_t)(next >> 8U);
    pt[3] = (uint8_t)(next & 0xFFU);
    pt[6] = psa_2btn_check_byte(pt);
    pt[7] = pt[6];
    uint8_t ct[8];
    psa_2btn_encrypt(pt, ct);
    if(next_out) *next_out = psa_2btn_be_to_u64(ct);
    return true;
}

static size_t psa_2btn_emit(LevelDuration* up, size_t i, size_t cap, bool level, uint32_t us) {
    if(i > 0 && level_duration_get_level(up[i - 1]) == level) {
        uint32_t prev = level_duration_get_duration(up[i - 1]);
        up[i - 1] = level_duration_make(level, prev + us);
        return i;
    }
    if(i < cap) up[i++] = level_duration_make(level, us);
    return i;
}

static size_t
    psa_2btn_emit_frame(LevelDuration* up, size_t index, size_t cap, uint16_t extra, uint64_t code) {
    index = psa_2btn_emit(up, index, cap, false, PSA_2BTN_PAUSE_US);
    index = psa_2btn_emit(up, index, cap, true, PSA_2BTN_TE);
    for(int i = 11; i >= 0; i--) {
        bool bit = ((extra >> i) & 1U) != 0U;
        index = psa_2btn_emit(up, index, cap, bit, PSA_2BTN_TE);
        index = psa_2btn_emit(up, index, cap, !bit, PSA_2BTN_TE);
    }
    for(int i = 63; i >= 0; i--) {
        bool bit = ((code >> i) & 1U) != 0U;
        index = psa_2btn_emit(up, index, cap, bit, PSA_2BTN_TE);
        index = psa_2btn_emit(up, index, cap, !bit, PSA_2BTN_TE);
    }
    index = psa_2btn_emit(up, index, cap, true, PSA_2BTN_END_US);
    return index;
}

static void
    subghz_protocol_encoder_psa_2button_get_upload(SubGhzProtocolEncoderPsa2Btn* instance) {
    furi_check(instance);
    LevelDuration* up = instance->encoder.upload;
    uint16_t extra = (uint16_t)(((uint16_t)instance->serial << 4U) | (instance->btn & 0x0FU));

    size_t index = 0;
    index = psa_2btn_emit(up, index, PSA_2BTN_UPLOAD_CAPACITY, true, PSA_2BTN_LEADIN_US);
    for(uint32_t copy = 0; copy < PSA_2BTN_TX_COPIES; copy++) {
        index = psa_2btn_emit_frame(up, index, PSA_2BTN_UPLOAD_CAPACITY, extra, instance->code);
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

void* subghz_protocol_encoder_psa_2button_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    return subghz_protocol_encoder_common_alloc(
        sizeof(SubGhzProtocolEncoderPsa2Btn),
        &subghz_protocol_psa_2button,
        1,
        PSA_2BTN_UPLOAD_CAPACITY);
}

SubGhzProtocolStatus
    subghz_protocol_encoder_psa_2button_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolEncoderPsa2Btn* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    instance->encoder.is_running = false;
    instance->encoder.front = 0;

    do {
        ret = subghz_block_generic_deserialize_check_count_bit(
            &instance->generic,
            flipper_format,
            subghz_protocol_psa_2button_const.min_count_bit_for_found);
        if(ret != SubGhzProtocolStatusOk) {
            break;
        }

        uint32_t serial_u32 = 0;
        uint32_t btn_u32 = 0;
        uint8_t serial = 0;
        uint8_t btn = 0;
        flipper_format_rewind(flipper_format);
        if(flipper_format_read_uint32(flipper_format, "Serial", &serial_u32, 1)) {
            serial = (uint8_t)(serial_u32 & 0xFFU);
        }
        flipper_format_rewind(flipper_format);
        if(flipper_format_read_uint32(flipper_format, "Btn", &btn_u32, 1)) {
            btn = (uint8_t)(btn_u32 & 0x0FU);
        }

        uint64_t code = instance->generic.data;
        uint16_t counter = 0;
        uint64_t next = 0;
        bool deciphered = psa_2btn_cipher_decode(code, &counter);
        if(deciphered && psa_2btn_cipher_next_code(code, &next)) {
            code = next;
            counter = (uint16_t)(counter + 1U);
            instance->crc_valid = true;
        } else {
            instance->crc_valid = false;
        }

        instance->code = code;
        instance->serial = serial;
        instance->btn = btn;
        instance->cnt = counter;

        instance->generic.data = code;
        instance->generic.data_count_bit = PSA_2BTN_FRAME_BITS;
        instance->generic.serial = serial;
        instance->generic.btn = btn;
        instance->generic.cnt = counter;

        if(instance->crc_valid) {
            uint8_t key_bytes[8];
            psa_2btn_u64_to_be(code, key_bytes);
            flipper_format_rewind(flipper_format);
            flipper_format_insert_or_update_hex(flipper_format, "Key", key_bytes, 8);
            uint32_t cnt_u32 = counter;
            flipper_format_rewind(flipper_format);
            flipper_format_insert_or_update_uint32(flipper_format, "Cnt", &cnt_u32, 1);
        }

        flipper_format_rewind(flipper_format);
        if(!flipper_format_read_uint32(
               flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1)) {
            instance->encoder.repeat = 1;
        }

        subghz_protocol_encoder_psa_2button_get_upload(instance);
        instance->encoder.is_running = true;
        ret = SubGhzProtocolStatusOk;
    } while(false);

    return ret;
}

static const SubGhzProtocolEncoder enc_psa_2button_vt = {
    .alloc = subghz_protocol_encoder_psa_2button_alloc,
    .free = subghz_protocol_encoder_common_free,
    .deserialize = subghz_protocol_encoder_psa_2button_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

const SubGhzProtocol subghz_protocol_psa_2button = {
    .name = SUBGHZ_PROTOCOL_PSA_2BUTTON_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_psa_2button_vt,
};

static const SubGhzEncodePluginEntry enc_psa_2button_entry = {
    .name = SUBGHZ_PROTOCOL_PSA_2BUTTON_NAME,
    .encoder = &enc_psa_2button_vt};
static const FlipperAppPluginDescriptor enc_psa_2button_descriptor = {
    .appid = SUBGHZ_ENCODE_PLUGIN_APP_ID,
    .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION,
    .entry_point = &enc_psa_2button_entry};
const FlipperAppPluginDescriptor* enc_psa_2button_ep(void) {
    return &enc_psa_2button_descriptor;
}
