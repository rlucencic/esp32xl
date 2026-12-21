/*
 * Atari 800XL and 130XE emulator on the Makerfabs MaTouch ESP32-S3 7" or
 * the M5Stack Tab5.
 *
 * The board side (tasks, LCD, touch, WiFi, Bluetooth, setup screen, web
 * page, console) is the shared runtime in ../esp32emu; this file plugs the
 * Atari into it: memory, ROMs, settings, keyboard map, joystick, drives
 * D1: and D2:, the Program slot (XEX files launched without DOS), status.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "emu/emu.h"
#include "rom_store.h"
#include "settings.h"
#include "xl.h"

static const char *TAG = "main";

static const char *const model_names[] = { "800XL", "130XE", "" };
static const char *const model_full[] = { "Atari 800XL", "Atari 130XE" };
static const char *const tv_names[] = { "PAL", "NTSC", "" };
static const char *const basic_names[] = { "Off", "On", "" };

static xl_config_t s_cfg;
static uint8_t *s_os, *s_basic;
static bool s_started;
static bool launch(const char *path);
static char s_program[DISKS_NAME_LEN + 64];     /* the Program slot's file (its path) */

/* ---- Memory ----
 *
 * Everything at power-on, before the screen, WiFi and Bluetooth fragment
 * PSRAM: 128 KB of RAM (the 130XE's; the 800XL uses 64), the ROMs, the
 * picture.
 */
static void reserve_memory(void)
{
    settings_load();
    s_cfg.ram = heap_caps_malloc(128 * 1024, MALLOC_CAP_SPIRAM);
    s_os = heap_caps_malloc(rom_store_size(ROM_OS), MALLOC_CAP_SPIRAM);
    s_basic = heap_caps_malloc(rom_store_size(ROM_BASIC), MALLOC_CAP_SPIRAM);
    s_cfg.frame = heap_caps_calloc(XL_SCREEN_WIDTH * XL_SCREEN_HEIGHT, 1, MALLOC_CAP_SPIRAM);
}

static void storage(bool sd_card)
{
    emu_set_drive_info(sd_card ? "Disk images on the SD card" : "No SD card: no disks");
}

/* ---- Starting ---- */

static bool start(void)
{
    if (s_cfg.ram == NULL || s_cfg.frame == NULL || s_os == NULL) {
        emu_set_message("Not enough memory: see the log.");
        return false;
    }
    if (!rom_store_load(ROM_OS, s_os)) {
        emu_set_message("No XL/XE OS ROM: put atarixl.rom into roms/ and flash with idf.py flash.");
        return false;
    }
    bool basic = s_basic && rom_store_load(ROM_BASIC, s_basic);
    s_cfg.model = settings.model;
    s_cfg.tv = settings.tv;
    s_cfg.os = s_os;
    s_cfg.basic_rom = basic ? s_basic : NULL;
    s_cfg.basic = basic && settings.basic;
    s_cfg.sio_patch = true;
    if (!xl_init(&s_cfg)) {
        emu_set_message("The Atari could not be set up: see the log.");
        return false;
    }
    s_started = true;
    ESP_LOGI(TAG, "%s %s, BASIC %s", model_full[settings.model], tv_names[settings.tv],
             s_cfg.basic ? "on" : "off");
    if (s_program[0] && !launch(s_program)) {
        ESP_LOGW(TAG, "can't launch %s", s_program);
    }
    return true;
}

/* Power off and on: a program in its slot launches again */
static void reset(void)
{
    if (!s_program[0] || !launch(s_program)) {
        xl_reset();
    }
}

static void screen_mode(emu_screen_t *mode)
{
    mode->width = XL_SCREEN_WIDTH;
    mode->height = XL_SCREEN_HEIGHT;
    mode->hz = xl_screen_hz();
}

/* ---- Keyboard and joystick ----
 *
 * Letters by position. Digits and symbols by the character they give on a
 * US keyboard, with SHIFT as the Atari needs it (Shift+' is ", which is
 * Shift+2 on the Atari). Return, Esc, Tab, Backspace (DELETE BACK S),
 * Caps Lock (CAPS) and Ctrl as themselves; Delete is Ctrl+DELETE, Insert
 * Ctrl+INSERT, Home CLEAR, ` and End the inverse (Atari) key; the cursor
 * keys are Ctrl with - = + *. F1 HELP, F2 START, F3 SELECT, F4 OPTION, F5
 * RESET, F7 or Pause BREAK. The numeric keypad is the joystick (8 4 6 2
 * and the diagonals, 0 or 5 fire) in port 1 (F11 switches to 2); F12 makes
 * the cursor keys the joystick too (Alt: fire).
 */
#define K_RETURN    0x0C
#define K_ESC       0x1C
#define K_TAB       0x2C
#define K_BACKSPACE 0x34
#define K_CAPS      0x3C
#define K_INVERSE   0x27
#define K_HELP      0x11
#define K_SPACE     0x21
#define K_LESS      0x36
#define K_GREATER   0x37
#define K_MINUS     0x0E
#define K_EQUALS    0x0F
#define K_PLUS      0x06
#define K_STAR      0x07

