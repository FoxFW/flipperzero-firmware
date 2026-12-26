#include "tm01x.h"

#include <furi.h>
#include <bit_lib/bit_lib.h>
#include <string.h>

#include "../misc/protocol_cyfral.h"

#define TM01X_CMD_WRITE_FLAG 0xC1
#define TM01X_CMD_WRITE_ROM  0xC5
#define TM01X_CMD_READ_ROM   0x33

#define TM01X_CMD_FINALIZE_CYFRAL  0xCA
#define TM01X_CMD_FINALIZE_METAKOM 0xCB

#define TM01X_FRAME_BIT_COUNT 36U

#define TM01X_FRAME_DATA_BYTES 5U

#define TM01X_BIT_DELAY_US        5000
#define TM01X_WRITE_FLAG_DELAY_US 5000
#define TM01X_FINALIZE_DELAY_US   10000

typedef struct {
    uint8_t frame_prefix;
    uint8_t finalize_command;
} Tm01xFrameInfo;

static const Tm01xFrameInfo tm01x_frames[iButtonBlankKeyTypeMax] = {
    [iButtonBlankKeyTypeCyfral] =
        {.frame_prefix = 0x01U, .finalize_command = TM01X_CMD_FINALIZE_CYFRAL},
    [iButtonBlankKeyTypeMetakom] =
        {.frame_prefix = 0x02U, .finalize_command = TM01X_CMD_FINALIZE_METAKOM},
};

static bool tm01x_frame_bit(const uint8_t rom[IBUTTON_BLANK_ROM_SIZE], size_t bit_index) {
    return !bit_lib_get_bit(rom, bit_index);
}

static uint32_t tm01x_frame_code(iButtonBlankKeyType type, const uint8_t* data) {
    if(type == iButtonBlankKeyTypeCyfral) {
        uint16_t code;
        memcpy(&code, data, sizeof(code));
        const uint32_t frame = protocol_cyfral_encode(code);
        return ((uint32_t)bit_lib_reverse_16_fast(frame & 0xFFFF) << 16) |
               bit_lib_reverse_16_fast(frame >> 16);
    }

    furi_check(type == iButtonBlankKeyTypeMetakom);
    uint32_t code;
    memcpy(&code, data, sizeof(code));
    return code;
}

void tm01x_make_image(
    uint8_t rom[IBUTTON_BLANK_ROM_SIZE],
    iButtonBlankKeyType type,
    const uint8_t* data) {
    furi_check(type < iButtonBlankKeyTypeMax);
    const uint8_t prefix = tm01x_frames[type].frame_prefix;
    furi_check(prefix);
    const uint32_t code = tm01x_frame_code(type, data);

    rom[0] = (uint8_t)(((prefix & 0x0F) << 4) | (code >> 28));
    rom[1] = (uint8_t)(code >> 20);
    rom[2] = (uint8_t)(code >> 12);
    rom[3] = (uint8_t)(code >> 4);
    rom[4] = (uint8_t)((code & 0x0F) << 4);
    rom[5] = 0;
    rom[6] = 0;
    rom[7] = 0;
}

static void tm01x_normalize_read(uint8_t rom[IBUTTON_BLANK_ROM_SIZE]) {
    for(size_t i = 0; i < TM01X_FRAME_DATA_BYTES; ++i) {
        rom[i] = (uint8_t)~bit_lib_reverse_8_fast(rom[i]);
    }

    rom[4] &= 0xF0;
    rom[5] = 0;
    rom[6] = 0;
    rom[7] = 0;
}

static void tm01x_write_byte(OneWireHost* host, uint8_t value) {
    for(int bit_index = 7; bit_index >= 0; --bit_index) {
        onewire_host_write_bit(host, bit_lib_get_bit(&value, bit_index));
        furi_delay_us(TM01X_BIT_DELAY_US);
    }
}

static bool tm01x_begin_write(OneWireHost* host) {
    onewire_host_set_timings_tm01x(host);

    if(!onewire_host_reset(host)) {
        return false;
    }

    onewire_host_write(host, TM01X_CMD_WRITE_FLAG);
    onewire_host_write_bit(host, true);
    furi_delay_us(TM01X_WRITE_FLAG_DELAY_US);

    onewire_host_reset(host);
    onewire_host_write(host, TM01X_CMD_WRITE_ROM);

    return true;
}

static bool
    tm01x_read_and_verify_dallas(OneWireHost* host, const uint8_t* data, size_t data_size) {
    if(!onewire_host_reset(host)) {
        return false;
    }

    onewire_host_write(host, TM01X_CMD_READ_ROM);

    for(size_t i = 0; i < data_size; ++i) {
        if(data[i] != onewire_host_read(host)) {
            return false;
        }
    }

    return true;
}

static bool
    tm01x_read_and_verify_frame(OneWireHost* host, const uint8_t expected[IBUTTON_BLANK_ROM_SIZE]) {
    if(!onewire_host_reset(host)) {
        return false;
    }

    onewire_host_write(host, TM01X_CMD_READ_ROM);

    uint8_t actual[IBUTTON_BLANK_ROM_SIZE];
    onewire_host_read_bytes(host, actual, IBUTTON_BLANK_ROM_SIZE);
    tm01x_normalize_read(actual);

    return memcmp(actual, expected, sizeof(actual)) == 0;
}

static bool tm01x_write_frame(OneWireHost* host, iButtonBlankKeyType type, const uint8_t* data) {
    uint8_t rom[IBUTTON_BLANK_ROM_SIZE];
    tm01x_make_image(rom, type, data);

    if(!tm01x_begin_write(host)) {
        return false;
    }

    for(size_t bit_index = 0; bit_index < TM01X_FRAME_BIT_COUNT; ++bit_index) {
        onewire_host_write_bit(host, tm01x_frame_bit(rom, bit_index));
        furi_delay_us(TM01X_BIT_DELAY_US);
    }

    if(!tm01x_read_and_verify_frame(host, rom)) {
        return false;
    }

    onewire_host_reset(host);
    onewire_host_write(host, tm01x_frames[type].finalize_command);
    onewire_host_write_bit(host, true);
    furi_delay_us(TM01X_FINALIZE_DELAY_US);

    return true;
}

static bool tm01x_write_rom(OneWireHost* host, const uint8_t* data, size_t data_size) {
    if(!tm01x_begin_write(host)) {
        return false;
    }

    for(size_t i = 0; i < data_size; ++i) {
        tm01x_write_byte(host, data[i]);
    }

    return tm01x_read_and_verify_dallas(host, data, data_size);
}

static iButtonBlankWriteResult tm01x_write(
    OneWireHost* host,
    iButtonBlankKeyType type,
    const uint8_t* data,
    const iButtonWriteTargetContext* write_ctx) {
    UNUSED(write_ctx);

    FURI_CRITICAL_ENTER();
    const bool success = (type == iButtonBlankKeyTypeDallas) ?
                             tm01x_write_rom(host, data, IBUTTON_BLANK_ROM_SIZE) :
                             tm01x_write_frame(host, type, data);
    FURI_CRITICAL_EXIT();

    return success ? iButtonBlankWriteDone : iButtonBlankWriteFailed;
}

const iButtonBlank ibutton_blank_tm01x = {
    .name = "TM01x",
    .enabled_by_default = true,
    .write =
        {
            [iButtonBlankKeyTypeDallas] = tm01x_write,
            [iButtonBlankKeyTypeCyfral] = tm01x_write,
            [iButtonBlankKeyTypeMetakom] = tm01x_write,
        },
};
