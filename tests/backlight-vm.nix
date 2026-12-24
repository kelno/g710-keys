# The Linux build in a virtual machine, with the fake keyboard: the desktop's keyboard brightness control, as UPower
# offers it to KDE and GNOME, sets the backlight and follows the keyboard's own light buttons.
{ pkgs, module }:

pkgs.testers.runNixOSTest {
  name = "g710-backlight";
  nodes.machine = { pkgs, ... }: {
    imports = [ module ];
    programs.g710-keys.enable = true;
    services.upower.enable = true;
    boot.kernelModules = [ "uhid" ];
    users.users.kim.isNormalUser = true;
    # A login at the screen, since the access rules open the devices only to the user sitting there.
    services.getty.autologinUser = "kim";
    environment.systemPackages = [ pkgs.python3 pkgs.acl ];
  };
  testScript = ''
    def upower(call):
        path = "/org/freedesktop/UPower/KbdBacklight org.freedesktop.UPower.KbdBacklight"
        return machine.succeed(f"busctl call org.freedesktop.UPower {path} {call}").strip()

    def wait_for_light(wasd, main):
        light = f"light: wasd {wasd}, other keys {main}"
        machine.wait_until_succeeds(f"grep light: /tmp/fake.log | tail -1 | grep '{light}'", timeout=30)

    def wait_for_control(level):
        machine.wait_until_succeeds(
            "busctl call org.freedesktop.UPower /org/freedesktop/UPower/KbdBacklight "
            f"org.freedesktop.UPower.KbdBacklight GetBrightness | grep 'i {level}'", timeout=30)

    machine.wait_until_succeeds("getfacl /dev/uleds | grep user:kim:rw", timeout=60)

    with subtest("the service starts with no keyboard, so it never holds up the login"):
        machine.succeed("systemctl --user --machine=kim@ start g710-keys")
        assert upower("GetMaxBrightness") == "i 0"

    with subtest("the control appears at the keyboard's own level"):
        machine.succeed(
            "python3 ${./fake_g710.py} ${./g710-interface1.desc} "
            "wait=20 light=4,3 wait=5 light=0,3 wait=15 > /tmp/fake.log 2>&1 &")
        wait_for_control(1)
        assert upower("GetMaxBrightness") == "i 4"

    with subtest("the control sets both zones to the same level"):
        upower("SetBrightness i 3")
        wait_for_light(3, 3)
        upower("SetBrightness i 0")
        wait_for_light(0, 0)
        upower("SetBrightness i 1")
        wait_for_light(1, 1)

    with subtest("the control follows the keyboard's buttons"):
        machine.wait_until_succeeds("grep 'step: light=4,3' /tmp/fake.log", timeout=30)
        wait_for_control(3)

    with subtest("WASD's own button leaves the control alone, whose next change sets both zones again"):
        machine.wait_until_succeeds("grep 'step: light=0,3' /tmp/fake.log", timeout=30)
        wait_for_light(0, 3)
        assert upower("GetBrightness") == "i 3"
        upower("SetBrightness i 4")
        wait_for_light(4, 4)

    with subtest("the control goes away with the keyboard"):
        machine.wait_until_succeeds("grep 'removed' /tmp/fake.log", timeout=40)
        machine.wait_until_fails("test -e /sys/class/leds/g710::kbd_backlight", timeout=10)

    with subtest("when UPower doesn't answer, the light stays as it is, and the control gets its level later"):
        machine.succeed("systemctl kill --signal=SIGSTOP upower")
        machine.succeed("python3 ${./fake_g710.py} ${./g710-interface1.desc} wait=45 > /tmp/fake2.log 2>&1 &")
        machine.wait_until_succeeds("journalctl --no-pager | grep \"Can't tell the desktop\"", timeout=30)
        machine.succeed("systemctl kill --signal=SIGCONT upower")
        machine.wait_until_succeeds("test $(cat /sys/class/leds/g710::kbd_backlight/brightness) = 1", timeout=40)
        machine.fail("grep light: /tmp/fake2.log")
        machine.wait_until_succeeds("grep removed /tmp/fake2.log", timeout=60)

    with subtest("the keys work on a keyboard that doesn't answer for its backlight"):
        machine.succeed("python3 ${./fake_g710.py} ${./g710-interface1.desc} nolight 0020 0000 > /tmp/fake3.log 2>&1 &")
        machine.wait_until_succeeds("journalctl --no-pager | grep 'Set M2 active'", timeout=30)
  '';
}