static const uint8_t letters[26] = {
    0x3F, 0x15, 0x12, 0x3A, 0x2A, 0x38, 0x3D, 0x39, 0x0D, 0x01, 0x05, 0x00, 0x25,
    0x23, 0x08, 0x0A, 0x2F, 0x28, 0x3E, 0x2D, 0x0B, 0x10, 0x2E, 0x16, 0x2B, 0x17,
};

/* US layout: the characters of the digit and symbol keys */
static const char us_plain[0x39] = {
    [0x1E] = '1', '2', '3', '4', '5', '6', '7', '8', '9', '0',
    [0x2D] = '-', '=', '[', ']', '\\', '#', ';', '\'', '`', ',', '.', '/',
};
static const char us_shift[0x39] = {
    [0x1E] = '!', '@', '#', '$', '%', '^', '&', '*', '(', ')',
    [0x2D] = '_', '+', '{', '}', '|', '~', ':', '"', '~', '<', '>', '?',
};

typedef struct {
    uint8_t key;                /* Atari key + 1, 0: none */
    int8_t shift, ctrl;         /* forced for it: -1 as held */
} held_t;

static held_t s_held[256];      /* per HID usage */
static bool s_pc_shift_l, s_pc_shift_r, s_pc_ctrl_l, s_pc_ctrl_r;
static bool s_shift, s_ctrl;    /* as the Atari has them now */
static uint8_t s_joy_pad, s_joy_arrows;
static bool s_arrows_joystick;

static void set_shift(bool on)
{
    if (on != s_shift) {
        s_shift = on;
        xl_key(XL_KEY_SHIFT, on);
    }
}

static void set_ctrl(bool on)
{
    if (on != s_ctrl) {
        s_ctrl = on;
        xl_key(XL_KEY_CTRL, on);
    }
}

/* Shift and Ctrl back to what the PC keyboard holds */
static void modifiers_as_held(void)
{
    set_shift(s_pc_shift_l || s_pc_shift_r);
    set_ctrl(s_pc_ctrl_l || s_pc_ctrl_r);
}

/* Press an Atari key, with Shift/Ctrl forced (0/1) or as held (-1) */
static void press(uint8_t usage, uint8_t key, int shift, int ctrl)
{
    if (shift >= 0) {
        set_shift(shift);
    }
    if (ctrl >= 0) {
        set_ctrl(ctrl);
    }
    xl_key(key, true);
    s_held[usage] = (held_t){ key + 1, shift, ctrl };
    /* KBCODE took the modifiers with the key: back as they are */
    modifiers_as_held();
}

static void release(uint8_t usage)
{
    if (s_held[usage].key) {
        xl_key(s_held[usage].key - 1, false);
        s_held[usage].key = 0;
    }
}

static void joystick_update(void)
{
    xl_joystick(settings.joystick, s_joy_pad | s_joy_arrows);
    xl_joystick(3 - settings.joystick, 0);
}

static bool keypad_joystick(uint8_t usage, bool pressed)
{
    static const uint8_t bits[] = {
        XL_JOY_DOWN | XL_JOY_LEFT, XL_JOY_DOWN, XL_JOY_DOWN | XL_JOY_RIGHT,
        XL_JOY_LEFT, XL_JOY_FIRE, XL_JOY_RIGHT,
        XL_JOY_UP | XL_JOY_LEFT, XL_JOY_UP, XL_JOY_UP | XL_JOY_RIGHT,
        XL_JOY_FIRE,                    /* 0 */
        XL_JOY_FIRE,                    /* . */
    };
    if (usage < 0x59 || usage > 0x63) {
        return false;
    }
    uint8_t b = bits[usage - 0x59];
    s_joy_pad = pressed ? s_joy_pad | b : s_joy_pad & ~b;
    joystick_update();
    return true;
}

