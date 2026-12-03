/*
 * Atari DOS binary files (.XEX .COM .EXE) launched without DOS
 * (docs/xex-launch-2026-12-03.md: DOS 2.5's loader measured, and why).
 *
 * xl_xex_launch() power-cycles the machine with BASIC off; the OS runs its
 * cold start up to its disk boot, whose first command to D1: stops the CPU
 * at the SIO entry (the patch's stop, there with or without the patch).
 * The boot's call is dropped there, S goes to $FF, and the OS is left as
 * after a successful boot (COLDST 0, BOOT? 1, DOSINI at an RTS in the OS
 * ROM); then the file is loaded by DOS 2.5's rules:
 *   - $FFFF first (else refused at the launch), then segments: a start and
 *     an end address, low byte first, and the bytes; another $FFFF may come
 *     before any segment
 *   - the length is (end - start + 1) & $FFFF, 0 meaning one byte read and
 *     dropped (CIO's zero length); each byte is written as the CPU would
 *     write it (ROM ignores it, I/O registers get it: PORTB's banks)
 *   - RUNAD and INITAD start as a sentinel (that RTS), INITAD again before
 *     each segment; a segment that leaves INITAD elsewhere has its INIT
 *     routine called; after the file RUN is, if RUNAD was written
 *   - the file ending inside a header is its end; inside data, ERROR 136:
 *     the bytes there kept, no RUN
 * INIT and RUN run on the CPU in the frame loop (breakpoints, interrupts,
 * the routine's own SIO calls as usual), called as by a JSR whose return
 * address is the SIO entry's: their RTS stops the CPU there with S back
 * where it was before the call. An SIO call they make arrives deeper (S
 * lower: the return address still pushed) and is served as any other.
 * When RUN returns, or there's no RUN, the CPU goes on at DOSVEC (DOS's
 * would be DUP; the OS's own is the Self Test).
 */
#include <stdio.h>
#include <string.h>
#include "xl_internal.h"

#define RUNAD       0x02E0
#define INITAD      0x02E2
#define DOSVEC      0x000A
#define DOSINI      0x000C
#define BOOTQ       0x0009
#define COLDST      0x0244
#define DDEVIC      0x0300
#define DUNIT       0x0301

static struct {
    const uint8_t *file;            /* the caller's, while loading */
    size_t size, pos;
    uint8_t s0;                     /* S once the routine called has returned */
    uint16_t rts;                   /* the sentinel: an RTS in the OS ROM */
    xl_xex_status_t st;
} s_x;

static uint16_t peek16(uint16_t a)
{
    return xl_peek(a) | xl_peek((uint16_t)(a + 1)) << 8;
}

static void poke16(uint16_t a, uint16_t v)
{
    xl_cpu_write(a, (uint8_t)v);
    xl_cpu_write((uint16_t)(a + 1), (uint8_t)(v >> 8));
}

static uint16_t file16(size_t at)
{
    return s_x.file[at] | s_x.file[at + 1] << 8;
}

bool xl_xex_valid(const uint8_t *file, size_t size)
{
    return file && size >= 2 && file[0] == 0xFF && file[1] == 0xFF;
}

void xex_reset(void)
{
    memset(&s_x, 0, sizeof(s_x));
    xl.xex = false;
}

void xex_warm_reset(void)
{
    if (xl.xex) {
        xl.xex = false;
        s_x.file = NULL;
        s_x.st.state = XL_XEX_RESET;
    }
}

bool xl_xex_launch(const uint8_t *file, size_t size)
{
    if (!xl_xex_valid(file, size)) {
        return false;
    }
    xl_reset();
    xl.option_frames = 150;                 /* BASIC off, whatever the setting */
    /* the sentinel: any $60 in the OS ROM's upper part is an RTS to jump to */
    s_x.rts = 0xE459;
    for (uint32_t o = 0x2400; o < 0x4000; o++) {
        if (xl.cfg.os[o] == 0x60) {
            s_x.rts = (uint16_t)(0xC000 + o);
            break;
        }
    }
    s_x.file = file;
    s_x.size = size;
    s_x.pos = 2;
    s_x.st.state = XL_XEX_WAITING;
    xl.xex = true;
    return true;
}

bool xl_xex_loading(void)
{
    return s_x.st.state == XL_XEX_WAITING || s_x.st.state == XL_XEX_LOADING;
}

void xl_xex_status(xl_xex_status_t *status)
{
    *status = s_x.st;
}

