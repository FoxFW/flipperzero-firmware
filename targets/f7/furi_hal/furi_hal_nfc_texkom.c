#include "furi_hal_nfc_i.h"
#include "furi_hal_nfc_tech_i.h"

#include <digital_signal/presets/nfc/texkom_signal.h>
#include <signal_reader/signal_reader.h>

#include <furi_hal_bus.h>
#include <furi_hal_gpio.h>
#include <furi_hal_resources.h>
#include <furi_hal_speaker.h>

#define FURI_HAL_NFC_TEXKOM_RX_TIMEOUT_MS (20U)

#define FURI_HAL_NFC_TEXKOM_SAMPLE_RATE_F64MHZ (127U)
#define FURI_HAL_NFC_TEXKOM_SAMPLE_PERIOD_US   ((FURI_HAL_NFC_TEXKOM_SAMPLE_RATE_F64MHZ + 1U) / 64U)

#define FURI_HAL_NFC_TEXKOM_SAMPLES(us) ((us) / FURI_HAL_NFC_TEXKOM_SAMPLE_PERIOD_US)

#define FURI_HAL_NFC_TEXKOM_BUFF_SIZE (32U)

#define FURI_HAL_NFC_TEXKOM_REFRACTORY FURI_HAL_NFC_TEXKOM_SAMPLES(12U)

#define FURI_HAL_NFC_TEXKOM_FRAME_GAP FURI_HAL_NFC_TEXKOM_SAMPLES(200U)

#define FURI_HAL_NFC_TEXKOM_TK17_GAPS (64U)
#define FURI_HAL_NFC_TEXKOM_TK13_GAPS (127U)
#define FURI_HAL_NFC_TEXKOM_MAX_GAPS  (FURI_HAL_NFC_TEXKOM_TK13_GAPS)

_Static_assert(
    FURI_HAL_NFC_TEXKOM_FRAME_GAP <= UINT8_MAX,
    "A gap is stored in a byte, so the saturation point has to fit in one");

#define FURI_HAL_NFC_TEXKOM_TX_GAP_MS (3U)

#define FURI_HAL_NFC_TEXKOM_TYPE_BYTE (2U)
#define FURI_HAL_NFC_TEXKOM_TYPE_TK17 (0xCAU)

#define BITS_IN_BYTE (8U)

#define TAG "FuriHalTexkom"

typedef struct {
    uint32_t since_impulse;
    bool impulse_seen;
    bool last_level;

    uint8_t gaps[FURI_HAL_NFC_TEXKOM_MAX_GAPS];
    size_t gap_count;
    bool overflow;

    size_t frame_count;

    FuriThreadId thread_id;

    size_t longest_train;
} FuriHalNfcTexkomCapture;

static TexkomSignal* furi_hal_nfc_texkom_signal = NULL;
static SignalReader* furi_hal_nfc_texkom_reader = NULL;

static void furi_hal_nfc_texkom_configure_rx(const FuriHalSpiBusHandle* handle) {
    st25r3916_change_reg_bits(
        handle,
        ST25R3916_REG_MODE,
        ST25R3916_REG_MODE_om_mask | ST25R3916_REG_MODE_tr_am,
        ST25R3916_REG_MODE_om_subcarrier_stream | ST25R3916_REG_MODE_tr_am_ook);

    st25r3916_write_reg(
        handle,
        ST25R3916_REG_STREAM_MODE,
        ST25R3916_REG_STREAM_MODE_scf_sc212 | ST25R3916_REG_STREAM_MODE_stx_106 |
            ST25R3916_REG_STREAM_MODE_scp_1pulse);

    st25r3916_write_reg(
        handle,
        ST25R3916_REG_RX_CONF1,
        ST25R3916_REG_RX_CONF1_z12k | ST25R3916_REG_RX_CONF1_h80 |
            ST25R3916_REG_RX_CONF1_lp_600khz);

    st25r3916_write_reg(
        handle,
        ST25R3916_REG_RX_CONF2,
        ST25R3916_REG_RX_CONF2_agc6_3 | ST25R3916_REG_RX_CONF2_agc_m |
            ST25R3916_REG_RX_CONF2_agc_en | ST25R3916_REG_RX_CONF2_sqm_dyn);

    st25r3916_write_reg(
        handle,
        ST25R3916_REG_RX_CONF3,
        ST25R3916_REG_RX_CONF3_rg1_am1 | ST25R3916_REG_RX_CONF3_rg1_am0);
    st25r3916_write_reg(handle, ST25R3916_REG_RX_CONF4, 0x00);

    st25r3916_write_reg(
        handle,
        ST25R3916_REG_CORR_CONF1,
        ST25R3916_REG_CORR_CONF1_corr_s0 | ST25R3916_REG_CORR_CONF1_corr_s1 |
            ST25R3916_REG_CORR_CONF1_corr_s4);
    st25r3916_write_reg(handle, ST25R3916_REG_CORR_CONF2, 0x00);

    st25r3916_clear_reg_bits(
        handle,
        ST25R3916_REG_AUX_MOD,
        ST25R3916_REG_AUX_MOD_dis_reg_am | ST25R3916_REG_AUX_MOD_res_am);
}