static void hid_key(uint8_t usage, bool pressed)
{
    if (usage >= 0xE0 && usage <= 0xE7) {
        /* LCtrl LShift LAlt LGUI RCtrl RShift RAlt RGUI */
        switch (usage) {
        case 0xE0: s_pc_ctrl_l = pressed; break;
        case 0xE4: s_pc_ctrl_r = pressed; break;
        case 0xE1: s_pc_shift_l = pressed; break;
        case 0xE5: s_pc_shift_r = pressed; break;
        case 0xE2:
        case 0xE6:
            if (s_arrows_joystick) {
                s_joy_arrows = pressed ? s_joy_arrows | XL_JOY_FIRE : s_joy_arrows & ~XL_JOY_FIRE;
                joystick_update();
            }
            return;
        default:
            return;
        }
        modifiers_as_held();
        return;
    }
    if (!pressed) {
        release(usage);
        switch (usage) {
        case 0x3B: xl_key(XL_KEY_START, false); break;
        case 0x3C: xl_key(XL_KEY_SELECT, false); break;
        case 0x3D: xl_key(XL_KEY_OPTION, false); break;
        case 0x40: case 0x48: xl_key(XL_KEY_BREAK, false); break;
        default: break;
        }
        if (s_arrows_joystick && usage >= 0x4F && usage <= 0x52) {
            static const uint8_t dir[4] = { XL_JOY_RIGHT, XL_JOY_LEFT, XL_JOY_DOWN, XL_JOY_UP };
            s_joy_arrows &= ~dir[usage - 0x4F];
            joystick_update();
        }
        keypad_joystick(usage, false);
        return;
    }
    if (keypad_joystick(usage, true)) {
        return;
    }
    if (usage >= 0x04 && usage <= 0x1D) {
        press(usage, letters[usage - 0x04], -1, -1);
        return;
    }
    switch (usage) {
    case 0x28: case 0x58: press(usage, K_RETURN, -1, -1); return;
    case 0x29: press(usage, K_ESC, -1, -1); return;
    case 0x2A: press(usage, K_BACKSPACE, -1, -1); return;
    case 0x2B: press(usage, K_TAB, -1, -1); return;
    case 0x2C: press(usage, K_SPACE, -1, -1); return;
    case 0x39: press(usage, K_CAPS, -1, -1); return;
    case 0x35: case 0x4D: press(usage, K_INVERSE, -1, -1); return;    /* ` End */
    case 0x4C: press(usage, K_BACKSPACE, 0, 1); return;                /* Delete */
    case 0x49:                                                          /* Insert */
        press(usage, K_GREATER, (s_pc_shift_l || s_pc_shift_r) ? 1 : 0, (s_pc_shift_l || s_pc_shift_r) ? 0 : 1);
        return;
    case 0x4A: press(usage, K_LESS, 1, 0); return;                     /* Home: CLEAR */
    case 0x3A: press(usage, K_HELP, -1, -1); return;                   /* F1 */
    case 0x3B: xl_key(XL_KEY_START, true); return;
    case 0x3C: xl_key(XL_KEY_SELECT, true); return;
    case 0x3D: xl_key(XL_KEY_OPTION, true); return;
    case 0x3E: xl_warm_reset(); return;                                 /* F5: RESET */
    case 0x40: case 0x48: xl_key(XL_KEY_BREAK, true); return;          /* F7, Pause */
    case 0x44:                                                          /* F11: joystick port */
        xl_joystick(settings.joystick, 0);
        settings.joystick = 3 - settings.joystick;
        settings_save();
        joystick_update();
        ESP_LOGI(TAG, "joystick in port %d", settings.joystick);
        return;
    case 0x45:                                                          /* F12: cursor keys <-> joystick */
        s_arrows_joystick = !s_arrows_joystick;
        s_joy_arrows = 0;
        joystick_update();
        return;
    default:
        break;
    }
    if (usage >= 0x4F && usage <= 0x52) {
        if (s_arrows_joystick) {
            static const uint8_t dir[4] = { XL_JOY_RIGHT, XL_JOY_LEFT, XL_JOY_DOWN, XL_JOY_UP };
            s_joy_arrows |= dir[usage - 0x4F];
            joystick_update();
            return;
        }
        static const uint8_t arrow[4] = { K_STAR, K_PLUS, K_EQUALS, K_MINUS };    /* right left down up */
        press(usage, arrow[usage - 0x4F], 0, 1);
        return;
    }
    char c = 0;
    if (usage == 0x64) {
        c = (s_pc_shift_l || s_pc_shift_r) ? '|' : '\\';     /* the ISO key */
    } else if (usage < sizeof(us_plain)) {
        c = (s_pc_shift_l || s_pc_shift_r) ? us_shift[usage] : us_plain[usage];
    }
    if (c == '`') {
        press(usage, K_INVERSE, -1, -1);
        return;
    }
    bool shift;
    int key = c ? xl_ascii_key(c, &shift) : -1;
    if (key >= 0) {
        press(usage, key, shift, -1);
    }
}

/* ---- Setup screen ---- */

static int model_get(void)
{
    return settings.model;
}

static void model_set(int i)
{
    if (i >= 0 && i < XL_MODEL_COUNT) {
        settings.model = i;
        settings_save();
    }
}

static int tv_get(void)
{
    return settings.tv;
}

static void tv_set(int i)
{
    if (i == XL_TV_PAL || i == XL_TV_NTSC) {
        settings.tv = i;
        settings_save();
    }
}

static int basic_get(void)
{
    return settings.basic;
}

static void basic_set(int i)
{
    if (i == 0 || i == 1) {
        settings.basic = i;
        settings_save();
    }
}

static const emu_choice_t choices[] = {
    { "Model", model_names, model_get, model_set, false },
    { "TV", tv_names, tv_get, tv_set, false },
    { "BASIC", basic_names, basic_get, basic_set, false },
};

/* ---- Drives D1: and D2:, and the Program slot ----
 *
 * A program (.XEX .COM .EXE: an Atari DOS binary file) in its slot
 * launches at once and at each start or power cycle, as a disk in D1:
 * boots, until it's ejected: the Atari power-cycled with BASIC off, the
 * file loaded at the OS's boot without DOS (xl_xex_launch()). It is read
 * into PSRAM for the load and freed once RUN begins.
 */
