{
  description = "IncusQt - a native Qt 6 desktop client for Incus";

  inputs.nixpkgs.url = "nixpkgs";

  outputs = { self, nixpkgs }:
    let
      systems = [ "x86_64-linux" "aarch64-linux" ];
      forAll = f: nixpkgs.lib.genAttrs systems (s: f nixpkgs.legacyPackages.${s});
    in {
      packages = forAll (pkgs: {
        default = pkgs.stdenv.mkDerivation {
          pname = "incusqt";
          version = "0.1.0";
          src = pkgs.lib.cleanSourceWith {
            src = ./.;
            filter = path: type:
              let name = baseNameOf path; in !(builtins.elem name [ "build" "result" "shots" ".git" ]);
          };
          nativeBuildInputs = with pkgs; [ cmake ninja pkg-config qt6.wrapQtAppsHook ];
          cmakeFlags = [ "-DINCUSQT_FONT_DIR=${pkgs.inter}/share/fonts/truetype" ];
          buildInputs = with pkgs; [
            qt6.qtbase qt6.qtsvg qt6.qtwayland
            libvterm-neovim yaml-cpp spice-gtk spice-protocol glib
          ];
        };
      });

      devShells = forAll (pkgs: {
        default = pkgs.mkShell {
          inputsFrom = [ self.packages.${pkgs.stdenv.hostPlatform.system}.default ];
          packages = [ pkgs.gdb ];
          shellHook = ''
            export INCUSQT_FONT_DIR=${pkgs.inter}/share/fonts/truetype
            export QT_PLUGIN_PATH=${pkgs.qt6.qtbase}/lib/qt-6/plugins:${pkgs.qt6.qtsvg}/lib/qt-6/plugins:${pkgs.qt6.qtwayland}/lib/qt-6/plugins
          '';
        };
      });

      # Optional: installs the polkit action so "Unlock admin" shows a proper prompt.
      nixosModules.default = { pkgs, ... }: {
        environment.systemPackages = [ self.packages.${pkgs.stdenv.hostPlatform.system}.default ];
      };
    };
}