/* A routine called as by JSR, returning to the SIO entry */
static void call(m6502_t *c, uint16_t address)
{
    uint16_t ret = (uint16_t)(xl.sio_entry - 1);
    s_x.s0 = c->s;
    xl_cpu_write(0x0100 + c->s, (uint8_t)(ret >> 8));
    c->s--;
    xl_cpu_write(0x0100 + c->s, (uint8_t)ret);
    c->s--;
    c->pc = address;
}

static void summary(const char *how)
{
    XL_LOG("xex: %u segments, %u bytes, %u INITs; %s", (unsigned)s_x.st.segments, (unsigned)s_x.st.bytes,
           (unsigned)s_x.st.inits, how);
}

/* The file read: RUN, or on at DOSVEC */
static void finish(m6502_t *c)
{
    s_x.file = NULL;
    uint16_t run = peek16(RUNAD);
    if (!s_x.st.error && run != s_x.rts) {
        s_x.st.run = run;
        s_x.st.state = XL_XEX_RUN;
        char how[24];
        snprintf(how, sizeof(how), "RUN $%04X", run);
        summary(how);
        call(c, run);
        return;
    }
    s_x.st.state = XL_XEX_OVER;
    xl.xex = false;
    summary(s_x.st.error ? "ERROR 136: the file ends inside a segment, no RUN" : "no RUN");
    c->pc = peek16(DOSVEC);
}

/* Segments from s_x.pos on, until an INIT routine is to run or the file ends */
static void load_on(m6502_t *c)
{
    size_t n = s_x.size;
    for (;;) {
        poke16(INITAD, s_x.rts);
        if (n - s_x.pos < 2) {
            break;                          /* the end inside a header: the end */
        }
        uint16_t start = file16(s_x.pos);
        s_x.pos += 2;
        if (start == 0xFFFF) {
            if (n - s_x.pos < 2) {
                break;
            }
            start = file16(s_x.pos);
            s_x.pos += 2;
        }
        if (n - s_x.pos < 2) {
            break;
        }
        uint16_t end = file16(s_x.pos);
        s_x.pos += 2;
        uint32_t len = (uint16_t)(end - start + 1);
        if (len == 0) {                     /* CIO's zero length: a byte, not stored */
            if (s_x.pos < n) {
                s_x.pos++;
            }
            continue;
        }
        uint32_t got = len < n - s_x.pos ? len : (uint32_t)(n - s_x.pos);
        for (uint32_t i = 0; i < got; i++) {
            xl_cpu_write((uint16_t)(start + i), s_x.file[s_x.pos + i]);
        }
        s_x.pos += got;
        s_x.st.segments++;
        s_x.st.bytes += got;
        if (got < len) {
            s_x.st.error = 136;
            break;
        }
        uint16_t init = peek16(INITAD);
        if (init != s_x.rts) {
            s_x.st.inits++;
            s_x.st.init = init;
            if (xl_sio_log) {
                XL_LOG("xex: INIT $%04X after segment %u ($%04X-$%04X)", init, (unsigned)s_x.st.segments, start,
                       end);
            }
            call(c, init);
            return;
        }
    }
    finish(c);
}

/* The OS's boot: the machine as after a successful one, then the file */
static bool take_over(m6502_t *c)
{
    if (xl_peek(DDEVIC) != 0x31 || xl_peek(DUNIT) != 1) {
        return false;
    }
    xl.option_frames = 0;                   /* OPTION up: the program doesn't see it held */
    gtia.consol_in &= ~0x04;
    xl_cpu_write(COLDST, 0);
    xl_cpu_write(BOOTQ, 1);
    poke16(DOSINI, s_x.rts);
    poke16(RUNAD, s_x.rts);
    c->s = 0xFF;
    c->p &= ~0x08;                          /* (D clear) */
    s_x.st.state = XL_XEX_LOADING;
    XL_LOG("xex: loading %u bytes at the OS's boot (frame %u)", (unsigned)s_x.size, (unsigned)xl.frames);
    load_on(c);
    return true;
}

bool xex_sio_stop(m6502_t *c)
{
    switch (s_x.st.state) {
    case XL_XEX_WAITING:
        return take_over(c);
    case XL_XEX_LOADING:
        if (c->s != s_x.s0) {
            return false;                   /* the INIT routine's own SIO call */
        }
        load_on(c);
        return true;
    case XL_XEX_RUN:
        if (c->s != s_x.s0) {
            return false;
        }
        XL_LOG("xex: RUN returned: on at DOSVEC $%04X", peek16(DOSVEC));
        s_x.st.state = XL_XEX_OVER;
        xl.xex = false;
        c->pc = peek16(DOSVEC);
        return true;
    default:
        return false;
    }
}
