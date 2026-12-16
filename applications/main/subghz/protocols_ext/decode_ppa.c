
#include "subghz_decode_plugin_desc.h"
#include <string.h>
#include <lib/subghz/protocols/ppa.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>

#define PPA_WORD_MASK    0xFFFFFFFUL
#define PPA_PAYLOAD_MASK 0xFFFFFFUL

struct SubGhzProtocolDecoderPPA {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;
};

static void ppa_decode(const SubGhzDecodeInput* input, FuriString* output) {
    if(!input || !input->decoder) return;
    SubGhzProtocolDecoderPPA* instance = input->decoder;

    const uint32_t fast = (uint32_t)(instance->generic.data & PPA_WORD_MASK);
    const uint32_t payload = (fast >> 4) & PPA_PAYLOAD_MASK;

    furi_string_printf(
        output,
        "%s %db\r\n"
        "Key:%06lX%08lX\r\n"
        "Sn:%06lX Btn:%01X Cnt:%03lX\r\n"
        "Rolling Hop:%06lX",
        instance->generic.protocol_name,
        instance->generic.data_count_bit,
        (uint32_t)((instance->generic.data >> 32) & 0xFFFFFFUL),
        (uint32_t)(instance->generic.data & 0xFFFFFFFFUL),
        instance->generic.serial,
        instance->generic.btn,
        instance->generic.cnt,
        payload);
}

static const SubGhzDecodeEntry ppa_items[] = {{.name = "PPA", .get_string = ppa_decode}};
static const SubGhzDecodeRegistry ppa_registry = {.items = ppa_items, .size = 1};
static const FlipperAppPluginDescriptor decode_ppa_descriptor = {
    .appid = SUBGHZ_DECODE_PLUGIN_APP_ID,
    .ep_api_version = SUBGHZ_DECODE_PLUGIN_API_VERSION,
    .entry_point = &ppa_registry};
const FlipperAppPluginDescriptor* decode_ppa_ep(void) {
    return &decode_ppa_descriptor;
}
