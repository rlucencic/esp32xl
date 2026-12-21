/* The cartridge slot (the XL/XE's one, the 800's left one): standard 8 and
 * 16 KB cartridges, OSS's, and the bank-switched kinds, by the type number
 * of a .CAR header (atari800's numbering, which the format comes from) or,
 * for a raw image, by its size when that says it: 8 KB standard, 16 KB
 * standard (or MAC/65, told by its name). Banks change on accesses to
 * $D5xx (the cartridge control line, CCTL): by the address the CPU reads
 * or writes there, or by the value it writes, as each kind decodes it.
 * The cartridge drives RD4 ($8000-$9FFF) and RD5 ($A000-$BFFF); RD5 is
 * TRIG3 on the XL/XE, which the OS reads as "a cartridge is there", so it
 * follows whether $A000-$BFFF is the cartridge's.
 *
 * Right before a cold start, replace the cartridge as a unit. A bad
 * replacement must leave the previous image and its bank intact. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "xl_internal.h"

enum {
    STD8 = 1, STD16 = 2, OSS_034M = 3, DB32 = 5, WILL64 = 8, EXP64 = 9, DIAMOND64 = 10, SDX64 = 11,
    XEGS32 = 12, XEGS64 = 13, XEGS128 = 14, OSS_M091 = 15, WILL32 = 22, XEGS256 = 23, XEGS512 = 24,
    XEGS1024 = 25, MEGA16 = 26, MEGA1024 = 32, SWXEGS32 = 33, SWXEGS1024 = 38, PHOENIX8 = 39,
    BLIZZARD16 = 40, ATMAX128 = 41, ATMAX1024_OLD = 42, SDX128 = 43, OSS8 = 44, OSS_043M = 45,
    TURBOSOFT64 = 50, TURBOSOFT128 = 51, XEGS64_8F = 67, ATRAX128 = 68, ATMAX1024_NEW = 75,
};

static struct {
    uint8_t *image;
    char *path;
    unsigned type, size;
    int state;                  /* the kind's own: a bank, flags, -1 off */
} cart;

static char s_error[96];
static uint8_t s_open_bus[256];     /* nothing drives the bus: FFh (filled at reset; written never) */

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static bool is_xegs(unsigned t)
{
    return (t >= XEGS32 && t <= XEGS128) || (t >= XEGS256 && t <= XEGS1024);
}

static bool is_swxegs(unsigned t)
{
    return t >= SWXEGS32 && t <= SWXEGS1024;
}

static bool is_mega(unsigned t)
{
    return t >= MEGA16 && t <= MEGA1024;
}

static unsigned image_size(unsigned type)
{
    switch (type) {
    case STD8: case PHOENIX8: case OSS8: return 8192;
    case STD16: case OSS_034M: case OSS_043M: case OSS_M091: case BLIZZARD16: return 16384;
    case DB32: case WILL32: return 32768;
    case WILL64: case EXP64: case DIAMOND64: case SDX64: case TURBOSOFT64: case XEGS64_8F: return 65536;
    case XEGS32: case XEGS64: case XEGS128: return 32768u << (type - XEGS32);
    case XEGS256: case XEGS512: case XEGS1024: return 262144u << (type - XEGS256);
    case ATMAX128: case SDX128: case TURBOSOFT128: case ATRAX128: return 131072;
    case ATMAX1024_OLD: case ATMAX1024_NEW: return 1048576;
    default:
        if (is_swxegs(type)) return 32768u << (type - SWXEGS32);
        if (is_mega(type)) return 16384u << (type - MEGA16);
        return 0;
    }
}

