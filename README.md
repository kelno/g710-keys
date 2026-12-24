# G710+ keys

> Vibe-coded: the code, this README and the protocol notes were written by Claude AI, and every step was tested on a real G710+.

Makes the Logitech G710+ G1-G6, M1-M3 and MR keys work without Logitech's software, as keys that games and programs (AutoHotkey, PowerToys, OBS, Discord...) can bind. A small tray program for Windows 10 and 11, using about 2 MB of memory where Logitech Gaming Software used 57 MB, and a user service for Linux ([Linux](#linux)).

**Download for Windows:** [latest release](https://github.com/kelno/g710-keys/releases/latest) (`g710.exe`).

## Install on Windows

1. Download `g710.exe` and run it. The exe isn't signed, so Windows may say "Windows protected your PC": click More info, then Run anyway.
2. It asks whether to install:
   - Yes: it copies itself to `%LOCALAPPDATA%\Programs\G710 keys\`, starts with Windows from there, and starts now. You can delete the downloaded file.
   - No: it runs from where it is, this time only.
3. A blue G appears in the tray. Hovering it shows the active set; clicking it gives the menu: Start at logon, Open settings file, Uninstall, Quit.
4. If Logitech Gaming Software starts with Windows, turn that off: Task Manager > Startup apps > "Launch LCore" > Disable. Running both, they undo each other's settings.

No admin rights or driver needed.

## What the keys do

M1, M2 and M3 choose one of three sets for G1-G6; the chosen M key lights up, and the set is remembered across restarts.

| | Set M1 | Set M2 | Set M3 |
|---|---|---|---|
| G1-G6 | F13-F18 | F19-F24 | Ctrl+F13 to Ctrl+F18 |

MR sends Ctrl+F19 in every set. No real keyboard has F13-F24, so nothing else uses them: bind them in your game or program like any other key.

## Change the keys

Tray icon > Open settings file, edit, save. Changes apply within 30 seconds or on the next M key press. A key is F1-F24, A-Z, 0-9 or `none`, optionally after `Ctrl+`, `Shift+`, `Alt+`, `Win+`, for example:

```ini
[M1]
G1=F13
G2=Ctrl+Shift+A
```

The file is `%APPDATA%\G710 keys\g710.ini`. On Linux, it's `~/.config/g710-keys/g710.ini` ([Settings and logs](#settings-and-logs)).

## Update on Windows

Download the new `g710.exe`, run it and answer Yes: it replaces the installed copy and keeps your settings.

## Uninstall on Windows

Tray icon > Uninstall. It removes the start-with-Windows entry, the installed copy and the settings, and puts G1-G6 back to typing 1-6.

## Linux

On Linux, `g710-keys` does the same as `g710.exe`, as a user service with no tray icon: it starts with the desktop session and stops with it. Tested on NixOS with KDE Plasma on Wayland.

### Install on NixOS

The repo is a flake with a NixOS module. In your system flake:

```nix
inputs.g710-keys.url = "github:kelno/g710-keys";
# in the machine's modules:
imports = [ inputs.g710-keys.nixosModules.default ];
programs.g710-keys.enable = true;
services.xserver.xkb.options = "fkeys:basic_13-24"; # see "F13-F24 on Linux" below
```

It installs the program, its access rule and its user service, which starts at the next login.

### Install on another distribution

Not tested yet. It needs a C compiler, `make`, `pkg-config` and systemd's development files (`libsystemd-dev` on Debian and Ubuntu, `systemd-devel` on Fedora).

1. In this folder: `make`, then `sudo make install` (into `/usr/local`).
2. udev doesn't read rules from `/usr/local`, so copy the access rule: `sudo cp linux/70-g710-keys.rules /etc/udev/rules.d/`, then `sudo udevadm control --reload` and `sudo udevadm trigger`.
3. For the backlight, load the kernel's `uleds` module now and at each start: `sudo modprobe uleds`, then `echo uleds | sudo tee /etc/modules-load.d/g710-keys.conf`.
4. As your user: `systemctl --user daemon-reload`, then `systemctl --user enable --now g710-keys`.

The access rule lets the user sitting at the PC reach the keyboard's G/M key interface, `/dev/uinput` (to type the combinations) and `/dev/uleds` (for the backlight) without root. Your desktop must start `graphical-session.target`, as KDE Plasma and GNOME do.

### Backlight

The desktop's keyboard brightness control sets the keyboard's light, in the keyboard's own five levels, and follows the keyboard's light buttons. In KDE Plasma it's the Keyboard Backlight slider of the Brightness and Color applet. It goes through UPower, so other desktops that use it should work too (only KDE is tested).

- The slider sets all the keys to the same level. WASD and the arrows can still be set apart with their own button on the keyboard, until the slider next moves. KDE moves it too, when it turns the light off with an idle screen and back on after.
- With only WASD and the arrows lit, the slider is already at 0. To turn them off from there, move it up, then back to 0. KDE leaves them lit too when the screen goes idle.
- KDE looks for a keyboard light only when it starts. After installing this program, or if the keyboard is plugged in after login, the slider works from the next login on.
- On a PC with another keyboard light, such as a laptop's own, the control may move that one too, and doesn't start at the G710+'s level or follow its buttons.

### Settings and logs

The settings file is `~/.config/g710-keys/g710.ini`, in the same format as on Windows, and written with the defaults on first start. Changes apply within 30 seconds or on the next M key press. The active set is kept in `~/.local/state/g710-keys/set`. What the program reports (keyboard found, set changed, a key it couldn't read) is in `journalctl --user --unit=g710-keys`.

### F13-F24 on Linux

Linux sees F13-F24 as F13-F24, but the usual keyboard layouts (xkeyboard-config) then turn most of them into other keys: F13 into Tools, F14-F18 into Launch5-9, F20 into microphone mute, F21-F23 into touchpad keys. Programs and games then see those, not F13-F24, and the desktop may act on them (F20 muting the microphone). The XKB option `fkeys:basic_13-24` ("Use F13-F24 as usual function keys") makes them F13-F24 again: on NixOS with `services.xserver.xkb.options` as above, in KDE Plasma under System Settings > Keyboard > Key Bindings, in GNOME with `gsettings set org.gnome.desktop.input-sources xkb-options "['fkeys:basic_13-24']"` (this replaces the options already set there).

## Good to know

- Windows: keys with Ctrl/Shift/Alt/Win, and MR, don't reach programs running as administrator (a Windows rule). Plain keys like F13 do.
- A letter in a combination (Ctrl+A) is the letter of your layout on Windows, and on Linux the key where A sits on an American (QWERTY) keyboard, which types Q on AZERTY. Plain keys from the keyboard's own table are always positions, on both.
- After Quit (Windows) or after stopping the service (Linux), the G keys keep sending the current set's plain keys until the keyboard is unplugged or the PC restarts; then they type 1-6 again.
- Logitech G Hub doesn't support the G710+ as far as known, so it shouldn't interfere (not tested while it ran).
- Portable use: put a `g710.ini` next to `g710.exe` (an empty file is enough). It then keeps its settings there and never offers to install.
- Start with Windows is a "G710 keys" entry in the current user's Run key (`HKCU\Software\Microsoft\Windows\CurrentVersion\Run`).

## Check your download (optional)

Each release is built by GitHub from this repo's code, and GitHub signs a public record of which exe came from which commit. To check that your `g710.exe` is that exe, with the [GitHub CLI](https://cli.github.com/):

```
gh attestation verify g710.exe --repo kelno/g710-keys
```

## Development

Building, releasing and how it works: [DEVELOPMENT.md](DEVELOPMENT.md). What was found about the keyboard: [PROTOCOL.md](PROTOCOL.md).

## License

MIT, see [LICENSE](LICENSE).
