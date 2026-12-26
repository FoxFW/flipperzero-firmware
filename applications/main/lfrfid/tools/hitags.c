#include "hitags.h"

#include <furi.h>
#include <furi_hal_rfid.h>
#include <lib/bit_lib/bit_lib.h>

#define TAG "HitagS"

#define HITAGS_GAP_US     64
#define HITAGS_BIT0_ON_US 96
#define HITAGS_BIT1_ON_US 160

#define HITAGS_CMD_UID_REQ_ADV 0xC8
#define HITAGS_CMD_SELECT      0x00
#define HITAGS_CMD_WRITE_PAGE  0x80

#define HITAGS_82XX_AUTH_PAGE 0x40
static const uint8_t hitags_82xx_password[LFRFID_HITAGS_PAGE_SIZE] = {0xBB, 0xDD, 0x33, 0x99};

#define HITAGS_EM_PAGE0 4
#define HITAGS_EM_PAGE1 5

#define HITAGS_UID_BITS (LFRFID_HITAGS_UID_SIZE * 8)
#define HITAGS_SOF_BITS 3

#define HITAGS_CELL_US         512

#define HITAGS_CELL_TOL_US     64
#define HITAGS_CELL_MAX        10
#define HITAGS_MAX_TRAILING    2
#define HITAGS_MIN_ZEROS       6
#define HITAGS_MAX_GUESS_BITS  6
#define HITAGS_REANCHOR_EVERY  8
#define HITAGS_AC_SEQ_K        16
#define HITAGS_VERIFY_MIN_BITS 8
#define HITAGS_VERIFY_MIN_EDGE 2

#define HITAGS_WIN_UID_MS 26
#define HITAGS_WIN_AC_MS  14

#define HITAGS_POWERDOWN_MS 10
#define HITAGS_TSWITCH_US   2800

#define HITAGS_RECOVER_MS 25

#define HITAGS_SETTLE_MS       450
#define HITAGS_SETTLE_SLICE_MS 50
#define HITAGS_ATTEMPTS        4

#define HITAGS_MAX_EDGES 192

#define HITAGS_FRAME_BYTES 8

typedef struct {
    uint8_t bits[HITAGS_FRAME_BYTES];
    size_t span;
    size_t edges;
    size_t frame_bits;
    bool truncated;
} HitagSInterior;

typedef struct {
    uint32_t now;
    uint32_t edge[HITAGS_MAX_EDGES];
    volatile uint16_t count;
    volatile bool rebased;
    volatile bool overflowed;
} HitagSCapture;

typedef enum {
    HitagSVerifyProven,
    HitagSVerifyInconclusive,
    HitagSVerifyRefused,
} HitagSVerify;

static HitagSCapture* s_capture;
static HitagSAbortCallback s_abort;
static void* s_abort_context;

static bool hitags_aborted(void) {
    return s_abort != NULL && s_abort(s_abort_context);
}

static void hitags_put_bits(uint8_t* buf, size_t* pos, uint8_t value, uint8_t nbits) {
    furi_check(nbits <= 8);
    bit_lib_copy_bits(buf, *pos, nbits, &value, 0);
    *pos += nbits;
}

static uint8_t hitags_crc8(const uint8_t* buf, size_t bitsize) {
    uint8_t crc = 0xFF;
    for(size_t i = 0; i < bitsize; i++) {
        uint8_t msb = (crc >> 7) & 1;
        crc <<= 1;
        if(msb ^ (bit_lib_get_bit(buf, i) ? 1 : 0)) crc ^= 0x1D;
    }
    return crc;
}

static size_t hitags_build_uid_request(uint8_t* tx) {
    size_t pos = 0;
    hitags_put_bits(tx, &pos, HITAGS_CMD_UID_REQ_ADV, 5);
    return pos;
}

static size_t hitags_build_ac_sequence(uint8_t* tx, const uint8_t* uid, size_t k) {
    furi_check(k > 0 && k < HITAGS_UID_BITS);
    size_t pos = 0;
    hitags_put_bits(tx, &pos, (uint8_t)(k << 3), 5);
    bit_lib_copy_bits(tx, pos, k, uid, 0);
    pos += k;
    hitags_put_bits(tx, &pos, hitags_crc8(tx, pos), 8);
    return pos;
}

