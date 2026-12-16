// SPDX-License-Identifier: GPL-3.0-or-later
#include <furi.h>
#include <furi_hal.h>
#include <bt/bt_service/bt.h>
#include <bt/bt_settings.h>
#include <profiles/serial_profile.h>
#include <gui/gui.h>
#include <power/power_service/power.h>
#include <stdio.h>
#include <lib/subghz/devices/devices.h>
#include <toolbox/level_duration.h>
#include <stdatomic.h>
#include "kat_fast_led.h"
#include "remote_rx.h"
#include "kat_pocket_remote_icons.h"

#define HZ 433920000
// Measured against the original bench LED transmitter using the same HackRF.
#define LED_TX_HZ 433800000
#define LED_FRAME_COUNT 19
typedef struct {
    FuriHalBleProfileBase base;
    BleServiceSerial* svc;
} Profile;

typedef struct {
    uint8_t cmd;
    uint16_t frame[50];
} Request;

typedef struct {
    RemoteRx cloud;
    Bt* bt;
    Profile* profile;
    const SubGhzDevice* radio;
    ViewPort* view;
    FuriMessageQueue *keys, *requests;
    atomic_bool ready, receiving, transmitting, about, enabled, error;
    atomic_uint hits;
    atomic_uint unknown_groups;
    unsigned valid_edges;
    atomic_uint last_named_ms;
    atomic_bool heard_named;
    bool preview_enabled, collecting, pending, armed;
    int8_t threshold, peak;
    uint8_t counts[128], snapshot[64], pre, length;
    uint32_t tags[128], trigger_ms, rx_start_ms, last_sample_ms, preview_hz;
    uint8_t quiet;

    int32_t train[50];
    unsigned size, tx_index;
    uint32_t last_poll;
    atomic_uint rx_hz;
    uint32_t requested_hz;
    atomic_bool links;
    bool external;
    atomic_uint dual;
    const SubGhzDevice* internal;
    int8_t dual_peak[2];
    uint16_t dual_samples;
    uint32_t dual_origin, dual_snapshot_seq;
    bool led_preview, led_latched, led_delivered;
    uint16_t led_snapshot[50], led_readout[50];
    uint32_t led_end_ms;
    uint16_t last_frame[50];
    uint16_t tx_frame[50];
    uint8_t input_frame[104];
    size_t input_size;
    atomic_bool input_consumed;
} Remote;

static const FuriHalBleProfileTemplate profile_template;
static FuriHalBleProfileBase* profile_open(void* ctx) {
    UNUSED(ctx);
    Profile* p=malloc(sizeof(Profile));
    p->base.config=&profile_template;
    p->svc=ble_svc_serial_start();
    return &p->base;
}
static void profile_close(FuriHalBleProfileBase* base) {
    Profile* p=(Profile*)base;
    ble_svc_serial_stop(p->svc);
    free(p);
}
static void profile_config(GapConfig* cfg, void* ctx) {
    ble_profile_serial->get_gap_config(cfg,ctx);
}
static const FuriHalBleProfileTemplate profile_template={
    .start=profile_open,.stop=profile_close,.get_gap_config=profile_config};

