#include "psa_2button.h"
#include "common.h"
#include "decode_plugin.h"
#include "../encode_plugin.h"

#include "../blocks/const.h"
#include "../blocks/custom_btn_i.h"
#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"

#include <string.h>

#define TAG "PSA2Button"

#define PSA_2BTN_TE           207U
#define PSA_2BTN_FRAME_BITS   76U
#define PSA_2BTN_WHOLE_HALVES (2U + 2U * PSA_2BTN_FRAME_BITS)
#define PSA_2BTN_END_MIN      2000U
#define PSA_2BTN_END_MAX      3300U
#define PSA_2BTN_MAX_PULSES   220U
#define PSA_2BTN_MAX_HALVES   176U

static const SubGhzBlockConst subghz_protocol_psa_2button_const = {
    .te_short = PSA_2BTN_TE,
    .te_long = 2U * PSA_2BTN_TE,
    .te_delta = PSA_2BTN_TE / 2U,
    .min_count_bit_for_found = PSA_2BTN_FRAME_BITS,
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

static const char* psa_2btn_get_button_name(uint8_t code) {
    switch(code & 0x0FU) {
    case 0xC:
        return "Unlock";
    case 0x3:
        return "Lock";
    default:
        return "Unknown";
    }
}

struct SubGhzProtocolDecoderPsa2Btn {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    uint16_t pulse_dur[PSA_2BTN_MAX_PULSES];
    uint8_t pulse_lvl[PSA_2BTN_MAX_PULSES];
    uint16_t pulse_count;
    int8_t lead;
    int8_t before;

    uint8_t serial;
    uint8_t btn;
    uint16_t cnt;
    bool crc_valid;
};
SUBGHZ_ASSERT_DECODER_COMMON_LAYOUT(SubGhzProtocolDecoderPsa2Btn);

static uint8_t subghz_protocol_decoder_psa_2button_get_hash_data(void* context);

const SubGhzProtocolDecoder subghz_protocol_psa_2button_decoder = {
    .alloc = subghz_protocol_decoder_psa_2button_alloc,
    .free = subghz_protocol_decoder_common_free,
    .feed = subghz_protocol_decoder_psa_2button_feed,
    .reset = subghz_protocol_decoder_psa_2button_reset,
    .get_hash_data = subghz_protocol_decoder_psa_2button_get_hash_data,
    .serialize = subghz_protocol_decoder_psa_2button_serialize,
    .deserialize = subghz_protocol_decoder_psa_2button_deserialize,
    .get_string = subghz_protocol_decoder_psa_2button_get_string,
};

static const SubGhzEncoderExternal subghz_protocol_psa_2button_encoder_ext =
    SUBGHZ_ENCODER_EXTERNAL("enc_psa_2button");

const SubGhzProtocol subghz_protocol_psa_2button = {
    .name = SUBGHZ_PROTOCOL_PSA_2BUTTON_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = &subghz_protocol_psa_2button_decoder,
    .encoder = &subghz_protocol_psa_2button_encoder_ext.vtable,
};

void* subghz_protocol_decoder_psa_2button_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderPsa2Btn* instance = subghz_protocol_decoder_common_alloc(
        sizeof(SubGhzProtocolDecoderPsa2Btn), &subghz_protocol_psa_2button);
    subghz_protocol_decoder_psa_2button_reset(instance);
    instance->serial = 0;
    instance->btn = 0;
    instance->cnt = 0;
    instance->crc_valid = false;
    return instance;
}

void subghz_protocol_decoder_psa_2button_reset(void* context) {
    furi_check(context);
    SubGhzProtocolDecoderPsa2Btn* instance = context;
    instance->pulse_count = 0;
    instance->lead = -1;
    instance->before = -1;
}

