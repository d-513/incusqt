# IncusQt

A native Qt 6 desktop client for [Incus](https://linuxcontainers.org/incus/). It talks to the
daemon directly over its REST API, the same way the `incus` command does: no web server, no
wrapper around the CLI.

## Features

- **Instances**: live list, create from remote or local images (or an empty VM), start / stop /
  restart / pause, bulk actions, duplicate, rename, publish as image, delete.
- **Instance detail**: live CPU / memory / network graphs, snapshots, backups and export, file
  browser with upload / download / edit, logs.
- **Configuration**: a sectioned form (devices, resource limits, security, snapshots, migration,
  boot, cloud-init, ...) generated from the server's own option documentation, so every option
  is listed and described. Options you have not set show the value they inherit and where it
  comes from (a profile or the Incus default) and stay untouched until you explicitly override
  them. The same editor is used for profiles. A switch flips the whole form to YAML.
- **Terminal and consoles**: built-in terminal for shells and text consoles, and an embedded
  SPICE graphical console for virtual machines.
- **Everything else**: profiles, images (browse and download from images.linuxcontainers.org),
  networks with forwards and leases, ACLs, zones and records, storage pools, volumes with
  snapshots and ISO upload, buckets and keys, projects, operations, warnings, trusted clients,
  cluster members, server configuration and hardware.
- Every object can also be edited as YAML, like `incus ... edit`.
- Updates live from the daemon's event stream. Light and dark theme follow the system.
- `Ctrl+K` jumps to any section or instance; `F5` reloads; `Ctrl+F` filters.

## Build and run

```sh
nix run            # build and start
nix develop        # shell with all dependencies
cmake -G Ninja -B build && cmake --build build && ./build/incusqt
```

Dependencies without Nix: Qt 6 (Widgets, Network, Svg), libvterm, yaml-cpp, spice-client-glib.
The Nix build bundles the Inter typeface; elsewhere point `INCUSQT_FONT_DIR` at a directory
containing `Inter.ttc`, or the system UI font is used.

## Connecting

IncusQt connects to the local daemon socket and lists the remotes from `~/.config/incus/config.yml`
(add servers with `incus remote add`).

If your user is only in the `incus` group you are confined to a personal project. **Unlock admin
access** in the sidebar asks polkit for administrator authentication and then gives the app the
full socket. Only a tiny helper (`incusqt-admin-helper`) runs as root: it hands the app
connections to the privileged socket and exits when the app closes or you click *Lock*.

For a named polkit prompt instead of the generic one, install the package system-wide so its
polkit action is picked up, e.g. on NixOS:

```nix
environment.systemPackages = [ inputs.incusqt.packages.${pkgs.system}.default ];
```

## Layout

| Path | What |
|---|---|
| `src/core/Net.*` | HTTP/1.1 and WebSocket client over unix sockets, passed fds and TLS |
| `src/core/IncusClient.*` | REST client, background operations, event stream |
| `src/core/AdminBridge.*`, `src/helper/` | polkit administrator access |
| `src/ui/ResourcePage.*`, `Pages.cpp` | generic list page and all sections |
| `src/ui/InstanceDetail.*` | instance tabs |
| `src/ui/ConfigEditor.*` | sectioned configuration form for instances and profiles |
| `src/ui/TerminalWidget.*`, `SpiceWidget.*` | terminal emulator (libvterm) and SPICE console |
