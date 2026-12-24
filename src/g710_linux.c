/*
 * g710-keys - the Linux build: makes the Logitech G710+ G and M keys usable, as g710.exe does on Windows.
 *
 * A user service, with no tray. It talks to the keyboard's vendor collection through hidraw (interface 1, the one
 * whose report descriptor uses usage page 0xFF00), as g710.exe does through Windows' HID functions:
 *   - plain keys go into the keyboard's own G-key table (feature report 0x09), so the keyboard types them itself;
 *   - keys with Ctrl/Shift/Alt/Win, and MR's key, are typed by this program through a uinput keyboard;
 *   - the active set's M key is lit (feature report 0x06);
 *   - the desktop's keyboard brightness control sets the backlight, and follows the keyboard's own light buttons
 *     (linux_backlight.c).
 * The table resets to 1-6 whenever the keyboard is plugged in, so it is written again whenever the keyboard
 * (re)appears and checked every 30 seconds, when the settings file is also read again.
 *
 * Settings: $XDG_CONFIG_HOME/g710-keys/g710.ini (written with the defaults on first start), the same format as
 * on Windows. The active set: $XDG_STATE_HOME/g710-keys/set.
 * Permissions: the user needs read and write access to the keyboard's hidraw node, to /dev/uinput and, for the
 * backlight, to /dev/uleds (linux/70-g710-keys.rules gives them to the user at the seat).
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/hidraw.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <systemd/sd-daemon.h>
#include <unistd.h>

#include "g710_core.h"
#include "linux_backlight.h"
#include "linux_say.h"

#define CHECK_MS 30000
#define RETRY_MS 2000

static G710Key g_sets[G710_SETS][G710_GKEYS], g_mr;
static int g_set;
static char g_ini[4096], g_state[4096];
static volatile sig_atomic_t g_quit;

void say(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

/* ---- Settings ---- */

/* $XDG_<kind>_HOME/g710-keys/<file>, with the XDG default under $HOME. Creates the folder. */
static int xdg_path(char *out, size_t size, const char *env, const char *fallback, const char *file)
{
    const char *base = getenv(env);
    char dir[1024];
    if (base && base[0] == '/') snprintf(dir, sizeof dir, "%s/g710-keys", base);
    else {
        const char *home = getenv("HOME");
        if (!home) { say("Neither $%s nor $HOME is set: can't tell where the settings go.", env); return 0; }
        snprintf(dir, sizeof dir, "%s/%s/g710-keys", home, fallback);
    }
    /* Creates each missing level, as `mkdir --parents` does. */
    for (char *p = dir + 1; *p; p++)
        if (*p == '/') { *p = 0; mkdir(dir, 0755); *p = '/'; }
    if (mkdir(dir, 0755) != 0 && errno != EEXIST) { say("Can't create %s: %s", dir, strerror(errno)); return 0; }
    if ((size_t)snprintf(out, size, "%s/%s", dir, file) >= size) { say("The path %s/%s is too long.", dir, file); return 0; }
    return 1;
}

static void write_default_ini(void)
{
    int fd = open(g_ini, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) {
        if (errno != EEXIST) say("Can't create %s: %s", g_ini, strerror(errno));
        return;
    }
    size_t len = strlen(G710_DEFAULT_SETTINGS);
    if (write(fd, G710_DEFAULT_SETTINGS, len) != (ssize_t)len) say("Can't write %s: %s", g_ini, strerror(errno));
    close(fd);
    say("Wrote the default settings to %s.", g_ini);
}

static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t') s++;
    size_t n = strlen(s);
    while (n && strchr(" \t\r\n", s[n - 1])) s[--n] = 0;
    return s;
}

/* Reads the settings file: each G key of each set, and MR. A missing key keeps its default; a value that isn't a
 * key is reported, then also falls back to its default, as on Windows. */
static void load_keys(void)
{
    for (int s = 0; s < G710_SETS; s++)
        for (int i = 0; i < G710_GKEYS; i++) g710_parse_key(G710_DEFAULTS[s][i], &g_sets[s][i]);
    g710_parse_key(G710_MR_DEFAULT, &g_mr);

    FILE *f = fopen(g_ini, "r");
    if (!f) { say("Can't read %s (%s): using the default keys.", g_ini, strerror(errno)); return; }
    char line[256], section[32] = "";
    int number = 0;
    while (fgets(line, sizeof line, f)) {
        number++;
        char *t = trim(line);
        if (!*t || *t == ';' || *t == '#') continue;
        if (*t == '[') {
            char *end = strchr(t, ']');
            if (end) { *end = 0; snprintf(section, sizeof section, "%s", trim(t + 1)); }
            continue;
        }
        char *eq = strchr(t, '=');
        if (!eq) continue;
        *eq = 0;
        const char *name = trim(t), *value = trim(eq + 1);
        G710Key *target = NULL;
        if (!strcasecmp(section, "MR") && !strcasecmp(name, "key")) target = &g_mr;
        for (int s = 0; s < G710_SETS && !target; s++)
            if (!strcasecmp(section, G710_SET_NAMES[s]))
                for (int i = 0; i < G710_GKEYS; i++)
                    if (!strcasecmp(name, G710_G_NAMES[i])) target = &g_sets[s][i];
        if (!target) continue;
        G710Key k;
        if (g710_parse_key(value, &k)) *target = k;
        else say("%s line %d: \"%s\" isn't a key, so it keeps its default.", g_ini, number, value);
    }
    fclose(f);
}

static void load_set(void)
{
    FILE *f = fopen(g_state, "r");
    int set = 1;
    if (f) {
        if (fscanf(f, "%d", &set) != 1) set = 1;
        fclose(f);
    }
    g_set = (set >= 1 && set <= G710_SETS) ? set - 1 : 0;
}

static void save_set(int set)
{
    FILE *f = fopen(g_state, "w");
    if (!f || fprintf(f, "%d\n", set + 1) < 0 || fclose(f) != 0)
        say("Can't save the active set in %s: %s", g_state, strerror(errno));
}

/* ---- Sending keys: a uinput keyboard ---- */

/* The evdev key code for a key's HID usage (the ones g710_parse_key gives). */
static int usage_code(uint8_t usage)
{
    static const int LETTERS[26] = {KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I,
                                    KEY_J, KEY_K, KEY_L, KEY_M, KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R,
                                    KEY_S, KEY_T, KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z};
    static const int DIGITS[10] = {KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9, KEY_0};
    static const int FKEYS[24] = {KEY_F1,  KEY_F2,  KEY_F3,  KEY_F4,  KEY_F5,  KEY_F6,  KEY_F7,  KEY_F8,
                                  KEY_F9,  KEY_F10, KEY_F11, KEY_F12, KEY_F13, KEY_F14, KEY_F15, KEY_F16,
                                  KEY_F17, KEY_F18, KEY_F19, KEY_F20, KEY_F21, KEY_F22, KEY_F23, KEY_F24};
    if (usage >= 0x04 && usage <= 0x1D) return LETTERS[usage - 0x04];
    if (usage >= 0x1E && usage <= 0x27) return DIGITS[usage - 0x1E];
    if (usage >= 0x3A && usage <= 0x45) return FKEYS[usage - 0x3A];
    if (usage >= 0x68 && usage <= 0x73) return FKEYS[12 + usage - 0x68];
    return 0;
}

static const struct { uint8_t mod; int code; } MODS[4] = {
    {G710_MOD_CTRL, KEY_LEFTCTRL}, {G710_MOD_SHIFT, KEY_LEFTSHIFT}, {G710_MOD_ALT, KEY_LEFTALT}, {G710_MOD_WIN, KEY_LEFTMETA}};

static int open_uinput(void)
{
    int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) { say("Can't open /dev/uinput: %s", strerror(errno)); return -1; }
    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    for (int i = 0; i < 4; i++) ioctl(fd, UI_SET_KEYBIT, MODS[i].code);
    for (int u = 0; u < 0x100; u++)
        if (usage_code((uint8_t)u)) ioctl(fd, UI_SET_KEYBIT, usage_code((uint8_t)u));
    struct uinput_setup setup = {0};
    setup.id.bustype = BUS_VIRTUAL;
    setup.id.vendor = G710_VENDOR_ID;
    setup.id.product = G710_PRODUCT_ID;
    snprintf(setup.name, UINPUT_MAX_NAME_SIZE, "G710+ keys");
    if (ioctl(fd, UI_DEV_SETUP, &setup) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) {
        say("Can't create the uinput keyboard: %s", strerror(errno));
        close(fd);
        return -1;
    }
    return fd;
}

static void emit(int fd, int type, int code, int value)
{
    struct input_event ev = {0};
    ev.type = (unsigned short)type;
    ev.code = (unsigned short)code;
    ev.value = value;
    if (write(fd, &ev, sizeof ev) != (ssize_t)sizeof ev) say("Can't send a key through uinput: %s", strerror(errno));
}

/* Presses (up = 0) or releases a key with its modifiers, modifiers first on press and last on release (a
 * G710SendFn; ctx points to the uinput descriptor). */
static void send_combo(void *ctx, const G710Key *k, int up)
{
    int fd = *(int *)ctx, code = usage_code(k->usage);
    if (!code) return;
    int order[5], n = 0;
    for (int i = 0; i < 4; i++)
        if (k->mods & MODS[i].mod) order[n++] = MODS[i].code;
    order[n++] = code;
    for (int i = 0; i < n; i++) {
        emit(fd, EV_KEY, up ? order[n - 1 - i] : order[i], up ? 0 : 1);
        /* One report per key, as a real keyboard sends them, so the modifier is down before the key arrives. */
        emit(fd, EV_SYN, SYN_REPORT, 0);
    }
}

