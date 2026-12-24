#ifndef LINUX_SAY_H
#define LINUX_SAY_H

/* Writes a line to stderr, which the systemd journal keeps. */
void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif
