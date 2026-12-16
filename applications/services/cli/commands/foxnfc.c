#include "../cli_main_commands.h"

#include <furi.h>
#include <furi_hal_random.h>
#include <toolbox/pipe.h>
#include <toolbox/cli/cli_command.h>
#include <toolbox/args.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include <nfc/nfc.h>
#include <nfc/nfc_poller.h>
#include <nfc/protocols/iso14443_3a/iso14443_3a.h>
#include <nfc/protocols/iso14443_3a/iso14443_3a_poller.h>
#include <nfc/protocols/mf_classic/mf_classic.h>
#include <nfc/helpers/crypto1.h>
#include <nfc/helpers/nfc_util.h>
#include <nfc/helpers/iso14443_crc.h>
#include <nfc/protocols/mf_ultralight/mf_ultralight.h>
#include <storage/storage.h>

#define FOXNFC_FWT (60000U)
#define FOXNFC_DS_FWT (4000U)
#define FOXNFC_DS_MAX_ENTRIES (24)
#define FOXNFC_DS_MAX_ATTEMPTS (20000U)
#define FOXNFC_DS_MAX_COMB (0x20)
#define FOXNFC_DS_CACHE_MAX (64)
#define FOXNFC_DS_CFG_PATH "/ext/apps_data/foxnfc/darkside.conf"
#define FOXNFC_DS_CFG_DIR "/ext/apps_data/foxnfc"
#define FOXNFC_DS_CFG_TEMPLATE                                                        \
    "# FoxFW darkside tuning - edit and re-run `foxnfc darkside`, no recompile.\r\n" \
    "# Values are decimal or 0x hex. Lines starting with # are ignored.\r\n"         \
    "#\r\n"                                                                          \
    "# --- performance / search ---\r\n"                                             \
    "fwt_us=4000\r\n"                                                                \
    "max_attempts=20000\r\n"                                                         \
    "max_entries=24\r\n"                                                             \
    "max_comb=32\r\n"                                                                \
    "nr_step=1\r\n"                                                                  \
    "pre_auth_us=0\r\n"                                                              \
    "#\r\n"                                                                          \
    "# --- experimental HAL conventions (collector debugging) ---\r\n"               \
    "par_invert=0\r\n"                                                               \
    "ks_xor=0x05\r\n"                                                                \
    "nack_bits=4\r\n"

typedef enum {
    FoxNfcOpRead,
    FoxNfcOpWrite,
    FoxNfcOpDarkside,
    FoxNfcOpDetect,
    FoxNfcOpIsen,
    FoxNfcOpNWrite,
    FoxNfcOpGen1a,
} FoxNfcOp;

typedef struct {
    uint32_t fwt_us;
    uint32_t max_attempts;
    uint32_t max_entries;
    uint32_t max_comb;
    uint32_t nr_step;
    uint32_t pre_auth_us;
    uint32_t start_nr;
    uint8_t par_invert;
    uint8_t ks_xor;
    uint8_t nack_bits;
} FoxNfcDsCfg;

typedef struct {
    Nfc* nfc;
    NfcPoller* poller;
    FuriSemaphore* done;
    FoxNfcOp op;
    uint8_t block;
    uint8_t auth_cmd;
    uint64_t key;
    uint8_t wdata[16];
    bool no_card;
    bool fail_auth;
    bool ok;
    uint8_t rdata[16];
    PipeSide* pipe;
    uint32_t ds_start_nr;
    bool ds_done;
    uint32_t ds_uid;
    uint32_t ds_nt;
    uint32_t ds_nrpfx;
    uint64_t ds_par;
    uint64_t ds_ks;
    uint32_t ds_attempts_done;
    uint32_t ds_distinct;
    uint32_t ds_topcount;
    uint32_t ds_nacks;
    uint32_t ds_skips;
    int ds_maxstage;
    uint8_t ds_sak;
    uint32_t ds_resp;
    uint16_t ds_rbits;
    int ds_rerr;
    uint8_t det_atqa[2];
    FoxNfcDsCfg ds_cfg;
} FoxNfcCtx;

static bool foxnfc_parse_hex(const char* s, uint8_t* out, size_t n) {
    if(strlen(s) != n * 2) return false;
    for(size_t i = 0; i < n; i++) {
        if(!args_char_to_hex(s[i * 2], s[i * 2 + 1], &out[i])) return false;
    }
    return true;
}

static void foxnfc_do_op(NfcGenericInstance* poller, FoxNfcCtx* ctx) {
    Iso14443_3aData iso = {};
    if(iso14443_3a_poller_activate(poller, &iso) != Iso14443_3aErrorNone) {
        ctx->no_card = true;
        return;
    }
    uint32_t cuid = iso14443_3a_get_cuid(&iso);

    Crypto1* crypto = crypto1_alloc();
    BitBuffer* tx_plain = bit_buffer_alloc(32);
    BitBuffer* tx_enc = bit_buffer_alloc(32);
    BitBuffer* rx = bit_buffer_alloc(32);
    BitBuffer* rp = bit_buffer_alloc(32);

    bool auth_ok = false;
    do {
        uint8_t cmd[2] = {ctx->auth_cmd, ctx->block};
        bit_buffer_copy_bytes(tx_plain, cmd, 2);
        Iso14443_3aError e =
            iso14443_3a_poller_send_standard_frame(poller, tx_plain, rx, FOXNFC_FWT);
        if(e != Iso14443_3aErrorWrongCrc) break;
        if(bit_buffer_get_size_bytes(rx) != 4) break;
        uint8_t nt[4];
        bit_buffer_write_bytes(rx, nt, 4);
        uint8_t nr[4];
        furi_hal_random_fill_buf(nr, 4);
        crypto1_encrypt_reader_nonce(crypto, ctx->key, cuid, nt, nr, tx_enc, false);
        e = iso14443_3a_poller_txrx_custom_parity(poller, tx_enc, rx, FOXNFC_FWT);
        if(e != Iso14443_3aErrorNone) break;
        if(bit_buffer_get_size_bytes(rx) != 4) break;
        crypto1_word(crypto, 0, 0);
        auth_ok = true;
    } while(false);

    if(!auth_ok) {
        ctx->fail_auth = true;
    } else if(ctx->op == FoxNfcOpRead) {
        uint8_t cmd[2] = {MF_CLASSIC_CMD_READ_BLOCK, ctx->block};
        bit_buffer_copy_bytes(tx_plain, cmd, 2);
        iso14443_crc_append(Iso14443CrcTypeA, tx_plain);
        crypto1_encrypt(crypto, NULL, tx_plain, tx_enc);
        Iso14443_3aError e =
            iso14443_3a_poller_txrx_custom_parity(poller, tx_enc, rx, FOXNFC_FWT);
        if(e == Iso14443_3aErrorNone && bit_buffer_get_size_bytes(rx) == 18) {
            crypto1_decrypt(crypto, rx, rp);
            iso14443_crc_trim(rp);
            if(bit_buffer_get_size_bytes(rp) == 16) {
                bit_buffer_write_bytes(rp, ctx->rdata, 16);
                ctx->ok = true;
            }
        }
    } else {
        uint8_t cmd[2] = {MF_CLASSIC_CMD_WRITE_BLOCK, ctx->block};
        bit_buffer_copy_bytes(tx_plain, cmd, 2);
        iso14443_crc_append(Iso14443CrcTypeA, tx_plain);
        crypto1_encrypt(crypto, NULL, tx_plain, tx_enc);
        Iso14443_3aError e =
            iso14443_3a_poller_txrx_custom_parity(poller, tx_enc, rx, FOXNFC_FWT);
        bool ack = false;
        if(e == Iso14443_3aErrorNone && bit_buffer_get_size(rx) == 4) {
            crypto1_decrypt(crypto, rx, rp);
            ack = (bit_buffer_get_byte(rp, 0) == MF_CLASSIC_CMD_ACK);
        }
        if(ack) {
            bit_buffer_copy_bytes(tx_plain, ctx->wdata, 16);
            iso14443_crc_append(Iso14443CrcTypeA, tx_plain);
            crypto1_encrypt(crypto, NULL, tx_plain, tx_enc);
            e = iso14443_3a_poller_txrx_custom_parity(poller, tx_enc, rx, FOXNFC_FWT);
            if(e == Iso14443_3aErrorNone && bit_buffer_get_size(rx) == 4) {
                crypto1_decrypt(crypto, rx, rp);
                ctx->ok = (bit_buffer_get_byte(rp, 0) == MF_CLASSIC_CMD_ACK);
            }
        }
    }

    iso14443_3a_poller_halt(poller);
    crypto1_free(crypto);
    bit_buffer_free(tx_plain);
    bit_buffer_free(tx_enc);
    bit_buffer_free(rx);
    bit_buffer_free(rp);
}

static void foxnfc_do_nwrite(NfcGenericInstance* poller, FoxNfcCtx* ctx) {
    Iso14443_3aData iso = {};
    if(iso14443_3a_poller_activate(poller, &iso) != Iso14443_3aErrorNone) {
        ctx->no_card = true;
        return;
    }
    BitBuffer* tx = bit_buffer_alloc(8);
    BitBuffer* rx = bit_buffer_alloc(8);
    uint8_t cmd[6] = {
        MF_ULTRALIGHT_CMD_WRITE_PAGE,
        ctx->block,
        ctx->wdata[0],
        ctx->wdata[1],
        ctx->wdata[2],
        ctx->wdata[3]};
    bit_buffer_copy_bytes(tx, cmd, sizeof(cmd));
    Iso14443_3aError e = iso14443_3a_poller_send_standard_frame(poller, tx, rx, FOXNFC_FWT);
    if(e == Iso14443_3aErrorWrongCrc && bit_buffer_get_size(rx) == 4 &&
       bit_buffer_get_byte(rx, 0) == MF_ULTRALIGHT_CMD_ACK) {
        ctx->ok = true;
    }
    iso14443_3a_poller_halt(poller);
    bit_buffer_free(tx);
    bit_buffer_free(rx);
}

