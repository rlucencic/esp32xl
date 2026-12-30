/*
 * Disk images: .ATR (16-byte header: $96 $02, size in 16-byte paragraphs,
 * sector size) and .XFD (raw sectors, the geometry from the size).
 * 256-byte sector images keep sectors 1-3 as 128 bytes, either packed
 * (3 x 128 + n x 256) or each in a 256-byte slot.
 */
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "xl_internal.h"

#define MAX_IMAGE   (16u * 1024 * 1024)

disk_t xl_disks[XL_DRIVES];

static bool has_ext(const char *name, const char *ext)
{
    size_t n = strlen(name), e = strlen(ext);
    return n > e && strcasecmp(name + n - e, ext) == 0;
}

static bool zero(const uint8_t *p, int n)
{
    for (int i = 0; i < n; i++) {
        if (p[i]) {
            return false;
        }
    }
    return true;
}

/* Geometry from the data size and sector size. A 256-byte image the size
 * of whole sectors gives the boot sectors three full slots (sector 4 at
 * 768): each in its own slot when the slots' second halves are empty,
 * else packed into the first 384 bytes.
 */
static bool geometry(disk_t *d, const uint8_t *data, uint32_t size, uint16_t sector_size)
{
    d->sector_size = sector_size;
    d->boot_stride = 128;
    d->data_start = 384;
    if (sector_size == 128) {
        d->sectors = size / 128;
    } else if (size >= 384 && (size - 384) % sector_size == 0) {
        d->sectors = 3 + (size - 384) / sector_size;      /* boot sectors packed */
    } else if (size % sector_size == 0 && size >= 3u * sector_size) {
        d->sectors = size / sector_size;
        d->data_start = 3 * sector_size;
        if (zero(data + 128, sector_size - 128) && zero(data + sector_size + 128, sector_size - 128) &&
            zero(data + 2 * sector_size + 128, sector_size - 128)) {
            d->boot_stride = sector_size;
        }
    } else {
        return false;
    }
    return d->sectors >= 3;
}

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool load_atx(disk_t *d, const uint8_t *buf, uint32_t size)
{
    if (size < 48 || memcmp(buf, "AT8X", 4) != 0) {
        return false;
    }
    uint8_t density = buf[18];
    uint8_t spt = density == 1 ? 26 : 18;
    uint16_t ss = density == 2 ? 256 : 128;
    uint32_t pos = le32(buf + 28);
    if (pos < 48 || pos > size) {
        pos = 48;
    }
    uint32_t track_off[44] = {0};
    uint32_t track_size[44] = {0};
    int max_track = 39;
    while (pos + 8 <= size) {
        uint32_t csize = le32(buf + pos);
        uint16_t ctype = le16(buf + pos + 4);
        if (csize < 8 || pos + csize > size) {
            break;
        }
        if (ctype == 0 && csize >= 32) {
            uint8_t trk = buf[pos + 8];
            uint8_t side = buf[pos + 9];
            if (side == 0 && trk < 44) {
                track_off[trk] = pos;
                track_size[trk] = csize;
                if (trk > max_track) {
                    max_track = trk;
                }
            }
        }
        pos += csize;
    }
    d->kind = DISK_ATX;
    d->sector_size = ss;
    d->spt = spt;
    d->sectors = (uint32_t)(max_track + 1) * spt;
    d->read_only = true;
    d->last_fdc_status = 0xFF;
    d->prng = 0x12345678u;
    d->phantom_seq = 0;
    memcpy(d->atx_track_off, track_off, sizeof(track_off));
    memcpy(d->atx_track_size, track_size, sizeof(track_size));
    return true;
}

static bool load_pro(disk_t *d, const uint8_t *buf, uint32_t size)
{
    if (size < 16 || buf[2] != 'P') {
        return false;
    }
    uint16_t total = (uint16_t)(((uint16_t)buf[0] << 8) | buf[1]);
    if (total < 720 || 16u + (uint32_t)total * 140u > size) {
        return false;
    }
    d->kind = DISK_PRO;
    d->sector_size = 128;
    d->spt = total >= 1040 && total != 720 && (buf[16 + 720 * 140] == 0x10 || total == 1040) ? 26 : 18;
    d->sectors = d->spt == 26 ? 1040 : 720;
    d->read_only = true;
    d->last_fdc_status = 0xFF;
    d->prng = 0x87654321u;
    d->phantom_seq = 0;
    return true;
}

