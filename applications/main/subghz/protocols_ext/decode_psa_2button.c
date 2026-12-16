
#include "subghz_decode_plugin_desc.h"
#include <string.h>
#include <lib/subghz/protocols/psa_2button.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>

struct SubGhzProtocolDecoderPsa2Btn {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;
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

static void psa_2button_decode(const SubGhzDecodeInput* input, FuriString* output) {
    if(!input || !input->decoder) return;
    SubGhzProtocolDecoderPsa2Btn* instance = input->decoder;
    uint16_t counter = 0;
    bool crc_valid = psa_2btn_cipher_decode(instance->generic.data, &counter);
    furi_string_printf(
        output,
        "%s %dbit\r\n"
        "Code:%016llX\r\n"
        "Sn:%02X Btn:%X [%s]\r\n",
        instance->generic.protocol_name,
        instance->generic.data_count_bit,
        (unsigned long long)instance->generic.data,
        (unsigned int)(instance->generic.serial & 0xFFU),
        (unsigned int)(instance->generic.btn & 0x0FU),
        psa_2btn_get_button_name((uint8_t)instance->generic.btn));
    if(crc_valid) {
        furi_string_cat_printf(output, "Cnt:%04X [OK]\r\n", counter);
    } else {
        furi_string_cat_printf(output, "Cnt:? [replay]\r\n");
    }
}

static const SubGhzDecodeEntry psa_2button_items[] = {
    {.name = "PSA 2-Button", .get_string = psa_2button_decode}};
static const SubGhzDecodeRegistry psa_2button_registry = {.items = psa_2button_items, .size = 1};
static const FlipperAppPluginDescriptor decode_psa_2button_descriptor = {
    .appid = SUBGHZ_DECODE_PLUGIN_APP_ID,
    .ep_api_version = SUBGHZ_DECODE_PLUGIN_API_VERSION,
    .entry_point = &psa_2button_registry};
const FlipperAppPluginDescriptor* decode_psa_2button_ep(void) {
    return &decode_psa_2button_descriptor;
}