static void foxnfc_do_gen1a(NfcGenericInstance* poller, FoxNfcCtx* ctx) {
    Iso14443_3aData iso = {};
    if(iso14443_3a_poller_activate(poller, &iso) != Iso14443_3aErrorNone) {
        ctx->no_card = true;
        return;
    }
    BitBuffer* tx = bit_buffer_alloc(32);
    BitBuffer* rx = bit_buffer_alloc(32);

    bool unlocked = false;
    do {
        uint8_t halt[2] = {0x50, 0x00};
        bit_buffer_copy_bytes(tx, halt, 2);
        iso14443_3a_poller_send_standard_frame(poller, tx, rx, FOXNFC_FWT);

        uint8_t u40 = 0x40;
        bit_buffer_copy_bytes(tx, &u40, 1);
        bit_buffer_set_size(tx, 7);
        Iso14443_3aError e = iso14443_3a_poller_txrx(poller, tx, rx, FOXNFC_FWT);
        if(e != Iso14443_3aErrorNone || bit_buffer_get_size(rx) != 4 ||
           bit_buffer_get_byte(rx, 0) != MF_CLASSIC_CMD_ACK)
            break;

        uint8_t u43 = 0x43;
        bit_buffer_copy_bytes(tx, &u43, 1);
        e = iso14443_3a_poller_txrx(poller, tx, rx, FOXNFC_FWT);
        if(e != Iso14443_3aErrorNone || bit_buffer_get_size(rx) != 4 ||
           bit_buffer_get_byte(rx, 0) != MF_CLASSIC_CMD_ACK)
            break;

        unlocked = true;
    } while(false);

    if(!unlocked) {
        ctx->fail_auth = true;
        iso14443_3a_poller_halt(poller);
        bit_buffer_free(tx);
        bit_buffer_free(rx);
        return;
    }

    bool ok = false;
    do {
        uint8_t cmd[2] = {MF_CLASSIC_CMD_WRITE_BLOCK, ctx->block};
        bit_buffer_copy_bytes(tx, cmd, 2);
        iso14443_crc_append(Iso14443CrcTypeA, tx);
        Iso14443_3aError e = iso14443_3a_poller_txrx(poller, tx, rx, FOXNFC_FWT);
        if(e != Iso14443_3aErrorNone || bit_buffer_get_size(rx) != 4 ||
           bit_buffer_get_byte(rx, 0) != MF_CLASSIC_CMD_ACK)
            break;

        bit_buffer_copy_bytes(tx, ctx->wdata, 16);
        iso14443_crc_append(Iso14443CrcTypeA, tx);
        e = iso14443_3a_poller_txrx(poller, tx, rx, FOXNFC_FWT);
        if(e == Iso14443_3aErrorNone && bit_buffer_get_size(rx) == 4 &&
           bit_buffer_get_byte(rx, 0) == MF_CLASSIC_CMD_ACK)
            ok = true;
    } while(false);

    ctx->ok = ok;
    iso14443_3a_poller_halt(poller);
    bit_buffer_free(tx);
    bit_buffer_free(rx);
}

typedef struct {
    uint32_t nt;
    bool used;
    int8_t stage;
    uint16_t s1_tries;
    uint8_t s1_par;
    uint32_t nr;
    uint32_t nrpfx;
    uint8_t fixed_lo3;
    uint8_t comb[8];
    uint8_t parwin[8];
    uint8_t ks[8];
    uint32_t seen;
} FoxNfcDsEntry;

static void foxnfc_send(PipeSide* pipe, const char* s);

static void foxnfc_ds_cfg_set(FoxNfcDsCfg* c, const char* key, const char* val) {
    uint32_t v = (uint32_t)strtol(val, NULL, 0);
    if(!strcmp(key, "fwt_us")) c->fwt_us = v;
    else if(!strcmp(key, "max_attempts")) c->max_attempts = v;
    else if(!strcmp(key, "max_entries")) c->max_entries = v;
    else if(!strcmp(key, "max_comb")) c->max_comb = v;
    else if(!strcmp(key, "nr_step")) c->nr_step = v;
    else if(!strcmp(key, "pre_auth_us")) c->pre_auth_us = v;
    else if(!strcmp(key, "start_nr")) c->start_nr = v;
    else if(!strcmp(key, "par_invert")) c->par_invert = (uint8_t)(v & 1);
    else if(!strcmp(key, "ks_xor")) c->ks_xor = (uint8_t)v;
    else if(!strcmp(key, "nack_bits")) c->nack_bits = (uint8_t)v;
}

static void foxnfc_ds_load_cfg(FoxNfcDsCfg* c) {
    c->fwt_us = FOXNFC_DS_FWT;
    c->max_attempts = FOXNFC_DS_MAX_ATTEMPTS;
    c->max_entries = FOXNFC_DS_MAX_ENTRIES;
    c->max_comb = FOXNFC_DS_MAX_COMB;
    c->nr_step = 1;
    c->pre_auth_us = 0;
    c->par_invert = 0;
    c->ks_xor = 0x05;
    c->nack_bits = 4;
    c->start_nr = 0;
}

static void foxnfc_ds_clamp(FoxNfcDsCfg* c) {
    if(c->max_entries < 1) c->max_entries = 1;
    if(c->max_entries > FOXNFC_DS_CACHE_MAX) c->max_entries = FOXNFC_DS_CACHE_MAX;
    if(c->max_comb < 1) c->max_comb = 1;
    if(c->max_comb > 0x100) c->max_comb = 0x100;
    if(c->nack_bits < 1) c->nack_bits = 1;
    if(c->nr_step < 1) c->nr_step = 1;
    if(c->fwt_us < 100) c->fwt_us = 100;
    if(c->fwt_us > 60000) c->fwt_us = 60000;
    if(c->pre_auth_us > 2000) c->pre_auth_us = 2000;
    if(c->max_attempts < 1) c->max_attempts = 1;
}