static size_t hitags_build_select(uint8_t* tx, const uint8_t* uid) {
    size_t pos = 0;
    hitags_put_bits(tx, &pos, HITAGS_CMD_SELECT, 5);
    bit_lib_copy_bits(tx, pos, HITAGS_UID_BITS, uid, 0);
    pos += HITAGS_UID_BITS;
    hitags_put_bits(tx, &pos, hitags_crc8(tx, pos), 8);
    return pos;
}

static size_t hitags_build_write_page(uint8_t* tx, uint8_t page) {
    size_t pos = 0;
    hitags_put_bits(tx, &pos, HITAGS_CMD_WRITE_PAGE, 4);
    hitags_put_bits(tx, &pos, page, 8);
    hitags_put_bits(tx, &pos, hitags_crc8(tx, pos), 8);
    return pos;
}

static size_t hitags_build_write_data(uint8_t* tx, const uint8_t* data) {
    size_t pos = 0;
    bit_lib_copy_bits(tx, pos, LFRFID_HITAGS_PAGE_SIZE * 8, data, 0);
    pos += LFRFID_HITAGS_PAGE_SIZE * 8;
    hitags_put_bits(tx, &pos, hitags_crc8(tx, pos), 8);
    return pos;
}

static void hitags_gap(void) {
    furi_hal_rfid_tim_read_pause();
    furi_delay_us(HITAGS_GAP_US);
    furi_hal_rfid_tim_read_continue();
}

static void hitags_send_bit(bool one) {
    hitags_gap();
    furi_delay_us(one ? HITAGS_BIT1_ON_US : HITAGS_BIT0_ON_US);
}

static void hitags_send_frame(const uint8_t* tx, size_t nbits) {
    for(size_t i = 0; i < nbits; i++) {
        hitags_send_bit(bit_lib_get_bit(tx, i));
    }
    hitags_gap();
}

static void hitags_capture_callback(bool level, uint32_t duration, void* context) {
    UNUSED(context);

    if(s_capture->rebased) {
        if(level) return;
        s_capture->now = 0;
        s_capture->rebased = false;
        return;
    }

    if(level) {
        uint16_t count = s_capture->count;
        if(count < HITAGS_MAX_EDGES) {
            s_capture->edge[count] = s_capture->now + duration;

            __DMB();
            s_capture->count = count + 1;
        } else {
            s_capture->overflowed = true;
        }
    } else {
        s_capture->now += duration;
    }
}

static void hitags_capture_rebase(void) {
    s_capture->count = 0;
    s_capture->now = 0;
    s_capture->overflowed = false;
    __DMB();
    s_capture->rebased = true;
}

static void hitags_tx_warm(const uint8_t* tx, size_t nbits) {
    FURI_CRITICAL_ENTER();
    hitags_send_frame(tx, nbits);
    hitags_capture_rebase();
    FURI_CRITICAL_EXIT();
}

static void hitags_tx_cold(const uint8_t* tx, size_t nbits) {
    furi_hal_rfid_tim_read_pause();
    furi_delay_ms(HITAGS_POWERDOWN_MS);

    FURI_CRITICAL_ENTER();
    furi_hal_rfid_tim_read_continue();
    furi_delay_us(HITAGS_TSWITCH_US);
    hitags_send_frame(tx, nbits);
    hitags_capture_rebase();
    FURI_CRITICAL_EXIT();
}

static bool hitags_decode_frame(size_t payload_bits, size_t min_edges, HitagSInterior* out) {
    const size_t total = HITAGS_SOF_BITS + payload_bits;
    const uint16_t count = s_capture->count;

    furi_check(total <= sizeof(out->bits) * 8);

    *out = (HitagSInterior){.frame_bits = total};
    memset(out->bits, 0xFF, sizeof(out->bits));

    if(count == 0) return false;

    bit_lib_set_bit(out->bits, 0, false);
    size_t position = 0;

    uint16_t i = 1;
    for(; i < count; i++) {
        uint32_t delta = s_capture->edge[i] - s_capture->edge[i - 1];
        uint32_t cells = (delta + HITAGS_CELL_US / 2) / HITAGS_CELL_US;
        uint32_t error = (delta > cells * HITAGS_CELL_US) ? delta - cells * HITAGS_CELL_US :
                                                            cells * HITAGS_CELL_US - delta;

        if(cells < 1 || error > HITAGS_CELL_TOL_US) break;
        if(cells > HITAGS_CELL_MAX) break;
        if(position + cells + HITAGS_SOF_BITS >= total) break;

        position += cells;
        bit_lib_set_bit(out->bits, position, false);
    }

    out->edges = i;
    if(out->edges < min_edges) return false;

    if((size_t)(count - i) > HITAGS_MAX_TRAILING) return false;

    out->span = position + 1;
    out->truncated = (count - i) > 0;
    return true;
}

