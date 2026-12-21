/* Synthetic cartridges: no Atari ROMs required. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "xl_internal.h"

void m6502_host_hook(m6502_t *cpu) { (void)cpu; }

static char path[] = "/tmp/xl-cart-XXXXXX";

static void image(unsigned type, unsigned size, int bad_sum)
{
    FILE *f = fopen(path, "wb");
    assert(f);
    unsigned sum = bad_sum;
    for (unsigned i = 0; i < size; i++) sum += (1 + i / 4096) & 255;   /* the bytes written */
    if (type) {
        unsigned char header[16] = { 'C','A','R','T', 0,0,0,type,
                                     sum >> 24, sum >> 16, sum >> 8, sum };
        assert(fwrite(header, 1, 16, f) == 16);
    }
    for (unsigned i = 0; i < size; i++) fputc(1 + i / 4096, f);
    assert(!fclose(f));
}

static void check(unsigned addr, int byte)
{
    assert(xl_peek(addr) == byte);
    assert(xl.antic_rd[addr >> 8][addr & 255] == byte);
}

int main(void)
{
    static uint8_t ram[131072], os[16384], frame[XL_SCREEN_WIDTH * XL_SCREEN_HEIGHT];
    xl_config_t cfg = { .ram = ram, .os = os, .frame = frame };
    int fd = mkstemp(path);
    assert(fd >= 0);
    close(fd);
    assert(xl_init(&cfg));
    for (unsigned type = 0; type <= 2; type++) {
        image(type, type == 1 ? 8192 : 16384, 0);
        assert(xl_cart_insert(path));
        xl_reset();
        assert(gtia.trig[3]);
        check(0x8000, type == 1 ? 0 : 1);
        xl_cpu_write(0xbfff, 99);
        check(0xbfff, type == 1 ? 2 : 4);
    }
    image(15, 16384, 0);
    assert(xl_cart_insert(path));
    xl_reset();
    check(0xa000, 2);
    check(0xb000, 1);
    xl_cpu_write(0xd501, 0);
    check(0xa000, 4);
    xl.cpu.bus.read(xl.cpu.bus.ctx, 0xd5f9);
    check(0xa000, 3);
    image(15, 16384, 1);
    assert(!xl_cart_insert(path));
    image(255, 16384, 0);
    assert(!xl_cart_insert(path));
    image(15, 8192, 0);
    assert(!xl_cart_insert(path));
    check(0xa000, 3);
    xl_cpu_write(0xd508, 0);
    assert(!gtia.trig[3]);
    xl_cpu_write(0xa000, 88);
    check(0xa000, 88);
    xl_cpu_write(0xd500, 0);
    check(0xa000, 2);
    xl_cpu_write(0xd508, 0);
    check(0xa000, 88);
    xl_reset();
    check(0xa000, 2);
    for (unsigned type = 3; type <= 45; type += 42) {
        image(type, 16384, 0);
        assert(xl_cart_insert(path));
        xl_reset();
        check(0xa000, 1);
        check(0xb000, 4);
        xl_cpu_write(0xd503, 0);
        check(0xa000, type == 3 ? 2 : 3);
        xl_cpu_write(0xd504, 0);
        check(0xa000, type == 3 ? 3 : 2);
        xl_cpu_write(0xd502, 0);
        check(0xa000, 255);
        xl_cpu_write(0xd508, 0);
        assert(!gtia.trig[3]);
    }
    for (unsigned type = 12; type <= 14; type++) {
        unsigned size = 32768u << (type - 12);
        image(type, size, 0);
        assert(xl_cart_insert(path));
        xl_reset();
        check(0x8000, 1);
        xl_cpu_write(0xd500, 2);
        check(0x8000, 5);
        check(0xbfff, size / 4096);
    }
    /* The bank-switched kinds (atari800's type numbers). Block b of an
     * image holds 1 + b (each 4 KB), so an 8 KB bank n starts with 1 + 2n. */
#define BANK8(n) ((1 + 2 * (n)) & 255)
#define RD(a) xl.cpu.bus.read(xl.cpu.bus.ctx, (a))
    /* XEGS 256 KB: the value written picks $8000's bank, the last fixed */
    image(23, 262144, 0);
    assert(xl_cart_insert(path) && !strcmp(xl_cart_type(), "XEGS"));
    xl_reset();
    xl_cpu_write(0xd5ff, 0x9e);                 /* 0x9e & 31 = 30 */
    check(0x8000, BANK8(30));
    check(0xa000, BANK8(31));
    RD(0xd503);                                 /* reads don't switch it */
    check(0x8000, BANK8(30));
    /* Switchable XEGS 64 KB: bit 7 turns both windows off (RD5 too) */
    image(34, 65536, 0);
    assert(xl_cart_insert(path));
    xl_reset();
    xl_cpu_write(0xd500, 3);
    check(0x8000, BANK8(3));
    check(0xa000, BANK8(7));
    xl_cpu_write(0xd500, 0x80);
    assert(!gtia.trig[3]);
    check(0xa000, 0);                           /* RAM (BASIC off) */
    xl_cpu_write(0xd500, 1);
    assert(gtia.trig[3]);
    check(0x8000, BANK8(1));
    /* XEGS 64 KB banks 8-15: 0-7 leave $8000-$9FFF unconnected */
    image(67, 65536, 0);
    assert(xl_cart_insert(path));
    xl_reset();
    check(0x8000, 255);
    xl_cpu_write(0xd500, 0x0b);
    check(0x8000, BANK8(3));
    check(0xa000, BANK8(7));
    /* MegaCart 128 KB: 16 KB banks at $8000-$BFFF, bit 7 off */
    image(29, 131072, 0);
    assert(xl_cart_insert(path));
    xl_reset();
    xl_cpu_write(0xd500, 5);
    check(0x8000, 1 + 4 * 5);
    check(0xbfff, 4 + 4 * 5);
    xl_cpu_write(0xd500, 0x85);
    assert(!gtia.trig[3]);
    check(0x8000, 0);
    /* Williams 64 KB: by the address, read or write; bit 3 off */
    image(8, 65536, 0);
    assert(xl_cart_insert(path) && !strcmp(xl_cart_type(), "Williams 64 KB"));
    xl_reset();
    check(0xa000, BANK8(0));
    check(0x8000, 0);                           /* $8000 stays RAM */
    RD(0xd505);
    check(0xa000, BANK8(5));
    xl_cpu_write(0xd502, 0);
    check(0xa000, BANK8(2));
    RD(0xd508);
    assert(!gtia.trig[3]);
    check(0xa000, 0);
    /* Express 64 KB: only $D57x, the bank inverted */
    image(9, 65536, 0);
    assert(xl_cart_insert(path));
    xl_reset();
    RD(0xd502);                                 /* not its page: no change */
    check(0xa000, BANK8(0));
    RD(0xd572);
    check(0xa000, BANK8(5));                    /* 2 ^ 7 */
    /* SpartaDOS X 128 KB: $D5Ex/$D5Fx, bit 4 the bank's top bit */
    image(43, 131072, 0);
    assert(xl_cart_insert(path));
    xl_reset();
    RD(0xd5e0);
    check(0xa000, BANK8(15));                   /* (0xe0 ^ 0x17) & 0x1f = 0x17: 7 + 8 */
    RD(0xd5f6);
    check(0xa000, BANK8(1));                    /* 0x01: 1 + 0 */
    RD(0xd5e8);
    assert(!gtia.trig[3]);
    /* Atarimax 1 MB (old): starts at bank 127 */
    image(42, 1048576, 0);
    assert(xl_cart_insert(path));
    xl_reset();
    check(0xa000, BANK8(127));
    RD(0xd503);
    check(0xa000, BANK8(3));
    RD(0xd580);
    assert(!gtia.trig[3]);
    /* Phoenix 8 KB: any $D5xx access takes it away until a reset */
    image(39, 8192, 0);
    assert(xl_cart_insert(path));
    xl_reset();
    check(0xa000, 1);
    RD(0xd5aa);
    assert(!gtia.trig[3]);
    check(0xa000, 0);
    xl_reset();
    check(0xa000, 1);
    /* Refused, each with its reason; the cartridge before stays in */
    image(4, 32768, 0);
    assert(!xl_cart_insert(path) && strstr(xl_cart_error(), "5200"));
    image(21, 8192, 0);
    assert(!xl_cart_insert(path) && strstr(xl_cart_error(), "right-slot"));
    image(99, 8192, 0);
    assert(!xl_cart_insert(path) && strstr(xl_cart_error(), "type 99"));
    image(0, 32768, 0);                         /* raw 32 KB: XEGS? Williams? */
    assert(!xl_cart_insert(path) && strstr(xl_cart_error(), "raw 32 KB"));
    assert(!strcmp(xl_cart_type(), "Phoenix 8 KB"));
    check(0xa000, 1);
    xl_cart_eject();
    xl_reset();
    assert(!xl_cart_path() && !gtia.trig[3]);
    check(0xa000, 0);
    unlink(path);
    puts("cartridge tests passed");
}