static size_t psa_2btn_count_halves(
    SubGhzProtocolDecoderPsa2Btn* instance,
    bool closing,
    bool halves[PSA_2BTN_MAX_HALVES]) {
    if(instance->pulse_count == 0) return 0;

    int64_t sum_high = 0, sum_low = 0;
    for(uint16_t i = 0; i < instance->pulse_count; i++) {
        if(instance->pulse_lvl[i]) {
            sum_high += instance->pulse_dur[i];
        } else {
            sum_low += instance->pulse_dur[i];
        }
    }
    int64_t skew = (sum_high - sum_low) / (int64_t)instance->pulse_count;
    const int64_t te = (int64_t)PSA_2BTN_TE;

    size_t hn = 0;
    if(instance->lead >= 0 && hn < PSA_2BTN_MAX_HALVES) {
        halves[hn++] = instance->lead != 0;
    }

    int64_t length = 0, counted = 0;
    int64_t sorted_sum[2] = {0, 0};
    int64_t sorted_cnt[2] = {0, 0};
    for(uint16_t i = 0; i < instance->pulse_count; i++) {
        bool level = instance->pulse_lvl[i] != 0;
        int64_t duration = instance->pulse_dur[i];
        int64_t fair = duration + (level ? -skew : skew);
        int64_t units = (fair * 2 < te * 3) ? 1 : 2;
        length += duration;
        counted += units;
        sorted_sum[units - 1] += fair;
        sorted_cnt[units - 1] += 1;
        for(int64_t u = 0; u < units; u++) {
            if(hn < PSA_2BTN_MAX_HALVES) halves[hn++] = level;
        }
    }

    
    int64_t diff = length - counted * te;
    if(diff < 0) diff = -diff;
    if(diff * 8 > counted * te) return 0;
    for(int u = 1; u <= 2; u++) {
        int64_t c = sorted_cnt[u - 1];
        if(c >= 3) {
            int64_t d = sorted_sum[u - 1] - c * (int64_t)u * te;
            if(d < 0) d = -d;
            if(d * 4 > c * te) return 0;
        }
    }

    if(hn < PSA_2BTN_MAX_HALVES) halves[hn++] = closing;
    return hn;
}

static bool psa_2btn_read(SubGhzProtocolDecoderPsa2Btn* instance, bool closing) {
    bool halves[PSA_2BTN_MAX_HALVES];
    size_t n = psa_2btn_count_halves(instance, closing, halves);

    if(!(n == PSA_2BTN_WHOLE_HALVES || n == PSA_2BTN_WHOLE_HALVES + 1U)) return false;
    if(halves[0] || !halves[1]) return false;

    
    
    bool frame[PSA_2BTN_FRAME_BITS];
    for(size_t k = 0; k < PSA_2BTN_FRAME_BITS; k++) {
        bool a = halves[2U + 2U * k];
        bool b = halves[2U + 2U * k + 1U];
        if(a == b) return false;
        frame[k] = a;
    }

    uint16_t extra = 0;
    for(size_t k = 0; k < 12U; k++) {
        extra = (uint16_t)((extra << 1U) | (frame[k] ? 1U : 0U));
    }
    uint64_t code = 0;
    for(size_t k = 12U; k < PSA_2BTN_FRAME_BITS; k++) {
        code = (code << 1U) | (frame[k] ? 1U : 0U);
    }

    uint16_t counter = 0;
    bool crc_valid = psa_2btn_cipher_decode(code, &counter);

    instance->serial = (uint8_t)((extra >> 4U) & 0xFFU);
    instance->btn = (uint8_t)(extra & 0x0FU);
    instance->cnt = crc_valid ? counter : 0U;
    instance->crc_valid = crc_valid;

    instance->generic.data = code;
    instance->generic.data_count_bit = PSA_2BTN_FRAME_BITS;
    instance->generic.serial = instance->serial;
    instance->generic.btn = instance->btn;
    instance->generic.cnt = instance->cnt;

    instance->decoder.decode_data = code;
    instance->decoder.decode_count_bit = PSA_2BTN_FRAME_BITS;
    return true;
}

