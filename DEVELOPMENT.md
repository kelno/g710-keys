# G710+ keys: development

> Vibe-coded: the code and these notes were written by Claude AI, and every step was tested on a real G710+.

How to use the program: [README.md](README.md). Everything found about the keyboard: [PROTOCOL.md](PROTOCOL.md).

## How it works

The keyboard has a table saying what each G key types (vendor feature report 0x09); it resets to 1-6 whenever the keyboard is plugged in or the PC starts. The program writes the active set's keys into it on start, after a replug, after the PC wakes (Windows), on each M key press, and checks it every 30 seconds. Plain keys (F13) are then sent by the keyboard itself. Keys with Ctrl/Shift/Alt/Win don't fit in that table, so the program sends those itself when it reads the G key from the keyboard's vendor collection, as it does for MR. The M lights are feature report 0x06.

Two builds share that logic:

- `src/g710_core.c` holds what doesn't depend on the system: the key names and defaults, parsing a key from the settings, what goes in the keyboard's table, what a G/M key report means (which combination to press or release, which set an M key chose), and the backlight's levels. It has no system header, so both builds compile it as is, and `tests/test_core.c` tests it.
- `src/g710.c` is the Windows build, `g710.exe`: a tray program on Windows' HID functions, typing with `SendInput`.
- `src/g710_linux.c` is the Linux build, `g710-keys`: a user service that reads and writes the keyboard through its hidraw node and types through a uinput keyboard named "G710+ keys". The kernel has no driver for the G710+'s extra keys, so nothing else claims them. `linux/70-g710-keys.rules` gives the user at the seat access to that hidraw node (interface 1 only) and to `/dev/uinput`, and `linux/g710-keys.service.in` is its systemd user unit, started with the desktop session (`graphical-session.target`), where that access exists.
- `src/linux_backlight.c` shows the backlight to the desktop on Linux: it makes a LED named `g710::kbd_backlight` through the kernel's `/dev/uleds`, which UPower takes for a keyboard's light and KDE's and GNOME's controls then set. The program is told of each change and writes it to the keyboard (report 0x08). The other way, when the keyboard says its light buttons were pressed (report 0x04), it reads the levels (report 0x07) and sets them through UPower over D-Bus, because a change written straight to the LED isn't announced to the desktop. `libsystemd` is for that D-Bus call, and for telling systemd the program has started. KDE asks for the light's maximum only once, as its power service starts, so the unit starts before that service and counts as started (`Type=notify`) only once the light is there. Without `/dev/uleds` or UPower, the program says so in its log and the keys work all the same. Not tested: where systemd's own rule for keyboard lights is active (`systemd-backlight@.service`; NixOS doesn't ship it), it may set the light back to the level it saved.

The Linux build keeps the active set in a state file (`~/.local/state/g710-keys/set`) rather than in the settings file as Windows does, so the settings file is only ever written once, with the defaults, and could come read-only from a system configuration.

Tested on a real G710+, Windows: every key in every set, setting the keys again after a replug, install, update and Uninstall. Not tested yet: setting them again after the PC wakes from sleep.

Tested on Linux (NixOS, KDE Plasma on Wayland, kernel 7.3): on the real keyboard, the program finds it, writes the M1 set's table (read back as F13-F18) and lights M1. Against `tests/fake_g710.py` (below): switching sets with M1-M3 (table and light follow, set saved), M3's Ctrl+F14 and MR's Ctrl+F19 typed through uinput (seen with `evtest`), and the keyboard going away. By hand on the real keyboard: M1-M3 switching sets, and the backlight both ways, KDE's slider setting it and following the main keys' light button. Not tested yet: the slider after a fresh login, and KDE turning the light off when the screen goes idle.

## Build on Windows

`build.cmd` builds `g710.exe` from `src/g710.c`, `src/g710_core.c` and `src/g710.rc` (icon and version information) with Visual Studio's C++ tools, found with `vswhere`. No other dependency: Windows' own HID functions.

## Build on Linux

`make` builds `g710-keys` with the system's C compiler; it needs `pkg-config` and libsystemd. `make check` runs the core's tests. `sudo make install` installs the program, the udev rule and the user unit under `/usr/local` (`PREFIX=` to change it).

With Nix, `nix build` builds the package (running the tests), and `flake.nix` also provides the NixOS module the README describes. `nix build .#checks.x86_64-linux.backlight` tries the backlight in a virtual machine, with UPower and the fake keyboard below (`tests/backlight-vm.nix`).

To test without pressing keys, `tests/fake_g710.py` makes a fake G710+ through `/dev/uhid` (needs root), with the real keyboard's interface 1 descriptor (`tests/g710-interface1.desc`, read from `/sys/class/hidraw/<node>/device/report_descriptor`). It answers feature reports, prints what the program writes, and plays the key reports and light button presses given as arguments; its docstring says how. Start it first, then `./g710-keys`, and watch the "G710+ keys" input device with `evtest`. The fake also shows up as a keyboard to the desktop, but sends nothing through it. While the real keyboard's node is closed to the user, `g710-keys` passes it by and opens the fake.

## Release

`.github/workflows/build.yml` builds on every push: `g710.exe` on Windows (attached to the run as an artifact), and the Linux build with its tests on Ubuntu. To publish a version: update the version numbers in `src/g710.rc`, commit, then push a tag such as `v1.0.3`; the workflow creates a release of that name with `g710.exe` attached and its SHA-256 in the notes. Linux users build from source, or take a commit through the flake.

On every push, the workflow also signs a build attestation for `g710.exe` (`actions/attest-build-provenance`): a public, Sigstore-signed record that this exact exe was built by this workflow from that commit. `gh attestation verify g710.exe --repo kelno/g710-keys` checks a download against it. The exe isn't bit-for-bit reproducible (the Microsoft compiler stamps build details into it), so a local build won't match a release's hash; the attestation is what ties a release to the code.

## Folder

- `src/g710_core.c`, `src/g710_core.h`: what both builds share.
- `src/g710.c`: the Windows program; `src/g710.rc` and `src/g710.ico`: its icon and version information. `build.cmd` builds it.
- `src/g710_linux.c`: the Linux program; `src/linux_backlight.c`: its link between the backlight and the desktop; `linux/`: its udev rule and user unit. `Makefile` builds and installs it, `flake.nix` packages it for Nix.
- `tests/`: the core's tests (`make check`) and the fake keyboard.
- `.github/workflows/build.yml`: the GitHub build and release.
- `PROTOCOL.md`: what was found about the keyboard.
- `tools/`: scripts used to find it, on Windows. The Python ones need `.venv` (`uv venv .venv`, then `uv pip install --python .venv\Scripts\python.exe hidapi`): `enum.py` and `features.py` only read; `capture.py` and `keywatch.py` log key presses; `gkeys_set.py` and `gkeys_off.py` write the G-key table. `make_icon.ps1` redraws `src/g710.ico` (run it with Windows PowerShell).
- `captures/`: logs from the tests.