static uint32_t furi_hal_nfc_texkom_wait_flags(uint32_t flags, uint32_t timeout_ms) {
    const uint32_t result = furi_thread_flags_wait(flags, FuriFlagWaitAny, timeout_ms);

    if(result == (unsigned)FuriFlagErrorTimeout) return 0;

    return result & flags;
}

static void furi_hal_nfc_texkom_cut_frame(FuriHalNfcTexkomCapture* capture) {
    if(!capture->overflow && (capture->gap_count == FURI_HAL_NFC_TEXKOM_TK13_GAPS ||
                              capture->gap_count == FURI_HAL_NFC_TEXKOM_TK17_GAPS)) {
        capture->frame_count = capture->gap_count;
        furi_thread_flags_set(
            capture->thread_id, FuriHalNfcEventInternalTypeTransparentDataReceived);
        return;
    }

    capture->gap_count = 0;
    capture->overflow = false;
    capture->impulse_seen = false;
}

static void furi_hal_nfc_texkom_handle_impulse(FuriHalNfcTexkomCapture* capture) {
    if(capture->since_impulse < FURI_HAL_NFC_TEXKOM_REFRACTORY) {
        return;
    }

    if(capture->impulse_seen) {
        if(capture->gap_count < FURI_HAL_NFC_TEXKOM_MAX_GAPS) {
            capture->gaps[capture->gap_count++] = capture->since_impulse;
            if(capture->gap_count > capture->longest_train) {
                capture->longest_train = capture->gap_count;
            }
        } else {
            capture->overflow = true;
        }
    }

    capture->impulse_seen = true;
    capture->since_impulse = 0;
}

static void
    furi_hal_nfc_texkom_feed(FuriHalNfcTexkomCapture* capture, const uint8_t* data, size_t bytes) {
    for(size_t i = 0; i < bytes; i++) {
        const uint8_t byte = data[i];

        if(byte == 0 && !capture->last_level) {
            if(!capture->impulse_seen) continue;
            if(capture->since_impulse + BITS_IN_BYTE < FURI_HAL_NFC_TEXKOM_FRAME_GAP) {
                capture->since_impulse += BITS_IN_BYTE;
                continue;
            }
        }

        for(size_t bit = 0; bit < BITS_IN_BYTE; bit++) {
            const bool level = FURI_BIT(byte, bit);

            if(capture->since_impulse < FURI_HAL_NFC_TEXKOM_FRAME_GAP) {
                capture->since_impulse++;
            } else if(capture->impulse_seen) {
                furi_hal_nfc_texkom_cut_frame(capture);
                if(capture->frame_count) return;
            }

            if(level && !capture->last_level) {
                furi_hal_nfc_texkom_handle_impulse(capture);
            }
            capture->last_level = level;
        }
    }
}

static void furi_hal_nfc_texkom_reader_callback(SignalReaderEvent event, void* context) {
    furi_assert(context);
    furi_assert(event.data->data);

    FuriHalNfcTexkomCapture* capture = context;
    if(capture->frame_count) return;

    furi_hal_nfc_texkom_feed(capture, event.data->data, event.data->len);
}

