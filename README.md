# IncusQt

A native desktop app for managing [Incus](https://linuxcontainers.org/incus/) containers and
virtual machines on Linux.

IncusQt talks to the Incus daemon directly over its REST API, the same way the `incus` command
does: there is no web server, no browser and no wrapper around the CLI. It follows your desktop's
colour scheme and, on KDE Plasma, its widget style.

## Features

- **Instances**: create containers and VMs from remote or local images (or an empty VM), then
  start, stop, restart, pause, duplicate, rename, publish as an image and delete them, alone or
  several at once.
- **Instance details**: live CPU, memory and network graphs, snapshots, backups and export, a
  file browser with upload, download and editing, and logs.
- **Terminal and console**: a built-in terminal for shells and text consoles, and a graphical
  SPICE console for virtual machines.
- **Configuration**: every instance and profile option in a sectioned form, generated from the
  server's own documentation. Options you have not set show the value they inherit and where it
  comes from, and stay untouched until you override them. Switch to YAML at any time.
- **Everything else**: profiles, images (browse and download from images.linuxcontainers.org),
  networks with forwards and leases, ACLs, zones, storage pools, volumes, buckets, projects,
  operations, warnings, trusted clients, cluster members and server settings.
- Updates live from the server's event stream; every object can also be edited as YAML.

## Install

You need a running Incus server and permission to use it: your user should be in the
`incus` group (personal project) or the `incus-admin` group (full access).

### NixOS (flake)

Add IncusQt to your flake inputs. The `release` branch always points at the newest release, so
`nix flake update` moves you from release to release and never onto unreleased code:

```nix
{
  inputs.incusqt.url = "github:d-513/incusqt/release";
  # or pin one version: "github:d-513/incusqt/v0.1.0"

  outputs = { nixpkgs, incusqt, ... }: {
    nixosConfigurations.my-machine = nixpkgs.lib.nixosSystem {
      modules = [
        incusqt.nixosModules.default
        { programs.incusqt.enable = true; }
        # ...
      ];
    };
  };
}
```

The module installs the app and its polkit action, so **Unlock admin** shows a proper
"IncusQt administrator access" prompt.

If you would rather add the package yourself, it is `incusqt.packages.${system}.default`, or
apply `incusqt.overlays.default` and use `pkgs.incusqt`.

### Nix on any distribution

```sh
nix profile install github:d-513/incusqt/release   # install
nix profile upgrade incusqt                        # later: update to the newest release
nix run github:d-513/incusqt/release               # or just try it without installing
```

### AppImage

Download `IncusQt-<version>-x86_64.AppImage` from the
[latest release](https://github.com/d-513/incusqt/releases/latest), then:

```sh
chmod +x IncusQt-*-x86_64.AppImage
./IncusQt-*-x86_64.AppImage
```

The AppImage runs on most distributions from 2022 onwards (glibc 2.35 or newer). It contains
update information, so [AppImageUpdate](https://github.com/AppImageCommunity/AppImageUpdate)
and AppImage managers can update it in place. `SHA256SUMS` on the release page lets you check
the download.

### From source

Requirements: CMake 3.21+, a C++20 compiler, Qt 6.5 or newer (Widgets, Network, Svg, and the
Wayland plugin for Wayland sessions), libvterm 0.3+, yaml-cpp and spice-client-glib.

```sh
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
sudo cmake --install build
```

The app uses the [Inter](https://rsms.me/inter/) typeface when it can find it; pass
`-DINCUSQT_FONT_DIR=/path/to/dir/with/Inter.ttc`, otherwise the system font is used.

## Using IncusQt

### Connecting

IncusQt connects to the local Incus socket on start. Servers you have added with
`incus remote add` (listed in `~/.config/incus/config.yml`) appear in the remote menu at the top
left; the project menu next to it switches projects.

### Administrator access

If your user is only in the `incus` group, Incus confines you to a personal project. Click
**Unlock admin** in the toolbar to authenticate as an administrator through polkit and manage
the whole server. Only a tiny helper runs as root: it hands the app connections to the
privileged Incus socket, does nothing else, and exits when you click **Lock** or close the app.

This needs `pkexec` (part of polkit). Installed through the NixOS module or a distribution
package you get a named prompt; otherwise polkit shows its generic "run a program as
administrator" prompt.

### Keyboard shortcuts

| Shortcut | Action |
|---|---|
| `Ctrl+K` | Jump to any section or instance |
| `Ctrl+F` | Filter the current list |
| `F5` | Reload |
| `Alt+Left` | Back from an instance to the list |

### Appearance

IncusQt follows the system light or dark mode. On KDE Plasma it also takes the colour scheme,
accent colour and widget style from your settings, so its toolbar matches your title bar. Set
`INCUSQT_THEME=light` or `INCUSQT_THEME=dark` to override the mode.

## Development

```sh
nix develop                           # shell with every dependency
cmake -G Ninja -B build && cmake --build build && ./build/incusqt
nix flake check                       # what CI runs
```

| Path | What |
|---|---|
| `src/core/Net.*` | HTTP/1.1 and WebSocket client over unix sockets, passed fds and TLS |
| `src/core/IncusClient.*` | REST client, background operations, event stream |
| `src/core/AdminBridge.*`, `src/helper/` | polkit administrator access |
| `src/ui/ResourcePage.*`, `Pages.cpp` | generic list page and all sections |
| `src/ui/InstanceDetail.*` | instance tabs |
| `src/ui/ConfigEditor.*` | sectioned configuration form for instances and profiles |
| `src/ui/TerminalWidget.*`, `SpiceWidget.*` | terminal emulator (libvterm) and SPICE console |
| `src/ui/Theme.*` | colours, desktop integration and the style sheet |
| `nix/`, `flake.nix` | Nix package, NixOS module and checks |
| `packaging/appimage/` | AppImage build script |

### Releasing

1. Bump `VERSION` in the `project()` line of `CMakeLists.txt` and commit.
2. Tag and push: `git tag v0.2.0 && git push origin v0.2.0`.

The release workflow checks that the tag matches the version, runs the Nix checks, builds the
AppImage, publishes the GitHub release and moves the `release` branch to the new tag.

## License

[MIT](LICENSE). The AppImage also bundles Qt (LGPL-3.0), the Inter typeface (SIL Open Font
License) and other libraries under their own licenses.