static void foxnfc_ds_build(BitBuffer* tx, uint32_t nr_wire, uint8_t par_byte, uint8_t par_invert) {
    bit_buffer_set_size_bytes(tx, 8);
    uint8_t nb[4] = {
        (uint8_t)(nr_wire >> 24),
        (uint8_t)(nr_wire >> 16),
        (uint8_t)(nr_wire >> 8),
        (uint8_t)(nr_wire)};
    for(int i = 0; i < 4; i++)
        bit_buffer_set_byte_with_parity(tx, i, nb[i], (((par_byte >> i) & 1) ^ par_invert) & 1);
    for(int i = 4; i < 8; i++)
        bit_buffer_set_byte_with_parity(tx, i, 0x00, (((par_byte >> i) & 1) ^ par_invert) & 1);
}

static bool foxnfc_pipe_stop(PipeSide* pipe) {
    if(!pipe) return false;
    if(pipe_state(pipe) == PipeStateBroken) return true;
    if(pipe_bytes_available(pipe) > 0) {
        uint8_t c = 0;
        if(pipe_receive(pipe, &c, 1) == 1 && c == 0x03) return true;
    }
    return false;
}

static void foxnfc_do_darkside(NfcGenericInstance* poller, FoxNfcCtx* ctx) {
    Iso14443_3aData iso = {};
    if(iso14443_3a_poller_activate(poller, &iso) != Iso14443_3aErrorNone) {
        ctx->no_card = true;
        return;
    }
    ctx->ds_uid = iso14443_3a_get_cuid(&iso);
    ctx->ds_sak = iso14443_3a_get_sak(&iso);
    ctx->ds_maxstage = -1;
    iso14443_3a_poller_halt(poller);

    FoxNfcDsCfg cfg = ctx->ds_cfg;

    FoxNfcDsEntry* ents =
        (FoxNfcDsEntry*)malloc(sizeof(FoxNfcDsEntry) * FOXNFC_DS_CACHE_MAX);
    if(!ents) return;
    memset(ents, 0, sizeof(FoxNfcDsEntry) * FOXNFC_DS_CACHE_MAX);

    BitBuffer* tx_plain = bit_buffer_alloc(16);
    BitBuffer* tx = bit_buffer_alloc(16);
    BitBuffer* rx = bit_buffer_alloc(16);

    if(ctx->pipe) {
        char dbg[112];
        snprintf(
            dbg,
            sizeof(dbg),
            "FOXNFC:DSDBG:fwt=%lu:pre=%lu:att=%lu:ent=%lu:comb=%lu:step=%lu:par=%u:ks=%02X:nb=%u\r\n",
            (unsigned long)cfg.fwt_us,
            (unsigned long)cfg.pre_auth_us,
            (unsigned long)cfg.max_attempts,
            (unsigned long)cfg.max_entries,
            (unsigned long)cfg.max_comb,
            (unsigned long)cfg.nr_step,
            cfg.par_invert,
            cfg.ks_xor,
            cfg.nack_bits);
        foxnfc_send(ctx->pipe, dbg);
    }

    for(uint32_t attempt = 0; attempt < cfg.max_attempts && !ctx->ds_done; attempt++) {
        if(foxnfc_pipe_stop(ctx->pipe)) break;
        if((attempt & 0x3ff) == 0 && ctx->pipe) {
            char pr[32];
            snprintf(pr, sizeof(pr), "FOXNFC:DSPROG:%lu\r\n", (unsigned long)attempt);
            foxnfc_send(ctx->pipe, pr);
        }

        if((attempt & 0x0f) == 0) furi_delay_ms(1);
        if(attempt >= 1000 && ctx->ds_distinct == 0) break;

        Iso14443_3aData a = {};
        if(iso14443_3a_poller_activate(poller, &a) != Iso14443_3aErrorNone) continue;

        if(cfg.pre_auth_us) furi_delay_us(cfg.pre_auth_us);

        uint8_t cmd[2] = {ctx->auth_cmd, ctx->block};
        bit_buffer_copy_bytes(tx_plain, cmd, 2);
        Iso14443_3aError e =
            iso14443_3a_poller_send_standard_frame(poller, tx_plain, rx, FOXNFC_FWT);
        if(e != Iso14443_3aErrorWrongCrc || bit_buffer_get_size_bytes(rx) != 4) {
            iso14443_3a_poller_halt(poller);
            continue;
        }
        uint8_t ntb[4];
        bit_buffer_write_bytes(rx, ntb, 4);
        uint32_t nt = ((uint32_t)ntb[0] << 24) | ((uint32_t)ntb[1] << 16) |
                      ((uint32_t)ntb[2] << 8) | ntb[3];

        FoxNfcDsEntry* ent = NULL;
        for(int i = 0; i < (int)cfg.max_entries; i++) {
            if(ents[i].used && ents[i].nt == nt) {
                ent = &ents[i];
                break;
            }
        }
        if(ent) {
            ent->seen++;
            if(ent->seen > ctx->ds_topcount) ctx->ds_topcount = ent->seen;
        } else {
            for(int i = 0; i < (int)cfg.max_entries; i++) {
                if(!ents[i].used) {
                    ent = &ents[i];
                    ent->used = true;
                    ent->nt = nt;
                    ent->stage = -1;
                    ent->s1_tries = 0;
                    ent->s1_par = 0;
                    ent->nr = cfg.start_nr;
                    ent->seen = 1;
                    ctx->ds_distinct++;
                    if(ctx->ds_topcount < 1) ctx->ds_topcount = 1;
                    break;
                }
            }
        }
        if(!ent) {
            ctx->ds_skips++;
            iso14443_3a_poller_halt(poller);
            continue;
        }

        uint32_t nr_wire;
        uint8_t par_byte;
        if(ent->stage < 0) {
            nr_wire = ent->nr;
            par_byte = ent->s1_par;
        } else {
            nr_wire = ent->nrpfx | ((uint32_t)ent->stage << 5);
            par_byte = (uint8_t)(ent->fixed_lo3 | (ent->comb[ent->stage] << 3));
        }

        foxnfc_ds_build(tx, nr_wire, par_byte, cfg.par_invert);
        bit_buffer_reset(rx);
        e = iso14443_3a_poller_txrx_custom_parity(poller, tx, rx, cfg.fwt_us);
        size_t rsz = bit_buffer_get_size(rx);
        if(rsz > 0) {
            ctx->ds_resp++;
            ctx->ds_rbits = (uint16_t)rsz;
            ctx->ds_rerr = (int)e;
        }
        bool nack = (rsz == cfg.nack_bits) &&
                    (e == Iso14443_3aErrorNone || e == Iso14443_3aErrorWrongCrc ||
                     e == Iso14443_3aErrorCommunication);
        uint8_t nibble = nack ? (bit_buffer_get_byte(rx, 0) & 0x0f) : 0;
        if(nack) ctx->ds_nacks++;

        if(ent->stage < 0) {
            if(nack) {
                ent->nrpfx = ent->nr & 0xFFFFFF1Fu;
                ent->fixed_lo3 = par_byte & 0x07;
                for(int i = 0; i < 8; i++) ent->comb[i] = 0;
                ent->stage = 0;
            } else {
                ent->s1_par++;
                ent->s1_tries++;
                if(ent->s1_tries >= 256) {
                    ent->s1_tries = 0;
                    ent->s1_par = 0;
                    ent->nr += cfg.nr_step;
                }
            }
        } else {
            int c = ent->stage;
            if(nack) {
                ent->ks[c] = nibble ^ cfg.ks_xor;
                ent->parwin[c] = par_byte;
                ent->stage++;
                if(ent->stage >= 8) {
                    uint64_t par_info = 0, ks_info = 0;
                    for(int R = 0; R < 8; R++) {
                        par_info = (par_info << 8) | ent->parwin[R];
                        ks_info = (ks_info << 8) | (ent->ks[R] & 0x0f);
                    }
                    ctx->ds_nt = ent->nt;
                    ctx->ds_nrpfx = ent->nrpfx;
                    ctx->ds_par = par_info;
                    ctx->ds_ks = ks_info;
                    ctx->ds_done = true;
                }
            } else {
                ent->comb[c]++;
                if(ent->comb[c] >= cfg.max_comb) {
                    ent->stage = -1;
                    ent->s1_tries = 0;
                    ent->s1_par = 0;
                    ent->nr += cfg.nr_step;
                }
            }
        }
        if(ent->stage > ctx->ds_maxstage) ctx->ds_maxstage = ent->stage;
        ctx->ds_attempts_done = attempt + 1;
        iso14443_3a_poller_halt(poller);
    }

    bit_buffer_free(tx_plain);
    bit_buffer_free(tx);
    bit_buffer_free(rx);
    free(ents);
}