static size_t hitags_lead_max(const HitagSInterior* interior) {
    furi_check(interior->span <= interior->frame_bits);
    return interior->frame_bits - interior->span;
}

static void hitags_place(const HitagSInterior* interior, size_t lead, uint8_t* frame) {
    memset(frame, 0xFF, HITAGS_FRAME_BYTES);
    bit_lib_copy_bits(frame, lead, interior->span, interior->bits, 0);
}

static bool hitags_read_uid_frame(HitagSInterior* out) {
    uint8_t tx[1] = {0};
    size_t nbits = hitags_build_uid_request(tx);

    hitags_tx_cold(tx, nbits);
    furi_delay_ms(HITAGS_RECOVER_MS);
    hitags_tx_warm(tx, nbits);
    furi_delay_ms(HITAGS_WIN_UID_MS);

    if(!hitags_decode_frame(HITAGS_UID_BITS, HITAGS_MIN_ZEROS, out)) return false;

    FURI_LOG_D(
        TAG,
        "%u cells / %u edges observed, %u alignments to try%s",
        (unsigned)out->span,
        (unsigned)out->edges,
        (unsigned)(hitags_lead_max(out) - HITAGS_SOF_BITS + 1),
        out->truncated ? " (run ended early)" : "");
    return true;
}

static size_t hitags_tail_zeros(const uint8_t* uid, size_t k) {
    size_t zeros = 0;
    for(size_t i = k; i < HITAGS_UID_BITS; i++) {
        if(!bit_lib_get_bit(uid, i)) zeros++;
    }
    return zeros;
}

static bool hitags_reply_matches(const HitagSInterior* reply, const uint8_t* uid, size_t k) {

    uint8_t expected[HITAGS_FRAME_BYTES];
    memset(expected, 0xFF, sizeof(expected));
    bit_lib_copy_bits(expected, HITAGS_SOF_BITS, HITAGS_UID_BITS - k, uid, k);

    const size_t lead_max = hitags_lead_max(reply);
    for(size_t lead = HITAGS_SOF_BITS; lead <= lead_max; lead++) {
        bool match = true;
        for(size_t i = 0; i < reply->span && match; i++) {
            match = bit_lib_get_bit(reply->bits, i) == bit_lib_get_bit(expected, lead + i);
        }
        if(match) return true;
    }
    return false;
}

static HitagSVerify hitags_verify_prefix(const uint8_t* uid, size_t k) {
    uint8_t tx[8] = {0};
    size_t nbits = hitags_build_ac_sequence(tx, uid, k);

    hitags_tx_warm(tx, nbits);
    furi_delay_ms(HITAGS_WIN_AC_MS);

    const size_t tail_bits = HITAGS_UID_BITS - k;
    HitagSInterior reply = {0};
    if(!hitags_decode_frame(tail_bits, HITAGS_VERIFY_MIN_EDGE, &reply)) {
        return HitagSVerifyInconclusive;
    }
    if(reply.span < HITAGS_VERIFY_MIN_BITS) return HitagSVerifyInconclusive;

    return hitags_reply_matches(&reply, uid, k) ? HitagSVerifyProven : HitagSVerifyRefused;
}

static bool hitags_verify_uid(const uint8_t* uid) {
    return hitags_verify_prefix(uid, HITAGS_AC_SEQ_K) == HitagSVerifyProven;
}

static void hitags_reanchor(void) {
    uint8_t tx[1] = {0};
    size_t nbits = hitags_build_uid_request(tx);
    hitags_tx_warm(tx, nbits);
    furi_delay_ms(HITAGS_WIN_UID_MS);
}

