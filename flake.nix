{
  description = "IncusQt - a native Qt 6 desktop client for Incus";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs =
    { self, nixpkgs }:
    let
      lib = nixpkgs.lib;
      systems = [
        "x86_64-linux"
        "aarch64-linux"
      ];
      forAll = f: lib.genAttrs systems (system: f nixpkgs.legacyPackages.${system});

      # The version lives in one place: CMakeLists.txt.
      version = builtins.head (
        builtins.match ".*project\\(IncusQt VERSION ([0-9.]+).*" (builtins.readFile ./CMakeLists.txt)
      );
      src = lib.fileset.toSource {
        root = ./.;
        fileset = lib.fileset.unions [
          ./CMakeLists.txt
          ./src
          ./data
          ./LICENSE
        ];
      };
      incusqtFor = pkgs: pkgs.callPackage ./nix/package.nix { inherit src version; };
    in
    {
      packages = forAll (pkgs: rec {
        incusqt = incusqtFor pkgs;
        default = incusqt;
      });

      apps = forAll (pkgs: {
        default = {
          type = "app";
          program = lib.getExe self.packages.${pkgs.stdenv.hostPlatform.system}.default;
        };
      });

      overlays.default = final: _prev: { incusqt = incusqtFor final; };

      # programs.incusqt.enable = true; installs the app and its polkit action, so
      # "Unlock admin" shows a proper administrator prompt.
      nixosModules.default =
        { config, pkgs, ... }:
        {
          options.programs.incusqt = {
            enable = lib.mkEnableOption "IncusQt, a desktop client for Incus";
            package = lib.mkOption {
              type = lib.types.package;
              default = self.packages.${pkgs.stdenv.hostPlatform.system}.default;
              defaultText = lib.literalExpression "incusqt.packages.\${system}.default";
              description = "The IncusQt package to install.";
            };
          };
          config = lib.mkIf config.programs.incusqt.enable {
            environment.systemPackages = [ config.programs.incusqt.package ];
            security.polkit.enable = true;
          };
        };

      checks = forAll (
        pkgs:
        let
          pkg = self.packages.${pkgs.stdenv.hostPlatform.system}.default;
        in
        {
          build = pkg;
          # The binary starts, links and reports the version it was built as.
          version = pkgs.runCommand "incusqt-version-check" { } ''
            out_version=$(LC_ALL=C.UTF-8 QT_QPA_PLATFORM=offscreen ${lib.getExe pkg} --version)
            echo "$out_version" | grep -F "${version}"
            touch $out
          '';
        }
      );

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

      formatter = forAll (pkgs: pkgs.nixfmt-rfc-style);
    };
}
