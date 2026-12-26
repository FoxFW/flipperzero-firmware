#pragma once
#include <toolbox/protocols/protocol_dict.h>
#include "protocols/lfrfid_protocols.h"
#include "tools/hitagmicro.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    LFRFIDWriteTargetT5577,
    LFRFIDWriteTargetEM4305,
    LFRFIDWriteTargetHitagMicro8265,
    LFRFIDWriteTargetHitagMicro8210,
    LFRFIDWriteTargetHitagMicroH55,
    LFRFIDWriteTargetHitagS8268,

    LFRFIDWriteTargetMax,
} LFRFIDWriteTarget;

typedef uint32_t LFRFIDWriteTargetMask;

#define LFRFID_WRITE_TARGET_MASK_ALL ((LFRFIDWriteTargetMask)((1UL << LFRFIDWriteTargetMax) - 1))

#define LFRFID_WRITE_TARGET_BIT(target) ((LFRFIDWriteTargetMask)(1UL << (target)))

LFRFIDWriteTargetMask lfrfid_write_targets_default(void);

LFRFIDWriteType lfrfid_write_target_type(LFRFIDWriteTarget target);

HitagMicroVariant lfrfid_write_target_variant(LFRFIDWriteTarget target);

const char* lfrfid_write_target_name(LFRFIDWriteTarget target);

LFRFIDWriteTargetMask lfrfid_write_targets_supported(ProtocolDict* dict, ProtocolId protocol);

#ifdef __cplusplus
}
#endif
