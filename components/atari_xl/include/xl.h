/*
 * Atari 800XL and 130XE, PAL or NTSC.
 *
 * The 6502C (esp32emu's 6502 core: every bus cycle an access, ANTIC's
 * HALT stopping reads and writes alike), ANTIC with its display list and
 * cycle-exact DMA (playfield, character data, player/missile, refresh,
 * WSYNC, DLIs and VBIs at cycle 8), GTIA (players and missiles, the
 * priority logic, collisions, the hi-res and GTIA modes, colour changes in
 * the middle of a line), POKEY (sound, timers, keyboard, serial port), the
 * PIA (joysticks, the XL/XE memory control in PORTB, the SIO command line)
 * and the 130XE's 64 KB of extended memory with separate ANTIC access.
 *
 * Disk drives D1: and D2: answer on the SIO bus at POKEY level, so custom
 * loaders work; calls to the OS's SIO routine are served directly (fast
 * loading) unless turned off. Images: .ATR (128 or 256 byte sectors) and
 * .XFD. Programs (.XEX) are launched without DOS, as DOS 2.5 loads them.
 *
 * Platform independent: the caller provides the ROMs and the big buffers
 * and drives the emulation one video frame at a time.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    XL_MODEL_800XL,             /* 64 KB */
    XL_MODEL_130XE,             /* 128 KB: 64 KB more in 16 KB banks at $4000 */
    XL_MODEL_COUNT
} xl_model_t;

typedef enum {
    XL_TV_PAL,                  /* 312 lines, 49.86 Hz, 1.773 MHz */
    XL_TV_NTSC,                 /* 262 lines, 59.92 Hz, 1.790 MHz */
} xl_tv_t;

/* NTSC high-res (ANTIC modes 2/3/F) colour artifacting: alternating hires
 * pixels on a colour clock produce blue/brown (or brown/blue) chroma
 */
typedef enum {
    XL_ARTIFACT_OFF,
    XL_ARTIFACT_BLUE_BROWN,
    XL_ARTIFACT_BROWN_BLUE,
} xl_artifact_t;

/* The picture: colour clocks 32-223 as hires pixels (two per colour
 * clock; 34-221 are visible, the rest is black) and scan lines 8-247, the
 * most ANTIC ever displays. Each pixel is an Atari colour number (hue in
 * the high nibble, luminance in the low).
 */
#define XL_SCREEN_WIDTH         384
#define XL_SCREEN_HEIGHT        240
#define XL_LINE_CYCLES          114

typedef struct {
    xl_model_t model;
    xl_tv_t tv;
    xl_artifact_t artifacts;    /* NTSC high-res artifacting (XL_ARTIFACT_OFF = 0) */
    bool basic;                 /* BASIC on (else OPTION is held while the OS starts) */
    bool sio_patch;             /* serve the OS's SIO calls for the drives directly */
    uint8_t *ram;               /* 64 KB (800XL) or 128 KB (130XE) */
    const uint8_t *os;          /* XL/XE OS, 16 KB */
    const uint8_t *basic_rom;   /* Atari BASIC, 8 KB (NULL: none) */
    uint8_t *frame;             /* XL_SCREEN_WIDTH x XL_SCREEN_HEIGHT colour numbers */
} xl_config_t;

typedef struct {
    uint32_t frames;
    uint16_t pc;
    uint8_t portb;              /* memory control as the MMU sees it */
    uint8_t dmactl, nmien;
    uint16_t dlist;
    int sio_led;                /* drive busy, -1 none */
} xl_status_t;

/* Change cartridges while stopped. Follow a successful change with
 * xl_init() or xl_reset() before resuming the CPU. */
bool xl_cart_insert(const char *path);
void xl_cart_eject(void);
const char *xl_cart_path(void);

/* Cassette (.CAS) images served through SIO device $60 (C:) */
bool xl_cas_insert(const char *path);
void xl_cas_eject(void);
const char *xl_cas_path(void);
void xl_cas_rewind(void);
/* The inserted cartridge's kind ("XEGS", "Williams 64 KB" ...), NULL: none */
const char *xl_cart_type(void);
/* Why the last xl_cart_insert() refused the file */
const char *xl_cart_error(void);

bool xl_init(const xl_config_t *config);
void xl_reset(void);            /* power off and on */
void xl_warm_reset(void);       /* the Reset key (the next frame) */
void xl_run_frame(void);
void xl_get_status(xl_status_t *status);

/* The chips as they are now, for the web page's status: plain copies of
 * their registers (any task may ask; a few cycles old at worst)
 */
typedef struct {
    uint8_t portb;              /* memory control as the MMU sees it */
    bool basic_rom;             /* a BASIC ROM is there */
    bool sio_patch;
    /* ANTIC */
    uint8_t dmactl, chactl, hscrol, vscrol, pmbase, chbase, nmien;
    uint16_t dlist;             /* the display list as this frame began */
    uint16_t screen;            /* its first LMS address (0: none) */
    uint8_t mode_lines[16];     /* its mode lines in each ANTIC mode (2-15) */
    /* GTIA */
    uint8_t col[9];             /* COLPM0-3, COLPF0-3, COLBK */
    uint8_t prior, gractl;
    uint8_t hposp[4], grafp[4];
    uint8_t consol;             /* console keys held: bit 0 START, 1 SELECT, 2 OPTION */
    /* POKEY */
    uint8_t audf[4], audc[4], audctl, skctl, irqen;
    uint32_t hz[4];             /* each channel's tone (0: the low half of a linked pair) */
} xl_chips_t;