bool disk_load(disk_t *d, const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size <= 0 || (uint32_t)size > MAX_IMAGE) {
        fclose(f);
        return false;
    }
    uint8_t hdr[16];
    bool atr = false;
    uint32_t data_size = (uint32_t)size;
    uint16_t sector_size = 128;
    size_t hdr_n = fread(hdr, 1, 16, f);
    if (hdr_n == 16 && (memcmp(hdr, "AT8X", 4) == 0 || (has_ext(path, ".pro") && hdr[2] == 'P'))) {
        bool is_atx = memcmp(hdr, "AT8X", 4) == 0;
        fseek(f, 0, SEEK_SET);
        uint8_t *data = xl_malloc((uint32_t)size);
        if (!data) {
            fclose(f);
            return false;
        }
        if (fread(data, 1, (uint32_t)size, f) != (uint32_t)size) {
            free(data);
            fclose(f);
            return false;
        }
        fclose(f);
        disk_unload(d);
        bool ok = is_atx ? load_atx(d, data, (uint32_t)size) : load_pro(d, data, (uint32_t)size);
        if (!ok) {
            free(data);
            return false;
        }
        d->data = data;
        d->size = d->capacity = (uint32_t)size;
        d->atr = false;
        d->dirty = false;
        d->reads = d->writes = 0;
        d->last_sector = 0;
        snprintf(d->path, sizeof(d->path), "%s", path);
        XL_LOG("disk %s: %s (%lu sectors, read-only)", path, is_atx ? "ATX" : "PRO", (unsigned long)d->sectors);
        return true;
    }
    if (size >= 16 && hdr_n == 16 && hdr[0] == 0x96 && hdr[1] == 0x02) {
        atr = true;
        uint32_t paragraphs = hdr[2] | hdr[3] << 8 | (uint32_t)hdr[6] << 16;
        data_size = paragraphs * 16;
        sector_size = hdr[4] | hdr[5] << 8;
        if (data_size > (uint32_t)size - 16) {
            data_size = (uint32_t)size - 16;
        }
    } else {
        if (has_ext(path, ".atr") || has_ext(path, ".atx") || has_ext(path, ".pro")) {
            fclose(f);
            return false;
        }
        fseek(f, 0, SEEK_SET);
        /* .XFD: 256-byte sectors if it's the size of such a disk */
        if (size == 183936 || size == 184320) {
            sector_size = 256;
        }
    }
    if (sector_size != 128 && sector_size != 256 && sector_size != 512) {
        fclose(f);
        return false;
    }
    uint8_t *data = xl_malloc(data_size ? data_size : 1);
    if (!data) {
        fclose(f);
        return false;
    }
    if (fread(data, 1, data_size, f) != data_size) {
        free(data);
        fclose(f);
        return false;
    }
    fclose(f);
    disk_unload(d);
    if (!geometry(d, data, data_size, sector_size)) {
        free(data);
        return false;
    }
    d->data = data;
    d->size = data_size;
    d->capacity = data_size;
    d->kind = atr ? DISK_ATR : DISK_RAW;
    d->atr = atr;
    d->dirty = false;
    d->last_fdc_status = 0xFF;
    d->reads = d->writes = 0;
    d->last_sector = 0;
    snprintf(d->path, sizeof(d->path), "%s", path);
    FILE *w = fopen(path, "r+b");
    d->read_only = w == NULL;
    if (w) {
        fclose(w);
    }
    XL_LOG("disk %s: %lu sectors of %u%s%s", path, (unsigned long)d->sectors, d->sector_size,
           d->data_start != 384 ? (d->boot_stride == 128 ? " (boot sectors packed in 768)" : " (boot sectors padded)") : "",
           d->read_only ? ", read-only" : "");
    return true;
}

void disk_unload(disk_t *d)
{
    free(d->data);
    d->data = NULL;
    d->size = d->capacity = 0;
    d->sectors = 0;
    d->kind = DISK_RAW;
    d->last_fdc_status = 0xFF;
    memset(d->atx_track_off, 0, sizeof(d->atx_track_off));
    memset(d->atx_track_size, 0, sizeof(d->atx_track_size));
    d->path[0] = 0;
    d->dirty = false;
}

