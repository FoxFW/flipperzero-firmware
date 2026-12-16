#include "loader_settings.h"

#include <storage/storage.h>
#include <toolbox/saved_struct.h>

#define LOADER_SETTINGS_PATH    EXT_PATH(".loader.settings")
#define LOADER_SETTINGS_MAGIC   0x1F
#define LOADER_SETTINGS_VERSION 1

void loader_settings_load(LoaderSettings* settings) {
    settings->ignore_api_mismatch = 0;
    saved_struct_load(
        LOADER_SETTINGS_PATH,
        settings,
        sizeof(LoaderSettings),
        LOADER_SETTINGS_MAGIC,
        LOADER_SETTINGS_VERSION);
}

void loader_settings_save(const LoaderSettings* settings) {
    saved_struct_save(
        LOADER_SETTINGS_PATH,
        settings,
        sizeof(LoaderSettings),
        LOADER_SETTINGS_MAGIC,
        LOADER_SETTINGS_VERSION);
}