void subghz_protocol_decoder_psa_2button_feed(void* context, bool level, uint32_t duration) {
    furi_check(context);
    SubGhzProtocolDecoderPsa2Btn* instance = context;

    const uint64_t d = duration;
    const uint64_t te = PSA_2BTN_TE;
    
    bool ends = (d * 5U < te * 2U) || (d * 10U > te * 29U);

    if(ends) {
        bool report = level && (duration >= PSA_2BTN_END_MIN) && (duration <= PSA_2BTN_END_MAX);
        if(report && psa_2btn_read(instance, level)) {
            if(instance->base.callback) {
                instance->base.callback(&instance->base, instance->base.context);
            }
        }
        instance->pulse_count = 0;
        instance->lead = -1;
        instance->before = level ? 1 : 0;
        return;
    }

    if(instance->pulse_count == 0) {
        instance->lead = (instance->before >= 0) ? instance->before : (level ? 0 : 1);
    }
    if(instance->pulse_count >= PSA_2BTN_MAX_PULSES) {
        
        uint16_t keep = PSA_2BTN_MAX_PULSES / 2U;
        uint16_t drop = (uint16_t)(instance->pulse_count - keep);
        memmove(instance->pulse_dur, instance->pulse_dur + drop, keep * sizeof(uint16_t));
        memmove(instance->pulse_lvl, instance->pulse_lvl + drop, keep * sizeof(uint8_t));
        instance->pulse_count = keep;
        instance->lead = -1;
    }
    instance->pulse_dur[instance->pulse_count] =
        (uint16_t)(duration > 0xFFFFU ? 0xFFFFU : duration);
    instance->pulse_lvl[instance->pulse_count] = level ? 1U : 0U;
    instance->pulse_count++;
}

static uint8_t subghz_protocol_decoder_psa_2button_get_hash_data(void* context) {
    furi_check(context);
    SubGhzProtocolDecoderPsa2Btn* instance = context;
    uint8_t hash = 0;
    for(size_t i = 0; i < 8; i++) {
        hash ^= (uint8_t)((instance->generic.data >> (i * 8U)) & 0xFFU);
    }
    hash ^= instance->serial;
    hash ^= instance->btn;
    return hash;
}

SubGhzProtocolStatus subghz_protocol_decoder_psa_2button_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_check(context);
    SubGhzProtocolDecoderPsa2Btn* instance = context;
    instance->generic.serial = instance->serial;
    instance->generic.btn = instance->btn;
    instance->generic.cnt = instance->cnt;
    return subghz_protocol_decoder_common_serialize_named(
        &instance->generic, flipper_format, preset, "Cnt", psa_2btn_get_button_name);
}

SubGhzProtocolStatus
    subghz_protocol_decoder_psa_2button_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolDecoderPsa2Btn* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize_check_count_bit(
        &instance->generic,
        flipper_format,
        subghz_protocol_psa_2button_const.min_count_bit_for_found);
    if(ret != SubGhzProtocolStatusOk) {
        return ret;
    }

    uint32_t serial_u32 = 0;
    uint32_t btn_u32 = 0;
    flipper_format_rewind(flipper_format);
    if(flipper_format_read_uint32(flipper_format, "Serial", &serial_u32, 1)) {
        instance->serial = (uint8_t)(serial_u32 & 0xFFU);
    }
    flipper_format_rewind(flipper_format);
    if(flipper_format_read_uint32(flipper_format, "Btn", &btn_u32, 1)) {
        instance->btn = (uint8_t)(btn_u32 & 0x0FU);
    }
    instance->generic.serial = instance->serial;
    instance->generic.btn = instance->btn;

    uint16_t counter = 0;
    instance->crc_valid = psa_2btn_cipher_decode(instance->generic.data, &counter);
    instance->cnt = instance->crc_valid ? counter : 0U;
    instance->generic.cnt = instance->cnt;
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_decoder_psa_2button_get_string(void* context, FuriString* output) {
    furi_check(context);
    SubGhzProtocolDecoderPsa2Btn* instance = context;

    subghz_block_generic_global.btn_is_available = true;
    subghz_block_generic_global.cnt_is_available = false;
    subghz_block_generic_global.current_btn = instance->btn;
    if(subghz_custom_btn_get_original() == 0) {
        subghz_custom_btn_set_original(instance->btn);
    }
    subghz_custom_btn_set_max(1);

    instance->generic.serial = instance->serial;
    instance->generic.btn = instance->btn;

    const SubGhzDecodeInput input = {
        .decoder = context,
        .generic = &instance->generic,
        .extra = NULL,
        .extra_count = 0,
        .aux = NULL,
    };
    subghz_decode_plugin_get_string(instance->generic.protocol_name, &input, output);
}
