#include "tagtinker_wifi_bmp.h"

#include <furi.h>
#include <string.h>

#define BMP_FILE_HDR    14U
#define BMP_DIB_HDR     40U
#define BMP_PALETTE_2    8U
#define BMP_PALETTE_3   12U

static void put_le16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put_le32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

bool tagtinker_wifi_bmp_open(TagTinkerWifiBmpWriter* w,
                             uint16_t width, uint16_t height,
                             uint8_t planes,
                             uint8_t accent_r, uint8_t accent_g, uint8_t accent_b) {
    tagtinker_wifi_bmp_abort(w);

    const uint32_t row_stride = ((width + 31U) / 32U) * 4U;
    w->pixel_size = row_stride * height * planes;

    const uint16_t pal_bytes = (planes == 2) ? BMP_PALETTE_3 : BMP_PALETTE_2;
    const uint16_t hdr_total = BMP_FILE_HDR + BMP_DIB_HDR + pal_bytes;

    uint8_t hdr[BMP_FILE_HDR + BMP_DIB_HDR + BMP_PALETTE_3] = {0};

    hdr[0] = 'B'; hdr[1] = 'M';
    put_le32(&hdr[2],  hdr_total + w->pixel_size);
    put_le32(&hdr[10], hdr_total);

    put_le32(&hdr[14], BMP_DIB_HDR);
    put_le32(&hdr[18], (uint32_t)width);
    put_le32(&hdr[22], (uint32_t)(-(int32_t)height));
    put_le16(&hdr[26], 1);
    put_le16(&hdr[28], (uint16_t)planes);
    put_le32(&hdr[30], 0);
    put_le32(&hdr[34], w->pixel_size);
    put_le32(&hdr[38], 2835);
    put_le32(&hdr[42], 2835);
    put_le32(&hdr[46], (uint32_t)(planes == 2 ? 3 : 2));
    put_le32(&hdr[50], 0);

    hdr[54] = 0xFF; hdr[55] = 0xFF; hdr[56] = 0xFF; hdr[57] = 0x00;
    hdr[58] = 0x00; hdr[59] = 0x00; hdr[60] = 0x00; hdr[61] = 0x00;
    if(planes == 2) {
        hdr[62] = accent_b; hdr[63] = accent_g;
        hdr[64] = accent_r; hdr[65] = 0x00;
    }

    w->storage = furi_record_open(RECORD_STORAGE);
    storage_common_mkdir(w->storage, "/ext/apps_data/tagtinker");
    w->file = storage_file_alloc(w->storage);
    if(!storage_file_open(w->file, TAGTINKER_WIFI_TMP_BMP, FSAM_WRITE, FSOM_CREATE_ALWAYS) ||
       storage_file_write(w->file, hdr, hdr_total) != hdr_total) {
        tagtinker_wifi_bmp_abort(w);
        return false;
    }
    return true;
}

bool tagtinker_wifi_bmp_chunk(TagTinkerWifiBmpWriter* w, const uint8_t* data, size_t len) {
    if(!w->file || w->bytes_written + len > w->pixel_size) return false;
    if(storage_file_write(w->file, data, len) != len) return false;
    w->bytes_written += (uint32_t)len;
    return true;
}

bool tagtinker_wifi_bmp_close(TagTinkerWifiBmpWriter* w) {
    const bool ok = w->file && w->bytes_written == w->pixel_size && storage_file_sync(w->file);
    tagtinker_wifi_bmp_abort(w);
    return ok;
}

void tagtinker_wifi_bmp_abort(TagTinkerWifiBmpWriter* w) {
    if(w->file) {
        storage_file_close(w->file);
        storage_file_free(w->file);
    }
    if(w->storage) furi_record_close(RECORD_STORAGE);
    memset(w, 0, sizeof(*w));
}