enum { DRIVE_PROGRAM = XL_DRIVES, DRIVE_CART, DRIVES };

static uint8_t *s_xex;                  /* the program's file while it loads */
#define XEX_MAX     (1024 * 1024)

static bool has_ext(const char *name, const char *ext)
{
    size_t n = strlen(name), e = strlen(ext);
    return n > e && strcasecmp(name + n - e, ext) == 0;
}

static bool is_program(const char *name)
{
    return has_ext(name, ".xex") || has_ext(name, ".com") || has_ext(name, ".exe");
}

static bool accepts(int drive, const char *name)
{
    if (drive == DRIVE_CART) {
        const char *base = strrchr(name, '/');
        base = base ? base + 1 : name;
        const char *win = strrchr(base, '\\');
        if (win) base = win + 1;
        return (has_ext(base, ".car") || has_ext(base, ".rom") || has_ext(base, ".bin")) &&
               strcasecmp(base, rom_store_name(ROM_OS)) && strcasecmp(base, rom_store_name(ROM_BASIC));
    }
    return drive == DRIVE_PROGRAM ? is_program(name) : has_ext(name, ".atr") || has_ext(name, ".xfd");
}

static bool takes_blank(int drive)
{
    return drive < XL_DRIVES;
}

/* Read the file, power-cycle the Atari and load it at the OS's boot (paused) */
static bool launch(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return false;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = size >= 2 && size <= XEX_MAX ? heap_caps_malloc(size, MALLOC_CAP_SPIRAM) : NULL;
    bool ok = buf && fread(buf, 1, size, f) == (size_t)size;
    fclose(f);
    if (!ok || !xl_xex_valid(buf, size)) {
        ESP_LOGW(TAG, "%s: %s", path, !ok ? "can't read it (1 MB at most)" : "not an Atari binary file (no $FFFF first)");
        free(buf);
        return false;
    }
    xl_xex_launch(buf, size);           /* (the old file, if any, is forgotten by its power cycle) */
    free(s_xex);
    s_xex = buf;
    ESP_LOGI(TAG, "launching %s (%ld bytes)", path, size);
    return true;
}

static void free_program(void *arg)
{
    if (s_xex && !xl_xex_loading()) {
        free(s_xex);
        s_xex = NULL;
    }
}

static bool insert(int drive, const char *path)
{
    if (!accepts(drive, path)) {
        return false;
    }
    if (drive == DRIVE_PROGRAM) {
        if (xl_cart_path()) {
            emu_set_message("A cartridge is in: eject it before launching a program.");
            return false;
        }
        if (s_started && !launch(path)) {
            return false;
        }
        snprintf(s_program, sizeof(s_program), "%s", path);
        return true;
    }
    if (drive == DRIVE_CART) {
        if (s_program[0]) {
            emu_set_message("A program is in the Program slot: eject it before a cartridge.");
            return false;
        }
        if (!xl_cart_insert(path)) {
            emu_set_message(xl_cart_error());
            return false;
        }
        if (s_started) xl_reset();
        return true;
    }
    return xl_disk_insert(drive, path);
}

static void eject(int drive)
{
    if (drive == DRIVE_PROGRAM) {
        s_program[0] = 0;               /* (what runs runs on: a power cycle boots plainly) */
    } else if (drive == DRIVE_CART) {
        if (xl_cart_path()) {
            xl_cart_eject();
            if (s_started) xl_reset();
        }
    } else {
        xl_disk_eject(drive);
    }
}

static const char *path(int drive)
{
    if (drive == DRIVE_PROGRAM) {
        return s_program[0] ? s_program : NULL;
    }
    return drive == DRIVE_CART ? xl_cart_path() : xl_disk_path(drive);
}

static bool write_protected(int drive)
{
    return drive >= XL_DRIVES || xl_disk_write_protected(drive);
}

static const char *const extensions[] = { ".atr", ".xfd", ".xex", ".com", ".exe", ".car", ".rom", ".bin", NULL };
static const char *const cart_extensions[] = { ".car", ".rom", ".bin", NULL };
static const char *const drive_names[] = { "D1:", "D2:", "Program", "Cartridge" };
static const disks_size_t sizes[] = {
    { XL_DISK_SD_BYTES, "90 KB single density" },
    { XL_DISK_ED_BYTES, "130 KB enhanced density (1050)" },
    { XL_DISK_DD_BYTES, "180 KB double density" },
};

static const disks_config_t disks = {
    .folder = "xl",
    .extensions = extensions,
    .cart_extensions = cart_extensions,
    .description = "Disks, programs and cartridges (.CAR .ROM .BIN)",
    .title = "Disks, program and cartridge",
    .button = "Disks",
    .nvs_namespace = "xldisks",
    .drives = DRIVES,
    .drive_names = drive_names,
    .new_prefix = "BLANK",
    .new_extension = ".atr",
    .sizes = sizes,
    .size_count = sizeof(sizes) / sizeof(sizes[0]),
    .max_upload = 16 * 1024 * 1024,
    .insert = insert,
    .eject = eject,
    .path = path,
    .write_protected = write_protected,
    .create = xl_disk_create,
    .accepts = accepts,
    .takes_blank = takes_blank,
};

