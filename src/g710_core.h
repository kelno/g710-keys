/*
 * What g710.exe (Windows) and g710-keys (Linux) share: the keyboard's reports, the settings' key names and
 * defaults, and what a G/M key report means. Plain C with no system headers, so both builds use the same code.
 * The protocol behind these numbers: PROTOCOL.md.
 */
#ifndef G710_CORE_H
#define G710_CORE_H

#include <stddef.h>
#include <stdint.h>

#define G710_VENDOR_ID 0x046D
#define G710_PRODUCT_ID 0xC24D

#define G710_SETS 3
#define G710_GKEYS 6

/* Vendor collection reports (interface 1, usage page 0xFF00), with their size without the report ID. */
#define G710_REPORT_KEYS 0x03   /* input: G and M keys held */
#define G710_REPORT_STATUS 0x04 /* input: the backlight was changed with the keyboard's own buttons */
#define G710_REPORT_LIGHTS 0x06 /* feature: M lights */
#define G710_LIGHTS_SIZE 1
#define G710_REPORT_TABLE 0x09  /* feature: the HID usage each of G1-G6 types; bytes 7-12 unused */
#define G710_TABLE_SIZE 12
#define G710_REPORT_LEVELS 0x08 /* feature: sets the backlight's levels; what it reads back isn't the light as it is */
#define G710_LEVELS_SIZE 3
#define G710_REPORT_POWER 0x07  /* feature: the backlight as it is now, whoever set it */
#define G710_POWER_SIZE 4

#define G710_BACKLIGHT_MAX 4 /* backlight levels go from 0 (off) to this */

#define G710_MOD_CTRL 1
#define G710_MOD_SHIFT 2
#define G710_MOD_ALT 4
#define G710_MOD_WIN 8

/* One key: its HID keyboard usage (0 for none) and modifiers. Each build maps the usage to its own key codes. */
typedef struct {
    uint8_t usage;
    uint8_t mods;
} G710Key;

extern const char *const G710_SET_NAMES[G710_SETS];
extern const char *const G710_G_NAMES[G710_GKEYS];
extern const char *const G710_DEFAULTS[G710_SETS][G710_GKEYS];
extern const char *const G710_MR_DEFAULT;
/* A new settings file's text, lines ending in "\n". Lists the defaults above. */
extern const char G710_DEFAULT_SETTINGS[];

/* Accepts F1-F24, A-Z, 0-9 or "none", optionally after Ctrl+, Shift+, Alt+, Win+. Returns 0 for any other text. */
int g710_parse_key(const char *text, G710Key *key);

/* What the keyboard's own table should hold for this key: only plain keys fit, so a combination leaves it empty. */
uint8_t g710_table_usage(const G710Key *key);

/* The M lights for a set (0-2): 0x10 M1, 0x20 M2, 0x40 M3 (0x80 would be MR). */
uint8_t g710_lights(int set);

/* The backlight's level in a report 0x07 (`data` after the report ID), from 0 (off) to G710_BACKLIGHT_MAX: the one of
 * every key but WASD and the arrows, which are a zone of their own with their own button. */
int g710_backlight_from_power(const uint8_t data[G710_POWER_SIZE]);

/* The report 0x08 (after the report ID) that sets both zones to `level`. */
void g710_backlight_to_levels(int level, uint8_t data[G710_LEVELS_SIZE]);

/* What the program sends itself (a combination, or MR's key) on a G/M key report: press (up = 0) or release. */
typedef void (*G710SendFn)(void *ctx, const G710Key *key, int up);

/* The keys held at the last report, and what the program pressed for them, so it releases the same ones. */
typedef struct {
    uint8_t g_prev, m_prev;
    G710Key g_down[G710_GKEYS];
    G710Key mr_down;
} G710Input;

/* Handles one report 0x03 (`data` after the report ID): sends the active set's combinations and MR's key, and
 * returns the set an M key just chose (0-2), or -1. *m_changed is set when the M keys held changed, since the
 * keyboard's lights and table are then checked again. */
int g710_handle_keys(G710Input *in, const G710Key set_keys[G710_GKEYS], const G710Key *mr, int active_set,
                     const uint8_t *data, size_t len, int *m_changed, G710SendFn send, void *ctx);

/* Releases whatever the program still holds pressed, when the keyboard goes away or the program stops. */
void g710_release_held(G710Input *in, G710SendFn send, void *ctx);

#endif
