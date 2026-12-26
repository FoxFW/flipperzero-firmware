#include "mf_ultralight_render.h"

#include "../iso14443_3a/iso14443_3a_render.h"

static void nfc_render_mf_ultralight_pages_count(const MfUltralightData* data, FuriString* str) {
    furi_string_cat_printf(str, "\nPages Read: %u/%u", data->pages_read, data->pages_total);
    if(data->pages_read != data->pages_total) {
        furi_string_cat_printf(
            str,
            "\n%s-protected pages!",
            data->type == MfUltralightTypeUltralightAES ? "AES" : "Password");
    }
}

static void nfc_render_mf_ultralight_counters(const MfUltralightData* data, FuriString* str) {
    for(uint8_t i = 0; i < MF_ULTRALIGHT_COUNTER_NUM; i++)
        furi_string_cat_printf(str, "\nCounter %u: %lu", i, data->counter[i].counter);
}

void nfc_render_mf_ultralight_pwd_pack(const MfUltralightData* data, FuriString* str) {
    MfUltralightConfigPages* config;

    bool all_pages = mf_ultralight_is_all_data_read(data);
    bool has_config = mf_ultralight_get_config_page(data, &config);

    if(!has_config) {
        furi_string_cat_printf(str, "\e#Already Unlocked!");
    } else if(all_pages) {
        furi_string_cat_printf(str, "\e#All Pages Are Unlocked!");
    } else {
        furi_string_cat_printf(str, "\e#Some Pages Are Locked!");
    }

    if(has_config) {
        furi_string_cat_printf(str, "\nPassword: ");
        nfc_render_iso14443_3a_format_bytes(
            str, config->password.data, MF_ULTRALIGHT_AUTH_PASSWORD_SIZE);

        furi_string_cat_printf(str, "\nPACK: ");
        nfc_render_iso14443_3a_format_bytes(str, config->pack.data, MF_ULTRALIGHT_AUTH_PACK_SIZE);
    } else {
        furi_string_cat_printf(str, "\nThis card does not support\npassword protection!");
    }

    nfc_render_mf_ultralight_pages_count(data, str);
}

static void nfc_render_mf_ultralight_aes_key(const MfUltralightData* data, FuriString* str) {
    const uint8_t* stored = data->page[MF_ULTRALIGHT_AES_DATA_KEY_PAGE].data;
    uint8_t key[MF_ULTRALIGHT_AES_KEY_SIZE];
    bool has_key = false;
    for(size_t i = 0; i < sizeof(key); i++) {
        key[i] = stored[sizeof(key) - 1 - i];
        if(key[i]) has_key = true;
    }
    if(!has_key) return;

    furi_string_cat_printf(str, "\nKey:");
    nfc_render_iso14443_3a_format_bytes(str, key, sizeof(key));
}

static void nfc_render_mf_ultralight_aes_config(const MfUltralightData* data, FuriString* str) {
    if(data->pages_read <= MF_ULTRALIGHT_AES_LOCK_KEYS_PAGE) return;

    const uint8_t* cfg = data->page[MF_ULTRALIGHT_AES_CFG_PAGE].data;
    const uint8_t* access = data->page[MF_ULTRALIGHT_AES_ACCESS_PAGE].data;
    const uint8_t lock = data->page[MF_ULTRALIGHT_AES_LOCK_KEYS_PAGE].data[0];
    const uint16_t limit = access[2] | ((access[3] & 0x03) << 8);

    furi_string_cat_printf(str, "\n\e#Card Settings");
    if(cfg[3] < data->pages_total) {
        furi_string_cat_printf(
            str,
            "\nLocked from page %u (%s)",
            cfg[3],
            (access[0] & MF_ULTRALIGHT_AES_ACCESS_PROT) ? "read+write" : "write");
    } else {
        furi_string_cat_printf(str, "\nNo locked pages");
    }
    if(limit) {
        furi_string_cat_printf(str, "\nWrong key limit: %u", limit);
    } else {
        furi_string_cat_printf(str, "\nWrong key limit: none");
    }
    furi_string_cat_printf(
        str,
        "\nSettings: %s",
        (access[0] & MF_ULTRALIGHT_AES_ACCESS_CFGLCK) ? "locked" : "open");
    furi_string_cat_printf(
        str, "\nRandom UID: %s", (cfg[0] & MF_ULTRALIGHT_AES_CFG_RID_ACT) ? "on" : "off");
    furi_string_cat_printf(
        str,
        "\nSecure messages: %s",
        (cfg[0] & MF_ULTRALIGHT_AES_CFG_SEC_MSG_ACT) ? "on" : "off");
    furi_string_cat_printf(
        str, "\nKey: %s", (lock & MF_ULTRALIGHT_AES_LOCK_KEY0) ? "locked" : "can be changed");
}

void nfc_render_mf_ultralight_info(
    const MfUltralightData* data,
    NfcProtocolFormatType format_type,
    FuriString* str) {
    nfc_render_iso14443_3a_info(data->iso14443_3a_data, format_type, str);

    nfc_render_mf_ultralight_pages_count(data, str);

    nfc_render_mf_ultralight_counters(data, str);

    if(data->type == MfUltralightTypeUltralightAES) {
        nfc_render_mf_ultralight_aes_key(data, str);
        if(format_type == NfcProtocolFormatTypeFull) {
            nfc_render_mf_ultralight_aes_config(data, str);
        }
    }
}

void nfc_render_mf_ultralight_dump(const MfUltralightData* data, FuriString* str) {
    furi_string_cat_printf(str, "\e*");
    for(size_t i = 0; i < data->pages_read; i++) {
        const uint8_t* page_data = data->page[i].data;
        for(size_t j = 0; j < MF_ULTRALIGHT_PAGE_SIZE; j += 2) {
            furi_string_cat_printf(str, " %02X%02X", page_data[j], page_data[j + 1]);
        }
    }
}