static uint16_t incoming(SerialServiceEvent event,void* ctx) {
    Remote* r=ctx;
    if(event.event==SerialServiceEventTypeDataReceived) {
        for(size_t i=0;i<event.data.size;i++) {
            uint8_t byte=event.data.buffer[i];
            if(r->input_size<3 && byte!=(uint8_t)"KP1"[r->input_size]) {
                r->input_size=(byte=='K')?1:0;
                continue;
            }
            r->input_frame[r->input_size++]=byte;
            if(r->input_size<4) continue;
            uint8_t cmd=r->input_frame[3];
            size_t needed=(cmd=='L'||cmd=='q')?104:(cmd=='F')?8:(cmd=='V'||cmd=='A')?5:4;
            if(r->input_size==needed) {
                Request request={.cmd=cmd};
                if(needed>4) memcpy(request.frame,r->input_frame+4,needed-4);
                furi_message_queue_put(r->requests,&request,0);
                r->input_size=0;
            }
        }
        atomic_store(&r->input_consumed,true);
    }
    return 128;
}
// Store transition counts only. Each display column covers eight milliseconds.
static void finish_preview(Remote* r,uint32_t now) {
    if(!r->collecting) return;
    uint32_t first=r->trigger_ms/8-r->pre;
    uint32_t bins=r->pre+1+(now-r->trigger_ms)/8;
    r->length=MIN(bins,(uint32_t)r->pre+48);
    FURI_CRITICAL_ENTER();
    for(unsigned i=0;i<r->length;i++) {
        unsigned slot=(first+i)%128;
        r->snapshot[i]=(r->tags[slot]==first+i)?r->counts[slot]:0;
    }
    FURI_CRITICAL_EXIT();
    // Named LED frames already have their own recording; do not also label them unknown.
    uint32_t named_age=now-atomic_load(&r->last_named_ms);
    r->pending=(r->led_preview && r->led_latched) || !atomic_load(&r->heard_named) || named_age>now-r->trigger_ms+r->pre*8;
    r->collecting=false;
}