static size_t hitags_prove_prefix(const uint8_t* uid) {
    static const size_t k_walk[] = {22};
    size_t proven = HITAGS_AC_SEQ_K;

    for(size_t i = 0; i < COUNT_OF(k_walk); i++) {
        if(hitags_aborted()) break;
        if(hitags_tail_zeros(uid, k_walk[i]) < HITAGS_VERIFY_MIN_EDGE) continue;

        hitags_reanchor();
        const HitagSVerify result = hitags_verify_prefix(uid, k_walk[i]);
        if(result == HitagSVerifyRefused) {
            FURI_LOG_W(
                TAG, "k=%u refused after k=%u proven", (unsigned)k_walk[i], (unsigned)proven);
            return 0;
        }

        if(result == HitagSVerifyProven) proven = k_walk[i];
    }
    return proven;
}

static bool hitags_resolve_candidate(const HitagSInterior* interior, uint8_t* winner) {

    const size_t lead_max =
        MIN(hitags_lead_max(interior), (size_t)(HITAGS_SOF_BITS + HITAGS_MAX_GUESS_BITS));
    uint32_t hits = 0;
    uint32_t tried = 0;

    for(size_t lead = HITAGS_SOF_BITS; lead <= lead_max; lead++) {

        const size_t guessed = lead - HITAGS_SOF_BITS;

        uint8_t frame[HITAGS_FRAME_BYTES];
        hitags_place(interior, lead, frame);

        uint8_t base[LFRFID_HITAGS_UID_SIZE];
        bit_lib_copy_bits(base, 0, HITAGS_UID_BITS, frame, HITAGS_SOF_BITS);

        for(uint32_t combination = 0; combination < (1u << guessed); combination++) {
            if(hitags_aborted()) return false;

            uint8_t candidate[LFRFID_HITAGS_UID_SIZE];
            memcpy(candidate, base, sizeof(candidate));
            for(size_t bit = 0; bit < guessed; bit++) {
                bit_lib_set_bit(candidate, bit, (combination >> (guessed - 1 - bit)) & 1);
            }

            if((tried % HITAGS_REANCHOR_EVERY) == 0) hitags_reanchor();

            tried++;
            if(!hitags_verify_uid(candidate)) continue;
            hits++;
            memcpy(winner, candidate, LFRFID_HITAGS_UID_SIZE);
        }
    }

    if(hits != 1) {
        FURI_LOG_W(
            TAG,
            "%lu of %lu candidates answered - not selecting",
            (unsigned long)hits,
            (unsigned long)tried);
        return false;
    }

    hitags_reanchor();
    uint8_t control[LFRFID_HITAGS_UID_SIZE];
    memcpy(control, winner, LFRFID_HITAGS_UID_SIZE);
    bit_lib_set_bit(control, HITAGS_AC_SEQ_K - 1, !bit_lib_get_bit(control, HITAGS_AC_SEQ_K - 1));
    if(hitags_verify_uid(control)) {
        FURI_LOG_W(TAG, "negative control answered - field is chattering, discarding");
        return false;
    }

    hitags_reanchor();
    if(!hitags_verify_uid(winner)) {
        FURI_LOG_W(TAG, "winner went quiet - the control proved nothing, discarding");
        return false;
    }

    return hitags_prove_prefix(winner) != 0;
}

#define HITAGS_CHARGE_US          3000
#define HITAGS_WAIT_UIDRESP_MS    24
#define HITAGS_WAIT_SELECT_MS     20
#define HITAGS_WAIT_WRITECMD_MS   12
#define HITAGS_WAIT_WRITEDATA_US  32000

#define HITAGS_WRITE_POWERDOWN_MS 20
#define HITAGS_WRITE_RESET_MS     100

static void hitags_tx_blind(const uint8_t* tx, size_t nbits, uint32_t wait_ms) {
    FURI_CRITICAL_ENTER();
    hitags_send_frame(tx, nbits);
    FURI_CRITICAL_EXIT();
    furi_delay_ms(wait_ms);
}

