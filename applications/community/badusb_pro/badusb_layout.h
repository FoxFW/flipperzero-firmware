#pragma once

#include <storage/storage.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BADUSB_LAYOUT_DIR      EXT_PATH("badusb/assets/layouts")
#define BADUSB_LAYOUT_KEYS     128
#define BADUSB_LAYOUT_NAME_LEN 24
#define BADUSB_LAYOUT_DEFAULT  "en-US"

/** Keyboard layout: ASCII code -> HID key + modifier bits (KEY_MOD_*). 0 = cannot be typed. */
typedef struct {
    uint16_t key[BADUSB_LAYOUT_KEYS];
} BadUsbLayout;

/** Fill in the built-in US layout. */
void badusb_layout_set_default(BadUsbLayout* layout);

/**
 * Load a layout by file name ("de-DE") or short code ("de").
 * The layout is left as it was when it cannot be loaded.
 */
bool badusb_layout_load(Storage* storage, BadUsbLayout* layout, const char* name);

/** HID key for a character, 0 if the layout has none. */
uint16_t badusb_layout_get(const BadUsbLayout* layout, char ch);

#ifdef __cplusplus
}
#endif