static void monitor_preview(Remote* r) {
    if(!r->preview_enabled || !atomic_load(&r->receiving)) return;
    uint32_t now=furi_get_tick();
    if(now-r->last_sample_ms<8) return;
    r->last_sample_ms=now;
    int8_t level=(int8_t)subghz_devices_get_rssi(r->radio);
    if(!r->pending && !r->collecting && r->armed && level>=r->threshold) {
        FURI_CRITICAL_ENTER();
        r->led_latched=false;
        if(r->led_preview && atomic_load(&r->heard_named) &&
           now-atomic_load(&r->last_named_ms)<=128) {
            memcpy(r->led_snapshot,r->last_frame,sizeof(r->led_snapshot));
            r->led_end_ms=atomic_load(&r->last_named_ms);
            r->led_latched=true;
        }
        r->collecting=true;
        FURI_CRITICAL_EXIT();
        r->armed=false;
        r->trigger_ms=now;
        r->preview_hz=atomic_load(&r->rx_hz);
        r->pre=MIN((now-r->rx_start_ms)/8,16u);
        r->peak=level;
    }
    if(r->collecting) {
        if(level>r->peak) r->peak=level;
        if(now-r->trigger_ms>=384) finish_preview(r,now);
    }
    if(level<=r->threshold-5) {
        if(r->quiet<3) r->quiet++;
        if(r->quiet>=3) r->armed=true;
    } else r->quiet=0;
}
// Bound the BLE preview to a 24-bit LED-style PWM envelope. Android identifies the protocol.
static bool led_pwm_frame(const int32_t* train) {
    if(train[48]<70 || train[48]>2000 || train[49]>-3000 || train[49]<-30000) return false;
    for(unsigned i=0;i<48;i+=2) {
        int32_t high=train[i], low=-train[i+1];
        if(high<50 || low<20 || high>2300 || low>2400) return false;
        int32_t period=high+low;
        if(period<370 || period>3200) return false;
        int32_t duty=100*high/period;
        if(duty<10 || (duty>40 && duty<60) || duty>90) return false;
    }
    return true;
}
// Called only after the Princeton PWM framing and duty checks.
static bool bench_lamp_frame(const int32_t* frame) {
    unsigned address=0;
    for(unsigned i=0;i<20;i++)
        address=(address<<1)|(frame[2*i]>-frame[2*i+1]);
    return address==(KAT_LED_WORD>>4) || address==(0x555403u>>4);
}
static void edge(bool high,uint32_t us,void* ctx) {
    Remote* r=ctx;
    if(r->preview_enabled) {
        uint32_t bin=furi_get_tick()/8;
        unsigned slot=bin%128;
        if(r->tags[slot]!=bin){r->tags[slot]=bin;r->counts[slot]=0;}
        if(r->counts[slot]<255) r->counts[slot]++;
    }
    if(!high && us>=3000) {
        bool known=false;
        if(r->size==49) {
            r->train[49]=-(int32_t)MIN(us,30001u);
            if(led_pwm_frame(r->train)) {
                for(unsigned i=0;i<50;i++) r->last_frame[i]=abs(r->train[i]);
                if(r->led_preview && r->collecting && !r->led_latched) {
                    memcpy(r->led_snapshot,r->last_frame,sizeof(r->led_snapshot));
                    r->led_end_ms=furi_get_tick();
                    r->led_latched=true;
                }
                if(atomic_load(&r->cloud.active) &&
                   (!atomic_load(&r->heard_named) || furi_get_tick()-atomic_load(&r->last_named_ms)>220)) {
                    atomic_store(&r->cloud.event_tick,furi_get_tick());
                    unsigned press=atomic_load(&r->cloud.presses)+1;
                    unsigned slot=press%4;
                    r->cloud.wave[slot].press=0;
                    if(us<=UINT16_MAX && bench_lamp_frame(r->train)) {
                        memcpy(r->cloud.wave[slot].durations,r->last_frame,sizeof(r->last_frame));
                        r->cloud.wave[slot].durations[49]=(uint16_t)us;
                        r->cloud.wave[slot].press=press;
                    }
                    atomic_fetch_add(&r->cloud.presses,1);
                }
                known=true;
                atomic_store(&r->last_named_ms,furi_get_tick());
                atomic_store(&r->heard_named,true);
                atomic_fetch_add(&r->hits,1);
            }
        }
        if(!known && r->valid_edges>=12) atomic_fetch_add(&r->unknown_groups,1);
        r->valid_edges=0;
        r->size=0;
    } else if(r->size<50 && high==(r->size%2==0)) {
        r->train[r->size++]=high?(int32_t)us:-(int32_t)us;
    } else r->size=50;
    if(us>=80 && us<3000 && r->valid_edges<255) r->valid_edges++;
}
static void rx(Remote* r,bool enable) {
    if(enable==atomic_load(&r->receiving)) return;
    if(enable) {
        atomic_store(&r->heard_named,false);
        memset(r->counts,0,sizeof(r->counts));
        r->rx_start_ms=furi_get_tick();
        r->armed=true; r->quiet=0;
        r->valid_edges=0;
        atomic_store(&r->unknown_groups,0);
        r->size=0;
        subghz_devices_flush_rx(r->radio);
        subghz_devices_start_async_rx(r->radio,edge,r);
    } else {
        subghz_devices_stop_async_rx(r->radio);
        finish_preview(r,furi_get_tick());
        subghz_devices_idle(r->radio);
    }
    atomic_store(&r->receiving,enable);
}
static LevelDuration led_pulse(void* ctx) {
    Remote* r=ctx;
    unsigned i=r->tx_index++;
    if(i>=50*LED_FRAME_COUNT) return level_duration_reset();
    unsigned pos=i%50;
    return level_duration_make((pos%2)==0,r->tx_frame[pos]);
}
static bool send_led(Remote* r,const uint16_t* frame) {
    int32_t signed_frame[50];
    for(unsigned i=0;i<50;i++) signed_frame[i]=(i%2)?-(int32_t)frame[i]:frame[i];
    if(kat_fast_led_check(signed_frame,50)!=LedMatch) return false;
    for(unsigned i=0;i<24;i++) {
        bool expected=(KAT_LED_WORD>>(23-i))&1;
        if((frame[i*2]>frame[i*2+1])!=expected) return false;
    }
    // Recover the LED symbol period from edge pairs: CC1101 OOK slicing
    // stretches highs at the expense of lows. The archived RX frame stays intact.
    uint32_t period_sum=0;
    for(unsigned i=0;i<48;i++) period_sum+=frame[i];
    uint16_t unit=(period_sum+48)/96;
    for(unsigned i=0;i<24;i++) {
        bool one=(KAT_LED_WORD>>(23-i))&1;
        uint16_t high=(one?3u:1u)*unit-4u;
        r->tx_frame[2*i]=high;
        r->tx_frame[2*i+1]=4u*unit-high;
    }
    r->tx_frame[48]=unit;
    r->tx_frame[49]=3924; // Measured inter-frame low on this specific LED remote.
    if(!furi_hal_region_is_frequency_allowed(LED_TX_HZ)) return false;
    bool resume=atomic_load(&r->receiving);
    rx(r,false);
    atomic_store(&r->transmitting,true);
    view_port_update(r->view);
    subghz_devices_set_frequency(r->radio,LED_TX_HZ);
    r->tx_index=0;
    bool ok=subghz_devices_start_async_tx(r->radio,led_pulse,r);
    if(ok) {
        uint32_t start=furi_get_tick();
        while(!subghz_devices_is_async_complete_tx(r->radio) && furi_get_tick()-start<1000)
            furi_delay_ms(5);
        ok=subghz_devices_is_async_complete_tx(r->radio);
        subghz_devices_stop_async_tx(r->radio);
        subghz_devices_idle(r->radio);
    }
    atomic_store(&r->rx_hz,subghz_devices_set_frequency(r->radio,r->requested_hz));
    atomic_store(&r->transmitting,false);
    rx(r,resume);
    return ok;
}
/* Both receivers remain tuned continuously. Poll RSSI locally between BLE requests. */
static void dual_stop(Remote* r) {
    unsigned mode=atomic_exchange(&r->dual,0);
    if(!mode) return;
    subghz_devices_stop_async_rx(mode==1?r->radio:r->internal);
    subghz_devices_idle(r->internal);
    subghz_devices_sleep(r->internal);
    subghz_devices_idle(r->radio);
    subghz_devices_load_preset(r->radio,FuriHalSubGhzPresetOok650Async,NULL);
    atomic_store(&r->rx_hz,subghz_devices_set_frequency(r->radio,r->requested_hz));
}

