// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stdint.h>
// Factory LED remote used in the bench fixture fast-only.sub.
#define KAT_LED_WORD 0x731503u
// One frame starts high, contains 24 high/low pairs, then a stop pulse and gap.
typedef enum { LedMatch, LedLength, LedTiming, LedPattern } LedCheck;
static inline LedCheck kat_led_check(const int32_t* run, unsigned count, bool any_button) {
    if(count != 50) return LedLength;
    if(run[48] < 70 || run[48] > 2000 || run[49] > -3000 || run[49] < -30000)
        return LedTiming;
    unsigned frac[24], sum[2]={0}, num[2]={0}, min_period=UINT16_MAX, max_period=0;
    for(unsigned bit=0; bit<24; bit++) {
        int32_t hi=run[bit*2], lo=run[bit*2+1];
        if(hi<50 || hi>2300 || lo > -20 || lo < -2400) return LedTiming;
        unsigned period=(unsigned)(hi-lo);
        if(period<370 || period>3200) return LedTiming;
        if(period<min_period) min_period=period;
        if(period>max_period) max_period=period;
        frac[bit]=(unsigned)hi*100/period;
        unsigned expected=(KAT_LED_WORD>>(23-bit))&1;
        if(any_button && bit>=20) continue;
        sum[expected]+=frac[bit];
        num[expected]++;
    }
    if(max_period*10>min_period*17) return LedTiming;
    unsigned a=sum[0]/num[0], b=sum[1]/num[1];
    if(b<a+32) return LedPattern;
    for(unsigned bit=0;bit<24;bit++) {
        unsigned expected=(KAT_LED_WORD>>(23-bit))&1;
        if(any_button && bit>=20) expected=(frac[bit]>(a+b)/2);
        unsigned center=expected?b:a;
        if(frac[bit]+15<center || frac[bit]>center+15) return LedPattern;
    }
    return LedMatch;
}

static inline LedCheck kat_fast_led_check(const int32_t* run, unsigned count) {
    return kat_led_check(run,count,false);
}
