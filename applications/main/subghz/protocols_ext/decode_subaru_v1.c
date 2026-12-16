
#include "subghz_decode_plugin_desc.h"
#include <string.h>
#include <lib/subghz/protocols/subaru_v1.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>

struct SubGhzProtocolDecoderSubaruV1 {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;
};

static const char* subaru_v1_button_name(uint8_t btn) {
    switch(btn & 0x0F) {
    case 0x1:
        return "Lock";
    case 0x2:
        return "Unlock";
    case 0xB:
        return "Trunk";
    case 0xA:
        return "Panic";
    default:
        return "Unknown";
    }
}

static void subaru_v1_decode(const SubGhzDecodeInput* input, FuriString* output) {
    if(!input || !input->decoder) return;
    SubGhzProtocolDecoderSubaruV1* instance = input->decoder;
    furi_string_printf(
        output,
        "%s %dbit\r\n"
        "Key:%014llX\r\n"
        "Sn:%06lX Btn:%02X [%s]\r\nCnt:%05lX\r\n",
        instance->generic.protocol_name,
        instance->generic.data_count_bit,
        (unsigned long long)instance->generic.data,
        (unsigned long)instance->generic.serial,
        instance->generic.btn,
        subaru_v1_button_name(instance->generic.btn),
        (unsigned long)instance->generic.cnt);
}

static const SubGhzDecodeEntry subaru_v1_items[] = {
    {.name = "Subaru V1", .get_string = subaru_v1_decode}};
static const SubGhzDecodeRegistry subaru_v1_registry = {.items = subaru_v1_items, .size = 1};
static const FlipperAppPluginDescriptor decode_subaru_v1_descriptor = {
    .appid = SUBGHZ_DECODE_PLUGIN_APP_ID,
    .ep_api_version = SUBGHZ_DECODE_PLUGIN_API_VERSION,
    .entry_point = &subaru_v1_registry};
const FlipperAppPluginDescriptor* decode_subaru_v1_ep(void) {
    return &decode_subaru_v1_descriptor;
}