static void flush(void *arg)
{
    xl_disk_flush();
}

static void every_second(void)
{
    static int dirty_for;
    if (s_xex && !xl_xex_loading()) {
        emu_paused(free_program, NULL);
    }
    if (xl_disk_dirty()) {
        if (++dirty_for >= 2) {
            emu_paused(flush, NULL);
            dirty_for = 0;
        }
    } else {
        dirty_for = 0;
    }
}

/* ---- Status ----
 *
 * The machine card's rows: the chips' registers now (xl_get_chips()).
 * The whole reply has esp32emu's 4 KB: the rows stay short.
 */

static void add(char *text, size_t size, size_t *n, const char *fmt, ...)
{
    if (*n >= size - 1) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(text + *n, size - *n, fmt, ap);
    va_end(ap);
    *n = k < 0 ? *n : *n + k >= size ? size - 1 : *n + k;
}

/* A GTIA colour register's colour (as the picture has it) */
static void swatch(char *text, size_t size, size_t *n, uint8_t colour)
{
    uint16_t v = xl_palette()[colour & 0xFE];
    unsigned r = (v >> 11) * 255 / 31, g = ((v >> 5) & 63) * 255 / 63, b = (v & 31) * 255 / 31;
    add(text, size, n, " <b style=\"background:#%02x%02x%02x\">&nbsp;&nbsp;&nbsp;</b>", r, g, b);
}

static void rom_row(emu_json_t *j, const xl_chips_t *c)
{
    char text[200];
    size_t n = 0;
    bool basic = s_cfg.basic_rom != NULL;
    bool os_sd = rom_store_from_sd(ROM_OS), basic_sd = basic && rom_store_from_sd(ROM_BASIC);
    if (!basic) {
        add(text, sizeof(text), &n, "XL/XE OS from the %s; no BASIC ROM", os_sd ? "SD card" : "flash");
    } else if (os_sd == basic_sd) {
        add(text, sizeof(text), &n, "XL/XE OS, Atari BASIC from the %s", os_sd ? "SD card" : "flash");
    } else {
        add(text, sizeof(text), &n, "XL/XE OS from the %s, Atari BASIC from the %s", os_sd ? "SD card" : "flash",
            basic_sd ? "SD card" : "flash");
    }
    bool os = c->portb & 0x01, in_basic = basic && !(c->portb & 0x02), self_test = os && !(c->portb & 0x80);
    add(text, sizeof(text), &n, "; in now: %s%s%s%s", os ? "OS" : "", os && in_basic ? ", " : "",
        in_basic ? "BASIC" : "", self_test ? ", Self Test" : "");
    if (!os && !in_basic) {
        add(text, sizeof(text), &n, "none (all RAM)");
    }
    emu_json_row(j, "ROM", text);
}

static void memory_row(emu_json_t *j, const xl_chips_t *c)
{
    char text[200];
    size_t n = 0;
    uint8_t pb = c->portb;
    bool os = pb & 0x01;
    add(text, sizeof(text), &n, "PORTB = $%02X: OS ROM %s, BASIC at $A000 %s, Self Test at $5000 %s", pb, os ? "in" : "out", (pb & 0x02) || !c->basic_rom ? "out" : "in",
        os && !(pb & 0x80) ? "in" : "out");
    if (settings.model == XL_MODEL_130XE) {
        unsigned bank = (pb >> 2) & 3;
        bool cpu = !(pb & 0x10), antic = !(pb & 0x20);
        if (cpu && antic) {
            add(text, sizeof(text), &n, "; $4000-$7FFF: bank %u", bank);
        } else if (cpu || antic) {
            add(text, sizeof(text), &n, "; $4000-$7FFF: bank %u for %s, main RAM for %s", bank,
                cpu ? "the CPU" : "ANTIC", cpu ? "ANTIC" : "the CPU");
        } else {
            add(text, sizeof(text), &n, "; $4000-$7FFF: main RAM");
        }
    }
    emu_json_row(j, "Memory", text);
}