static void foxnfc_do_detect(NfcGenericInstance* poller, FoxNfcCtx* ctx) {
    Iso14443_3aData iso = {};
    if(iso14443_3a_poller_activate(poller, &iso) != Iso14443_3aErrorNone) {
        ctx->no_card = true;
        return;
    }
    ctx->ds_uid = iso14443_3a_get_cuid(&iso);
    ctx->ds_sak = iso14443_3a_get_sak(&iso);
    iso14443_3a_get_atqa(&iso, ctx->det_atqa);
    iso14443_3a_poller_halt(poller);
}

static bool foxnfc_isen_auth_first(
    NfcGenericInstance* poller,
    Crypto1* crypto,
    uint32_t cuid,
    uint8_t auth_cmd,
    uint8_t block,
    uint64_t key,
    BitBuffer* tx_plain,
    BitBuffer* tx_enc,
    BitBuffer* rx) {
    uint8_t cmd[2] = {auth_cmd, block};
    bit_buffer_copy_bytes(tx_plain, cmd, 2);
    Iso14443_3aError e = iso14443_3a_poller_send_standard_frame(poller, tx_plain, rx, FOXNFC_FWT);
    if(e != Iso14443_3aErrorWrongCrc) return false;
    if(bit_buffer_get_size_bytes(rx) != 4) return false;
    uint8_t nt[4];
    bit_buffer_write_bytes(rx, nt, 4);
    uint8_t nr[4];
    furi_hal_random_fill_buf(nr, 4);
    crypto1_encrypt_reader_nonce(crypto, key, cuid, nt, nr, tx_enc, false);
    e = iso14443_3a_poller_txrx_custom_parity(poller, tx_enc, rx, FOXNFC_FWT);
    if(e != Iso14443_3aErrorNone) return false;
    if(bit_buffer_get_size_bytes(rx) != 4) return false;
    crypto1_word(crypto, 0, 0);
    return true;
}

