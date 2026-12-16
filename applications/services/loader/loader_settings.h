#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t ignore_api_mismatch;
} LoaderSettings;

void loader_settings_load(LoaderSettings* settings);

void loader_settings_save(const LoaderSettings* settings);