void xl_get_chips(xl_chips_t *chips);
uint8_t xl_peek(uint16_t address);  /* as the CPU sees it, no side effects */
void xl_set_sio_patch(bool on);
void xl_set_artifacts(xl_artifact_t artifacts);

/* ---- Screen ---- */

int xl_screen_hz(void);         /* 50 or 60 */
void xl_render_line_rgb565(int y, uint16_t *dst);
uint32_t xl_screen_signature(void);
/* A key for row y of the picture, changing whenever its pixels may have
 * (set after the emulation draws them): the presenter's line keys
 */
uint32_t xl_line_key(int y);
/* The palette in use, RGB565 (256 entries) */
const uint16_t *xl_palette(void);

/* ---- Sound: 16-bit stereo, POKEY in both channels (and the console
 * speaker)
 */
#define XL_AUDIO_HZ             31250

void xl_audio_enable(bool enable);
int xl_audio_render(int16_t *dst, int frames);
int xl_audio_pending(void);

/* ---- Disk drives D1: and D2: (0, 1) ----
 *
 * .ATR (16-byte header; 128 or 256 byte sectors, the first three always
 * 128, stored packed or padded) and .XFD (raw). Read into memory; writes
 * go back to the file with xl_disk_flush(). Not while xl_run_frame() runs.
 */
#define XL_DRIVES               2

bool xl_disk_insert(int drive, const char *path);
void xl_disk_eject(int drive);
const char *xl_disk_path(int drive);        /* NULL when empty */
bool xl_disk_write_protected(int drive);
bool xl_disk_dirty(void);
void xl_disk_flush(void);
/* The disk's free space and size in bytes, as its DOS counts them (Atari
 * DOS 2, MyDOS, SpartaDOS); worked out at insert and flush (any task may
 * ask). False if not known (no disk, no DOS's figures found)
 */
bool xl_disk_space(int drive, uint64_t *free_bytes, uint64_t *size);

/* Blank (unformatted) disks: single density (720 x 128), enhanced density
 * (1040 x 128, the 1050's), double density (720 x 256)
 */
#define XL_DISK_SD_BYTES        (16 + 720 * 128)
#define XL_DISK_ED_BYTES        (16 + 1040 * 128)
#define XL_DISK_DD_BYTES        (16 + 3 * 128 + 717 * 256)
bool xl_disk_create(const char *path, uint32_t bytes);

typedef struct {
    int light;                  /* drive busy, -1 none */
    uint32_t reads[XL_DRIVES];  /* sectors */
    uint32_t writes[XL_DRIVES];
    uint16_t sector[XL_DRIVES]; /* last one accessed */
} xl_disk_status_t;

void xl_disk_status(xl_disk_status_t *status);

/* ---- Programs: Atari DOS binary files (.XEX .COM .EXE) without DOS ----
 *
 * xl_xex_launch() power-cycles the Atari with BASIC off and, when the OS
 * boots, loads the file as DOS 2.5's loader would: the segments in order,
 * each INIT routine after its segment, then RUN (docs/xex-launch-2026-12-03.md).
 * False, and nothing done, without the $FFFF header. The caller keeps the
 * file until xl_xex_loading() is false; xl_reset() (a plain power cycle:
 * the debugger's) forgets a launch. Not while xl_run_frame() runs.
 */
enum {
    XL_XEX_NONE,                /* no launch since the last power cycle */
    XL_XEX_WAITING,             /* for the OS's boot */
    XL_XEX_LOADING,             /* segments and INIT routines */
    XL_XEX_RUN,                 /* RUN called */
    XL_XEX_OVER,                /* loaded, no RUN (none, or the error), on at DOSVEC */
    XL_XEX_RESET,               /* the Reset key came while loading or running */
};

typedef struct {
    int state;                  /* XL_XEX_* */
    uint32_t segments, bytes;   /* loaded so far */
    uint32_t inits;             /* INIT routines called */
    uint16_t init, run;         /* the last INIT's address, RUN's */
    int error;                  /* 136: the file ends inside a segment (no RUN) */
} xl_xex_status_t;

bool xl_xex_valid(const uint8_t *file, size_t size);
bool xl_xex_launch(const uint8_t *file, size_t size);
bool xl_xex_loading(void);
void xl_xex_status(xl_xex_status_t *status);

/* ---- Keyboard, console keys and joysticks: safe from another task ----
 *
 * Keys are POKEY key codes 0-63 (KBCODE without Shift and Control: $0C
 * Return, $21 Space, $3F A, ...) and the keys below.
 */
enum {
    XL_KEY_SHIFT = 64, XL_KEY_CTRL, XL_KEY_BREAK,
    XL_KEY_START, XL_KEY_SELECT, XL_KEY_OPTION,
    XL_KEYS
};
void xl_key(uint8_t key, bool down);
void xl_keys_up(void);

/* Type text: one key every few frames, after what's still being typed
 * (1024 characters waiting at most: the rest left out). ASCII, '\n' is
 * Return.
 */
void xl_type(const char *text);
/* Whether a key of typed text is still to come or still down */
bool xl_typing(void);

/* The key code for an ASCII character (*shift: with Shift); -1 if none */
int xl_ascii_key(char c, bool *shift);

enum {
    XL_JOY_UP = 0x01, XL_JOY_DOWN = 0x02, XL_JOY_LEFT = 0x04, XL_JOY_RIGHT = 0x08,
    XL_JOY_FIRE = 0x10,
};
/* Port 1 or 2 */
void xl_joystick(int port, uint8_t bits);