static bool foxnfc_isen_nested(
    NfcGenericInstance* poller,
    Crypto1* crypto,
    uint8_t cmd,
    uint8_t block,
    BitBuffer* tx_plain,
    BitBuffer* tx_enc,
    BitBuffer* rx,
    uint32_t* nt_enc_out,
    uint8_t* par4_out) {
    uint8_t c[2] = {cmd, block};
    bit_buffer_copy_bytes(tx_plain, c, 2);
    crypto1_encrypt(crypto, NULL, tx_plain, tx_enc);
    iso14443_3a_poller_txrx_custom_parity(poller, tx_enc, rx, FOXNFC_FWT);
    if(bit_buffer_get_size_bytes(rx) != 4) return false;
    uint8_t b[4];
    bit_buffer_write_bytes(rx, b, 4);
    *nt_enc_out = ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) |
                  (uint32_t)b[3];
    if(par4_out) {
        const uint8_t* par = bit_buffer_get_parity(rx);
        uint8_t p4 = 0;
        for(int j = 0; j < 4; j++) {
            uint8_t wire = (uint8_t)((par[0] >> j) & 1);
            uint8_t err = (uint8_t)(wire ^ nfc_util_odd_parity8(b[j]));
            p4 |= (uint8_t)(err << (3 - j));
        }
        *par4_out = p4;
    }
    return true;
}

static void foxnfc_do_isen(NfcGenericInstance* poller, FoxNfcCtx* ctx) {
    Iso14443_3aData iso = {};
    if(iso14443_3a_poller_activate(poller, &iso) != Iso14443_3aErrorNone) {
        ctx->no_card = true;
        return;
    }
    uint32_t cuid = iso14443_3a_get_cuid(&iso);
    iso14443_3a_poller_halt(poller);

    {
        char uline[40];
        snprintf(uline, sizeof(uline), "FOXNFC:ISEN:UID:%08lX\r\n", (unsigned long)cuid);
        foxnfc_send(ctx->pipe, uline);
    }

    MfClassicKey bdkey;
    for(int i = 0; i < 6; i++) bdkey.data[i] = (uint8_t)(ctx->key >> (8 * (5 - i)));

    Crypto1* crypto = crypto1_alloc();
    BitBuffer* tx_plain = bit_buffer_alloc(32);
    BitBuffer* tx_enc = bit_buffer_alloc(32);
    BitBuffer* rx = bit_buffer_alloc(32);

    uint32_t got = 0;
    char line[64];
    for(uint8_t sec = 0; sec < 16; sec++) {
        furi_delay_ms(1);
        uint8_t block = (uint8_t)(sec * 4);
        for(uint8_t kt = 0; kt < 2; kt++) {
            uint8_t bd_cmd = (uint8_t)(MF_CLASSIC_CMD_AUTH_KEY_A + kt + 4);
            uint8_t real_cmd = (uint8_t)(MF_CLASSIC_CMD_AUTH_KEY_A + kt);

            Iso14443_3aData iso_b = {};
            if(iso14443_3a_poller_activate(poller, &iso_b) != Iso14443_3aErrorNone) continue;
            crypto1_reset(crypto);
            if(!foxnfc_isen_auth_first(
                   poller, crypto, cuid, bd_cmd, block, ctx->key, tx_plain, tx_enc, rx)) {
                iso14443_3a_poller_halt(poller);
                continue;
            }
            uint32_t nt_enc_bd = 0;
            bool okb = foxnfc_isen_nested(
                poller, crypto, bd_cmd, block, tx_plain, tx_enc, rx, &nt_enc_bd, NULL);
            iso14443_3a_poller_halt(poller);
            if(!okb) continue;
            uint32_t nt = crypto1_decrypt_nt_enc(cuid, nt_enc_bd, bdkey);

            Iso14443_3aData iso_d = {};
            if(iso14443_3a_poller_activate(poller, &iso_d) != Iso14443_3aErrorNone) continue;
            crypto1_reset(crypto);
            if(!foxnfc_isen_auth_first(
                   poller, crypto, cuid, bd_cmd, block, ctx->key, tx_plain, tx_enc, rx)) {
                iso14443_3a_poller_halt(poller);
                continue;
            }
            uint32_t nt_enc = 0;
            uint8_t par4 = 0;
            bool okd = foxnfc_isen_nested(
                poller, crypto, real_cmd, block, tx_plain, tx_enc, rx, &nt_enc, &par4);
            iso14443_3a_poller_halt(poller);
            if(!okd) continue;

            int n = snprintf(
                line,
                sizeof(line),
                "FOXNFC:ISEN:%u:%u:%08lX:%08lX:%X\r\n",
                (unsigned)sec,
                (unsigned)kt,
                (unsigned long)nt,
                (unsigned long)nt_enc,
                (unsigned)(par4 & 0xF));
            if(n > 0) foxnfc_send(ctx->pipe, line);
            got++;
        }
    }

    crypto1_free(crypto);
    bit_buffer_free(tx_plain);
    bit_buffer_free(tx_enc);
    bit_buffer_free(rx);

    ctx->ds_distinct = got;
    ctx->ok = (got > 0);
}