uint8_t *disk_sector(disk_t *d, uint32_t sector, int *len)
{
    if (!d->data || d->kind == DISK_ATX || d->kind == DISK_PRO || sector < 1 || sector > d->sectors) {
        return NULL;
    }
    uint32_t offset;
    if (sector <= 3) {
        offset = (sector - 1) * d->boot_stride;
        *len = 128;
    } else {
        offset = d->data_start + (sector - 4) * d->sector_size;
        *len = d->sector_size;
    }
    if (offset + *len > d->size) {
        return NULL;
    }
    return d->data + offset;
}

static uint8_t next_rand(disk_t *d)
{
    d->prng = d->prng * 1664525u + 1013904223u;
    return (uint8_t)(d->prng >> 24);
}

bool disk_read_sector(disk_t *d, uint32_t sector, uint8_t *out, int *len, uint8_t *fdc_status)
{
    if (!d || !d->data || sector < 1 || sector > d->sectors) {
        if (fdc_status) {
            *fdc_status = 0xEF;         /* RNF */
        }
        return false;
    }
    if (d->kind == DISK_RAW || d->kind == DISK_ATR) {
        uint8_t *p = disk_sector(d, sector, len);
        if (!p) {
            return false;
        }
        memcpy(out, p, (size_t)*len);
        d->last_fdc_status = 0xFF;
        if (fdc_status) {
            *fdc_status = 0xFF;
        }
        return true;
    }
    if (d->kind == DISK_PRO) {
        uint16_t total = (uint16_t)(((uint16_t)d->data[0] << 8) | d->data[1]);
        uint32_t idx = sector - 1;
        const uint8_t *rec = d->data + 16u + idx * 140u;
        uint8_t pcount = rec[5];
        if (pcount > 0) {
            if (pcount > 6) {
                pcount = 6;
            }
            uint32_t pick = (d->phantom_seq++) % (uint32_t)(pcount + 1);
            if (pick > 0) {
                uint8_t pslot = rec[5 + pick];
                if (pslot > 0 && d->sectors + pslot - 1 < total) {
                    rec = d->data + 16u + (uint32_t)(d->sectors + pslot - 1) * 140u;
                }
            }
        }
        uint8_t st = rec[1];
        d->last_fdc_status = st;
        if (fdc_status) {
            *fdc_status = st;
        }
        *len = 128;
        memcpy(out, rec + 12, 128);
        return (st & 0x10) != 0;        /* bit 4 low = RNF */
    }
    /* DISK_ATX */
    uint32_t trk = (sector - 1) / d->spt;
    uint8_t sec_num = (uint8_t)((sector - 1) % d->spt + 1);
    *len = sector <= 3 ? 128 : d->sector_size;
    if (trk >= 44 || d->atx_track_off[trk] == 0) {
        d->last_fdc_status = 0xEF;      /* RNF */
        if (fdc_status) {
            *fdc_status = 0xEF;
        }
        memset(out, 0, (size_t)*len);
        return false;
    }
    uint32_t toff = d->atx_track_off[trk];
    uint32_t tsize = d->atx_track_size[trk];
    const uint8_t *tb = d->data + toff;
    uint16_t scount = le16(tb + 10);
    uint32_t hdr_size = le32(tb + 20);
    if (hdr_size < 32 || hdr_size > tsize) {
        hdr_size = 32;
    }
    const uint8_t *slist = NULL;
    int weak_off = -1;
    /* Find sector list sub-chunk (type 1) */
    uint32_t cpos = hdr_size;
    while (cpos + 8 <= tsize) {
        uint32_t ssize = le32(tb + cpos);
        uint8_t stype = tb[cpos + 4];
        if (ssize < 8 || cpos + ssize > tsize) {
            break;
        }
        if (stype == 1 && ssize >= 8u + (uint32_t)scount * 8u) {
            slist = tb + cpos + 8;
        }
        cpos += ssize;
    }
    if (!slist) {
        d->last_fdc_status = 0xEF;
        if (fdc_status) {
            *fdc_status = 0xEF;
        }
        memset(out, 0, (size_t)*len);
        return false;
    }
    /* Collect matching sector indices (supports phantom/duplicate sectors) */
    int matches[16], nmatch = 0;
    for (int i = 0; i < scount && nmatch < 16; i++) {
        if (slist[i * 8] == sec_num) {
            matches[nmatch++] = i;
        }
    }
    if (nmatch == 0) {
        d->last_fdc_status = 0xEF;
        if (fdc_status) {
            *fdc_status = 0xEF;
        }
        memset(out, 0, (size_t)*len);
        return false;
    }
    int chosen = matches[(d->phantom_seq++) % (uint32_t)nmatch];
    const uint8_t *ent = slist + chosen * 8;
    uint8_t raw_st = ent[1];
    uint32_t doff = le32(ent + 4);
    /* Look for weak-sector extension sub-chunk (type 0x10) for chosen sector */
    if (raw_st & 0x40) {
        cpos = hdr_size;
        while (cpos + 8 <= tsize) {
            uint32_t ssize = le32(tb + cpos);
            uint8_t stype = tb[cpos + 4];
            if (ssize < 8 || cpos + ssize > tsize) {
                break;
            }
            if (stype == 0x10 && tb[cpos + 5] == (uint8_t)chosen) {
                weak_off = le16(tb + cpos + 6);
                break;
            }
            cpos += ssize;
        }
    }
    if (doff + (uint32_t)*len <= tsize) {
        memcpy(out, tb + doff, (size_t)*len);
    } else {
        memset(out, 0, (size_t)*len);
    }
    if (weak_off >= 0 && weak_off < *len) {
        for (int i = weak_off; i < *len; i++) {
            out[i] = next_rand(d);
        }
    }
    uint8_t inv_st = (uint8_t)~(raw_st & 0x3C);
    d->last_fdc_status = inv_st;
    if (fdc_status) {
        *fdc_status = inv_st;
    }
    return (raw_st & 0x10) == 0;
}

