
#include "subghz_decode_plugin_desc.h"
#include <string.h>
#include <lib/subghz/protocols/holtek_ht6p20b.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>

#define HT6P20B_WORD_MASK 0xFFFFFFFUL

struct SubGhzProtocolDecoderHoltek_HT6P20B {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;
    uint32_t te;
    uint32_t guard;
    uint32_t last_data;
    uint8_t repeat_cnt;
};

static void holtek_ht6p20b_decode(const SubGhzDecodeInput* input, FuriString* output) {
    if(!input || !input->decoder) return;
    SubGhzProtocolDecoderHoltek_HT6P20B* instance = input->decoder;

    furi_string_printf(
        output,
        "%s %db\r\n"
        "Key:%07lX\r\n"
        "Sn:%06lX Btn:%X\r\n"
        "Te:%luus",
        instance->generic.protocol_name,
        instance->generic.data_count_bit,
        (uint32_t)(instance->generic.data & HT6P20B_WORD_MASK),
        instance->generic.serial,
        instance->generic.btn,
        instance->te);
}

static const SubGhzDecodeEntry holtek_ht6p20b_items[] = {
    {.name = "Holtek_HT6P20B", .get_string = holtek_ht6p20b_decode}};
static const SubGhzDecodeRegistry holtek_ht6p20b_registry = {
    .items = holtek_ht6p20b_items,
    .size = 1};
static const FlipperAppPluginDescriptor decode_holtek_ht6p20b_descriptor = {
    .appid = SUBGHZ_DECODE_PLUGIN_APP_ID,
    .ep_api_version = SUBGHZ_DECODE_PLUGIN_API_VERSION,
    .entry_point = &holtek_ht6p20b_registry};
const FlipperAppPluginDescriptor* decode_holtek_ht6p20b_ep(void) {
    return &decode_holtek_ht6p20b_descriptor;
}