static const char *type_name(unsigned type)
{
    switch (type) {
    case STD8: return "Standard 8 KB";
    case STD16: return "Standard 16 KB";
    case OSS_034M: return "OSS two chip 16 KB (034M)";
    case OSS_043M: return "OSS two chip 16 KB (043M)";
    case OSS_M091: return "OSS one chip 16 KB";
    case OSS8: return "OSS 8 KB";
    case DB32: return "DB 32 KB";
    case WILL32: return "Williams 32 KB";
    case WILL64: return "Williams 64 KB";
    case EXP64: return "Express 64 KB";
    case DIAMOND64: return "Diamond 64 KB";
    case SDX64: return "SpartaDOS X 64 KB";
    case SDX128: return "SpartaDOS X 128 KB";
    case XEGS64_8F: return "XEGS 64 KB (banks 8-15)";
    case PHOENIX8: return "Phoenix 8 KB";
    case BLIZZARD16: return "Blizzard 16 KB";
    case ATMAX128: return "Atarimax 128 KB";
    case ATMAX1024_OLD: return "Atarimax 1 MB (old)";
    case ATMAX1024_NEW: return "Atarimax 1 MB (new)";
    case TURBOSOFT64: return "Turbosoft 64 KB";
    case TURBOSOFT128: return "Turbosoft 128 KB";
    case ATRAX128: return "Atrax 128 KB";
    default:
        if (is_xegs(type)) return "XEGS";
        if (is_swxegs(type)) return "Switchable XEGS";
        if (is_mega(type)) return "MegaCart";
        return "?";
    }
}

/* Why a .CAR type isn't taken */
static void refuse_type(unsigned type)
{
    switch (type) {
    case 4: case 6: case 7: case 16: case 19: case 20: case 71: case 72: case 73: case 74:
        snprintf(s_error, sizeof(s_error), "An Atari 5200 cartridge (type %u): not for the XL/XE", type);
        break;
    case 21: case 59:
        snprintf(s_error, sizeof(s_error), "A right-slot cartridge (type %u): only the 800 has that slot", type);
        break;
    default:
        snprintf(s_error, sizeof(s_error), "Cartridge type %u isn't supported", type);
        break;
    }
}

bool xl_cart_insert(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(s_error, sizeof(s_error), "Can't open the cartridge");
        return false;
    }
    uint8_t header[16], *data = NULL;
    const char *ext = strrchr(path, '.');
    unsigned type = 0;
    s_error[0] = 0;
    if (fseek(f, 0, SEEK_END) != 0) goto fail;
    long len = ftell(f);
    if (len < 0 || fseek(f, 0, SEEK_SET) != 0) goto fail;
    bool car = len % 8192 == 16;
    if (car) {
        if (fread(header, 1, 16, f) != 16 || memcmp(header, "CART", 4)) goto fail;
        type = be32(header + 4);
        len -= 16;
        if (!image_size(type)) {
            refuse_type(type);
            goto fail;
        }
    } else {
        if (ext && !strcasecmp(ext, ".car")) goto fail;
        if (len != 8192 && len != 16384) {
            /* 32 KB and up could be XEGS, Williams, MegaCart ...: the size
             * doesn't say which, and a wrong guess crashes later */
            snprintf(s_error, sizeof(s_error),
                     "A raw %ld KB image: its banking can't be told from the size (use a .CAR)", len / 1024);
            goto fail;
        }
        type = len == 8192 ? STD8 : STD16;
    }
    if (!len || image_size(type) != len) goto fail;
    data = xl_malloc(len);
    if (!data || fread(data, 1, len, f) != (size_t)len) goto fail;
    if (car) {
        uint32_t sum = 0;
        for (long i = 0; i < len; ++i) sum += data[i];
        if (sum != be32(header + 8)) {
            snprintf(s_error, sizeof(s_error), "The .CAR's checksum doesn't match its contents");
            goto fail;
        }
    } else if (type == STD16 && !memcmp(data + 4097, "MAC/65", 6)) {
        /* Raw MAC/65 dumps start with the fixed $B000 bank. */
        type = OSS_M091;
    } else if (!car && type == STD16 && !memcmp(data + 1, "MAC/65", 6)) {
        /* The two legacy dump orders have different middle blocks.
         * The last byte of the second block identifies its select code. */
        type = data[8191] == 4 ? OSS_043M : OSS_034M;
    }
    if (type == OSS_034M || type == OSS_043M) {
        /* Precompute the two combinations of simultaneously enabled
         * chips and the undriven bus for direct CPU and ANTIC reads. */
        uint8_t *expanded = xl_malloc(7 * 4096);
        if (!expanded) goto fail;
        memcpy(expanded, data, len);
        unsigned lo = type == OSS_034M ? 4096 : 8192;
        unsigned hi = 12288 - lo;
        for (int i = 0; i < 4096; ++i) {
            expanded[16384 + i] = data[lo + i] & data[i];
            expanded[20480 + i] = data[lo + i] & data[hi + i];
            expanded[24576 + i] = 0xff;
        }
        free(data);
        data = expanded;
    }
    char *name = strdup(path);
    if (!name) goto fail;
    fclose(f);
    xl_cart_eject();
    cart.image = data;
    cart.path = name;
    cart.type = type;
    cart.size = len;
    cart_reset();
    XL_LOG("cartridge: %s, %s", type_name(type), path);
    return true;