/* ANTIC's display list: its modes, most lines first; where it reads */
static void screen_row(emu_json_t *j, const xl_chips_t *c)
{
    static const struct {
        int8_t graphics;        /* BASIC's GRAPHICS mode (-1: none) */
        bool text;
        uint16_t across;        /* characters or pixels a line, normal width */
        const char *colours;
    } modes[16] = {
        [2] = { 0, true, 40, "2 shades" }, [3] = { -1, true, 40, "2 shades, descenders" },
        [4] = { 12, true, 40, "4 colours" }, [5] = { 13, true, 40, "4 colours" },
        [6] = { 1, true, 20, "5 colours" }, [7] = { 2, true, 20, "5 colours" },
        [8] = { 3, false, 40, "4 colours" }, [9] = { 4, false, 80, "2 colours" },
        [10] = { 5, false, 80, "4 colours" }, [11] = { 6, false, 160, "2 colours" },
        [12] = { 14, false, 160, "2 colours" }, [13] = { 7, false, 160, "4 colours" },
        [14] = { 15, false, 160, "4 colours" }, [15] = { 8, false, 320, "2 shades" },
    };
    static const uint8_t height[16] = { 0, 0, 8, 10, 8, 16, 8, 16, 8, 4, 4, 2, 1, 2, 1, 1 };
    static const uint8_t widths[4] = { 0, 32, 40, 48 };
    static const char *const gtia_modes[4] = { NULL, "80 × %u, 16 shades", "80 × %u, 9 colours", "80 × %u, 16 hues" };
    char text[300];
    size_t n = 0;
    unsigned width = c->dmactl & 3;
    if (!(c->dmactl & 0x20) || width == 0) {
        add(text, sizeof(text), &n, "Off (DMACTL $%02X): the background colour only", c->dmactl);
        emu_json_row(j, "Screen", text);
        return;
    }
    bool used[16] = { false };
    int listed = 0, total = 0;
    for (int m = 2; m < 16; m++) {
        total += c->mode_lines[m] != 0;
    }
    for (; listed < 3 && listed < total; listed++) {
        int best = 0;
        for (int m = 2; m < 16; m++) {
            if (c->mode_lines[m] && !used[m] &&
                (!best || c->mode_lines[m] * height[m] > c->mode_lines[best] * height[best])) {
                best = m;
            }
        }
        used[best] = true;
        unsigned rows = c->mode_lines[best], across = modes[best].across * widths[width] / 40;
        add(text, sizeof(text), &n, "%sANTIC %d", listed ? "; " : "", best);
        if (best == 15 && (c->prior >> 6)) {
            add(text, sizeof(text), &n, " (GRAPHICS %d): ", 8 + (c->prior >> 6));
            add(text, sizeof(text), &n, gtia_modes[c->prior >> 6], rows);
            continue;
        }
        if (modes[best].graphics >= 0) {
            add(text, sizeof(text), &n, " (GRAPHICS %d)", modes[best].graphics);
        }
        add(text, sizeof(text), &n, ": %s%u × %u, %s", modes[best].text ? "text " : "", across, rows,
            modes[best].colours);
    }
    if (total > listed) {
        add(text, sizeof(text), &n, "; %d more modes", total - listed);
    }
    if (total == 0) {
        add(text, sizeof(text), &n, "Blank lines only");
    }
    add(text, sizeof(text), &n, "; display list at $%04X", c->dlist);
    if (c->screen) {
        add(text, sizeof(text), &n, ", screen at $%04X", c->screen);
    }
    add(text, sizeof(text), &n, ", characters at $%02X00%s", c->chbase, width == 1 ? "; narrow" :
        width == 3 ? "; wide" : "");
    emu_json_row(j, "Screen", text);
}

static void colour_rows(emu_json_t *j, const xl_chips_t *c)
{
    char text[600];
    size_t n = 0;
    bool players = ((c->dmactl & 0x08) && (c->gractl & 0x02)) || (c->grafp[0] | c->grafp[1] | c->grafp[2] |
                                                                    c->grafp[3]);
    bool missiles = (c->dmactl & 0x04) && (c->gractl & 0x01);
    add(text, sizeof(text), &n, "Background");
    swatch(text, sizeof(text), &n, c->col[8]);
    add(text, sizeof(text), &n, ", playfield");
    for (int i = 4; i < 8; i++) {
        swatch(text, sizeof(text), &n, c->col[i]);
    }
    if (players || missiles) {
        add(text, sizeof(text), &n, ", players");
        for (int i = 0; i < 4; i++) {
            swatch(text, sizeof(text), &n, c->col[i]);
        }
    }
    emu_json_row(j, "Palette", text);

    n = 0;
    if (players || missiles) {
        add(text, sizeof(text), &n, "%s at %u, %u, %u, %u", missiles && !players ? "Missiles" : "Players",
            c->hposp[0], c->hposp[1], c->hposp[2], c->hposp[3]);
        if (c->dmactl & 0x0C) {
            add(text, sizeof(text), &n, "; DMA from $%02X00, %s lines", c->pmbase & ((c->dmactl & 0x10) ? 0xF8 : 0xFC),
                (c->dmactl & 0x10) ? "single" : "double");
        }
        add(text, sizeof(text), &n, "; PRIOR $%02X%s%s", c->prior, (c->prior & 0x10) ? ", fifth player" : "",
            (c->prior & 0x20) ? ", multicolour" : "");
    } else {
        add(text, sizeof(text), &n, "Off");
    }
    emu_json_row(j, "Players", text);
}

