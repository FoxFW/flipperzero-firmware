#pragma once

#include <nfc/nfc_device.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Fill the device with an empty MIFARE Classic 1K card: random 4-byte UID, FF keys */
void nfc_magic_blank_card_mf_classic_1k(NfcDevice* nfc_device);

#ifdef __cplusplus
}
#endif
