<p align="center"><img src="data/icons/hicolor/256x256/apps/io.github.simplemonitor.SimpleMonitor.png" width="128" alt=""></p>
<h1 align="center">Simple Monitor</h1>
<p align="center">A task manager for Linux, written in C.</p>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/dark.png">
  <img src="docs/light.png" alt="Simple Monitor showing running apps with their CPU, memory and disk use">
</picture>

Simple Monitor groups processes under the app they belong to and keeps CPU, memory, disk, network and
temperature in view. It has its own design and looks the same on every desktop.

## Status

Early development. Working today:

- Live list of apps, background processes and kernel threads, with search and sorting
- Live CPU, memory, disk and network readings, CPU temperature, and GPU load on AMD cards
- Light and dark themes, text size, font weight, update interval and temperature unit
- Keyboard shortcuts, listed in Settings

Planned: ending tasks, process details, efficiency mode, graphs, energy, app history, startup apps, users
and services. Their pages are in the sidebar and say that they are not built yet.

## Install

There are no ready-made packages yet, so it is built from source. This works on x86-64 and ARM (aarch64),
and needs GTK 4.14 or newer.

Fedora:

    sudo dnf install gcc meson ninja-build gtk4-devel fontconfig-devel glib2-devel

Debian 13, Ubuntu 24.04 or newer:

    sudo apt install gcc meson ninja-build libgtk-4-dev libfontconfig-dev libglib2.0-dev-bin

Arch:

    sudo pacman -S --needed base-devel meson gtk4 fontconfig

Then, in this folder:

    meson setup build
    ninja -C build
    sudo meson install -C build

Simple Monitor is now in your app menu. To remove it: `sudo ninja -C build uninstall`.

To try it without installing: `meson devenv -C build ./simple-monitor`.

## Source

GTK 4 is used for windows, text and input. All of its styling is replaced by `data/style.css`.

| File | Job |
|---|---|
| `src/sampler.c` | Reads processes, CPU, memory, disk, network and sensors |
| `src/apps.c` | Works out which app a process belongs to |
| `src/rows.c` | Groups, filters and sorts the list |
| `src/window.c` | The window |
| `src/settings.c` | The settings card |
| `src/config.c` | Loads and saves the settings |
| `src/theme.c` | Font, light and dark |

Run the tests with `meson test -C build`.

## Credits

- [Inter](https://rsms.me/inter/) by Rasmus Andersson, SIL Open Font License 1.1
- [Fluent System Icons](https://github.com/microsoft/fluentui-system-icons) by Microsoft, MIT License
