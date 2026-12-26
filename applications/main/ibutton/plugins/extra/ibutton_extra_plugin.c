#include "ibutton_extra_plugin.h"

#include <furi.h>
#include <furi_hal.h>
#include <one_wire/one_wire_host.h>
#include <flipper_application/flipper_application.h>
#include <stm32wbxx_ll_comp.h>

#define TAG "iButtonExtra"

#define TM01X_UNLOCK_WORD       0x74D2U
#define TM01X_UNLOCK_WORD_BITS  16U
#define TM01X_CMD_CLEAR_CYFRAL  0xCAU
#define TM01X_CMD_CLEAR_METAKOM 0xCBU

#define TM01X_SENSE_MS         30
#define TM01X_EDGES_MAX        128U
#define TM01X_PERIOD_MIN_US    60U
#define TM01X_PERIOD_MAX_US    250U
#define TM01X_PERIOD_MIN_COUNT 16U
#define TM01X_PRESENCE_RESETS  3U

#define TM01X_HIGH_MIN_US         10U
#define TM01X_CYFRAL_FALLS_MAX    80U
#define TM01X_CYFRAL_FRAME_BITS   36U
#define TM01X_CYFRAL_START_NIBBLE 0x0EU

#define TM01X_METAKOM_LOWS_MAX   72U
#define TM01X_METAKOM_WORD_AFTER 34U
#define TM01X_METAKOM_UNREAD_MAX 2U

#define TM01X_ATTEMPT_MS      1000U
#define TM01X_WORD_MISSES_MAX 12U
#define TM01X_QUIET_FROM_US   50U
#define TM01X_QUIET_CHECK_MS  3U
#define TM01X_CLEAR_WAIT_MS   29U
#define TM01X_FLAG_WRITE_MS   7U
#define TM01X_POWER_OFF_MS    100U

#define TM01X_PULL_ON_SETTLE_MS  10U
#define TM01X_PULL_OFF_SETTLE_MS 2U

#define TM01X_RESET_LOW_US          706U
#define TM01X_PRESENCE_START_MAX_US 70U
#define TM01X_PRESENCE_MIN_US       60U
#define TM01X_PRESENCE_MAX_US       250U
#define TM01X_RESET_RECOVERY_US     575U
#define TM01X_SLOT_US               96U
#define TM01X_WRITE_0_LOW_US        81U
#define TM01X_WRITE_1_LOW_US        11U

static inline uint32_t tm01x_cycles(uint32_t us) {
    return us * furi_hal_cortex_instructions_per_microsecond();
}

static inline void tm01x_wait_until(uint32_t start, uint32_t us) {
    furi_hal_cortex_timer_wait((FuriHalCortexTimer){.start = start, .value = tm01x_cycles(us)});
}

static inline bool tm01x_line_high(void) {
    return LL_COMP_ReadOutputLevel(COMP1) == LL_COMP_OUTPUT_LEVEL_HIGH;
}

static struct {
    uint32_t count[2];
    uint32_t edges[2][TM01X_EDGES_MAX];
} tm01x_sense;

static void tm01x_sense_callback(bool level, void* context) {
    UNUSED(context);

    const size_t kind = level ? 0 : 1;
    if(tm01x_sense.count[kind] < TM01X_EDGES_MAX) {
        tm01x_sense.edges[kind][tm01x_sense.count[kind]++] = DWT->CYCCNT;
    }
}

static void tm01x_front_end_start(void) {
    furi_hal_rfid_pins_reset();
    furi_hal_rfid_pin_pull_pulldown();
    furi_hal_rfid_comp_start();
}

static void tm01x_front_end_stop(void) {
    furi_hal_rfid_comp_stop();
    furi_hal_rfid_pins_reset();
}

