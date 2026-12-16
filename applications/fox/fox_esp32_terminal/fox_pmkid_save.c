#include "fox_pmkid_save.h"

#include <furi.h>
#include <furi_hal_rtc.h>
#include <string.h>
#include <stdio.h>

#define FOX_PMKID_DIR      "/ext/PMKID"
#define FOX_PMKID_NAME_MAX 33

static int fox_pmkid_hex_val(char c) {
    if(c >= '0' && c <= '9') return c - '0';
    if(c >= 'a' && c <= 'f') return c - 'a' + 10;
    if(c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void fox_pmkid_name_from_fields(
    const char** fstart,
    const size_t* flen,
    char* name,
    size_t name_size) {
    name[0] = '\0';

    size_t essid_hex = flen[5];
    if(essid_hex >= 2 && (essid_hex % 2) == 0) {
        size_t w = 0;
        bool ok = true;
        for(size_t i = 0; i + 1 < essid_hex && w + 1 < name_size; i += 2) {
            int hi = fox_pmkid_hex_val(fstart[5][i]);
            int lo = fox_pmkid_hex_val(fstart[5][i + 1]);
            if(hi < 0 || lo < 0) {
                ok = false;
                break;
            }
            char ch = (char)((hi << 4) | lo);
            if(ch < 0x20 || ch > 0x7e) ch = '_';
            name[w++] = ch;
        }
        name[w] = '\0';
        if(!ok) name[0] = '\0';
    }

    if(name[0] == '\0') {
        size_t n = flen[3];
        if(n > name_size - 1) n = name_size - 1;
        memcpy(name, fstart[3], n);
        name[n] = '\0';
    }

    for(char* p = name; *p != '\0'; p++) {
        char c = *p;
        bool keep = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
        if(!keep) *p = '_';
    }

    if(name[0] == '\0') {
        name[0] = 'c';
        name[1] = 'a';
        name[2] = 'p';
        name[3] = '\0';
    }
}

void fox_pmkid_save_line(Storage* storage, const char* line) {
    if(storage == NULL || line == NULL) return;
    if(strncmp(line, "WPA*01*", 7) != 0 && strncmp(line, "WPA*02*", 7) != 0) return;

    const char* fstart[6];
    size_t flen[6];
    int nf = 0;
    const char* seg = line;
    for(const char* p = line; nf < 6; p++) {
        if(*p == '*' || *p == '\0') {
            fstart[nf] = seg;
            flen[nf] = (size_t)(p - seg);
            nf++;
            if(*p == '\0') break;
            seg = p + 1;
        }
    }
    if(nf < 6) return;
    if(flen[3] == 0) return;

    char name[FOX_PMKID_NAME_MAX];
    fox_pmkid_name_from_fields(fstart, flen, name, sizeof(name));

    DateTime dt;
    memset(&dt, 0, sizeof(dt));
    furi_hal_rtc_get_datetime(&dt);

    char stamp[32];
    snprintf(
        stamp,
        sizeof(stamp),
        "%04u%02u%02u-%02u%02u%02u",
        dt.year,
        dt.month,
        dt.day,
        dt.hour,
        dt.minute,
        dt.second);

    char path[128];
    snprintf(path, sizeof(path), "%s/%s_%s.22000", FOX_PMKID_DIR, name, stamp);

    storage_simply_mkdir(storage, FOX_PMKID_DIR);

    File* file = storage_file_alloc(storage);
    if(file == NULL) return;

    if(storage_file_open(file, path, FSAM_READ_WRITE, FSOM_OPEN_APPEND)) {
        storage_file_write(file, line, strlen(line));
        storage_file_write(file, "\n", 1);
        storage_file_close(file);
    }

    storage_file_free(file);
}