/* ---- The keyboard ---- */

/* Opens the G710+'s vendor collection: the hidraw node of 046D:C24D whose report descriptor declares usage
 * page 0xFF00 (bytes 06 00 FF), the first one it may open when there are several. Returns -1 when none could be
 * opened; *denied then says whether one was there but refused. */
static int open_vendor(int *denied)
{
    *denied = 0;
    DIR *dir = opendir("/sys/class/hidraw");
    if (!dir) return -1;
    int found = -1;
    struct dirent *e;
    while (found < 0 && (e = readdir(dir))) {
        if (strncmp(e->d_name, "hidraw", 6)) continue;
        char path[512], line[256];
        snprintf(path, sizeof path, "/sys/class/hidraw/%s/device/uevent", e->d_name);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        int match = 0;
        char want[64];
        snprintf(want, sizeof want, "HID_ID=0003:%08X:%08X", G710_VENDOR_ID, G710_PRODUCT_ID);
        while (fgets(line, sizeof line, f))
            if (!strncasecmp(line, want, strlen(want))) match = 1;
        fclose(f);
        if (!match) continue;

        snprintf(path, sizeof path, "/sys/class/hidraw/%s/device/report_descriptor", e->d_name);
        f = fopen(path, "rb");
        if (!f) continue;
        unsigned char desc[4096];
        size_t n = fread(desc, 1, sizeof desc, f);
        fclose(f);
        int vendor = 0;
        for (size_t i = 0; i + 2 < n; i++)
            if (desc[i] == 0x06 && desc[i + 1] == 0x00 && desc[i + 2] == 0xFF) vendor = 1;
        if (!vendor) continue;

        snprintf(path, sizeof path, "/dev/%s", e->d_name);
        found = open(path, O_RDWR | O_CLOEXEC);
        if (found < 0) {
            if (errno == EACCES || errno == EPERM) *denied = 1;
            say("Can't open %s, the G710+'s vendor collection: %s", path, strerror(errno));
        }
    }
    closedir(dir);
    return found;
}

/* Reads a feature report into buf (buf[0] = report ID, then `size` bytes). Returns 1 on success. */
static int get_feature(int fd, uint8_t id, uint8_t *buf, size_t size)
{
    memset(buf, 0, size + 1);
    buf[0] = id;
    return ioctl(fd, HIDIOCGFEATURE(size + 1), buf) >= (int)(size + 1);
}

static int set_feature(int fd, const uint8_t *buf, size_t size)
{
    if (ioctl(fd, HIDIOCSFEATURE(size + 1), buf) < 0) {
        say("Can't write the keyboard's report 0x%02x: %s", buf[0], strerror(errno));
        return 0;
    }
    return 1;
}

/* Brings the keyboard in line with the active set: its G-key table and M lights. Writes only what differs.
 * Returns 0 when the keyboard doesn't answer. */
static int apply_device(int fd)
{
    uint8_t buf[1 + G710_TABLE_SIZE];
    if (!get_feature(fd, G710_REPORT_TABLE, buf, G710_TABLE_SIZE)) {
        say("Can't read the keyboard's G-key table: %s", strerror(errno));
        return 0;
    }
    int same = 1;
    for (int i = 0; i < G710_GKEYS; i++) {
        uint8_t want = g710_table_usage(&g_sets[g_set][i]);
        if (buf[1 + i] != want) same = 0;
        buf[1 + i] = want;
    }
    if (!same && !set_feature(fd, buf, G710_TABLE_SIZE)) return 0;

    uint8_t leds = g710_lights(g_set);
    if (!get_feature(fd, G710_REPORT_LIGHTS, buf, G710_LIGHTS_SIZE) || buf[1] != leds) {
        buf[0] = G710_REPORT_LIGHTS;
        buf[1] = leds;
        if (!set_feature(fd, buf, G710_LIGHTS_SIZE)) return 0;
    }
    return 1;
}

/* The backlight's level as it is now. Returns 0 when the keyboard doesn't answer. */
static int read_backlight(int fd, int *light)
{
    uint8_t buf[1 + G710_POWER_SIZE];
    if (!get_feature(fd, G710_REPORT_POWER, buf, G710_POWER_SIZE)) {
        say("Can't read the keyboard's backlight: %s", strerror(errno));
        return 0;
    }
    *light = g710_backlight_from_power(buf + 1);
    return 1;
}

static void write_backlight(int fd, int light)
{
    uint8_t buf[1 + G710_LEVELS_SIZE] = {G710_REPORT_LEVELS};
    g710_backlight_to_levels(light, buf + 1);
    set_feature(fd, buf, G710_LEVELS_SIZE); /* says so when it fails */
}