static void hitags_tx_write_page(uint8_t page, const uint8_t* data, bool programs) {
    uint8_t tx[HITAGS_FRAME_BYTES] = {0};
    size_t bits = hitags_build_write_page(tx, page);
    hitags_tx_blind(tx, bits, HITAGS_WAIT_WRITECMD_MS);

    memset(tx, 0, sizeof(tx));
    bits = hitags_build_write_data(tx, data);
    if(!programs) {
        hitags_tx_blind(tx, bits, HITAGS_WAIT_WRITECMD_MS);
        return;
    }

    FURI_CRITICAL_ENTER();
    hitags_send_frame(tx, bits);
    FURI_CRITICAL_EXIT();
    furi_delay_us(HITAGS_WAIT_WRITEDATA_US);
}

static void hitags_write_one_page(uint8_t page, const uint8_t* pagedata, const uint8_t* uid) {
    uint8_t tx[HITAGS_FRAME_BYTES] = {0};
    size_t bits = hitags_build_uid_request(tx);

    furi_delay_ms(HITAGS_WRITE_RESET_MS);

    FURI_CRITICAL_ENTER();
    furi_hal_rfid_tim_read_start(125000, 0.5);
    furi_delay_us(HITAGS_CHARGE_US);
    hitags_send_frame(tx, bits);
    FURI_CRITICAL_EXIT();
    furi_delay_ms(HITAGS_WAIT_UIDRESP_MS);

    memset(tx, 0, sizeof(tx));
    bits = hitags_build_select(tx, uid);
    hitags_tx_blind(tx, bits, HITAGS_WAIT_SELECT_MS);

    hitags_tx_write_page(HITAGS_82XX_AUTH_PAGE, hitags_82xx_password, false);
    hitags_tx_write_page(page, pagedata, true);

    furi_hal_rfid_tim_read_stop();
    furi_hal_rfid_pins_reset();
    furi_delay_ms(HITAGS_WRITE_POWERDOWN_MS);
}

bool hitags_read_uid(uint8_t* uid, HitagSAbortCallback abort, void* context) {
    furi_check(uid);

    furi_check(s_capture == NULL);

    s_capture = malloc(sizeof(HitagSCapture));
    s_abort = abort;
    s_abort_context = context;
    hitags_capture_rebase();

    furi_hal_rfid_tim_read_start(125000, 0.5);
    furi_hal_rfid_tim_read_capture_start(hitags_capture_callback, NULL);
    for(uint32_t elapsed = 0; elapsed < HITAGS_SETTLE_MS; elapsed += HITAGS_SETTLE_SLICE_MS) {
        if(hitags_aborted()) break;
        furi_delay_ms(HITAGS_SETTLE_SLICE_MS);
    }

    uint8_t winner[LFRFID_HITAGS_UID_SIZE] = {0};
    bool found = false;
    bool saw_reply = false;
    for(uint8_t attempt = 0; attempt < HITAGS_ATTEMPTS && !found; attempt++) {
        if(hitags_aborted()) break;

        HitagSInterior interior;
        if(!hitags_read_uid_frame(&interior)) {

            if(s_capture->count >= HITAGS_MIN_ZEROS) saw_reply = true;
            continue;
        }
        saw_reply = true;
        found = hitags_resolve_candidate(&interior, winner);
    }

    const bool aborted = hitags_aborted();

    furi_hal_rfid_tim_read_capture_stop();
    furi_hal_rfid_tim_read_stop();
    furi_hal_rfid_pins_reset();

    free(s_capture);
    s_capture = NULL;
    s_abort = NULL;
    s_abort_context = NULL;

    if(found) {
        memcpy(uid, winner, LFRFID_HITAGS_UID_SIZE);
        FURI_LOG_I(TAG, "UID %02X%02X%02X%02X confirmed", uid[0], uid[1], uid[2], uid[3]);
    } else if(!aborted) {

        FURI_LOG_W(
            TAG,
            "no UID confirmed in %u attempts (%s)",
            HITAGS_ATTEMPTS,
            saw_reply ? "a tag is modulating but did not answer" : "nothing in the field");
    }
    return found;
}

void hitags_write(const LFRFIDHitagS* data, const uint8_t* uid) {
    furi_check(data);
    furi_check(uid);

    FURI_LOG_I(TAG, "writing EM pages of %02X%02X%02X%02X", uid[0], uid[1], uid[2], uid[3]);

    hitags_write_one_page(HITAGS_EM_PAGE0, data->page4, uid);
    hitags_write_one_page(HITAGS_EM_PAGE1, data->page5, uid);
}