static uint32_t tm01x_steady_period(const uint32_t* edges, size_t edge_count) {
    const uint32_t cycles_per_us = furi_hal_cortex_instructions_per_microsecond();
    static uint32_t periods[TM01X_EDGES_MAX];
    size_t count = 0;

    for(size_t i = 1; i < edge_count; i++) {
        const uint32_t period = edges[i] - edges[i - 1];
        if(period < TM01X_PERIOD_MIN_US * cycles_per_us) continue;
        if(period > TM01X_PERIOD_MAX_US * cycles_per_us) continue;

        size_t j = count++;
        for(; j > 0 && periods[j - 1] > period; j--) {
            periods[j] = periods[j - 1];
        }
        periods[j] = period;
    }

    if(count < TM01X_PERIOD_MIN_COUNT) return 0;

    const uint32_t median = periods[count / 2];
    size_t steady = 0;
    for(size_t i = 0; i < count; i++) {
        const uint32_t diff = periods[i] > median ? periods[i] - median : median - periods[i];
        if(diff <= median / 16) steady++;
    }
    if(steady < TM01X_PERIOD_MIN_COUNT || steady * 4 < count * 3) return 0;
    return median;
}

static uint32_t tm01x_sense_period(bool* metakom) {
    tm01x_sense.count[0] = 0;
    tm01x_sense.count[1] = 0;
    furi_hal_rfid_comp_set_callback(tm01x_sense_callback, NULL);
    furi_delay_ms(TM01X_SENSE_MS);
    furi_hal_rfid_comp_set_callback(NULL, NULL);

    uint32_t period = tm01x_steady_period(tm01x_sense.edges[1], tm01x_sense.count[1]);
    *metakom = period != 0;
    if(!period) period = tm01x_steady_period(tm01x_sense.edges[0], tm01x_sense.count[0]);
    return period;
}

static inline void tm01x_word_first_low(bool release_pull) {
    furi_hal_ibutton_pin_write(false);
    if(release_pull) furi_hal_rfid_pin_pull_release();
}

static bool tm01x_line_wait_fall(uint32_t timeout, uint32_t* fall, uint32_t* rise) {
    const uint32_t high_min = tm01x_cycles(TM01X_HIGH_MIN_US);
    const uint32_t from = DWT->CYCCNT;
    uint32_t high_since = from;
    bool high = false;

    for(uint32_t now = from; now - from < timeout; now = DWT->CYCCNT) {
        if(tm01x_line_high()) {
            if(!high) high_since = now;
            high = true;
        } else if(high && now - high_since >= high_min) {
            *fall = now;
            *rise = high_since;
            return true;
        } else {
            high = false;
        }
    }

    return false;
}

static bool tm01x_send_word_cyfral(uint32_t period_estimate, bool release_pull) {
    const uint32_t timeout = 3 * period_estimate;
    const uint32_t interval_min = period_estimate - period_estimate / 4;
    const uint32_t interval_max = period_estimate + period_estimate / 4;
    const uint32_t long_low = period_estimate * 7 / 16;

    uint32_t prev = 0;
    uint32_t fall = 0;
    uint32_t rise = 0;
    uint32_t sum = 0;
    uint32_t intervals = 0;
    uint32_t pattern = 0;
    uint32_t countdown = 0;
    bool sent = false;

    FURI_CRITICAL_ENTER();
    bool ok = tm01x_line_wait_fall(timeout, &prev, &rise);
    for(uint32_t falls = 1; ok && falls < TM01X_CYFRAL_FALLS_MAX; falls++) {
        if(!tm01x_line_wait_fall(timeout, &fall, &rise)) break;
        const uint32_t interval = fall - prev;
        const bool steady = interval >= interval_min && interval <= interval_max;

        if(steady && countdown == 1) {
            const uint32_t period = sum / intervals;
            tm01x_word_first_low(release_pull);
            for(uint32_t i = 0; i < TM01X_UNLOCK_WORD_BITS; i++) {
                furi_hal_ibutton_pin_write((TM01X_UNLOCK_WORD >> i) & 1U);
                furi_hal_cortex_timer_wait(
                    (FuriHalCortexTimer){.start = fall, .value = (i + 1) * period});
            }
            furi_hal_ibutton_pin_write(true);
            sent = true;
            break;
        }

        if(steady) {
            sum += interval;
            intervals++;
            pattern = ((pattern << 1) | (rise - prev > long_low)) & 0x0FU;
            if(countdown) {
                countdown--;
            } else if(pattern == TM01X_CYFRAL_START_NIBBLE) {
                countdown = TM01X_CYFRAL_FRAME_BITS - 4;
            }
        } else {
            pattern = 0;
            countdown = 0;
        }
        prev = fall;
    }
    FURI_CRITICAL_EXIT();

    return sent;
}