bool disk_format(disk_t *d, uint16_t sector_size, uint32_t sectors)
{
    uint32_t size = sector_size == 128 ? sectors * 128 : 384 + (sectors - 3) * sector_size;
    if (size > d->capacity) {
        uint8_t *data = xl_malloc(size);
        if (!data) {
            return false;
        }
        free(d->data);
        d->data = data;
        d->capacity = size;
    }
    memset(d->data, 0, size);
    d->size = size;
    d->sector_size = sector_size;
    d->sectors = sectors;
    d->boot_stride = 128;
    d->data_start = 384;
    d->dirty = true;
    return true;
}

static void atr_header(uint8_t *hdr, uint32_t size, uint16_t sector_size)
{
    uint32_t paragraphs = size / 16;
    memset(hdr, 0, 16);
    hdr[0] = 0x96;
    hdr[1] = 0x02;
    hdr[2] = paragraphs & 0xFF;
    hdr[3] = (paragraphs >> 8) & 0xFF;
    hdr[4] = sector_size & 0xFF;
    hdr[5] = sector_size >> 8;
    hdr[6] = (paragraphs >> 16) & 0xFF;
}

bool disk_flush(disk_t *d)
{
    if (!d->data || !d->dirty || d->read_only) {
        return true;
    }
    FILE *f = fopen(d->path, "wb");
    if (!f) {
        return false;
    }
    bool ok = true;
    if (d->atr) {
        uint8_t hdr[16];
        atr_header(hdr, d->size, d->sector_size);
        ok = fwrite(hdr, 1, 16, f) == 16;
    }
    ok = ok && fwrite(d->data, 1, d->size, f) == d->size;
    ok = fclose(f) == 0 && ok;
    if (ok) {
        d->dirty = false;
    }
    return ok;
}

bool xl_disk_create(const char *path, uint32_t bytes)
{
    uint16_t sector_size;
    uint32_t sectors;
    if (bytes == XL_DISK_SD_BYTES) {
        sector_size = 128;
        sectors = 720;
    } else if (bytes == XL_DISK_ED_BYTES) {
        sector_size = 128;
        sectors = 1040;
    } else if (bytes == XL_DISK_DD_BYTES) {
        sector_size = 256;
        sectors = 720;
    } else {
        return false;
    }
    uint32_t size = sector_size == 128 ? sectors * 128 : 384 + (sectors - 3) * 256;
    FILE *f = fopen(path, "wb");
    if (!f) {
        return false;
    }
    uint8_t hdr[16];
    atr_header(hdr, size, sector_size);
    bool ok = fwrite(hdr, 1, 16, f) == 16;
    static const uint8_t zero[256];
    for (uint32_t n = 0; ok && n < size; n += 256) {
        uint32_t k = size - n < 256 ? size - n : 256;
        ok = fwrite(zero, 1, k, f) == k;
    }
    return fclose(f) == 0 && ok;
}
