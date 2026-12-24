/*
 * Shows the keyboard's backlight to the desktop, so its keyboard brightness control works: a LED made through
 * /dev/uleds, named as the kernel names keyboard backlights, which UPower finds and KDE and GNOME control.
 */
#ifndef LINUX_BACKLIGHT_H
#define LINUX_BACKLIGHT_H

#include "g710_core.h"

typedef struct {
    int led;   /* the /dev/uleds descriptor, -1 when the desktop isn't shown the light */
    int level; /* the level the desktop and the keyboard last agreed on */
    int retry; /* the desktop couldn't be told the level at first: tell it once more at the next check */
} Backlight;

/* Makes the LED and gives it the keyboard's `current` level. On failure, says why and leaves led at -1. */
void backlight_open(Backlight *b, int current);
void backlight_close(Backlight *b);

/* The keyboard's level as just read: when it was changed on the keyboard, tells the desktop. */
void backlight_from_keyboard(Backlight *b, int current);

/* Reads what the desktop asked for, once `led` is readable. Returns 1 when the keyboard must be set to *wanted. */
int backlight_from_desktop(Backlight *b, int *wanted);

#endif