static NfcCommand foxnfc_poller_cb(NfcGenericEventEx event, void* context) {
    FoxNfcCtx* ctx = context;
    NfcEvent* nfc_event = event.parent_event_data;
    if(nfc_event->type == NfcEventTypePollerReady) {
        if(ctx->op == FoxNfcOpDarkside) {
            foxnfc_do_darkside(event.poller, ctx);
        } else if(ctx->op == FoxNfcOpDetect) {
            foxnfc_do_detect(event.poller, ctx);
        } else if(ctx->op == FoxNfcOpIsen) {
            foxnfc_do_isen(event.poller, ctx);
        } else if(ctx->op == FoxNfcOpNWrite) {
            foxnfc_do_nwrite(event.poller, ctx);
        } else if(ctx->op == FoxNfcOpGen1a) {
            foxnfc_do_gen1a(event.poller, ctx);
        } else {
            foxnfc_do_op(event.poller, ctx);
        }
    }
    furi_semaphore_release(ctx->done);
    return NfcCommandStop;
}

static void foxnfc_send(PipeSide* pipe, const char* s) {
    pipe_send(pipe, s, strlen(s));
}

static void execute(PipeSide* pipe, FuriString* args, void* context) {
    UNUSED(context);

    FoxNfcCtx ctx = {0};
    FuriString* tok = furi_string_alloc();
    bool parsed = false;

    do {
        if(!args_read_string_and_trim(args, tok)) break;
        bool is_read = furi_string_equal_str(tok, "read");
        bool is_write = furi_string_equal_str(tok, "write");
        bool is_darkside = furi_string_equal_str(tok, "darkside");
        bool is_detect = furi_string_equal_str(tok, "detect");
        bool is_isen = furi_string_equal_str(tok, "isen");
        bool is_nwrite = furi_string_equal_str(tok, "nwrite");
        bool is_gen1a = furi_string_equal_str(tok, "gen1a");
        if(!is_read && !is_write && !is_darkside && !is_detect && !is_isen && !is_nwrite &&
           !is_gen1a)
            break;
        if(is_detect) {
            ctx.op = FoxNfcOpDetect;
            parsed = true;
            break;
        }
        if(is_isen) {
            ctx.op = FoxNfcOpIsen;
            if(!args_read_string_and_trim(args, tok)) break;
            uint8_t kb[6];
            if(!foxnfc_parse_hex(furi_string_get_cstr(tok), kb, 6)) break;
            ctx.key = 0;
            for(int i = 0; i < 6; i++) ctx.key = (ctx.key << 8) | kb[i];
            parsed = true;
            break;
        }
        if(is_nwrite || is_gen1a) {
            ctx.op = is_nwrite ? FoxNfcOpNWrite : FoxNfcOpGen1a;
            if(!args_read_string_and_trim(args, tok)) break;
            int pg = atoi(furi_string_get_cstr(tok));
            if(pg < 0 || pg > 255) break;
            ctx.block = (uint8_t)pg;
            if(!args_read_string_and_trim(args, tok)) break;
            size_t dn = is_nwrite ? 4 : 16;
            if(!foxnfc_parse_hex(furi_string_get_cstr(tok), ctx.wdata, dn)) break;
            parsed = true;
            break;
        }
        ctx.op = is_read ? FoxNfcOpRead : (is_write ? FoxNfcOpWrite : FoxNfcOpDarkside);

        if(!args_read_string_and_trim(args, tok)) break;
        int blk = atoi(furi_string_get_cstr(tok));
        if(blk < 0 || blk > 255) break;
        ctx.block = (uint8_t)blk;

        if(!args_read_string_and_trim(args, tok)) break;
        if(furi_string_equal_str(tok, "A"))
            ctx.auth_cmd = MF_CLASSIC_CMD_AUTH_KEY_A;
        else if(furi_string_equal_str(tok, "B"))
            ctx.auth_cmd = MF_CLASSIC_CMD_AUTH_KEY_B;
        else
            break;

        if(ctx.op == FoxNfcOpDarkside) {
            foxnfc_ds_load_cfg(&ctx.ds_cfg);
            bool first = true;
            while(args_read_string_and_trim(args, tok)) {
                const char* t = furi_string_get_cstr(tok);
                if(first && !strchr(t, '=')) {
                    uint8_t sn[4];
                    if(foxnfc_parse_hex(t, sn, 4))
                        ctx.ds_cfg.start_nr = ((uint32_t)sn[0] << 24) | ((uint32_t)sn[1] << 16) |
                                              ((uint32_t)sn[2] << 8) | sn[3];
                } else {
                    char kv[48];
                    strncpy(kv, t, sizeof(kv) - 1);
                    kv[sizeof(kv) - 1] = '\0';
                    char* eq = strchr(kv, '=');
                    if(eq) {
                        *eq = '\0';
                        foxnfc_ds_cfg_set(&ctx.ds_cfg, kv, eq + 1);
                    }
                }
                first = false;
            }
            foxnfc_ds_clamp(&ctx.ds_cfg);
            parsed = true;
            break;
        }

        if(!args_read_string_and_trim(args, tok)) break;
        uint8_t kb[6];
        if(!foxnfc_parse_hex(furi_string_get_cstr(tok), kb, 6)) break;
        ctx.key = 0;
        for(int i = 0; i < 6; i++) ctx.key = (ctx.key << 8) | kb[i];

        if(ctx.op == FoxNfcOpWrite) {
            if(!args_read_string_and_trim(args, tok)) break;
            if(!foxnfc_parse_hex(furi_string_get_cstr(tok), ctx.wdata, 16)) break;
        }
        parsed = true;
    } while(false);
    furi_string_free(tok);

    if(!parsed) {
        foxnfc_send(
            pipe,
            "FOXNFC:ERR:USAGE\r\n"
            "usage: foxnfc read <block> <A|B> <key12hex>\r\n"
            "       foxnfc write <block> <A|B> <key12hex> <data32hex>\r\n"
            "       foxnfc nwrite <page> <data8hex>\r\n"
            "       foxnfc gen1a <block> <data32hex>\r\n"
            "       foxnfc darkside <block> <A|B> [startnr8hex]\r\n"
            "       foxnfc detect\r\n"
            "       foxnfc isen <backdoorkey12hex>\r\n");
        return;
    }

    ctx.pipe = pipe;
    ctx.nfc = nfc_alloc();
    ctx.done = furi_semaphore_alloc(1, 0);
    ctx.poller = nfc_poller_alloc(ctx.nfc, NfcProtocolIso14443_3a);
    nfc_poller_start_ex(ctx.poller, foxnfc_poller_cb, &ctx);
    furi_semaphore_acquire(ctx.done, FuriWaitForever);
    nfc_poller_stop(ctx.poller);
    nfc_poller_free(ctx.poller);
    furi_semaphore_free(ctx.done);
    nfc_free(ctx.nfc);

    if(ctx.op == FoxNfcOpIsen) {
        if(ctx.no_card) {
            foxnfc_send(pipe, "FOXNFC:ERR:NOCARD\r\n");
        } else {
            char out[48];
            snprintf(out, sizeof(out), "FOXNFC:ISEN:DONE:%lu\r\n", (unsigned long)ctx.ds_distinct);
            foxnfc_send(pipe, out);
        }
    } else if(ctx.op == FoxNfcOpDetect) {
        if(ctx.no_card) {
            foxnfc_send(pipe, "FOXNFC:ERR:NOCARD\r\n");
        } else {
            char out[80];
            snprintf(
                out,
                sizeof(out),
                "FOXNFC:DETECT:%08lX:%02X:%02X%02X\r\n",
                (unsigned long)ctx.ds_uid,
                ctx.ds_sak,
                ctx.det_atqa[0],
                ctx.det_atqa[1]);
            foxnfc_send(pipe, out);
        }
    } else if(ctx.op == FoxNfcOpDarkside) {
        if(ctx.no_card) {
            foxnfc_send(pipe, "FOXNFC:ERR:NOCARD\r\n");
        } else if(!ctx.ds_done) {
            char out[128];
            snprintf(
                out,
                sizeof(out),
                "FOXNFC:DSFAIL:att=%lu:nts=%lu:top=%lu:nack=%lu:stage=%d:skip=%lu:resp=%lu:rbits=%u:rerr=%d:sak=%02X\r\n",
                (unsigned long)ctx.ds_attempts_done,
                (unsigned long)ctx.ds_distinct,
                (unsigned long)ctx.ds_topcount,
                (unsigned long)ctx.ds_nacks,
                (int)ctx.ds_maxstage,
                (unsigned long)ctx.ds_skips,
                (unsigned long)ctx.ds_resp,
                (unsigned)ctx.ds_rbits,
                ctx.ds_rerr,
                ctx.ds_sak);
            foxnfc_send(pipe, out);
        } else {
            char out[96];
            snprintf(
                out,
                sizeof(out),
                "FOXNFC:DARKSIDE:%08lX:%08lX:%08lX:%08lX%08lX:%08lX%08lX\r\n",
                (unsigned long)ctx.ds_uid,
                (unsigned long)ctx.ds_nt,
                (unsigned long)ctx.ds_nrpfx,
                (unsigned long)(ctx.ds_par >> 32),
                (unsigned long)(ctx.ds_par & 0xFFFFFFFFUL),
                (unsigned long)(ctx.ds_ks >> 32),
                (unsigned long)(ctx.ds_ks & 0xFFFFFFFFUL));
            foxnfc_send(pipe, out);
        }
    } else if(ctx.no_card) {
        foxnfc_send(pipe, "FOXNFC:ERR:NOCARD\r\n");
    } else if(ctx.fail_auth) {
        foxnfc_send(pipe, "FOXNFC:ERR:AUTH\r\n");
    } else if(!ctx.ok) {
        foxnfc_send(pipe, "FOXNFC:ERR:OP\r\n");
    } else if(ctx.op == FoxNfcOpRead) {
        char out[64];
        int p = snprintf(out, sizeof(out), "FOXNFC:READ:");
        for(int i = 0; i < 16; i++) p += snprintf(out + p, sizeof(out) - p, "%02X", ctx.rdata[i]);
        snprintf(out + p, sizeof(out) - p, "\r\n");
        foxnfc_send(pipe, out);
    } else if(ctx.op == FoxNfcOpNWrite) {
        foxnfc_send(pipe, "FOXNFC:NWRITE:OK\r\n");
    } else if(ctx.op == FoxNfcOpGen1a) {
        foxnfc_send(pipe, "FOXNFC:GEN1A:OK\r\n");
    } else {
        foxnfc_send(pipe, "FOXNFC:WRITE:OK\r\n");
    }
}

CLI_COMMAND_INTERFACE(foxnfc, execute, CliCommandFlagParallelSafe, 4096, CLI_APPID);
