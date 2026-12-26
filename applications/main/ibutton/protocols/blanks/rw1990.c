#include "rw1990.h"

#include <furi.h>
#include <bit_lib/bit_lib.h>
#include <string.h>

#define TAG "RW1990"

#define RW1990_1_CMD_WRITE_RECORD_FLAG 0xD1
#define RW1990_1_CMD_READ_RECORD_FLAG  0xB5
#define RW1990_1_CMD_WRITE_ROM         0xD5

#define RW1990_2_CMD_WRITE_RECORD_FLAG 0x1D
#define RW1990_2_CMD_READ_RECORD_FLAG  0x1E
#define RW1990_2_CMD_WRITE_ROM         0xD5

#define DS1990_CMD_READ_ROM 0x33

#define RW1990_UNLOCK_US      5000
#define RW1990_BIT_PROGRAM_US 5000
#define RW1990_LOCK_US        10000

#define RW1990_LOW_POWER_REST_MS     25
#define RW1990_LOW_POWER_REST_MAX_MS 200
#define RW1990_LOW_POWER_KEPT_BIT_US 1000
#define RW1990_LOW_POWER_WATCH_US    200
#define RW1990_LOW_POWER_PASSES_MAX  32
#define RW1990_LOW_POWER_STALLED_MAX 8

typedef void (*Rw1990Transaction)(OneWireHost* host);

static void rw1990_write_byte(OneWireHost* host, uint8_t value) {
    for(uint8_t bitMask = 0x01; bitMask; bitMask <<= 1) {
        onewire_host_write_bit(host, (bool)(bitMask & value));
        furi_delay_us(RW1990_BIT_PROGRAM_US);
    }
}

static bool rw1990_v1_write_bit_watched(OneWireHost* host, bool bit, uint32_t watch_us) {
    FURI_CRITICAL_ENTER();

    onewire_host_write_bit(host, !bit);
    const bool blank_reset = onewire_host_wait_for_low(host, watch_us);

    FURI_CRITICAL_EXIT();

    return !blank_reset;
}

bool rw1990_read_rom(OneWireHost* host, uint8_t* rom, size_t size) {
    furi_check(size <= IBUTTON_BLANK_ROM_SIZE);

    FURI_CRITICAL_ENTER();

    const bool present = onewire_host_reset(host);
    if(present) {
        onewire_host_write(host, DS1990_CMD_READ_ROM);
        onewire_host_read_bytes(host, rom, size);
    }

    FURI_CRITICAL_EXIT();

    return present;
}

static bool rw1990_read_and_compare(OneWireHost* host, const uint8_t* data, size_t data_size) {
    uint8_t rom[IBUTTON_BLANK_ROM_SIZE];

    return rw1990_read_rom(host, rom, data_size) && memcmp(rom, data, data_size) == 0;
}

static void rw1990_v1_unlock(OneWireHost* host) {
    onewire_host_reset(host);
    onewire_host_write(host, RW1990_1_CMD_WRITE_RECORD_FLAG);
    furi_delay_us(10);

    onewire_host_write_bit(host, false);
}

static void rw1990_v1_open_rom_write(OneWireHost* host) {
    onewire_host_reset(host);
    onewire_host_write(host, RW1990_1_CMD_WRITE_ROM);
}

static void rw1990_v1_lock(OneWireHost* host) {
    onewire_host_write(host, RW1990_1_CMD_WRITE_RECORD_FLAG);

    onewire_host_write_bit(host, true);
}

static bool rw1990_write_v1_standard(OneWireHost* host, const uint8_t* data, size_t data_size) {
    onewire_host_set_timings_default(host);

    rw1990_v1_unlock(host);
    furi_delay_us(RW1990_UNLOCK_US);

    rw1990_v1_open_rom_write(host);

    for(size_t i = 0; i < data_size; ++i) {
        for(uint8_t mask = 0x01; mask; mask <<= 1) {
            if(!rw1990_v1_write_bit_watched(host, data[i] & mask, RW1990_BIT_PROGRAM_US)) {
                return false;
            }
        }
        furi_delay_us(30000);
    }

    rw1990_v1_lock(host);
    furi_delay_us(RW1990_LOCK_US);

    return true;
}

static void rw1990_masked(OneWireHost* host, Rw1990Transaction transaction) {
    FURI_CRITICAL_ENTER();
    transaction(host);
    FURI_CRITICAL_EXIT();
}

static size_t rw1990_bits_to_change(const uint8_t* rom, const uint8_t* data, size_t size) {
    size_t bits = 0;

    for(size_t i = 0; i < size; ++i) {
        bits += bit_lib_get_bit_count(rom[i] ^ data[i]);
    }

    return bits;
}

static bool rw1990_low_power_pass(
    OneWireHost* host,
    const uint8_t* data,
    const uint8_t* rom,
    size_t data_size,
    const iButtonWriteTargetContext* write_ctx) {
    rw1990_masked(host, rw1990_v1_unlock);
    furi_delay_ms(RW1990_UNLOCK_US / 1000);

    rw1990_masked(host, rw1990_v1_open_rom_write);

    for(size_t i = 0; i < data_size; ++i) {
        const uint8_t changed = data[i] ^ rom[i];

        for(uint8_t mask = 0x01; mask; mask <<= 1) {
            if(!rw1990_v1_write_bit_watched(host, data[i] & mask, RW1990_LOW_POWER_WATCH_US)) {
                return false;
            }

            if(changed & mask) {
                furi_delay_ms(RW1990_LOW_POWER_REST_MS);
            } else {
                furi_delay_us(RW1990_LOW_POWER_KEPT_BIT_US);
            }

            if(ibutton_blank_write_aborted(write_ctx)) return false;
        }
    }

    rw1990_masked(host, rw1990_v1_lock);
    furi_delay_ms(RW1990_LOCK_US / 1000);

    return true;
}

