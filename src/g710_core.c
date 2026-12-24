#include "g710_core.h"

#include <ctype.h>
#include <string.h>

const char *const G710_SET_NAMES[G710_SETS] = {"M1", "M2", "M3"};
const char *const G710_G_NAMES[G710_GKEYS] = {"G1", "G2", "G3", "G4", "G5", "G6"};
const char *const G710_DEFAULTS[G710_SETS][G710_GKEYS] = {
    {"F13", "F14", "F15", "F16", "F17", "F18"},
    {"F19", "F20", "F21", "F22", "F23", "F24"},
    {"Ctrl+F13", "Ctrl+F14", "Ctrl+F15", "Ctrl+F16", "Ctrl+F17", "Ctrl+F18"},
};
const char *const G710_MR_DEFAULT = "Ctrl+F19";

const char G710_DEFAULT_SETTINGS[] =
    "; G710+ keys settings. Saved changes apply within 30 seconds, or on the next M key press.\n"
    "; A key is F1-F24, A-Z, 0-9 or none, optionally after Ctrl+, Shift+, Alt+, Win+ (Ctrl+F13).\n"
    "; Plain keys are sent by the keyboard itself; keys with Ctrl/Shift/Alt/Win by the program.\n"
    "[M1]\nG1=F13\nG2=F14\nG3=F15\nG4=F16\nG5=F17\nG6=F18\n"
    "[M2]\nG1=F19\nG2=F20\nG3=F21\nG4=F22\nG5=F23\nG6=F24\n"
    "[M3]\nG1=Ctrl+F13\nG2=Ctrl+F14\nG3=Ctrl+F15\nG4=Ctrl+F16\nG5=Ctrl+F17\nG6=Ctrl+F18\n"
    "[MR]\nkey=Ctrl+F19\n";

/* Case-insensitive comparison of a token (not NUL-terminated, `len` long) with a word. */
static int token_is(const char *token, size_t len, const char *word)
{
    if (strlen(word) != len) return 0;
    for (size_t i = 0; i < len; i++)
        if (tolower((unsigned char)token[i]) != tolower((unsigned char)word[i])) return 0;
    return 1;
}

int g710_parse_key(const char *text, G710Key *key)
{
    key->usage = 0;
    key->mods = 0;
    /* Each "+"-separated part, trimmed; every part but the last is a modifier. */
    const char *p = text;
    for (;;) {
        while (*p == ' ' || *p == '\t') p++;
        const char *end = strchr(p, '+');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        while (len && (p[len - 1] == ' ' || p[len - 1] == '\t' || p[len - 1] == '\r' || p[len - 1] == '\n')) len--;
        if (end) {
            if (token_is(p, len, "Ctrl") || token_is(p, len, "Control")) key->mods |= G710_MOD_CTRL;
            else if (token_is(p, len, "Shift")) key->mods |= G710_MOD_SHIFT;
            else if (token_is(p, len, "Alt")) key->mods |= G710_MOD_ALT;
            else if (token_is(p, len, "Win")) key->mods |= G710_MOD_WIN;
            else return 0;
            p = end + 1;
            continue;
        }
        if (len == 0 || token_is(p, len, "none")) { key->mods = 0; return 1; }
        if ((p[0] == 'F' || p[0] == 'f') && len >= 2 && len <= 3) {
            int n = 0;
            for (size_t i = 1; i < len; i++) {
                if (!isdigit((unsigned char)p[i])) return 0;
                n = n * 10 + (p[i] - '0');
            }
            if (n < 1 || n > 24) return 0;
            key->usage = (uint8_t)(n <= 12 ? 0x3A + n - 1 : 0x68 + n - 13);
            return 1;
        }
        if (len != 1) return 0;
        int c = toupper((unsigned char)p[0]);
        if (c >= 'A' && c <= 'Z') { key->usage = (uint8_t)(0x04 + c - 'A'); return 1; }
        if (c >= '1' && c <= '9') { key->usage = (uint8_t)(0x1E + c - '1'); return 1; }
        if (c == '0') { key->usage = 0x27; return 1; }
        return 0;
    }
}

uint8_t g710_table_usage(const G710Key *key) { return key->mods ? 0 : key->usage; }

uint8_t g710_lights(int set) { return (uint8_t)(0x10 << set); }

int g710_handle_keys(G710Input *in, const G710Key set_keys[G710_GKEYS], const G710Key *mr, int active_set,
                     const uint8_t *data, size_t len, int *m_changed, G710SendFn send, void *ctx)
{
    *m_changed = 0;
    if (len < 2) return -1;
    uint8_t g = data[0] & 0x3F, m = data[1] & 0xF0;

    /* Plain keys are typed by the keyboard's own table; only combinations are sent from here. */
    for (int i = 0; i < G710_GKEYS; i++) {
        uint8_t bit = (uint8_t)(1 << i);
        if ((g & bit) && !(in->g_prev & bit)) {
            const G710Key *k = &set_keys[i];
            if (k->mods && k->usage) { in->g_down[i] = *k; send(ctx, k, 0); }
        } else if (!(g & bit) && (in->g_prev & bit) && in->g_down[i].usage) {
            send(ctx, &in->g_down[i], 1);
            in->g_down[i].usage = 0;
        }
    }

    int chosen = -1;
    for (int s = 0; s < G710_SETS; s++) {
        uint8_t bit = g710_lights(s);
        if ((m & bit) && !(in->m_prev & bit) && s != active_set) chosen = s;
    }

    /* MR can't go in the keyboard's table, so its key is always sent from here, plain or not. */
    int mr_held = (m & 0x80) != 0;
    if (mr_held && !(in->m_prev & 0x80) && mr->usage) { in->mr_down = *mr; send(ctx, mr, 0); }
    else if (!mr_held && (in->m_prev & 0x80) && in->mr_down.usage) { send(ctx, &in->mr_down, 1); in->mr_down.usage = 0; }

    *m_changed = m != in->m_prev;
    in->g_prev = g;
    in->m_prev = m;
    return chosen;
}

void g710_release_held(G710Input *in, G710SendFn send, void *ctx)
{
    for (int i = 0; i < G710_GKEYS; i++)
        if (in->g_down[i].usage) { send(ctx, &in->g_down[i], 1); in->g_down[i].usage = 0; }
    if (in->mr_down.usage) { send(ctx, &in->mr_down, 1); in->mr_down.usage = 0; }
    in->g_prev = in->m_prev = 0;
}

/* The power report 0x07 holds for each level, from off to brightest: 16 bits, low byte first. */
static const int BACKLIGHT_POWER[G710_BACKLIGHT_MAX + 1] = {0x0000, 0x01DF, 0x07DF, 0x118F, 0x2000};

/* The level whose power is nearest, since other software may set one in between. */
static int level_from_power(int power)
{
    int level = 0;
    for (int l = 1; l <= G710_BACKLIGHT_MAX; l++)
        if (power > (BACKLIGHT_POWER[l - 1] + BACKLIGHT_POWER[l]) / 2) level = l;
    return level;
}

int g710_backlight_from_power(const uint8_t data[G710_POWER_SIZE])
{
    return level_from_power(data[2] | data[3] << 8);
}

void g710_backlight_to_levels(int level, uint8_t data[G710_LEVELS_SIZE])
{
    /* The keyboard counts the other way: 0 is the brightest. */
    level = level < 0 ? 0 : level > G710_BACKLIGHT_MAX ? G710_BACKLIGHT_MAX : level;
    data[0] = data[1] = (uint8_t)(G710_BACKLIGHT_MAX - level);
    data[2] = 0;
}