static void sound_row(emu_json_t *j, const xl_chips_t *c)
{
    static const char *const kinds[8] = {
        "noise", "buzz", "buzz", "buzz", "noise", "pure tone", "buzz", "pure tone",
    };
    char text[300];
    size_t n = 0;
    add(text, sizeof(text), &n, "AUDCTL $%02X", c->audctl);
    if (c->audctl & 0x18) {
        add(text, sizeof(text), &n, " (16-bit%s%s)", (c->audctl & 0x10) ? " 1+2" : "", (c->audctl & 0x08) ? " 3+4" : "");
    }
    int sounding = 0;
    for (int ch = 0; ch < 4; ch++) {
        uint8_t audc = c->audc[ch];
        if (!(audc & 15) || (!c->hz[ch] && !(audc & 0x10))) {
            continue;
        }
        add(text, sizeof(text), &n, "; %d: ", ch + 1);
        if (audc & 0x10) {
            add(text, sizeof(text), &n, "volume only, %u", audc & 15);
        } else {
            add(text, sizeof(text), &n, "%lu Hz %s, volume %u", (unsigned long)c->hz[ch], kinds[audc >> 5], audc & 15);
        }
        sounding++;
    }
    if (!sounding) {
        add(text, sizeof(text), &n, ", silent");
    }
    emu_json_row(j, "Sound", text);
}

static void interrupts_row(emu_json_t *j, const xl_chips_t *c)
{
    static const char *const irqs[8] = {
        "timer 1", "timer 2", "timer 4", "serial out done", "serial out", "serial in", "keys", "BREAK",
    };
    char text[200];
    size_t n = 0;
    add(text, sizeof(text), &n, "NMI:%s%s%s; IRQ:", (c->nmien & 0x40) ? " VBI" : "", (c->nmien & 0x80) ? " DLI" : "",
        (c->nmien & 0xC0) ? "" : " none");
    for (int i = 7; i >= 0; i--) {
        if (c->irqen & (1 << i)) {
            add(text, sizeof(text), &n, " %s%s", irqs[i], c->irqen & ((1 << i) - 1) ? "," : "");
        }
    }
    if (!c->irqen) {
        add(text, sizeof(text), &n, " none");
    }
    emu_json_row(j, "Interrupts", text);
}

static void status(emu_json_t *j, int section)
{
    char text[300];
    if (section == EMU_STATUS_ROWS) {
        xl_chips_t c;
        xl_get_chips(&c);
        snprintf(text, sizeof(text), "%s (%s): a 6502C at %s MHz, %u KB RAM, ANTIC, GTIA, POKEY, PIA",
                 model_full[settings.model], tv_names[settings.tv], settings.tv == XL_TV_PAL ? "1.77" : "1.79",
                 settings.model == XL_MODEL_130XE ? 128 : 64);
        emu_json_row(j, "System", text);
        rom_row(j, &c);
        memory_row(j, &c);
        screen_row(j, &c);
        colour_rows(j, &c);
        sound_row(j, &c);
        interrupts_row(j, &c);
        size_t n = 0;
        add(text, sizeof(text), &n, "Letters by position, symbols as on a US keyboard; Caps Lock CAPS, ` or End "
            "inverse, Home CLEAR; F1 HELP, F2 START, F3 SELECT, F4 OPTION, F5 RESET, F7 or Pause BREAK");
        if (c.consol & 7) {
            add(text, sizeof(text), &n, "; held:%s%s%s", (c.consol & 1) ? " START" : "", (c.consol & 2) ? " SELECT" : "",
                (c.consol & 4) ? " OPTION" : "");
        }
        emu_json_row(j, "Keyboard", text);
        uint8_t joy = s_joy_pad | s_joy_arrows;
        n = 0;
        add(text, sizeof(text), &n, "Port %d: keypad (0, 5 fire)%s; F11 swaps ports, F12 the cursor keys",
            settings.joystick, s_arrows_joystick ? " and cursor keys (Alt fire)" : "");
        if (joy) {
            static const char *const dirs[5] = { "up", "down", "left", "right", "fire" };
            add(text, sizeof(text), &n, "; now:");
            for (int i = 0; i < 5; i++) {
                if (joy & (1 << i)) {
                    add(text, sizeof(text), &n, " %s", dirs[i]);
                }
            }
        }
        emu_json_row(j, "Joystick", text);
        snprintf(text, sizeof(text), "D1: and D2: on the SIO bus (1050s): ATR, XFD; %s; programs (XEX, COM, EXE) "
                 "loaded at the OS's boot without DOS, BASIC off", c.sio_patch ? "the SIO patch on" : "through POKEY");
        emu_json_row(j, "Disks", text);
        return;
    }
    xl_disk_status_t ds;
    xl_disk_status(&ds);
    for (int d = 0; d < XL_DRIVES; d++) {
        const char *name = disks_name(d);
        uint64_t free_bytes = 0, size = 0;
        xl_disk_space(d, &free_bytes, &size);
        snprintf(text, sizeof(text), "sector %u", ds.sector[d]);
        emu_json_drive_space(j, drive_names[d], name, xl_disk_write_protected(d), ds.light == d, ds.reads[d],
                             ds.writes[d], name && ds.sector[d] ? text : NULL, free_bytes, size);
    }
    const char *program = disks_name(DRIVE_PROGRAM);
    xl_xex_status_t x;
    xl_xex_status(&x);
    size_t n = 0;
    if (program) {
        switch (x.state) {
        case XL_XEX_NONE:
            add(text, sizeof(text), &n, "launches at the next power cycle");
            break;
        case XL_XEX_WAITING:
            add(text, sizeof(text), &n, "waiting for the OS's boot");
            break;
        default:
            add(text, sizeof(text), &n, "%u segments, %u bytes, %u INITs", (unsigned)x.segments, (unsigned)x.bytes,
                (unsigned)x.inits);
            if (x.state == XL_XEX_LOADING) {
                add(text, sizeof(text), &n, " so far: INIT $%04X running", x.init);
            } else if (x.state == XL_XEX_RUN) {
                add(text, sizeof(text), &n, "; RUN $%04X", x.run);
            } else if (x.state == XL_XEX_RESET) {
                add(text, sizeof(text), &n, "; the Reset key since");
            } else if (x.error) {
                add(text, sizeof(text), &n, "; ERROR %d: the file ends inside a segment, no RUN", x.error);
            } else {
                add(text, sizeof(text), &n, "; no RUN");
            }
            break;
        }
    }
    emu_json_drive(j, drive_names[DRIVE_PROGRAM], program, true, false, 0, 0, program ? text : NULL);
    emu_json_drive(j, drive_names[DRIVE_CART], disks_name(DRIVE_CART), true, false, 0, 0, xl_cart_type());
}

