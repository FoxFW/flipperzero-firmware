
#include "subghz_decode_plugin_desc.h"
#include <string.h>
#include <lib/subghz/protocols/vw_1.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>

#define VW_1_UNLOCK 1U
#define VW_1_LOCK   2U

struct SubGhzProtocolDecoderVw1 {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;
};

static const char* vw_1_button_name(uint8_t button) {
    switch(button) {
    case VW_1_UNLOCK:
        return "Unlock";
    case VW_1_LOCK:
        return "Lock";
    default:
        return "Unknown";
    }
}

static void vw_1_decode(const SubGhzDecodeInput* input, FuriString* output) {
    if(!input || !input->decoder) return;
    SubGhzProtocolDecoderVw1* instance = input->decoder;
    furi_string_printf(
        output,
        "%s %dbit\r\n"
        "Key:%015llX\r\n"
        "Sn:%08lX Btn:%X [%s]\r\n"
        "State:%06lX\r\n",
        instance->generic.protocol_name,
        instance->generic.data_count_bit,
        (unsigned long long)instance->generic.data,
        (unsigned long)instance->generic.serial,
        instance->generic.btn,
        vw_1_button_name(instance->generic.btn),
        (unsigned long)instance->generic.cnt);
}

static const SubGhzDecodeEntry vw_1_items[] = {{.name = "VW-1", .get_string = vw_1_decode}};
static const SubGhzDecodeRegistry vw_1_registry = {.items = vw_1_items, .size = 1};
static const FlipperAppPluginDescriptor decode_vw_1_descriptor = {
    .appid = SUBGHZ_DECODE_PLUGIN_APP_ID,
    .ep_api_version = SUBGHZ_DECODE_PLUGIN_API_VERSION,
    .entry_point = &vw_1_registry};
const FlipperAppPluginDescriptor* decode_vw_1_ep(void) {
    return &decode_vw_1_descriptor;
}
