#define _GNU_SOURCE
#include "linux_backlight.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/uleds.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <systemd/sd-bus.h>
#include <unistd.h>

#include "linux_say.h"

/* UPower takes any LED with "kbd_backlight" in its name for a keyboard's light. */
#define LED_NAME "g710::kbd_backlight"

#define UPOWER_WAIT_MS 2000 /* the longest it waits for UPower to notice a new LED */
#define UPOWER_POLL_MS 50
#define UPOWER_CALL_US 1000000 /* a desktop service that hangs must not hold up the G keys for long */

static int upower_call(sd_bus *bus, const char *method, sd_bus_error *error, sd_bus_message **reply, int level)
{
    sd_bus_message *call = NULL;
    int r = sd_bus_message_new_method_call(bus, &call, "org.freedesktop.UPower", "/org/freedesktop/UPower/KbdBacklight",
                                           "org.freedesktop.UPower.KbdBacklight", method);
    if (r >= 0 && !reply) r = sd_bus_message_append(call, "i", level);
    if (r >= 0) r = sd_bus_call(bus, call, UPOWER_CALL_US, error, reply);
    sd_bus_message_unref(call);
    return r;
}

/* Gives the desktop the light's level. It goes through UPower rather than the LED's brightness file, because
 * the kernel announces no change made there, so a slider would keep showing the old level. Returns 0 when UPower
 * didn't take it. */
static int tell_desktop(int level)
{
    sd_bus *bus = NULL;
    sd_bus_error error = SD_BUS_ERROR_NULL;
    int32_t max = 0;
    int r = sd_bus_open_system(&bus);
    for (int waited = 0; r >= 0; waited += UPOWER_POLL_MS) {
        sd_bus_message *reply = NULL;
        r = upower_call(bus, "GetMaxBrightness", &error, &reply, 0);
        if (r >= 0) r = sd_bus_message_read(reply, "i", &max);
        sd_bus_message_unref(reply);
        if (r < 0 || max > 0 || waited >= UPOWER_WAIT_MS) break;
        poll(NULL, 0, UPOWER_POLL_MS);
    }
    /* UPower has one control for every keyboard light of the PC. With another one there, such as a laptop's own, it
     * takes the coarsest one's scale, so this keyboard's level would mean something else and set that light too. */
    if (r >= 0 && max == G710_BACKLIGHT_MAX) r = upower_call(bus, "SetBrightness", &error, NULL, level);
    else if (r >= 0) say("UPower's keyboard light goes to %d, not %d: the desktop won't follow the keyboard's own light buttons.",
                         max, G710_BACKLIGHT_MAX);
    if (r < 0) say("Can't tell the desktop the backlight's level: %s", error.message ? error.message : strerror(-r));
    sd_bus_error_free(&error);
    sd_bus_flush_close_unref(bus);
    return r >= 0;
}

void backlight_open(Backlight *b, int current)
{
    b->level = current;
    b->led = open("/dev/uleds", O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (b->led < 0) {
        say("Can't open /dev/uleds (%s): no keyboard brightness control in the desktop.", strerror(errno));
        return;
    }
    struct uleds_user_dev dev = {.name = LED_NAME, .max_brightness = G710_BACKLIGHT_MAX};
    if (write(b->led, &dev, sizeof dev) != (ssize_t)sizeof dev) {
        say("Can't make the LED %s (%s): no keyboard brightness control in the desktop.", LED_NAME, strerror(errno));
        backlight_close(b);
        return;
    }
    /* A new LED at once reports the brightness 0 it was made with. Left there, that would pass for the desktop
     * asking for darkness whenever tell_desktop can't set the real level. */
    int made_with;
    if (read(b->led, &made_with, sizeof made_with) < 0 && errno != EAGAIN)
        say("Reading the new LED failed: %s", strerror(errno));
    /* UPower may still be starting, at login. Only one more try, since a PC may not have it at all. */
    b->retry = !tell_desktop(b->level);
}

void backlight_close(Backlight *b)
{
    if (b->led >= 0) close(b->led);
    b->led = -1;
}

void backlight_from_keyboard(Backlight *b, int current)
{
    if (b->led < 0 || (current == b->level && !b->retry)) return;
    b->level = current;
    b->retry = 0;
    tell_desktop(b->level);
}

int backlight_from_desktop(Backlight *b, int *wanted)
{
    int level;
    if (read(b->led, &level, sizeof level) != (ssize_t)sizeof level) {
        if (errno != EAGAIN && errno != EINTR) {
            say("Reading the desktop's brightness control failed: %s", strerror(errno));
            backlight_close(b);
        }
        return 0;
    }
    if (level == b->level) return 0; /* what tell_desktop just set, coming back */
    b->level = *wanted = level;
    return 1;
}
