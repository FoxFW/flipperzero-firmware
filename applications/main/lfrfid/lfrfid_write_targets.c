#include "lfrfid_write_targets.h"

#include <furi.h>
#include <string.h>

_Static_assert(
    LFRFIDWriteTargetMax < 32,
    "A write target mask is a uint32_t, so there is room for 31 targets");

static const struct {
    HitagMicroVariant variant;
    const char* name;
} lfrfid_write_targets[LFRFIDWriteTargetMax] = {
    [LFRFIDWriteTargetT5577] = {0, "T5577"},
    [LFRFIDWriteTargetEM4305] = {0, "EM4305"},
    [LFRFIDWriteTargetHitagMicro8265] = {HitagMicroVariant8265, NULL},
    [LFRFIDWriteTargetHitagMicro8210] = {HitagMicroVariant8210, NULL},
    [LFRFIDWriteTargetHitagMicroH55] = {HitagMicroVariantH55, NULL},
    [LFRFIDWriteTargetHitagS8268] = {.name = "ID82xx"},
};

static bool lfrfid_write_target_is_default(LFRFIDWriteTarget target) {
    switch(target) {
    case LFRFIDWriteTargetT5577:
    case LFRFIDWriteTargetEM4305:
    case LFRFIDWriteTargetHitagMicro8265:
    case LFRFIDWriteTargetHitagMicro8210:
    case LFRFIDWriteTargetHitagMicroH55:

        return true;
    case LFRFIDWriteTargetHitagS8268:

        return false;
    case LFRFIDWriteTargetMax:
        break;
    }

    furi_crash("Unknown write target");
}

LFRFIDWriteTargetMask lfrfid_write_targets_default(void) {
    LFRFIDWriteTargetMask mask = 0;

    for(LFRFIDWriteTarget target = 0; target < LFRFIDWriteTargetMax; target++) {
        if(lfrfid_write_target_is_default(target)) mask |= LFRFID_WRITE_TARGET_BIT(target);
    }

    return mask;
}

LFRFIDWriteType lfrfid_write_target_type(LFRFIDWriteTarget target) {

    switch(target) {
    case LFRFIDWriteTargetT5577:
        return LFRFIDWriteTypeT5577;
    case LFRFIDWriteTargetEM4305:
        return LFRFIDWriteTypeEM4305;
    case LFRFIDWriteTargetHitagMicro8265:
    case LFRFIDWriteTargetHitagMicro8210:
    case LFRFIDWriteTargetHitagMicroH55:
        return LFRFIDWriteTypeHitagMicro;
    case LFRFIDWriteTargetHitagS8268:
        return LFRFIDWriteTypeHitagS;
    case LFRFIDWriteTargetMax:
        break;
    }

    furi_crash("Unknown write target");
}

HitagMicroVariant lfrfid_write_target_variant(LFRFIDWriteTarget target) {
    furi_check(lfrfid_write_target_type(target) == LFRFIDWriteTypeHitagMicro);

    return lfrfid_write_targets[target].variant;
}

const char* lfrfid_write_target_name(LFRFIDWriteTarget target) {
    if(lfrfid_write_target_type(target) == LFRFIDWriteTypeHitagMicro) {
        return hitagmicro_variant_name(lfrfid_write_target_variant(target));
    }

    const char* name = lfrfid_write_targets[target].name;
    furi_check(name);

    return name;
}

LFRFIDWriteTargetMask lfrfid_write_targets_supported(ProtocolDict* dict, ProtocolId protocol) {
    furi_check(dict);
    furi_check(protocol != PROTOCOL_NO);

    LFRFIDWriteRequest* request = malloc(sizeof(LFRFIDWriteRequest));
    LFRFIDWriteTargetMask mask = 0;

    for(LFRFIDWriteTarget target = 0; target < LFRFIDWriteTargetMax; target++) {
        memset(request, 0, sizeof(LFRFIDWriteRequest));
        request->write_type = lfrfid_write_target_type(target);

        if(protocol_dict_get_write_data(dict, protocol, request)) {
            mask |= LFRFID_WRITE_TARGET_BIT(target);
        }
    }

    free(request);

    return mask;
}
