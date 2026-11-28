{
  lib,
  stdenv,
  cmake,
  ninja,
  pkg-config,
  qt6,
  libvterm-neovim,
  yaml-cpp,
  spice-gtk,
  spice-protocol,
  glib,
  inter,
  src,
  version,
}:

stdenv.mkDerivation {
  pname = "incusqt";
  inherit src version;

  nativeBuildInputs = [
    cmake
    ninja
    pkg-config
    qt6.wrapQtAppsHook
  ];

  buildInputs = [
    qt6.qtbase
    qt6.qtsvg
    qt6.qtwayland
    libvterm-neovim
    yaml-cpp
    spice-gtk
    spice-protocol
    glib
  ];

  # Inter is the interface typeface; the app falls back to the system font without it.
  cmakeFlags = [ "-DINCUSQT_FONT_DIR=${inter}/share/fonts/truetype" ];

  meta = {
    description = "Native Qt 6 desktop client for Incus containers and virtual machines";
    homepage = "https://github.com/d-513/incusqt";
    license = lib.licenses.mit;
    mainProgram = "incusqt";
    platforms = lib.platforms.linux;
  };
}
