// SPDX-License-Identifier: GPL-3.0-or-later
#include "remote_rx.h"
#include <furi_hal.h>
#include <storage/storage.h>
#include <input/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#define DIR "/ext/apps_data/kat_pocket_remote"
#define FEED "kat/home/rx/princeton"
#define SYNC "kat/home/rx/sync"
#define SAMPLE_COUNT 12
#define TRACE_BINS 24
#define BIN_MS 50

typedef struct { char host[99], user[99], pass[99]; unsigned port; uint32_t hz; } Broker;
typedef struct { uint32_t time,hz; } Entry;
typedef struct {
    RemoteRx* rx;
    FuriHalSerialHandle* serial;
    FuriStreamBuffer* bytes;
    Storage* sd;
    File* log;
    Broker broker, draft;
    uint32_t ledger,count,hz,handled,latest,next,limit,last_sample,last_report,next_try,detail,last_network;
    uint8_t samples[SAMPLE_COUNT], ns;
    bool online,stopped,scanning,sd_error;
    char command[680],line[256],aps[20][33],associated[33],ssid[33],wifi_pass[65];
    uint32_t trace_bin[TRACE_BINS], last_rssi;
    uint8_t trace_value[TRACE_BINS], rssi;
    size_t used;
    unsigned networks;
} Modem;

static void status(Modem* m,const char* s) {
    atomic_store(&m->rx->status,s);
    view_port_update(m->rx->view);
}

static void journal_open(Modem* m) {
    m->log=storage_file_alloc(m->sd);
    if(!storage_file_open(m->log,DIR "/presses.bin",FSAM_READ_WRITE,FSOM_OPEN_ALWAYS)) goto fail;
    uint64_t size=storage_file_size(m->log);
    if(!size) {
        m->ledger=furi_hal_random_get()|1u;
        if(storage_file_write(m->log,&m->ledger,4)!=4 || !storage_file_sync(m->log)) goto fail;
    } else {
        if(size<4 || size>UINT32_MAX || storage_file_read(m->log,&m->ledger,4)!=4 || !m->ledger) goto fail;
        m->count=(size-4)/sizeof(Entry);
        uint32_t end=4+m->count*sizeof(Entry);
        if(size!=end && (!storage_file_seek(m->log,end,true) || !storage_file_truncate(m->log))) goto fail;
    }
    storage_file_close(m->log);
    m->latest=m->count;
    return;
fail:
    if(storage_file_is_open(m->log)) storage_file_close(m->log);
    m->sd_error=true;
    status(m,"SD journal unavailable");
}

// Fixed slots within small banks keep the original SD journal readable.
static bool trace_io(Modem* m,unsigned seq,uint8_t* bins,bool write) {
    char path[96];
    snprintf(path,sizeof(path),DIR "/rssi_%08lx_%08x.bin",(unsigned long)m->ledger,(seq-1)/64);
    uint32_t offset=((seq-1)%64)*(TRACE_BINS+1);
    File* f=m->log;
    if(!storage_file_open(f,path,write?FSAM_WRITE:FSAM_READ,write?FSOM_OPEN_ALWAYS:FSOM_OPEN_EXISTING)) return false;
    uint8_t record[TRACE_BINS+1];
    bool ok=(write || storage_file_size(f)>=offset+sizeof(record)) && storage_file_seek(f,offset,true);
    if(ok && write) {
        record[0]=0xa1;
        memcpy(record+1,bins,TRACE_BINS);
        ok=storage_file_write(f,record,sizeof(record))==sizeof(record) && storage_file_sync(f);
    } else if(ok) {
        ok=storage_file_read(f,record,sizeof(record))==sizeof(record) && record[0]==0xa1;
        if(ok) memcpy(bins,record+1,TRACE_BINS);
    }
    storage_file_close(f);
    return ok;
}