/* The service counts as started once the desktop has been shown the backlight, or there's no keyboard to show: KDE
 * looks for a keyboard light only as its power service starts, and the unit makes that service wait for this. */
static void tell_started(void)
{
    int r = sd_notify(0, "READY=1");
    if (r < 0) say("Can't tell systemd the service has started: %s", strerror(-r));
}

/* Serves the keyboard until it goes away or the program is asked to stop: its key reports and its backlight. A
 * backlight that doesn't answer never stops the keys. */
static void serve(int hid, int uinput)
{
    int light;
    load_keys();
    if (!apply_device(hid)) return;
    say("G710+ found: set M%d active.", g_set + 1);
    Backlight backlight = {.led = -1};
    if (read_backlight(hid, &light)) backlight_open(&backlight, light);
    tell_started();

    G710Input input = {0};
    for (;;) {
        struct pollfd p[2] = {{hid, POLLIN, 0}, {backlight.led, POLLIN, 0}}; /* poll() skips a led of -1 */
        int r = poll(p, 2, CHECK_MS);
        if (g_quit) break;
        if (r < 0) {
            if (errno == EINTR) continue;
            say("Waiting for the keyboard failed: %s", strerror(errno));
            break;
        }
        if (r == 0) { /* the 30-second check */
            load_keys();
            if (!apply_device(hid)) break;
            if (backlight.led >= 0 && read_backlight(hid, &light)) backlight_from_keyboard(&backlight, light);
            continue;
        }
        if (p[1].revents && backlight_from_desktop(&backlight, &light)) write_backlight(hid, light);
        if (!p[0].revents) continue;
        uint8_t buf[64];
        ssize_t n = read(hid, buf, sizeof buf);
        if (n <= 0) {
            say("The G710+ went away (%s).", n < 0 ? strerror(errno) : "end of file");
            break;
        }
        if (buf[0] == G710_REPORT_STATUS && backlight.led >= 0 && read_backlight(hid, &light))
            backlight_from_keyboard(&backlight, light);
        if (buf[0] != G710_REPORT_KEYS) continue;
        int m_changed;
        int chosen = g710_handle_keys(&input, g_sets[g_set], &g_mr, g_set, buf + 1, (size_t)n - 1, &m_changed,
                                      send_combo, &uinput);
        if (chosen >= 0) {
            g_set = chosen;
            save_set(chosen);
            load_keys();
            say("Set M%d active.", chosen + 1);
        }
        if (m_changed && !apply_device(hid)) break;
    }
    g710_release_held(&input, send_combo, &uinput);
    backlight_close(&backlight);
}

static void on_signal(int sig)
{
    (void)sig;
    g_quit = 1;
}

int main(int argc, char **argv)
{
    if (argc > 1) {
        fprintf(stderr, "Usage: %s\nMakes the Logitech G710+ G and M keys usable. Settings: "
                        "$XDG_CONFIG_HOME/g710-keys/g710.ini.\n", argv[0]);
        return 2;
    }
    if (!xdg_path(g_ini, sizeof g_ini, "XDG_CONFIG_HOME", ".config", "g710.ini") ||
        !xdg_path(g_state, sizeof g_state, "XDG_STATE_HOME", ".local/state", "set"))
        return 1;
    write_default_ini();
    load_set();

    struct sigaction sa = {0};
    sa.sa_handler = on_signal; /* no SA_RESTART, so a signal ends the wait in poll() */
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);

    /* Without uinput, combinations and MR can't be typed: stop, so the service shows as failed. */
    int uinput = open_uinput();
    if (uinput < 0) return 1;

    int was_found = -1; /* -1 at start, so the first state is always reported, then only changes */
    while (!g_quit) {
        int denied;
        int hid = open_vendor(&denied);
        if (hid < 0) {
            /* No access: the udev rule is missing, or the user isn't at the seat. Waiting won't fix it. */
            if (denied) { ioctl(uinput, UI_DEV_DESTROY); close(uinput); return 1; }
            if (was_found != 0) {
                say("Waiting for a G710+ to be plugged in.");
                tell_started();
            }
            was_found = 0;
            poll(NULL, 0, RETRY_MS);
            continue;
        }
        was_found = 1;
        serve(hid, uinput);
        close(hid);
        tell_started(); /* a keyboard that didn't answer from the start must not hold up the desktop's login */
        /* After an unplug or a keyboard that stopped answering: a pause, so a keyboard in a bad state isn't
         * hammered with reopens. */
        if (!g_quit) poll(NULL, 0, RETRY_MS);
    }
    ioctl(uinput, UI_DEV_DESTROY);
    close(uinput);
    return 0;
}