typedef enum {
    Tm01xMetakomBitRead,
    Tm01xMetakomBitUnread,
    Tm01xMetakomBitLost,
} Tm01xMetakomBit;

static bool tm01x_line_wait_level(bool level, uint32_t from, uint32_t timeout) {
    while(tm01x_line_high() != level) {
        if(DWT->CYCCNT - from > timeout) return false;
    }
    return true;
}

static Tm01xMetakomBit tm01x_metakom_next_bit(uint32_t* end, uint32_t period) {
    const uint32_t from = *end;
    const uint32_t look_from = period / 4;
    const uint32_t low_by = period * 7 / 8;
    const uint32_t rise_from = period * 3 / 4;
    const uint32_t rise_by = period + period / 4;

    furi_hal_cortex_timer_wait((FuriHalCortexTimer){.start = from, .value = look_from});
    bool low = false;
    for(;;) {
        const uint32_t elapsed = DWT->CYCCNT - from;
        if(!tm01x_line_high()) {
            low = true;
            if(elapsed > rise_by) return Tm01xMetakomBitLost;
        } else if(low && elapsed >= rise_from) {
            *end = DWT->CYCCNT;
            return Tm01xMetakomBitRead;
        } else {
            low = false;
            if(elapsed > low_by) break;
        }
    }

    furi_hal_cortex_timer_wait((FuriHalCortexTimer){.start = from, .value = period});
    *end = from + period;
    return Tm01xMetakomBitUnread;
}

static bool tm01x_send_word_metakom(uint32_t period, bool release_pull) {
    const uint32_t timeout = 3 * period;

    FURI_CRITICAL_ENTER();
    bool ok = tm01x_line_wait_level(true, DWT->CYCCNT, timeout);
    uint32_t mark = DWT->CYCCNT;
    bool synced = false;
    for(uint32_t lows = 0; ok && !synced && lows < TM01X_METAKOM_LOWS_MAX; lows++) {
        ok = tm01x_line_wait_level(false, mark, timeout);
        const uint32_t fall = DWT->CYCCNT;
        ok = ok && tm01x_line_wait_level(true, fall, timeout);
        mark = DWT->CYCCNT;
        synced = mark - fall > period;
    }
    ok = ok && synced;

    const uint32_t sync_end = mark;
    uint32_t unread = 0;
    for(uint32_t bit = 0; ok && bit < TM01X_METAKOM_WORD_AFTER; bit++) {
        const Tm01xMetakomBit next = tm01x_metakom_next_bit(&mark, period);
        if(next == Tm01xMetakomBitUnread) unread++;
        ok = next != Tm01xMetakomBitLost && unread <= TM01X_METAKOM_UNREAD_MAX;
    }

    if(ok) {
        const uint32_t bit_period = (mark - sync_end) / TM01X_METAKOM_WORD_AFTER;
        tm01x_word_first_low(release_pull);
        for(uint32_t i = 0; i <= TM01X_UNLOCK_WORD_BITS; i++) {
            const uint32_t word_bit = i < 2 ? 0 : i - 1;
            furi_hal_ibutton_pin_write((TM01X_UNLOCK_WORD >> word_bit) & 1U);
            furi_hal_cortex_timer_wait(
                (FuriHalCortexTimer){.start = mark, .value = (i + 1) * bit_period});
        }
        furi_hal_ibutton_pin_write(true);
    }
    FURI_CRITICAL_EXIT();

    return ok;
}

static bool tm01x_line_stays_quiet(void) {
    furi_delay_us(TM01X_QUIET_FROM_US);
    const uint32_t from = DWT->CYCCNT;
    const uint32_t window = tm01x_cycles(TM01X_QUIET_CHECK_MS * 1000U);
    const bool level = tm01x_line_high();
    const bool quiet = !tm01x_line_wait_level(!level, from, window);
    furi_hal_cortex_timer_wait((FuriHalCortexTimer){.start = from, .value = window});
    return quiet;
}