fail:
    fclose(f);
    free(data);
    if (!s_error[0]) {
        snprintf(s_error, sizeof(s_error), "Not a cartridge image (.CAR, or a raw 8 or 16 KB .ROM)");
    }
    XL_LOG("%s: %s", s_error, path);
    return false;
}

void xl_cart_eject(void)
{
    free(cart.image);
    free(cart.path);
    memset(&cart, 0, sizeof(cart));
}

const char *xl_cart_path(void)
{
    return cart.path;
}

const char *xl_cart_type(void)
{
    return cart.image ? type_name(cart.type) : NULL;
}

const char *xl_cart_error(void)
{
    return s_error;
}

/* The 8 KB bank at $A000-$BFFF of the kinds that switch only that window,
 * or -1 while the cartridge is off */
static int a0_bank(void)
{
    int s = cart.state;
    switch (cart.type) {
    case WILL64: case WILL32: case EXP64: case DIAMOND64: case SDX64:
        return s & 8 ? -1 : s & 7;
    case SDX128:
        return s & 8 ? -1 : (s & 7) | (s & 0x10) >> 1;
    case ATMAX128: case TURBOSOFT64: case TURBOSOFT128:
        return s & 0x10 ? -1 : s & 0x0f;
    case ATMAX1024_OLD: case ATMAX1024_NEW: case ATRAX128:
        return s & 0x80 ? -1 : s & 0x7f;
    default:
        return -2;              /* not one of them */
    }
}

/* RD5: the cartridge drives $A000-$BFFF */
static bool rd5(void)
{
    if (!cart.image) return false;
    int bank = a0_bank();
    if (bank != -2) return bank >= 0;
    switch (cart.type) {
    case OSS_M091: return cart.state != 0;
    case OSS_034M: case OSS_043M: return cart.state != 7;
    case OSS8: return cart.state >= 0;
    case PHOENIX8: case BLIZZARD16: return cart.state == 0;
    default:
        if (is_swxegs(cart.type) || is_mega(cart.type)) return !(cart.state & 0x80);
        return true;
    }
}

void cart_reset(void)
{
    memset(s_open_bus, 0xFF, sizeof(s_open_bus));
    cart.state = cart.type == OSS_M091 ? 1 : cart.type == ATMAX1024_OLD ? 0x7f : 0;
    gtia.trig[3] = rd5();
}

