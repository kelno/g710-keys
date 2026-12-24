"""A fake G710+ for testing the Linux build without pressing keys: it creates a HID device through /dev/uhid with
the keyboard's IDs and the report descriptor of its interface 1, answers the feature reports g710-keys reads and
writes (printing each write), and, once a program asks for one, plays the key reports given as arguments.

Needs root for /dev/uhid, and g710-keys then needs access to the fake's hidraw node, which this script grants
with a chmod, since the udev rule only covers the real keyboard's interface 1:

    sudo python3 tests/fake_g710.py tests/g710-interface1.desc 0100 0000 0020 0000

Each argument after the descriptor is one step, 0.5 s apart:
  0100          an input report 0x03 without its ID, in hex (G byte, then M byte)
  light=2,1     the light buttons pressed until WASD is at level 2 and the other keys at 1 (0 off, 4 brightest)
  wait=10       10 more seconds
`nolight` among them makes a keyboard that doesn't answer for its backlight.
The fake stays up 3 s after the last, then removes itself, which g710-keys sees as an unplug.
"""

import glob
import os
import select
import struct
import sys
import time

UHID_DESTROY = 1
UHID_GET_REPORT = 9
UHID_GET_REPORT_REPLY = 10
UHID_CREATE2 = 11
UHID_INPUT2 = 12
UHID_SET_REPORT = 13
UHID_SET_REPORT_REPLY = 14

# struct uhid_event: a u32 type, then a union whose largest member (uhid_create2_req) is 4372 bytes.
EVENT_SIZE = 4 + 4372
BUS_USB = 3

# Feature reports as the real keyboard holds them after being plugged in, with the report ID first.
features = {
    0x05: bytes([0x05, 0x00, 0x19, 0x49, 0x51, 0xFF, 0xFF, 0xFF]),
    0x06: bytes([0x06, 0x00]),
    0x07: bytes([0x07, 0xDF, 0x07, 0xDF, 0x01]),  # the backlight as it is: WASD level 2, the other keys 1
    0x08: bytes([0x08, 0x02, 0x03, 0x00]),
    0x09: bytes([0x09, 0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0, 0, 0, 0, 0, 0]),
}

# What report 0x07 holds for each backlight level, from off to brightest.
POWER = [0x0000, 0x01DF, 0x07DF, 0x118F, 0x2000]


def set_light(wasd, main):
    features[0x07] = struct.pack("<BHH", 0x07, POWER[wasd], POWER[main])
    print(f"light: wasd {wasd}, other keys {main}", flush=True)


def send(fd, payload):
    os.write(fd, payload.ljust(EVENT_SIZE, b"\0"))


def handle(fd, event):
    """Answers one event from the kernel. Returns True for a feature report request, the sign that a program uses
    the device (the kernel's open event can't tell: the desktop opens the fake's keyboard collection first)."""
    (kind,) = struct.unpack_from("<I", event)
    if kind == UHID_GET_REPORT:
        req_id, rnum, _rtype = struct.unpack_from("<IBB", event, 4)
        data = features.get(rnum)
        if data is None:
            send(fd, struct.pack("<IIHH", UHID_GET_REPORT_REPLY, req_id, 5, 0))  # EIO
        else:
            send(fd, struct.pack("<IIHH", UHID_GET_REPORT_REPLY, req_id, 0, len(data)) + data)
        return True
    elif kind == UHID_SET_REPORT:
        req_id, rnum, _rtype, size = struct.unpack_from("<IBBH", event, 4)
        data = event[12 : 12 + size]
        if rnum == 0x08:
            # As on the real keyboard, this sets the light, but 0x08 keeps reading the same.
            set_light(4 - data[1], 4 - data[2])
        else:
            features[rnum] = bytes(data)
        print(f"set feature 0x{rnum:02x}: {data.hex(' ')}", flush=True)
        send(fd, struct.pack("<IIH", UHID_SET_REPORT_REPLY, req_id, 0))
        return True
    return False


def pump(fd, timeout):
    """Answers the kernel's events for `timeout` seconds. Returns True if a program used the device meanwhile."""
    opened = False
    end = time.monotonic() + timeout
    while (left := end - time.monotonic()) > 0:
        ready, _, _ = select.select([fd], [], [], left)
        if ready:
            opened |= handle(fd, os.read(fd, EVENT_SIZE))
    return opened


def main():
    descriptor = open(sys.argv[1], "rb").read()
    steps = [step for step in sys.argv[2:] if step != "nolight"]
    if "nolight" in sys.argv[2:]:
        del features[0x07]
    before = set(glob.glob("/dev/hidraw*"))
    fd = os.open("/dev/uhid", os.O_RDWR)
    create = struct.pack(
        "<I128s64s64sHHIIII",
        UHID_CREATE2,
        b"Fake G710+ (tests/fake_g710.py)",
        b"fake-g710/input1",
        b"",
        len(descriptor),
        BUS_USB,
        0x046D,
        0xC24D,
        0x0111,
        0,
    ) + descriptor
    send(fd, create)
    try:
        # The node appears once the kernel has started the device: open it to everyone, as the test's only user.
        pump(fd, 1.0)
        nodes = sorted(set(glob.glob("/dev/hidraw*")) - before)
        for node in nodes:
            os.chmod(node, 0o666)
        print(f"fake G710+ at {', '.join(nodes) or '(no hidraw node!)'}", flush=True)
        while not pump(fd, 0.2):
            pass
        print("used by a program", flush=True)
        # Time for the test to start watching what the program types.
        pump(fd, 2.0)
        for step in steps:
            print(f"step: {step}", flush=True)
            name, _, value = step.partition("=")
            if name == "wait":
                pump(fd, float(value))
                continue
            if name == "light":
                wasd, main_keys = (int(level) for level in value.split(","))
                set_light(wasd, main_keys)
                report = bytes([0x04, 0, 4 - wasd, 4 - main_keys, 0, 0, 0, 0])
            else:
                report = bytes([0x03]) + bytes.fromhex(step)
            send(fd, struct.pack("<IH", UHID_INPUT2, len(report)) + report)
            pump(fd, 0.5)
        pump(fd, 3.0)
    finally:
        send(fd, struct.pack("<I", UHID_DESTROY))
        os.close(fd)
        print("fake G710+ removed", flush=True)


if __name__ == "__main__":
    main()