// A separate bank preserves the original journal and RSSI record layouts.
static bool wave_io(Modem* m,unsigned seq,uint16_t* timings,bool writing) {
    if(!seq || seq>m->count) return false;
    char path[96];
    snprintf(path,sizeof(path),DIR "/wave_%08lx_%08x.bin",(unsigned long)m->ledger,(seq-1)/64);
    File* f=m->log;
    if(!storage_file_open(f,path,writing?FSAM_WRITE:FSAM_READ,writing?FSOM_OPEN_ALWAYS:FSOM_OPEN_EXISTING)) return false;
    uint32_t offset=((seq-1)%64)*100;
    bool ok=(writing || storage_file_size(f)>=offset+100) && storage_file_seek(f,offset,true);
    if(ok && writing) ok=storage_file_write(f,timings,100)==100 && storage_file_sync(f);
    else if(ok) ok=storage_file_read(f,timings,100)==100;
    storage_file_close(f);
    for(unsigned i=0;ok && i<50;i++) ok=timings[i]>0;
    return ok;
}

// Each group of three printable digits holds one measured duration in microseconds.
static void wave_encode(char* out,const uint16_t* timings,unsigned count) {
    static const char digits[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    for(unsigned i=0;i<count;i++) {
        unsigned value=timings[i];
        *out++=digits[value>>12]; *out++=digits[(value>>6)&63]; *out++=digits[value&63];
    }
    *out=0;
}

static bool service(Modem* m) {
    if(atomic_load(&m->rx->exit_requested)) m->stopped=true;
    InputKey key;
    while(furi_message_queue_get(m->rx->keys,&key,0)==FuriStatusOk)
        if(key==InputKeyBack) m->stopped=true;
    uint32_t now=furi_get_tick();
    if(now-m->last_rssi>=15) {
        m->last_rssi=now;
        uint32_t bin=now/BIN_MS;
        unsigned slot=bin%TRACE_BINS;
        m->rssi=(uint8_t)(128+(int)CLAMP(m->rx->strength(m->rx->owner),0,-127));
        if(m->trace_bin[slot]!=bin || m->rssi>m->trace_value[slot]) m->trace_value[slot]=m->rssi;
        m->trace_bin[slot]=bin;
    }
    if(now-m->last_sample>=200) {
        m->last_sample=now;
        if(m->ns==SAMPLE_COUNT) {
            memmove(m->samples,m->samples+1,SAMPLE_COUNT-1);
            m->ns--;
        }
        m->samples[m->ns++]=m->rssi;
    }
    while(!m->sd_error && m->handled<atomic_load(&m->rx->presses)) {
        Entry e={furi_hal_rtc_get_timestamp(),m->hz};
        bool ok=storage_file_open(m->log,DIR "/presses.bin",FSAM_WRITE,FSOM_OPEN_EXISTING) &&
            storage_file_seek(m->log,4+m->count*sizeof(e),true) &&
            storage_file_write(m->log,&e,sizeof(e))==sizeof(e) && storage_file_sync(m->log);
        if(storage_file_is_open(m->log)) storage_file_close(m->log);
        if(!ok) {
            m->sd_error=true;
            status(m,"SD write failed");
            break;
        }
        m->handled++;
        m->count++;
        uint16_t timings[50];
        unsigned slot=m->handled%4;
        FURI_CRITICAL_ENTER();
        bool captured=m->rx->wave[slot].press==m->handled;
        if(captured) memcpy(timings,m->rx->wave[slot].durations,sizeof(timings));
        FURI_CRITICAL_EXIT();
        if(captured && !wave_io(m,m->count,timings,true)) status(m,"Pulse write failed");
        if(m->handled==atomic_load(&m->rx->presses)) {
            uint32_t end=atomic_load(&m->rx->event_tick)/BIN_MS;
            uint8_t bins[TRACE_BINS];
            for(unsigned i=0;i<TRACE_BINS;i++) {
                uint32_t t=end-(TRACE_BINS-1-i);
                unsigned slot=t%TRACE_BINS;
                bins[i]=m->trace_bin[slot]==t && m->trace_value[slot]?m->trace_value[slot]:255;
            }
            if(!trace_io(m,m->count,bins,true)) status(m,"RSSI trace write failed");
        }
    }
    return !m->stopped;
}

static void serial_event(FuriHalSerialHandle* port,FuriHalSerialRxEvent event,void* ctx) {
    if(event & FuriHalSerialRxEventData) {
        uint8_t b=furi_hal_serial_async_rx(port);
        furi_stream_buffer_send(((Modem*)ctx)->bytes,&b,1,0);
    }
}

// ESP-AT quotes SSIDs using backslash escapes.
static void read_ap(Modem* m,const char* line) {
    const char* p=strchr(line,'"');
    if(!p || m->networks>=20) return;
    char name[33]; size_t n=0;
    while(*++p && *p!='"' && n<32) {
        if(*p=='\\' && !*++p) return;
        name[n++]=*p;
    }
    if(*p!='"' || !n) return;
    name[n]=0;
    for(unsigned i=0;i<m->networks;i++) if(!strcmp(name,m->aps[i])) return;
    strlcpy(m->aps[m->networks++],name,33);
}

static void incoming(Modem* m,const char* s) {
    if(!strncmp(s,"+CWSTATE:",9)) {
        m->associated[0]=0;
        if(!strncmp(s,"+CWSTATE:2,",11)) {
            const char* p=strchr(s,'"');
            size_t n=0;
            if(p) while(*++p && *p!='"' && n<32) {
                if(*p=='\\' && !*++p) break;
                m->associated[n++]=*p;
            }
            m->associated[n]=0;
        }
    }
    static const char prefix[]="+MQTTSUBRECV:0,\"" SYNC "\",";
    if(!strncmp(s,prefix,sizeof(prefix)-1)) {
        const char* payload=strchr(s+sizeof(prefix)-1,',');
        unsigned long ledger,first;
        char tail;
        if(payload && sscanf(payload+1,"D|%lx|%lu%c",&ledger,&first,&tail)==2 &&
           ledger==m->ledger && first>0 && first<=m->count) m->detail=first;
        if(payload && sscanf(payload+1,"G|%lx|%lu%c",&ledger,&first,&tail)==2 &&
           ledger==m->ledger && first>0 && first<=m->count) {
            m->next=first;
            m->limit=first+MIN(7u,m->count-first);
        }
    }
    if(m->scanning && !strncmp(s,"+CWLAP:",7)) read_ap(m,s);
}

// Keep partial lines between commands so asynchronous MQTT requests survive AT traffic.
static int read_line(Modem* m,uint32_t timeout,const char* marker,bool* seen) {
    uint8_t b;
    if(!furi_stream_buffer_receive(m->bytes,&b,1,timeout)) return 0;
    if(b=='\r') return 0;
    if(b!='\n') {
        if(m->used<sizeof(m->line)-1) m->line[m->used++]=b;
        return 0;
    }
    m->line[m->used]=0; m->used=0;
    incoming(m,m->line);
    if(marker && strstr(m->line,marker)) *seen=true;
    if(!strcmp(m->line,"OK")) return 1;
    if(!strcmp(m->line,"ERROR") || !strcmp(m->line,"FAIL")) return -1;
    return 0;
}

static bool at(Modem* m,const char* cmd,uint32_t timeout,const char* marker) {
    bool seen=!marker;
    furi_hal_serial_tx(m->serial,(const uint8_t*)cmd,strlen(cmd));
    furi_hal_serial_tx(m->serial,(const uint8_t*)"\r\n",2);
    uint32_t start=furi_get_tick();
    while(furi_get_tick()-start<timeout && service(m)) {
        int result=read_line(m,15,marker,&seen);
        if(result) return result==1 && seen;
    }
    return false;
}

static bool safe_text(const char* s) {
    for(;*s;s++) if((unsigned char)*s<32 || *s==127) return false;
    return true;
}
static bool valid(const Broker* b) {
    if(!*b->host || !*b->user || !*b->pass || !b->port || b->port>65535) return false;
    for(const char* p=b->host;*p;p++) if(!isalnum((unsigned char)*p) && *p!='.' && *p!='-') return false;
    return safe_text(b->user) && safe_text(b->pass);
}
static void escape(char* out,const char* p) {
    while(*p) {
        if(*p=='"' || *p=='\\' || *p==',') *out++='\\';
        *out++=*p++;
    }
    *out=0;
}

static bool load(Modem* m,const char* path) {
    File* f=storage_file_alloc(m->sd);
    bool ok=storage_file_open(f,path,FSAM_READ,FSOM_OPEN_EXISTING);
    size_t n=ok?storage_file_read(f,m->command,sizeof(m->command)-1):0;
    storage_file_free(f); m->command[n]=0;
    char* fields[]={m->broker.host,m->broker.user,m->broker.pass};
    char* p=m->command;
    for(unsigned i=0;i<3;i++) {
        size_t len=strcspn(p,"\r\n");
        if(!len || len>=99) return false;
        memcpy(fields[i],p,len); fields[i][len]=0;
        p+=len; p+=strspn(p,"\r\n");
    }
    char* end=NULL;
    m->broker.port=*p?strtoul(p,&end,10):8883;
    m->broker.hz=end?strtoul(end,NULL,10):0;
    if(!m->broker.hz) m->broker.hz=433920000;
    return valid(&m->broker);
}

static bool save(Modem* m) {
    File* f=storage_file_alloc(m->sd);
    size_t n=snprintf(m->command,sizeof(m->command),"%s\n%s\n%s\n%u\n%lu\n",m->broker.host,m->broker.user,m->broker.pass,m->broker.port,(unsigned long)m->broker.hz);
    bool ok=storage_file_open(f,DIR "/mqtt.new",FSAM_WRITE,FSOM_CREATE_ALWAYS) &&
        storage_file_write(f,m->command,n)==n && storage_file_sync(f);
    storage_file_free(f);
    if(!ok) return false;
    if(storage_file_exists(m->sd,DIR "/mqtt.txt")) {
        storage_common_remove(m->sd,DIR "/mqtt.prev");
        if(storage_common_rename(m->sd,DIR "/mqtt.txt",DIR "/mqtt.prev")!=FSE_OK) return false;
    }
    ok=storage_common_rename(m->sd,DIR "/mqtt.new",DIR "/mqtt.txt")==FSE_OK;
    if(ok) storage_common_remove(m->sd,DIR "/mqtt.prev");
    return ok;
}
static bool connect_broker(Modem* m) {
    status(m,"Checking Wi-Fi");
    if(!at(m,"AT",1500,NULL) || !at(m,"ATE0",1200,NULL) ||
       !at(m,"AT+CWSTATE?",2000,"+CWSTATE:2,")) return false;
    status(m,"Broker TLS");
    at(m,"AT+MQTTCLEAN=0",1500,NULL);
    if(!at(m,"AT+CIPSNTPCFG=1,0,\"pool.ntp.org\",\"time.cloudflare.com\"",2000,NULL)) return false;
    char u[198],p[198];
    escape(u,m->broker.user); escape(p,m->broker.pass);
    snprintf(m->command,sizeof(m->command),"AT+MQTTUSERCFG=0,3,\"kat-%08lx\",\"%s\",\"%s\",0,0,\"\"",(unsigned long)furi_hal_random_get(),u,p);
    if(!at(m,m->command,2000,NULL)) return false;
    snprintf(m->command,sizeof(m->command),"AT+MQTTSNI=0,\"%s\"",m->broker.host);
    if(!at(m,m->command,2000,NULL)) return false;
    snprintf(m->command,sizeof(m->command),"AT+MQTTCONN=0,\"%s\",%u,0",m->broker.host,m->broker.port);
    if(!at(m,m->command,15000,NULL) || !at(m,"AT+MQTTSUB=0,\"" SYNC "\",1",2500,NULL)) return false;
    status(m,"Listening - INT / AM");
    return true;
}

static bool publish(Modem* m,const char* text,unsigned qos) {
    snprintf(m->command,sizeof(m->command),"AT+MQTTPUB=0,\"" FEED "\",\"%s\",%u,0",text,qos);
    return at(m,m->command,5000,NULL);
}
static bool publish_wave(Modem* m,unsigned seq) {
    uint16_t timings[50];
    if(!wave_io(m,seq,timings,false)) return true;
    char text[180];
    int n=snprintf(text,sizeof(text),"W|%08lx|%u|",(unsigned long)m->ledger,seq);
    wave_encode(text+n,timings,50);
    return publish(m,text,1);
}
static bool event_text(Modem* m,unsigned seq,char* out,size_t size) {
    Entry e;
    if(!seq || seq>m->count || !storage_file_open(m->log,DIR "/presses.bin",FSAM_READ,FSOM_OPEN_EXISTING)) return false;
    bool ok=storage_file_seek(m->log,4+(seq-1)*sizeof(e),true) && storage_file_read(m->log,&e,sizeof(e))==sizeof(e);
    storage_file_close(m->log);
    if(!ok) return false;
    int n=snprintf(out,size,"E|%08lx|%u|%lu|%lu",(unsigned long)m->ledger,seq,(unsigned long)e.time,(unsigned long)e.hz);
    uint8_t bins[TRACE_BINS];
    if(n>0 && (size_t)n+2*TRACE_BINS+2<=size && trace_io(m,seq,bins,false)) {
        out[n++]='|';
        for(unsigned i=0;i<TRACE_BINS;i++) n+=snprintf(out+n,size-n,"%02x",bins[i]);
    }
    return true;
}

static void setup(Modem* m,uint8_t* packet) {
    packet[99]=0;
    const char* value=(const char*)packet+1;
    char result[104]="OK";
    bool ok=safe_text(value);
    if(ok) switch(packet[0]) {
    case 'O':
        m->draft=m->broker; m->ssid[0]=0; memset(m->wifi_pass,0,sizeof(m->wifi_pass));
        snprintf(result,sizeof(result),"%lu",(unsigned long)m->hz); break;
    case 'F': m->draft.hz=strtoul(value,NULL,10); break;
    case 'S':
        m->networks=0; m->scanning=true;
        ok=at(m,"ATE0",2000,NULL) && at(m,"AT+CWMODE=1",2000,NULL) && at(m,"AT+CWLAP",12000,NULL);
        m->scanning=false; snprintf(result,sizeof(result),"%u",m->networks); break;
    case 'N': {
        unsigned i=strtoul(value,NULL,10);
        if(i<m->networks) strlcpy(result,m->aps[i],sizeof(result)); else ok=false;
        break;
    }
    case 'W': ok=strlen(value)<=32; if(ok) strlcpy(m->ssid,value,sizeof(m->ssid)); break;
    case 'K': ok=strlen(value)<=64; if(ok) strlcpy(m->wifi_pass,value,sizeof(m->wifi_pass)); break;
    case 'H': strlcpy(m->draft.host,value,sizeof(m->draft.host)); break;
    case 'U': strlcpy(m->draft.user,value,sizeof(m->draft.user)); break;
    case 'P': strlcpy(m->draft.pass,value,sizeof(m->draft.pass)); break;
    case 'T': m->draft.port=strtoul(value,NULL,10); break;
    case 'J': {
        if(!valid(&m->draft) || strlen(value)!=32 || strspn(value,"0123456789abcdef")!=32) {ok=false;break;}
        if(*m->ssid) {
            char name[66],key[130];
            escape(name,m->ssid);escape(key,m->wifi_pass);
            snprintf(m->command,sizeof(m->command),"AT+CWJAP=\"%s\",\"%s\"",name,key);
            ok=at(m,"AT+SYSSTORE=1",2000,NULL) && at(m,m->command,30000,NULL);
            at(m,"AT+SYSSTORE=0",2000,NULL);
            memset(m->wifi_pass,0,sizeof(m->wifi_pass));
            if(!ok) break;
        }
        uint32_t old_hz=m->hz;
        uint32_t tuned=m->rx->tune(m->rx->owner,m->draft.hz);
        if(!tuned) {ok=false;break;}
        if(m->hz!=tuned) memset(m->trace_value,0,sizeof(m->trace_value));
        m->hz=tuned;
        Broker old=m->broker;
        m->broker=m->draft;
        m->online=connect_broker(m);
        snprintf(result,sizeof(result),"V|%.32s|%08lx",value,(unsigned long)m->ledger);
        ok=m->online && save(m) && publish(m,result,1);
        if(!ok) {m->broker=old; if(valid(&old)) save(m); m->hz=m->rx->tune(m->rx->owner,old_hz); m->online=false;}
        break;
    }
    case 'Z':
        m->associated[0]=0;
        ok=at(m,"AT+CWSTATE?",2000,"+CWSTATE:2,") && m->associated[0];
        if(ok) strlcpy(result,m->associated,sizeof(result));
        break;
    case 'I': snprintf(result,sizeof(result),"%08lx|%lu",(unsigned long)m->ledger,(unsigned long)m->count); break;
    case 'R': {
        unsigned seq=strtoul(value,NULL,10);
        uint16_t timings[50];
        ok=event_text(m,seq,result,sizeof(result));
        if(ok && wave_io(m,seq,timings,false)) strlcat(result,"|W",sizeof(result));
        break;
    }
    case 'X': case 'Y': {
        uint16_t timings[50];
        ok=wave_io(m,strtoul(value,NULL,10),timings,false);
        if(ok) wave_encode(result,timings+(packet[0]=='Y'?25:0),25);
        break;
    }
    default: ok=false;
    }
    m->rx->reply(m->rx->owner,ok?0:2,ok?result:"Setup failed");
}

void remote_rx_run(RemoteRx* rx,uint32_t frequency) {
    Modem* m=calloc(1,sizeof(Modem)); m->rx=rx;m->hz=frequency;
    m->sd=furi_record_open(RECORD_STORAGE);
    storage_common_mkdir(m->sd,DIR);
    journal_open(m);
    if(!load(m,DIR "/mqtt.txt") && !load(m,DIR "/mqtt.prev")) memset(&m->broker,0,sizeof(m->broker));
    if(m->broker.hz) {uint32_t hz=rx->tune(rx->owner,m->broker.hz); if(hz) m->hz=hz;}
    m->draft=m->broker;
    m->serial=furi_hal_serial_control_acquire(FuriHalSerialIdUsart);
    if(!m->serial) status(m,"GPIO UART busy");
    else {
        m->bytes=furi_stream_buffer_alloc(2048,1);
        furi_hal_serial_init(m->serial,115200);
        furi_hal_serial_async_rx_start(m->serial,serial_event,m,false);
        status(m,"Ready for setup");
        while(service(m) && !m->sd_error) {
            uint8_t packet[100];
            if(rx->request(rx->owner,packet)) setup(m,packet);
            if(!m->online && valid(&m->broker) && (int32_t)(furi_get_tick()-m->next_try)>=0) {
                m->online=connect_broker(m);
                m->next_try=furi_get_tick()+8000;
            }
            if(m->online) {
                bool seen=false;
                while(furi_stream_buffer_bytes_available(m->bytes)) read_line(m,0,NULL,&seen);
                char text[128];
                if(furi_get_tick()-m->last_report>=2500) {
                    int n=snprintf(text,sizeof(text),"S|%08lx|%lu|%lu|",(unsigned long)m->ledger,(unsigned long)m->count,(unsigned long)m->hz);
                    for(unsigned i=0;i<m->ns;i++) n+=snprintf(text+n,sizeof(text)-n,"%02x",m->samples[i]);
                    snprintf(text+n,sizeof(text)-n,"|%u",furi_hal_power_get_pct());
                    m->ns=0;m->last_report=furi_get_tick();
                    m->online=publish(m,text,0);
                }
                if(m->online && m->associated[0] && (!m->last_network || furi_get_tick()-m->last_network>=10000)) {
                    int n=snprintf(text,sizeof(text),"N|%08lx|",(unsigned long)m->ledger);
                    for(size_t i=0;m->associated[i];i++) n+=snprintf(text+n,sizeof(text)-n,"%02x",(unsigned char)m->associated[i]);
                    m->online=publish(m,text,0);
                    m->last_network=furi_get_tick();
                }
                if(m->online && m->detail) {
                    unsigned wanted=m->detail; m->detail=0;
                    if(event_text(m,wanted,text,sizeof(text))) {
                        text[0]='D';
                        m->online=publish(m,text,1) && publish_wave(m,wanted);
                    }
                }
                unsigned seq=m->latest<m->count?m->latest+1:m->next;
                if(m->online && seq && event_text(m,seq,text,sizeof(text))) {
                    m->online=publish(m,text,1) && publish_wave(m,seq);
                    if(m->online) {
                        if(seq==m->latest+1) {m->latest++;atomic_store(&rx->delivered,m->handled);}
                        if(seq==m->next) m->next=seq<m->limit?seq+1:0;
                        view_port_update(rx->view);
                    }
                }
            }
            furi_delay_ms(15);
        }
        while(m->sd_error && service(m)) furi_delay_ms(50);
        furi_hal_serial_tx(m->serial,(const uint8_t*)"AT+MQTTCLEAN=0\r\n",strlen("AT+MQTTCLEAN=0\r\n"));
        furi_hal_serial_tx_wait_complete(m->serial);
        furi_hal_serial_async_rx_stop(m->serial);
        furi_hal_serial_deinit(m->serial);furi_hal_serial_control_release(m->serial);
        furi_stream_buffer_free(m->bytes);
    }
    while(service(m)) furi_delay_ms(50);
    storage_file_free(m->log);
    furi_record_close(RECORD_STORAGE);
    memset(m,0,sizeof(Modem));free(m);
}
