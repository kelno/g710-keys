# The Linux build as a Nix package, and a NixOS module that runs it: `programs.g710-keys.enable = true;`.
{
  description = "G710+ keys: the Logitech G710+ G and M keys without Logitech's software";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs = { self, nixpkgs }:
    let
      systems = [ "x86_64-linux" "aarch64-linux" ];
      forAll = f: nixpkgs.lib.genAttrs systems (system: f nixpkgs.legacyPackages.${system});
      package = pkgs: pkgs.stdenv.mkDerivation {
        pname = "g710-keys";
        version = self.shortRev or self.dirtyShortRev or "dev";
        src = self;
        nativeBuildInputs = [ pkgs.pkg-config ];
        buildInputs = [ pkgs.systemd ];
        makeFlags = [ "PREFIX=${placeholder "out"}" ];
        doCheck = true;
        meta = {
          description = "Makes the Logitech G710+ G and M keys usable without Logitech's software";
          license = pkgs.lib.licenses.mit;
          platforms = pkgs.lib.platforms.linux;
          mainProgram = "g710-keys";
        };
      };
    in
    {
      packages = forAll (pkgs: { default = package pkgs; });

      checks = forAll (pkgs: {
        backlight = import ./tests/backlight-vm.nix { inherit pkgs; module = self.nixosModules.default; };
      });

      nixosModules.default = { config, lib, pkgs, ... }:
        let cfg = config.programs.g710-keys;
        in {
          options.programs.g710-keys = {
            enable = lib.mkEnableOption "G710+ keys, a user service in every graphical session";
            package = lib.mkOption {
              type = lib.types.package;
              default = package pkgs;
              description = "The g710-keys package.";
            };
          };
          config = lib.mkIf cfg.enable {
            environment.systemPackages = [ cfg.package ];
            # Its access rule for the keyboard, /dev/uinput and /dev/uleds, and its user unit, which is then enabled here.
            services.udev.packages = [ cfg.package ];
            systemd.packages = [ cfg.package ];
            systemd.user.services.g710-keys.wantedBy = [ "graphical-session.target" ];
            boot.kernelModules = [ "uinput" "uleds" ];
          };
        };
    };
}