/* ---- Console ---- */

static void console_info(char *buf, size_t len)
{
    xl_status_t s;
    xl_get_status(&s);
    snprintf(buf, len, "frames %lu PC $%04X PORTB $%02X DMACTL $%02X DL $%04X", (unsigned long)s.frames, s.pc,
             s.portb, s.dmactl, s.dlist);
}

/*   k <hex>            tap a key (POKEY key code: 0C Return, 21 Space, 3F A)
 *   K <hex> <0|1>      key down (1) or up (0); 40 Shift, 41 Ctrl, 42 Break,
 *                      43 Start, 44 Select, 45 Option
 *   T <text>           type text (\n is Return)
 *   j <port> <bits>    joystick (1 up 2 down 4 left 8 right 16 fire)
 *   W                  Reset key (warm start)
 *   P <0|1>            serve the OS's SIO calls directly (fast disks)
 *   R <model> [tv]     restart as 0 800XL, 1 130XE; tv 0 PAL, 1 NTSC
 */
static bool console_command(const char *line)
{
    switch (line[0]) {
    case 'k': {
        unsigned key = strtoul(line + 1, NULL, 16);
        xl_key(key, true);
        vTaskDelay(pdMS_TO_TICKS(80));
        xl_key(key, false);
        return true;
    }
    case 'K': {
        unsigned key = 0, down = 0;
        if (sscanf(line + 1, "%x %u", &key, &down) == 2) {
            xl_key(key, down);
        }
        return true;
    }
    case 'T': {
        char text[256];
        const char *s = line + 1;
        while (*s == ' ') {
            s++;
        }
        size_t n = 0;
        for (; *s && n < sizeof(text) - 1; s++) {
            if (s[0] == '\\' && s[1] == 'n') {
                text[n++] = '\n';
                s++;
            } else {
                text[n++] = *s;
            }
        }
        text[n] = 0;
        xl_type(text);
        return true;
    }
    case 'j': {
        int port = 1;
        unsigned bits = 0;
        sscanf(line + 1, "%d %u", &port, &bits);
        xl_joystick(port, bits);
        return true;
    }
    case 'W':
        xl_warm_reset();
        return true;
    case 'P':
        xl_set_sio_patch(atoi(line + 1) != 0);
        return true;
    case 'R': {
        int model = 0, tv = settings.tv;
        int n = sscanf(line + 1, "%d %d", &model, &tv);
        if (n >= 1 && model >= 0 && model < XL_MODEL_COUNT && (tv == XL_TV_PAL || tv == XL_TV_NTSC)) {
            settings.model = model;
            settings.tv = tv;
            settings_save();
            emu_restart();
        }
        return true;
    }
    default:
        return false;
    }
}

/* ---- The machine ---- */

static const emu_machine_t machine = {
    .name = "Atari 800XL/130XE",
    .short_name = "Atari",
    .view_width = XL_SCREEN_WIDTH * 5 / 2,  /* 384 x 240: 960 x 600, 3x on the Tab5 */
    .scale = EMU_SCALE_NEAREST,
    .reserve_memory = reserve_memory,
    .storage = storage,
    .start = start,
    .reset = reset,
    .run_frame = xl_run_frame,
    .screen_mode = screen_mode,
    .screen_signature = xl_screen_signature,
    .render_line = xl_render_line_rgb565,
    .line_key = xl_line_key,                /* (each frame's changed rows: smooth scrolling) */
    .audio_hz = XL_AUDIO_HZ,
    .audio_enable = xl_audio_enable,
    .audio_render = xl_audio_render,
    .audio_pending = xl_audio_pending,
    .hid_key = hid_key,
    .choices = choices,
    .choice_count = sizeof(choices) / sizeof(choices[0]),
    .disks = &disks,
    .status = status,
    .console_info = console_info,
    .console_command = console_command,
    .typing = xl_typing,
    .every_second = every_second,
};

void app_main(void)
{
    emu_run(&machine);
}