static uint8_t dual_start(Remote* r,unsigned mode) {
    if(!r->external || !r->internal || !subghz_devices_is_connect(r->radio)) return 4;
    if(atomic_load(&r->receiving) || atomic_load(&r->dual)) return 2;
    if(!subghz_devices_is_frequency_valid(r->internal,r->requested_hz)) return 3;
    r->size=0;
    r->valid_edges=0;
    r->preview_enabled=false;
    atomic_store(&r->hits,0);
    subghz_devices_reset(r->internal);
    for(unsigned i=0;i<2;i++) {
        const SubGhzDevice* dev=i?r->radio:r->internal;
        bool am=(mode==1)==(i==1);
        subghz_devices_idle(dev);
        subghz_devices_load_preset(dev,am?FuriHalSubGhzPresetOok650Async:FuriHalSubGhzPreset2FSKDev238Async,NULL);
        subghz_devices_set_frequency(dev,r->requested_hz);
        subghz_devices_flush_rx(dev);
        if(am) subghz_devices_start_async_rx(dev,edge,r);
        else subghz_devices_set_rx(dev);
    }
    r->dual_peak[0]=r->dual_peak[1]=INT8_MIN;
    r->dual_samples=0;
    r->dual_origin=furi_get_tick();
    atomic_store(&r->dual,mode);
    return 0;
}

static void dual_sample(Remote* r) {
    if(!atomic_load(&r->dual)) return;
    int8_t values[2]={(int8_t)subghz_devices_get_rssi(r->internal),(int8_t)subghz_devices_get_rssi(r->radio)};
    for(unsigned i=0;i<2;i++) if(values[i]>r->dual_peak[i]) r->dual_peak[i]=values[i];
    if(r->dual_samples<UINT16_MAX) r->dual_samples++;
}

