// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <furi.h>
#include <gui/gui.h>
#include <stdatomic.h>

typedef struct {
    void* owner;
    bool (*request)(void*,uint8_t*);
    void (*reply)(void*,uint8_t,const char*);
    uint32_t (*tune)(void*,uint32_t);
    float (*strength)(void*);
    FuriMessageQueue* keys;
    ViewPort* view;
    _Atomic(const char*) status;
    atomic_uint presses, event_tick;
    // ISR owns the producer slot until presses is published.
    struct { unsigned press; uint16_t durations[50]; } wave[4];
    atomic_uint delivered;
    atomic_bool active, exit_requested;
} RemoteRx;
void remote_rx_run(RemoteRx* rx, uint32_t frequency);