static void tm01x_write_bit(bool bit) {
    const uint32_t start = DWT->CYCCNT;
    furi_hal_ibutton_pin_write(false);
    tm01x_wait_until(start, bit ? TM01X_WRITE_1_LOW_US : TM01X_WRITE_0_LOW_US);
    furi_hal_ibutton_pin_write(true);
    tm01x_wait_until(start, TM01X_SLOT_US);
}

static void tm01x_clear_flag(bool metakom) {
    const uint8_t command = metakom ? TM01X_CMD_CLEAR_METAKOM : TM01X_CMD_CLEAR_CYFRAL;

    FURI_CRITICAL_ENTER();
    for(size_t i = 0; i < 8; i++) {
        tm01x_write_bit((command >> i) & 1U);
    }
    tm01x_write_bit(false);
    FURI_CRITICAL_EXIT();
    furi_delay_ms(TM01X_FLAG_WRITE_MS);
}

static bool tm01x_reset_gets_dallas(void) {
    const uint32_t cycles_per_us = furi_hal_cortex_instructions_per_microsecond();
    uint32_t start = 0;
    uint32_t end = 0;
    bool low_again = false;
    const uint32_t watch = tm01x_cycles(TM01X_RESET_RECOVERY_US);
    const uint32_t high_min = tm01x_cycles(TM01X_HIGH_MIN_US);

    FURI_CRITICAL_ENTER();
    const uint32_t low = DWT->CYCCNT;
    furi_hal_ibutton_pin_write(false);
    tm01x_wait_until(low, TM01X_RESET_LOW_US);
    furi_hal_ibutton_pin_write(true);
    const uint32_t release = DWT->CYCCNT;

    bool risen = false;
    while(DWT->CYCCNT - release < watch) {
        const bool high = furi_hal_gpio_read(&gpio_ibutton);
        const uint32_t now = DWT->CYCCNT;
        if(high) {
            if(start && !end) end = now;
            risen = true;
        } else if(risen && !start) {
            start = now;
        } else if(end && now - end >= high_min) {
            low_again = true;
        }
    }
    FURI_CRITICAL_EXIT();

    if(!end || low_again) return false;
    const uint32_t start_us = (start - release) / cycles_per_us;
    const uint32_t length_us = (end - start) / cycles_per_us;
    return start_us <= TM01X_PRESENCE_START_MAX_US && length_us >= TM01X_PRESENCE_MIN_US &&
           length_us <= TM01X_PRESENCE_MAX_US;
}

static bool tm01x_answers_1wire(OneWireHost* host) {
    bool present = true;
    for(size_t i = 0; i < TM01X_PRESENCE_RESETS && present; i++) {
        FURI_CRITICAL_ENTER();
        present = onewire_host_reset(host);
        FURI_CRITICAL_EXIT();
    }
    return present;
}

static bool tm01x_silent_key_answers(OneWireHost* host, uint32_t* period, bool* metakom) {
    tm01x_front_end_stop();
    onewire_host_start(host);
    if(!tm01x_answers_1wire(host)) return false;

    tm01x_front_end_start();
    *period = tm01x_sense_period(metakom);
    return !*period;
}

