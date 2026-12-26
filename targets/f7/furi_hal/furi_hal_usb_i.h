#pragma once

#include "usb.h"

#define USB_EP0_SIZE 8

void furi_hal_usb_hid_init(void);
void furi_hal_usb_u2f_init(void);

enum UsbDevDescStr {
    UsbDevLang = 0,
    UsbDevManuf = 1,
    UsbDevProduct = 2,
    UsbDevSerial = 3,
};