static FuriHalNfcError furi_hal_nfc_texkom_poller_init(const FuriHalSpiBusHandle* handle) {
    furi_check(furi_hal_nfc_texkom_reader == NULL);

    furi_hal_nfc_texkom_configure_rx(handle);

    furi_hal_nfc_texkom_reader =
        signal_reader_alloc(&gpio_spi_r_miso, FURI_HAL_NFC_TEXKOM_BUFF_SIZE);
    signal_reader_set_sample_rate(
        furi_hal_nfc_texkom_reader,
        SignalReaderTimeUnit64Mhz,
        FURI_HAL_NFC_TEXKOM_SAMPLE_RATE_F64MHZ);
    signal_reader_set_pull(furi_hal_nfc_texkom_reader, GpioPullDown);
    signal_reader_set_polarity(furi_hal_nfc_texkom_reader, SignalReaderPolarityNormal);
    signal_reader_set_trigger(furi_hal_nfc_texkom_reader, SignalReaderTriggerNone);

    return FuriHalNfcErrorNone;
}

static FuriHalNfcError furi_hal_nfc_texkom_poller_deinit(const FuriHalSpiBusHandle* handle) {
    UNUSED(handle);
    furi_check(furi_hal_nfc_texkom_reader);

    signal_reader_free(furi_hal_nfc_texkom_reader);
    furi_hal_nfc_texkom_reader = NULL;

    return FuriHalNfcErrorNone;
}

static FuriHalNfcError furi_hal_nfc_texkom_poller_tx(
    const FuriHalSpiBusHandle* handle,
    const uint8_t* tx_data,
    size_t tx_bits) {
    UNUSED(handle);
    UNUSED(tx_data);
    UNUSED(tx_bits);

    return FuriHalNfcErrorDataFormat;
}

static FuriHalNfcError furi_hal_nfc_texkom_poller_rx(
    const FuriHalSpiBusHandle* handle,
    uint8_t* rx_data,
    size_t rx_data_size,
    size_t* rx_bits) {
    furi_check(furi_hal_nfc_texkom_reader);
    furi_check(rx_bits);

    *rx_bits = 0;

    if(furi_hal_bus_is_enabled(FuriHalBusTIM16) || !furi_hal_speaker_acquire(0)) {
        return FuriHalNfcErrorCommunicationTimeout;
    }
    furi_hal_gpio_init(&gpio_speaker, GpioModeAnalog, GpioPullDown, GpioSpeedLow);
    furi_hal_bus_disable(FuriHalBusTIM16);

    FuriHalNfcTexkomCapture capture = {0};
    capture.since_impulse = FURI_HAL_NFC_TEXKOM_FRAME_GAP;
    capture.thread_id = furi_thread_get_current_id();

    furi_hal_nfc_transparent_mode_enter(handle);

    furi_thread_flags_clear(FuriHalNfcEventInternalTypeTransparentDataReceived);
    signal_reader_start(furi_hal_nfc_texkom_reader, furi_hal_nfc_texkom_reader_callback, &capture);

    furi_hal_nfc_texkom_wait_flags(
        FuriHalNfcEventInternalTypeTransparentDataReceived, FURI_HAL_NFC_TEXKOM_RX_TIMEOUT_MS);

    signal_reader_stop(furi_hal_nfc_texkom_reader);

    furi_hal_nfc_transparent_mode_exit(handle);

    furi_hal_bus_enable(FuriHalBusTIM16);
    furi_hal_speaker_release();

    if(capture.frame_count == 0) {
        FURI_LOG_D(TAG, "No frame, longest train %zu gaps", capture.longest_train);
        return FuriHalNfcErrorCommunicationTimeout;
    }

    if(capture.frame_count > rx_data_size) {
        return FuriHalNfcErrorBufferOverflow;
    }

    memcpy(rx_data, capture.gaps, capture.frame_count);
    *rx_bits = capture.frame_count * BITS_IN_BYTE;

    return FuriHalNfcErrorNone;
}

static TexkomSignalCoding furi_hal_nfc_texkom_coding(const uint8_t* frame) {
    return (frame[FURI_HAL_NFC_TEXKOM_TYPE_BYTE] == FURI_HAL_NFC_TEXKOM_TYPE_TK17) ?
               TexkomSignalCodingTk17 :
               TexkomSignalCodingTk13;
}