static iButtonTm01xEraseResult
    tm01x_unlock_and_clear(OneWireHost* host, uint32_t period, bool metakom) {
    uint32_t words = 0;
    uint32_t quiet[2] = {0};
    uint32_t misses = 0;
    bool pulled = true;
    bool presence = false;

    const FuriHalCortexTimer budget = furi_hal_cortex_timer_get(TM01X_ATTEMPT_MS * 1000U);
    while(!presence && misses < TM01X_WORD_MISSES_MAX &&
          !furi_hal_cortex_timer_is_expired(budget)) {
        if(!pulled) {
            furi_hal_rfid_pin_pull_pulldown();
            furi_delay_ms(TM01X_PULL_ON_SETTLE_MS);
            pulled = true;
        }

        const bool release_pull = words % 2 == 0;
        const bool sent = metakom ? tm01x_send_word_metakom(period, release_pull) :
                                    tm01x_send_word_cyfral(period, release_pull);
        if(!sent) {
            misses++;
            continue;
        }
        misses = 0;
        words++;
        if(tm01x_line_stays_quiet()) quiet[release_pull]++;

        furi_delay_ms(TM01X_CLEAR_WAIT_MS - TM01X_QUIET_CHECK_MS);
        tm01x_clear_flag(metakom);
        if(!release_pull) {
            furi_hal_rfid_pin_pull_release();
            furi_delay_ms(TM01X_PULL_OFF_SETTLE_MS);
        }
        pulled = false;
        presence = tm01x_reset_gets_dallas();
    }

    bool cleared = false;
    const char* outcome = "not cleared";
    if(words) {
        uint32_t late_period = 0;
        bool late_metakom = false;
        tm01x_front_end_start();
        if(tm01x_sense_period(&late_metakom)) {
            outcome = "not cleared: code again";
        } else if(!tm01x_silent_key_answers(host, &late_period, &late_metakom)) {
            outcome = late_period ? "not cleared: 1-Wire, then code" :
                                    "not cleared: silent, no 1-Wire";
        } else {
            cleared = true;
            outcome = "cleared";
        }
    }

    FURI_LOG_I(
        TAG,
        "%s, %lu us a bit: %lu words, %lu + %lu quiet after (pull-down let go + kept), %s, %s%s",
        metakom ? "Metakom" : "Cyfral",
        period / furi_hal_cortex_instructions_per_microsecond(),
        words,
        quiet[1],
        quiet[0],
        presence ? "a presence" : "no presence",
        outcome,
        misses >= TM01X_WORD_MISSES_MAX ? ", stopped: the last words could not be sent" : "");

    if(cleared) return iButtonTm01xEraseResultErased;
    return words ? iButtonTm01xEraseResultStillLocked : iButtonTm01xEraseResultFailed;
}

static void tm01x_power_cycle(OneWireHost* host) {
    onewire_host_start(host);
    furi_hal_ibutton_pin_write(false);
    furi_delay_ms(TM01X_POWER_OFF_MS);
    furi_hal_ibutton_pin_write(true);
    tm01x_front_end_start();
}

static iButtonTm01xEraseResult
    tm01x_sense_key(OneWireHost* host, uint32_t* period, bool* metakom) {
    *period = tm01x_sense_period(metakom);
    if(!*period && tm01x_silent_key_answers(host, period, metakom)) {
        FURI_LOG_I(TAG, "Silent and answers 1-Wire: not locked");
        return iButtonTm01xEraseResultNotLocked;
    }
    return iButtonTm01xEraseResultNoKey;
}

static iButtonTm01xEraseResult tm01x_erase(void) {
    furi_hal_power_insomnia_enter();
    OneWireHost* host = onewire_host_alloc(&gpio_ibutton);
    onewire_host_set_timings_tm01x(host);

    tm01x_front_end_start();
    bool metakom = false;
    uint32_t period = 0;
    iButtonTm01xEraseResult result = tm01x_sense_key(host, &period, &metakom);

    if(period) {
        tm01x_power_cycle(host);
        result = tm01x_sense_key(host, &period, &metakom);
        if(period) {
            onewire_host_start(host);
            result = tm01x_unlock_and_clear(host, period, metakom);
        } else if(result == iButtonTm01xEraseResultNoKey) {
            FURI_LOG_I(TAG, "No code and no 1-Wire after powering the blank off and on");
            result = iButtonTm01xEraseResultFailed;
        }
    }

    tm01x_front_end_stop();
    onewire_host_free(host);
    furi_hal_power_insomnia_exit();

    return result;
}

static const iButtonExtraPlugin ibutton_extra_plugin = {
    .tm01x_erase = tm01x_erase,
};

static const FlipperAppPluginDescriptor ibutton_extra_plugin_descriptor = {
    .appid = IBUTTON_EXTRA_PLUGIN_APP_ID,
    .ep_api_version = IBUTTON_EXTRA_PLUGIN_API_VERSION,
    .entry_point = &ibutton_extra_plugin,
};

const FlipperAppPluginDescriptor* ibutton_extra_plugin_ep(void) {
    return &ibutton_extra_plugin_descriptor;
}