/* Return true if the CPU and ANTIC maps need refreshing. */
bool cart_access(uint16_t addr, int value)
{
    int state = cart.state;
    unsigned banks = cart.size / 8192;
    switch (cart.type) {
    case OSS_M091:
        /* A3 and A0 are decoded on reads and writes. Bank zero here
         * means disabled, since block zero is the fixed upper half. */
        switch (addr & 9) {
        case 0: state = 1; break;
        case 1: state = 3; break;
        case 8: state = 0; break;
        case 9: state = 2; break;
        }
        break;
    case OSS_034M: case OSS_043M: {
        /* Block 3 is fixed at $B000. Select 7 means cartridge off. */
        static const uint8_t banks2[2][8] = {
            { 0, 4, 6, 1, 2, 5, 6, 1 },
            { 0, 4, 6, 2, 1, 5, 6, 2 },
        };
        state = (addr & 8) ? 7 : banks2[cart.type == OSS_043M][addr & 7];
        break;
    }
    case OSS8:
        switch (addr & 9) {
        case 0: case 1: state = 1; break;
        case 8: state = -1; break;
        case 9: state = 0; break;
        }
        break;
    /* By the address, on a read or a write */
    case DB32: state = addr & 3; break;
    case WILL64: state = addr & 0x0f; break;
    case WILL32: state = addr & 0x0b; break;
    case EXP64:
        if ((addr & 0xf0) != 0x70) return false;   /* only $D57x */
        state = (addr ^ 7) & 0x0f;
        break;
    case DIAMOND64:
        if ((addr & 0xf0) != 0xd0) return false;   /* only $D5Dx */
        state = (addr ^ 7) & 0x0f;
        break;
    case SDX64:
        if ((addr & 0xf0) != 0xe0) return false;   /* only $D5Ex */
        state = addr & 8 ? addr & 0x0c : (addr ^ 7) & 0x0f;
        break;
    case SDX128:
        if ((addr & 0xe0) != 0xe0) return false;   /* $D5Ex and $D5Fx */
        state = addr & 8 ? addr & 0x0c : (addr ^ 0x17) & 0x1f;
        break;
    case ATMAX128:
        if (addr & 0xe0) return false;             /* only $D500-$D51F */
        state = addr & 0x1f;
        break;
    case TURBOSOFT128: state = addr & 0x1f; break;
    case TURBOSOFT64: state = addr & 0x17; break;
    case ATMAX1024_OLD: case ATMAX1024_NEW: state = addr & 0xff; break;
    case PHOENIX8: case BLIZZARD16: state = 1; break;          /* off until a reset */
    default:
        /* By the value written */
        if (value < 0) return false;
        if (is_xegs(cart.type)) state = value & (banks - 1);
        else if (cart.type == XEGS64_8F) state = value & 0x0f;
        else if (is_swxegs(cart.type)) state = value & (0x80 | (banks - 1));
        else if (is_mega(cart.type)) state = value & (0x80 | (cart.size / 16384 - 1));
        else if (cart.type == ATRAX128) state = value & 0x8f;
        else return false;
        break;
    }
    if (state == cart.state) return false;
    cart.state = state;
    gtia.trig[3] = rd5();
    return true;
}

/* Page $80..$BF. NULL leaves the normal RAM/BASIC mapping in place. */
uint8_t *cart_page(unsigned p)
{
    if (!cart.image) return NULL;
    unsigned in8 = (p & 31) * 256;
    int bank = a0_bank();
    if (bank != -2) {
        return bank < 0 || p < 0xA0 ? NULL : cart.image + (unsigned)bank % (cart.size / 8192) * 8192 + in8;
    }
    switch (cart.type) {
    case STD8:
        return p < 0xA0 ? NULL : cart.image + in8;
    case PHOENIX8:
        return cart.state || p < 0xA0 ? NULL : cart.image + in8;
    case STD16:
        return cart.image + (p - 0x80) * 256;
    case BLIZZARD16:
        return cart.state ? NULL : cart.image + (p - 0x80) * 256;
    case OSS_034M: case OSS_043M:
        if (cart.state == 7 || p < 0xA0) return NULL;
        return cart.image + (p < 0xB0 ? cart.state * 4096 : 12288) + (p & 15) * 256;
    case OSS_M091:
        if (!cart.state || p < 0xA0) return NULL;
        return cart.image + (p < 0xB0 ? cart.state * 4096 : 0) + (p & 15) * 256;
    case OSS8:
        if (cart.state < 0 || p < 0xA0) return NULL;
        return cart.image + (p < 0xB0 ? cart.state * 4096 : 0) + (p & 15) * 256;
    case XEGS64_8F:
        if (p >= 0xA0) return cart.image + cart.size - 8192 + in8;
        /* banks 8-15 select a bank; 0-7 leave $8000-$9FFF unconnected */
        return cart.state & 8 ? cart.image + (cart.state & 7) * 8192 + in8 : s_open_bus;
    default:
        if (is_mega(cart.type)) {
            if (cart.state & 0x80) return NULL;
            return cart.image + (cart.state & 0x7f) * 16384 + (p - 0x80) * 256;
        }
        if (is_xegs(cart.type) || is_swxegs(cart.type) || cart.type == DB32) {
            if (cart.state & 0x80) return NULL;
            /* a bank at $8000-$9FFF, the last one fixed at $A000-$BFFF */
            return cart.image + (p < 0xA0 ? (cart.state & 0x7f) * 8192 : cart.size - 8192) + in8;
        }
        return NULL;
    }
}
