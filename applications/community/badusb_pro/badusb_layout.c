/* badusb_layout.c — Keyboard layouts for BadUSB Pro.
 * Uses the same .kl files as the stock BadUSB app: 128 little-endian uint16 HID keys. */

#include "badusb_layout.h"
#include "ducky_parser.h"
#include <furi_hal_usb_hid.h>
#include <string.h>
#include <stdio.h>

static const struct {
    const char* code;
    const char* name;
} short_codes[] = {
    {"us", "en-US"}, {"en", "en-US"}, {"uk", "en-UK"}, {"gb", "en-UK"}, {"de", "de-DE"},
    {"fr", "fr-FR"}, {"es", "es-ES"}, {"it", "it-IT"}, {"be", "fr-BE"}, {"br", "pt-BR"},
    {"ca", "fr-CA"}, {"ch", "de-CH"}, {"cz", "cz_CS"}, {"cs", "cz_CS"}, {"dk", "da-DA"},
    {"da", "da-DA"}, {"fi", "fi-FI"}, {"hr", "hr-HR"}, {"hu", "hu-HU"}, {"jp", "ja-JP"},
    {"ja", "ja-JP"}, {"no", "nb-NO"}, {"nb", "nb-NO"}, {"nl", "nl-NL"}, {"pt", "pt-PT"},
    {"se", "sv-SE"}, {"sv", "sv-SE"}, {"si", "si-SI"}, {"sk", "sk-SK"}, {"tr", "tr-TR"},
    {"ba", "ba-BA"}, {"la", "es-LA"},
};

void badusb_layout_set_default(BadUsbLayout* layout) {
    memset(layout, 0, sizeof(*layout));
    layout->key['\t'] = HID_KEYBOARD_TAB;
    layout->key['\n'] = HID_KEYBOARD_RETURN;
    for(uint8_t ch = 0x20; ch <= 0x7E; ch++) {
        uint16_t mapped = badusb_ascii_to_hid[ch - 0x20];
        layout->key[ch] = (mapped & 0x7FFF) | ((mapped & 0x8000) ? KEY_MOD_LEFT_SHIFT : 0);
    }
}

static bool name_is_valid(const char* name) {
    size_t len = strlen(name);
    if(len == 0 || len >= BADUSB_LAYOUT_NAME_LEN) return false;
    for(size_t i = 0; i < len; i++) {
        char c = name[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '-' || c == '_';
        if(!ok) return false;
    }
    return true;
}

bool badusb_layout_load(Storage* storage, BadUsbLayout* layout, const char* name) {
    for(size_t i = 0; i < COUNT_OF(short_codes); i++) {
        if(ducky_strcicmp(name, short_codes[i].code) == 0) {
            name = short_codes[i].name;
            break;
        }
    }
    if(!name_is_valid(name)) return false;
    if(ducky_strcicmp(name, BADUSB_LAYOUT_DEFAULT) == 0) {
        badusb_layout_set_default(layout);
        return true;
    }

    char path[sizeof(BADUSB_LAYOUT_DIR) + BADUSB_LAYOUT_NAME_LEN + 4];
    snprintf(path, sizeof(path), "%s/%s.kl", BADUSB_LAYOUT_DIR, name);

    BadUsbLayout loaded;
    File* file = storage_file_alloc(storage);
    bool ok = storage_file_open(file, path, FSAM_READ, FSOM_OPEN_EXISTING) &&
              storage_file_size(file) == sizeof(loaded) &&
              storage_file_read(file, &loaded, sizeof(loaded)) == sizeof(loaded);
    storage_file_close(file);
    storage_file_free(file);
    if(ok) *layout = loaded;
    return ok;
}

uint16_t badusb_layout_get(const BadUsbLayout* layout, char ch) {
    uint8_t code = (uint8_t)ch;
    return code < BADUSB_LAYOUT_KEYS ? layout->key[code] : 0;
}
