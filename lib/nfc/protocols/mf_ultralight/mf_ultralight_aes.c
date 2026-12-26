#include "mf_ultralight_aes.h"

#include <mbedtls/aes.h>
#include <string.h>

void mf_ultralight_aes_cbc(
    const uint8_t* key,
    bool encrypt,
    size_t length,
    const uint8_t* input,
    uint8_t* output) {
    mbedtls_aes_context ctx;
    uint8_t iv[MF_ULTRALIGHT_AES_BLOCK_SIZE] = {0};
    mbedtls_aes_init(&ctx);
    if(encrypt) {
        mbedtls_aes_setkey_enc(&ctx, key, 128);
    } else {
        mbedtls_aes_setkey_dec(&ctx, key, 128);
    }
    mbedtls_aes_crypt_cbc(
        &ctx, encrypt ? MBEDTLS_AES_ENCRYPT : MBEDTLS_AES_DECRYPT, length, iv, input, output);
    mbedtls_aes_free(&ctx);
}

void mf_ultralight_aes_rol(uint8_t* block) {
    const uint8_t first = block[0];
    memmove(block, block + 1, MF_ULTRALIGHT_AES_BLOCK_SIZE - 1);
    block[MF_ULTRALIGHT_AES_BLOCK_SIZE - 1] = first;
}

void mf_ultralight_aes_swap_key(const uint8_t* in, uint8_t* out) {
    for(size_t i = 0; i < MF_ULTRALIGHT_AES_KEY_SIZE; i++) {
        out[i] = in[MF_ULTRALIGHT_AES_KEY_SIZE - 1 - i];
    }
}

static void mf_ultralight_aes_double(uint8_t* block) {
    const uint8_t carry = block[0] >> 7;
    for(size_t i = 0; i < MF_ULTRALIGHT_AES_BLOCK_SIZE - 1; i++) {
        block[i] = (block[i] << 1) | (block[i + 1] >> 7);
    }
    block[MF_ULTRALIGHT_AES_BLOCK_SIZE - 1] =
        (block[MF_ULTRALIGHT_AES_BLOCK_SIZE - 1] << 1) ^ (carry ? 0x87 : 0);
}

static void mf_ultralight_aes_cmac(
    const uint8_t* key,
    const uint8_t* prefix,
    size_t prefix_length,
    const uint8_t* data,
    size_t length,
    uint8_t* mac) {
    mbedtls_aes_context ctx;
    mbedtls_aes_init(&ctx);
    mbedtls_aes_setkey_enc(&ctx, key, 128);

    uint8_t subkey[MF_ULTRALIGHT_AES_BLOCK_SIZE] = {0};
    mbedtls_aes_crypt_ecb(&ctx, MBEDTLS_AES_ENCRYPT, subkey, subkey);
    mf_ultralight_aes_double(subkey);

    memset(mac, 0, MF_ULTRALIGHT_AES_BLOCK_SIZE);
    size_t used = 0;
    for(size_t i = 0; i < prefix_length + length; i++) {
        if(used == MF_ULTRALIGHT_AES_BLOCK_SIZE) {
            mbedtls_aes_crypt_ecb(&ctx, MBEDTLS_AES_ENCRYPT, mac, mac);
            used = 0;
        }
        mac[used++] ^= (i < prefix_length) ? prefix[i] : data[i - prefix_length];
    }
    if(used < MF_ULTRALIGHT_AES_BLOCK_SIZE) {
        mac[used] ^= 0x80;
        mf_ultralight_aes_double(subkey);
    }
    for(size_t i = 0; i < MF_ULTRALIGHT_AES_BLOCK_SIZE; i++) {
        mac[i] ^= subkey[i];
    }
    mbedtls_aes_crypt_ecb(&ctx, MBEDTLS_AES_ENCRYPT, mac, mac);
    mbedtls_aes_free(&ctx);
}

void mf_ultralight_aes_session_start(
    MfUltralightAesSession* session,
    const uint8_t* key,
    const uint8_t* rnd_a,
    const uint8_t* rnd_b) {
    uint8_t vector[32] = {0x5A, 0xA5, 0x00, 0x01, 0x00, 0x80};
    memcpy(&vector[6], rnd_a, 8);
    memcpy(&vector[14], &rnd_b[6], 10);
    memcpy(&vector[24], &rnd_a[8], 8);
    for(size_t i = 0; i < 6; i++) {
        vector[8 + i] ^= rnd_b[i];
    }
    mf_ultralight_aes_cmac(key, NULL, 0, vector, sizeof(vector), session->key);
    session->counter = 0;
}

void mf_ultralight_aes_session_mac(
    const MfUltralightAesSession* session,
    uint16_t counter,
    const uint8_t* data,
    size_t length,
    uint8_t* mac) {
    const uint8_t prefix[2] = {counter & 0xFF, counter >> 8};
    uint8_t full[MF_ULTRALIGHT_AES_BLOCK_SIZE];
    mf_ultralight_aes_cmac(session->key, prefix, sizeof(prefix), data, length, full);
    for(size_t i = 0; i < MF_ULTRALIGHT_AES_CMAC_SIZE; i++) {
        mac[i] = full[2 * i + 1];
    }
}
