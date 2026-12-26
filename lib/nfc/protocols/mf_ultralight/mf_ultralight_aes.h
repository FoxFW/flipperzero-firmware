#pragma once

#include "mf_ultralight.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MF_ULTRALIGHT_AES_BLOCK_SIZE       (16)
#define MF_ULTRALIGHT_AES_CMAC_SIZE        (8)
#define MF_ULTRALIGHT_AES_AUTH_MORE        (0xAF)
#define MF_ULTRALIGHT_AES_AUTH_DONE        (0x00)
#define MF_ULTRALIGHT_AES_AUTH_P1_RESP_LEN (1 + MF_ULTRALIGHT_AES_BLOCK_SIZE)
#define MF_ULTRALIGHT_AES_AUTH_P2_CMD_LEN  (1 + 2 * MF_ULTRALIGHT_AES_BLOCK_SIZE)
#define MF_ULTRALIGHT_AES_AUTH_P2_RESP_LEN (1 + MF_ULTRALIGHT_AES_BLOCK_SIZE)

typedef struct {
    uint8_t key[MF_ULTRALIGHT_AES_KEY_SIZE];
    uint16_t counter;
    bool active;
} MfUltralightAesSession;

void mf_ultralight_aes_cbc(
    const uint8_t* key,
    bool encrypt,
    size_t length,
    const uint8_t* input,
    uint8_t* output);

void mf_ultralight_aes_rol(uint8_t* block);

void mf_ultralight_aes_swap_key(const uint8_t* in, uint8_t* out);

void mf_ultralight_aes_session_start(
    MfUltralightAesSession* session,
    const uint8_t* key,
    const uint8_t* rnd_a,
    const uint8_t* rnd_b);

void mf_ultralight_aes_session_mac(
    const MfUltralightAesSession* session,
    uint16_t counter,
    const uint8_t* data,
    size_t length,
    uint8_t* mac);

#ifdef __cplusplus
}
#endif