static bool rw1990_read_rom_steady(OneWireHost* host, uint8_t* rom, size_t size) {
    return rw1990_read_rom(host, rom, size) && rw1990_read_and_compare(host, rom, size);
}

static bool rw1990_low_power_read(
    OneWireHost* host,
    uint8_t* rom,
    size_t size,
    bool blank_reset,
    const iButtonWriteTargetContext* write_ctx) {
    if(!blank_reset && rw1990_read_rom_steady(host, rom, size)) return true;

    for(uint32_t rest = RW1990_LOW_POWER_REST_MS; rest <= RW1990_LOW_POWER_REST_MAX_MS;
        rest *= 2) {
        if(!ibutton_blank_write_delay(write_ctx, rest)) return false;
        if(rw1990_read_rom_steady(host, rom, size)) return true;
    }

    return false;
}

static iButtonBlankWriteResult rw1990_write_v1_low_power(
    OneWireHost* host,
    const uint8_t* data,
    size_t data_size,
    const iButtonWriteTargetContext* write_ctx) {
    uint8_t rom[IBUTTON_BLANK_ROM_SIZE];
    size_t left = SIZE_MAX;
    size_t fewest_left = SIZE_MAX;
    bool took_bits = false;
    uint8_t stalled = 0;
    uint8_t pass = 0;
    bool blank_reset = true;
    const char* stop;

    onewire_host_set_timings_short_write_0(host);

    for(;; ++pass) {
        if(!rw1990_low_power_read(host, rom, data_size, blank_reset, write_ctx)) {
            stop = ibutton_blank_write_aborted(write_ctx) ? "aborted" : "no steady answer";
            if(pass > 0) took_bits = true;
            break;
        }

        left = rw1990_bits_to_change(rom, data, data_size);

        if(left == 0) {
            stop = "done";
            break;
        }
        if(ibutton_blank_write_aborted(write_ctx)) {
            stop = "aborted";
            break;
        }
        if(pass >= RW1990_LOW_POWER_PASSES_MAX) {
            stop = "pass limit";
            break;
        }

        if(left < fewest_left) {
            took_bits = pass > 0;
            fewest_left = left;
            stalled = 0;
        } else if(++stalled >= RW1990_LOW_POWER_STALLED_MAX) {
            stop = "stalled";
            break;
        }

        blank_reset = !rw1990_low_power_pass(host, data, rom, data_size, write_ctx);
    }

    onewire_host_set_timings_default(host);

    if(left == SIZE_MAX) {
        FURI_LOG_I(TAG, "Low-power write: %s before the first pass", stop);
    } else {
        FURI_LOG_I(
            TAG,
            "Low-power write: %s, %u passes, %u bits left at the last read",
            stop,
            pass,
            (unsigned)left);
    }

    if(left == 0) return iButtonBlankWriteDone;

    return took_bits ? iButtonBlankWriteUnfinished : iButtonBlankWriteFailed;
}

iButtonBlankWriteResult rw1990_write_v1(
    OneWireHost* host,
    iButtonBlankKeyType type,
    const uint8_t* data,
    const iButtonWriteTargetContext* write_ctx) {
    UNUSED(type);

    FURI_CRITICAL_ENTER();

    const bool written = rw1990_write_v1_standard(host, data, IBUTTON_BLANK_ROM_SIZE);
    const bool success = written && rw1990_read_and_compare(host, data, IBUTTON_BLANK_ROM_SIZE);

    FURI_CRITICAL_EXIT();

    if(written) return success ? iButtonBlankWriteDone : iButtonBlankWriteFailed;

    return rw1990_write_v1_low_power(host, data, IBUTTON_BLANK_ROM_SIZE, write_ctx);
}

static bool rw1990_write_v2(OneWireHost* host, const uint8_t* data, size_t data_size) {
    onewire_host_set_timings_default(host);

    onewire_host_reset(host);
    onewire_host_write(host, RW1990_2_CMD_WRITE_RECORD_FLAG);
    furi_delay_us(10);

    onewire_host_write_bit(host, true);
    furi_delay_us(RW1990_UNLOCK_US);

    onewire_host_reset(host);
    onewire_host_write(host, RW1990_2_CMD_WRITE_ROM);

    for(size_t i = 0; i < data_size; ++i) {
        rw1990_write_byte(host, data[i]);
        furi_delay_us(30000);
    }

    onewire_host_write(host, RW1990_2_CMD_WRITE_RECORD_FLAG);

    onewire_host_write_bit(host, false);
    furi_delay_us(RW1990_LOCK_US);

    return rw1990_read_and_compare(host, data, data_size);
}

static iButtonBlankWriteResult rw1990_2_write(
    OneWireHost* host,
    iButtonBlankKeyType type,
    const uint8_t* data,
    const iButtonWriteTargetContext* write_ctx) {
    UNUSED(type);
    UNUSED(write_ctx);

    FURI_CRITICAL_ENTER();
    const bool success = rw1990_write_v2(host, data, IBUTTON_BLANK_ROM_SIZE);
    FURI_CRITICAL_EXIT();

    return success ? iButtonBlankWriteDone : iButtonBlankWriteFailed;
}

const iButtonBlank ibutton_blank_rw1990_1 = {
    .name = "RW1990.1",
    .enabled_by_default = true,
    .write = {[iButtonBlankKeyTypeDallas] = rw1990_write_v1},
};

const iButtonBlank ibutton_blank_rw1990_2 = {
    .name = "RW1990.2",
    .enabled_by_default = true,
    .write = {[iButtonBlankKeyTypeDallas] = rw1990_2_write},
};