static void handle(Remote* r,const Request* request) {
    uint8_t cmd=request->cmd;
    if(cmd=='H') atomic_store(&r->ready,true);
    if(!atomic_load(&r->ready)) return;
    r->last_poll=furi_get_tick();
    uint8_t status=0;
    if(cmd=='D' || cmd=='E') status=dual_start(r,cmd=='D'?1:2);
    else if(cmd=='J' || cmd=='K') { if(!atomic_load(&r->dual)) status=2; }
    else if(atomic_load(&r->dual) && cmd!='H' && cmd!='S' && cmd!='X') status=2;
    else if(cmd=='V' || cmd=='A') {
        int8_t threshold=(int8_t)request->frame[0];
        if(atomic_load(&r->receiving)) status=2;
        else {
            r->preview_enabled=threshold>=-100 && threshold<=-30;
            r->led_preview=(cmd=='A');
            r->led_latched=false; r->led_delivered=false;
            r->threshold=threshold;
            r->collecting=false; r->pending=false;
        }
    } else if(cmd=='B' && r->led_delivered) { /* measured LED snapshot */ } else if(cmd=='W') { /* preview delivery below */ }
    else if(cmd=='R') rx(r,true);
    else if(cmd=='S'||cmd=='X') { dual_stop(r); rx(r,false); }
    else if(cmd=='F') {
        uint32_t hz;
        memcpy(&hz,request->frame,sizeof(hz));
        if(!subghz_devices_is_frequency_valid(r->radio,hz)) status=3;
        else {
            bool resume=atomic_load(&r->receiving);
            rx(r,false);
            r->requested_hz=hz;
            atomic_store(&r->rx_hz,subghz_devices_set_frequency(r->radio,hz));
            rx(r,resume);
        }
    }
    else if(cmd=='L') status=send_led(r,request->frame)?0:1;
    else if(cmd!='P' && cmd!='M' && cmd!='U' && cmd!='H') status=2;
    uint8_t reply[115]={'K','P','1',cmd,status,atomic_load(&r->receiving)|(r->external?2:0)};
    FURI_CRITICAL_ENTER();
    uint32_t hits=atomic_load(&r->hits);
    memcpy(reply+6,&hits,4);
    memcpy(reply+10,r->last_frame,100);
    uint32_t frame_end=atomic_load(&r->last_named_ms)-r->dual_origin;
    uint32_t sample_end=furi_get_tick()-r->dual_origin;
    FURI_CRITICAL_EXIT();
    if(cmd=='K' && !status) {
        memcpy(reply+6,&r->dual_snapshot_seq,4);
        memcpy(reply+10,r->led_readout,100);
    }
    if(cmd=='F') {
        uint32_t tuned=atomic_load(&r->rx_hz);
        memcpy(reply+10,&tuned,sizeof(tuned));
    }
    // Advertise RSSI polling; keep legacy replies exactly 110 bytes.
    if(cmd=='H') reply[5] |= 0xf8;
    if(atomic_load(&r->dual)) reply[5]|=1;
    if((cmd=='D' || cmd=='E') && !status) reply[5]|=0x08; /* dual LED snapshots */
    if(cmd=='J' && !status) {
        memcpy(r->led_readout,reply+10,100);
        r->dual_snapshot_seq=hits;
        reply[9]=1; /* session-relative millisecond clock */
        memcpy(reply+16,&sample_end,4);
        memcpy(reply+20,&frame_end,4);
        memcpy(reply+12,&hits,sizeof(hits));
        reply[6]=(uint8_t)atomic_load(&r->dual);
        reply[7]=(uint8_t)r->dual_peak[0];
        reply[8]=(uint8_t)r->dual_peak[1];
        memcpy(reply+10,&r->dual_samples,2);
        r->dual_peak[0]=r->dual_peak[1]=INT8_MIN;
        r->dual_samples=0;
    }
    if(cmd=='U' && r->pending) reply[5] |= 0x20;
    if(cmd=='B' && !status) {
        memcpy(reply+10,r->led_readout,sizeof(r->led_readout));
        r->led_delivered=false;
    }
    if(cmd=='W') {
        memset(reply+6,0,104);
        if(r->pending) {
            reply[6]=r->length; reply[7]=r->pre; reply[8]=(uint8_t)r->peak;
            memcpy(reply+9,&r->preview_hz,4);
            uint32_t age=furi_get_tick()-r->trigger_ms;
            memcpy(reply+13,&age,4);
            memcpy(reply+17,r->snapshot,r->length);
            if(r->led_preview && r->led_latched) {
                memcpy(r->led_readout,r->led_snapshot,sizeof(r->led_readout));
                r->led_delivered=true;
                reply[5]|=0x10;
                int32_t end_offset=(int32_t)(r->led_end_ms-r->trigger_ms);
                memcpy(reply+82,&end_offset,4);
            }
            r->pending=false;
        }
    }
    if((cmd=='M' || cmd=='U') && atomic_load(&r->receiving)) {
        reply[110]=(uint8_t)(int8_t)subghz_devices_get_rssi(r->radio);
    }
    if(cmd=='U') {
        uint32_t count=atomic_load(&r->unknown_groups);
        memcpy(reply+111,&count,sizeof(count));
    }
    ble_svc_serial_update_tx(r->profile->svc, reply, cmd=='U' ? 115 : cmd=='M' ? 111 : 110);
    if(cmd=='X') atomic_store(&r->ready,false);
    if(cmd!='P' && cmd!='M' && cmd!='U') view_port_update(r->view);
}
static bool cloud_request(void* ctx,uint8_t* data) {
    Remote* r=ctx;
    if(r->profile && atomic_exchange(&r->input_consumed,false))
        ble_svc_serial_notify_buffer_is_empty(r->profile->svc);
    Request req;
    if(furi_message_queue_get(r->requests,&req,0)!=FuriStatusOk || req.cmd!='q') return false;
    memcpy(data,req.frame,100);
    return true;
}
static void cloud_reply(void* ctx,uint8_t code,const char* value) {
    Remote* r=ctx;
    if(r->profile && atomic_exchange(&r->input_consumed,false))
        ble_svc_serial_notify_buffer_is_empty(r->profile->svc);
    uint8_t reply[110]={'K','P','1','q',code};
    strlcpy((char*)reply+6,value,104);
    if(r->profile) ble_svc_serial_update_tx(r->profile->svc,reply,sizeof(reply));
}
static uint32_t cloud_tune(void* ctx,uint32_t hz) {
    Remote* r=ctx;
    if(!subghz_devices_is_frequency_valid(r->internal,hz)) return 0;
    rx(r,false);
    uint32_t actual=subghz_devices_set_frequency(r->internal,hz);
    rx(r,true);
    return actual;
}
static float cloud_strength(void* ctx) {
    return subghz_devices_get_rssi(((Remote*)ctx)->internal);
}
static void input(InputEvent* e,void* ctx) {
    Remote* r=ctx;
    if(e->key==InputKeyBack && atomic_load(&r->cloud.active) && (e->type==InputTypeShort || e->type==InputTypeLong)) {
        atomic_store(&r->cloud.exit_requested,true);
        return;
    }
    if(e->type==InputTypeShort) furi_message_queue_put(r->keys,&e->key,0);
}
static void draw(Canvas* c,void* ctx) {
    Remote* r=ctx;
    canvas_clear(c);
    canvas_draw_icon(c,2,1,&I_kat_10px);
    canvas_set_font(c,FontPrimary);
    canvas_draw_str(c,16,10,"KAT Pocket Remote");
    canvas_draw_line(c,1,14,126,14);
    canvas_set_font(c,FontSecondary);
    if(atomic_load(&r->about)) {
        if(atomic_load(&r->links)) {
            canvas_draw_str(c,3,25,"github.com/KaraZajac");
            canvas_draw_str(c,3,35,"  /KAT-Mobile");
            canvas_draw_str(c,3,47,"github.com/viruskrew");
            canvas_draw_str(c,3,62,"< Credits");
        } else {
            canvas_draw_icon(c,3,18,&I_cookie_small);
            canvas_draw_str(c,24,27,"[ REMOTE v0.12 ]");
            canvas_draw_str(c,24,38,"Coded by CooKie");
            canvas_draw_str(c,3,49,"Thanks to Kara Zajac");
            canvas_draw_str(c,3,62,"Back");
            canvas_draw_str_aligned(c,126,62,AlignRight,AlignBottom,"GitHub >");
        }
        return;
    }
    if(atomic_load(&r->cloud.active)) {
        canvas_draw_str(c,3,26,"REMOTE RX   /   WI-FI");
        canvas_draw_str(c,3,39,atomic_load(&r->cloud.status));
        char count[32];
        snprintf(count,sizeof(count),"Published %u  /  heard %u",atomic_load(&r->cloud.delivered),atomic_load(&r->cloud.presses));
        canvas_draw_str(c,3,50,count);
        canvas_draw_str(c,3,62,"Back: Stop");
        return;
    }
    const char* state=atomic_load(&r->error)?"Bluetooth unavailable":
        !atomic_load(&r->enabled)?"Bluetooth off":
        atomic_load(&r->transmitting)?"TX LED":
        atomic_load(&r->dual)?"Dual AM + FM":
        atomic_load(&r->receiving)?"Working":
        atomic_load(&r->ready)?"Connected":"Waiting for KAT Mobile";
    canvas_set_font(c,FontPrimary);
    canvas_draw_str_aligned(c,64,32,AlignCenter,AlignBottom,state);
    canvas_set_font(c,FontSecondary);
    uint32_t khz=((atomic_load(&r->transmitting)?LED_TX_HZ:atomic_load(&r->rx_hz))+500)/1000;
    char channel[32];
    snprintf(channel,sizeof(channel),"%s  |  %lu.%03lu MHz  |  AM",r->external?"EXT":"INT",(unsigned long)(khz/1000),(unsigned long)(khz%1000));
    if(atomic_load(&r->dual)) snprintf(channel,sizeof(channel),"%s",atomic_load(&r->dual)==1?"INT FM  |  EXT AM":"INT AM  |  EXT FM");
    canvas_draw_str_aligned(c,64,46,AlignCenter,AlignBottom,channel);
    canvas_draw_line(c,1,51,126,51);
    canvas_draw_str(c,1,62,"< About  > Wi-Fi");
    canvas_draw_str_aligned(c,126,62,AlignRight,AlignBottom,
        !atomic_load(&r->enabled)?"OK: Enable":atomic_load(&r->ready)?"OK: End":"Back: Exit");
}
static void open_ble(Remote* r) {
    r->profile=(Profile*)bt_profile_start(r->bt,&profile_template,NULL);
    atomic_store(&r->error,r->profile==NULL);
    if(r->profile) ble_svc_serial_set_callbacks(r->profile->svc,128,incoming,r);
}
int32_t kat_pocket_remote_app(void* arg) {
    UNUSED(arg);
    Remote* r=calloc(1,sizeof(Remote));
    r->requests=furi_message_queue_alloc(4,sizeof(Request));
    r->keys=furi_message_queue_alloc(8,sizeof(InputKey));
    r->bt=furi_record_open(RECORD_BT);
    subghz_devices_init();
    r->internal=r->radio=subghz_devices_get_by_name("cc1101_int");
    Power* power=furi_record_open(RECORD_POWER);
    bool otg=power_is_otg_enabled(power);
    const SubGhzDevice* ext=subghz_devices_get_by_name("cc1101_ext");
    if(ext) {
        if(!otg) power_enable_otg(power,true);
        furi_delay_ms(20);
        if(subghz_devices_is_connect(ext) && subghz_devices_begin(ext)) {
            r->radio=ext;
            r->external=true;
        } else if(!otg) power_enable_otg(power,false);
    }
    subghz_devices_reset(r->radio);
    subghz_devices_idle(r->radio);
    subghz_devices_load_preset(r->radio,FuriHalSubGhzPresetOok650Async,NULL);
    r->requested_hz=HZ;
    atomic_store(&r->rx_hz,subghz_devices_set_frequency(r->radio,HZ));
    BtSettings settings;
    bt_settings_load(&settings);
    atomic_store(&r->enabled,settings.enabled);
    r->view=view_port_alloc();
    view_port_draw_callback_set(r->view,draw,r);
    view_port_input_callback_set(r->view,input,r);
    Gui* gui=furi_record_open(RECORD_GUI);
    gui_add_view_port(gui,r->view,GuiLayerFullscreen);
    if(settings.enabled) open_ble(r);
    for(;;) {
        InputKey k;
        if(furi_message_queue_get(r->keys,&k,r->preview_enabled && atomic_load(&r->receiving)?4:15)==FuriStatusOk) {
            if(atomic_load(&r->about)) {
                if(k==InputKeyBack) {
                    atomic_store(&r->about,false);
                    atomic_store(&r->links,false);
                } else if(k==InputKeyRight || k==InputKeyLeft)
                    atomic_store(&r->links,k==InputKeyRight);
            }
            else if(k==InputKeyBack) break;
            else if(k==InputKeyRight) {
                dual_stop(r);
                rx(r,false);
                const SubGhzDevice* previous=r->radio;
                r->radio=r->internal;
                bool powered=power_is_otg_enabled(power);
                if(!powered) power_enable_otg(power,true);
                subghz_devices_reset(r->radio);
                subghz_devices_load_preset(r->radio,FuriHalSubGhzPresetOok650Async,NULL);
                uint32_t hz=subghz_devices_set_frequency(r->radio,HZ);
                r->cloud.keys=r->keys;
                r->cloud.owner=r;
                r->cloud.request=cloud_request;
                r->cloud.reply=cloud_reply;
                r->cloud.strength=cloud_strength;
                r->cloud.tune=cloud_tune;
                r->cloud.view=r->view;
                atomic_store(&r->cloud.status,"Starting");
                atomic_store(&r->cloud.presses,0);
                atomic_store(&r->cloud.delivered,0);
                atomic_store(&r->cloud.exit_requested,false);
                atomic_store(&r->cloud.active,true);
                rx(r,true);
                remote_rx_run(&r->cloud,hz);
                rx(r,false);
                atomic_store(&r->cloud.active,false);
                r->radio=previous;
                subghz_devices_load_preset(r->radio,FuriHalSubGhzPresetOok650Async,NULL);
                atomic_store(&r->rx_hz,subghz_devices_set_frequency(r->radio,r->requested_hz));
                if(!powered) power_enable_otg(power,false);
            }
            else if(k==InputKeyLeft) atomic_store(&r->about,true);
            else if(k==InputKeyOk && !settings.enabled) {
                settings.enabled=true;
                bt_settings_save(&settings);
                atomic_store(&r->enabled,true);
                open_ble(r);
            } else if(k==InputKeyOk && atomic_load(&r->ready)) {
                dual_stop(r); rx(r,false);
                atomic_store(&r->ready,false);
                bt_disconnect(r->bt);
            }
            view_port_update(r->view);
        }
        if(r->profile && atomic_exchange(&r->input_consumed,false))
            ble_svc_serial_notify_buffer_is_empty(r->profile->svc);
        dual_sample(r);
        monitor_preview(r);
        Request request;
        if(furi_message_queue_get(r->requests,&request,0)==FuriStatusOk) {
            if(request.cmd=='q' && ((uint8_t*)request.frame)[0]=='O' && !atomic_load(&r->receiving)) {
                InputKey key=InputKeyRight;
                atomic_store(&r->about,false);
                furi_message_queue_put(r->keys,&key,0);
                cloud_reply(r,0,"Opening");
            } else handle(r,&request);
        }
        if(atomic_load(&r->ready) && furi_get_tick()-r->last_poll>5000) {
            dual_stop(r); rx(r,false); atomic_store(&r->ready,false); view_port_update(r->view);
        }
    }
    dual_stop(r); rx(r,false);
    if(r->profile) {
        ble_svc_serial_set_callbacks(r->profile->svc,0,NULL,NULL);
        bt_profile_restore_default(r->bt);
    }
    subghz_devices_sleep(r->radio);
    if(r->external) subghz_devices_end(r->radio);
    subghz_devices_deinit();
    if(r->external && !otg) power_enable_otg(power,false);
    furi_record_close(RECORD_POWER);
    view_port_enabled_set(r->view,false);
    gui_remove_view_port(gui,r->view);
    view_port_free(r->view);
    furi_record_close(RECORD_GUI);
    furi_record_close(RECORD_BT);
    furi_message_queue_free(r->keys);
    furi_message_queue_free(r->requests);
    free(r);
    return 0;
}
