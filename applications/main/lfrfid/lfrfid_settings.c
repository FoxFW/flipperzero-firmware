#include "lfrfid_settings.h"

#include <furi.h>
#include <storage/storage.h>
#include <toolbox/saved_struct.h>

#define TAG "LfRfidSettings"

#define LFRFID_SETTINGS_FOLDER  EXT_PATH("lfrfid")
#define LFRFID_SETTINGS_PATH    LFRFID_SETTINGS_FOLDER "/.lfrfid.settings"
#define LFRFID_SETTINGS_VERSION (1)
#define LFRFID_SETTINGS_MAGIC   (0x4C)

typedef struct {
    LFRFIDWriteTargetMask write_target_mask;
} LFRFIDSettings;

_Static_assert(
    sizeof(LFRFIDSettings) == sizeof(LFRFIDWriteTargetMask),
    "Adding a setting: make lfrfid_settings_set_write_targets() load before it stores");

LFRFIDWriteTargetMask lfrfid_settings_get_write_targets(void) {

    Storage* storage = furi_record_open(RECORD_STORAGE);
    FS_Error stat = storage_common_stat(storage, LFRFID_SETTINGS_PATH, NULL);
    furi_record_close(RECORD_STORAGE);

    LFRFIDSettings settings;

    if(stat == FSE_OK) {
        if(saved_struct_load(
               LFRFID_SETTINGS_PATH,
               &settings,
               sizeof(LFRFIDSettings),
               LFRFID_SETTINGS_MAGIC,
               LFRFID_SETTINGS_VERSION)) {

            return settings.write_target_mask & LFRFID_WRITE_TARGET_MASK_ALL;
        }

        FURI_LOG_W(TAG, "%s unusable, restoring the default write targets", LFRFID_SETTINGS_PATH);

    } else if(stat != FSE_NOT_EXIST) {
        FURI_LOG_W(
            TAG,
            "%s unreachable (%s), using the default write targets",
            LFRFID_SETTINGS_PATH,
            storage_error_get_desc(stat));
    }

    return lfrfid_write_targets_default();
}

bool lfrfid_settings_set_write_targets(LFRFIDWriteTargetMask mask) {
    LFRFIDSettings settings = {.write_target_mask = mask & LFRFID_WRITE_TARGET_MASK_ALL};

    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_mkdir(storage, LFRFID_SETTINGS_FOLDER);
    furi_record_close(RECORD_STORAGE);

    bool result = saved_struct_save(
        LFRFID_SETTINGS_PATH,
        &settings,
        sizeof(LFRFIDSettings),
        LFRFID_SETTINGS_MAGIC,
        LFRFID_SETTINGS_VERSION);

    if(!result) {
        FURI_LOG_E(TAG, "Failed to save %s", LFRFID_SETTINGS_PATH);
    }

    return result;
}
