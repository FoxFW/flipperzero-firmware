#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#define IBUTTON_EXTRA_PLUGIN_APP_ID "IButtonExtraPlugin"

#define IBUTTON_EXTRA_PLUGIN_API_VERSION 2

typedef enum {
    iButtonTm01xEraseResultNoKey,
    iButtonTm01xEraseResultNotLocked,
    iButtonTm01xEraseResultErased,
    iButtonTm01xEraseResultFailed,
    iButtonTm01xEraseResultStillLocked,
} iButtonTm01xEraseResult;

typedef struct {
    iButtonTm01xEraseResult (*tm01x_erase)(void);
} iButtonExtraPlugin;

#ifdef __cplusplus
}
#endif