static FuriHalNfcError furi_hal_nfc_texkom_listener_init(const FuriHalSpiBusHandle* handle) {
    furi_check(furi_hal_nfc_texkom_signal == NULL);

    furi_hal_nfc_texkom_signal = texkom_signal_alloc(&gpio_spi_r_mosi);

    st25r3916_change_reg_bits(
        handle,
        ST25R3916_REG_OP_CONTROL,
        ST25R3916_REG_OP_CONTROL_rx_en,
        ST25R3916_REG_OP_CONTROL_rx_en);

    st25r3916_change_reg_bits(
        handle,
        ST25R3916_REG_MODE,
        ST25R3916_REG_MODE_targ | ST25R3916_REG_MODE_om_mask | ST25R3916_REG_MODE_tr_am,
        ST25R3916_REG_MODE_targ_targ | ST25R3916_REG_MODE_om_targ_nfca |
            ST25R3916_REG_MODE_tr_am_ook);

    furi_hal_nfc_transparent_mode_enter(handle);

    return FuriHalNfcErrorNone;
}

static FuriHalNfcError furi_hal_nfc_texkom_listener_deinit(const FuriHalSpiBusHandle* handle) {
    furi_check(furi_hal_nfc_texkom_signal);

    furi_hal_nfc_transparent_mode_exit(handle);

    texkom_signal_free(furi_hal_nfc_texkom_signal);
    furi_hal_nfc_texkom_signal = NULL;

    return FuriHalNfcErrorNone;
}

static FuriHalNfcEvent furi_hal_nfc_texkom_listener_wait_event(uint32_t timeout_ms) {
    const uint32_t wait_ms = MIN(timeout_ms, FURI_HAL_NFC_TEXKOM_TX_GAP_MS);

    if(furi_hal_nfc_texkom_wait_flags(FuriHalNfcEventInternalTypeAbort, wait_ms)) {
        return FuriHalNfcEventAbortRequest;
    }

    return FuriHalNfcEventListenerTick;
}

static FuriHalNfcError furi_hal_nfc_texkom_listener_tx(
    const FuriHalSpiBusHandle* handle,
    const uint8_t* tx_data,
    size_t tx_bits) {
    UNUSED(handle);
    furi_check(furi_hal_nfc_texkom_signal);
    furi_check(tx_data);

    if(tx_bits != TEXKOM_SIGNAL_FRAME_SIZE * BITS_IN_BYTE) {
        return FuriHalNfcErrorDataFormat;
    }

    texkom_signal_tx(furi_hal_nfc_texkom_signal, furi_hal_nfc_texkom_coding(tx_data), tx_data);

    return FuriHalNfcErrorNone;
}

static FuriHalNfcError furi_hal_nfc_texkom_listener_rx(
    const FuriHalSpiBusHandle* handle,
    uint8_t* rx_data,
    size_t rx_data_size,
    size_t* rx_bits) {
    UNUSED(handle);
    UNUSED(rx_data);
    UNUSED(rx_data_size);
    furi_check(rx_bits);

    *rx_bits = 0;

    return FuriHalNfcErrorDataFormat;
}

static FuriHalNfcError furi_hal_nfc_texkom_listener_sleep(const FuriHalSpiBusHandle* handle) {
    UNUSED(handle);

    return FuriHalNfcErrorNone;
}

const FuriHalNfcTechBase furi_hal_nfc_texkom = {
    .poller =
        {
            .compensation =
                {
                    .fdt = FURI_HAL_NFC_POLLER_FDT_COMP_FC,
                    .fwt = FURI_HAL_NFC_POLLER_FWT_COMP_FC,
                },
            .init = furi_hal_nfc_texkom_poller_init,
            .deinit = furi_hal_nfc_texkom_poller_deinit,
            .wait_event = furi_hal_nfc_wait_event_common,
            .tx = furi_hal_nfc_texkom_poller_tx,
            .rx = furi_hal_nfc_texkom_poller_rx,
        },

    .listener =
        {
            .compensation = {.fdt = 0},
            .init = furi_hal_nfc_texkom_listener_init,
            .deinit = furi_hal_nfc_texkom_listener_deinit,
            .wait_event = furi_hal_nfc_texkom_listener_wait_event,
            .tx = furi_hal_nfc_texkom_listener_tx,
            .rx = furi_hal_nfc_texkom_listener_rx,
            .sleep = furi_hal_nfc_texkom_listener_sleep,
            .idle = furi_hal_nfc_texkom_listener_sleep,
        },
};
