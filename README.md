<div align="center">

<img src="assets/gleam-logo.png" alt="GleamOS Logo" width="128" />

# GleamOS

### *One desktop. Every app.*

A fast, lightweight, liquid-glass Linux desktop built on **Debian 13 (Trixie)** — engineered to run smoothly on everything from 2 GB legacy laptops to modern gaming rigs.

[![Latest Release](https://img.shields.io/github/v/release/Spidermonkey1234/gleam-os?style=for-the-badge&color=2B8ADA)](https://github.com/Spidermonkey1234/gleam-os/releases/latest)
[![Base](https://img.shields.io/badge/Base-Debian%2013%20Trixie-A81D33?style=for-the-badge&logo=debian&logoColor=white)](https://www.debian.org/)
[![Display](https://img.shields.io/badge/Display-Native%20Wayland-2B8ADA?style=for-the-badge)](https://wayland.freedesktop.org/)
[![Idle Overhead](https://img.shields.io/badge/Compat%20Idle%20RAM-0%20MB-248F59?style=for-the-badge)](#universal-app-compatibility)

[**Download Latest ISO**](https://github.com/Spidermonkey1234/gleam-os/releases/latest) • [**Features**](#highlights) • [**Shortcuts**](#keyboard-shortcuts) • [**CLI Reference**](#gleam-cli) • [**Install Guide**](#installation)

</div>

---

## Visuals — Light & Dark Mode (4K Static & Live Video)

GleamOS pairs a frosted liquid-glass desktop with matched 4K Light and Dark molten crystal-glass wallpapers — including hardware-accelerated 4K seamless looping video wallpapers and custom `.mp4`/`.webm`/`.mkv` uploads inside **Gleam Wallpaper**.

| Light Mode (Frosted Pearl) | Dark Mode (Deep Obsidian) |
| :---: | :---: |
| <img src="assets/gleam-light-preview.jpg" alt="GleamOS Light Mode 4K Wallpaper" /> | <img src="assets/gleam-dark-preview.jpg" alt="GleamOS Dark Mode 4K Wallpaper" /> |

---

## Highlights

- **Universal App Compatibility (0 MB Idle RAM):** Double-click `.deb`, `.AppImage`, `.flatpakref`, `.rpm`, `.exe`, `.msi`, `.apk`, `.dmg`, `.jar`, or archives (`.zip`, `.7z`, `.rar`, `.tar.*`, `.iso`) directly in Files. Runtimes start on demand and shut down automatically after 5 minutes of inactivity.
- **Gleam Store:** Powered by GNOME Software 48 + Flathub + Debian APT/DEB plugins, custom-styled to match GleamOS Light and Dark Mode with 0 MB background overhead.
- **1-Click Over-The-Air Updates:** Open **Gleam Updater** to check for, verify (SHA-256), and install GleamOS updates directly from GitHub Releases — no reinstalling required.
- **Native Wayland Spotlight Search:** Tap the **Windows / Super** key or press **`Alt+Space`** for instant liquid-glass app search, recent & recommended apps, and an inline calculator.
- **Built for Any PC (Old or New):** Pre-loaded with broad Intel, Realtek, Qualcomm/Atheros, and AMD Wi-Fi/GPU firmware, CPU microcode, Linux 6.12 MGLRU memory management, LZ4 fast boot, adaptive storage schedulers (`none` for NVMe/eMMC, `mq-deadline` for SSD, `bfq` for HDD), ZRAM compression, `thermald`, and a 1-click **Gleam Lite Mode**.
- **PC Gaming Ready:** Includes `gamemode`, `vm.max_map_count` tuning, BBR networking, `mesa-vulkan-drivers`, and `gleam focus` to pause background apps while gaming.

---

## Universal App Compatibility

| Ecosystem | Formats Supported | Runtime | Idle RAM |
| :--- | :--- | :--- | :--- |
| **Linux Native** | `.deb`, `.AppImage`, `.flatpak`, `.flatpakref`, `.rpm`, `.jar`, `.sh` | APT, Flatpak/Flathub, FUSE2/3, Distrobox | `0 MB` |
| **Windows & PC Games** | `.exe`, `.msi`, `.bat`, `.cmd`, `.lnk` | Wine 10 WoW64, GameMode, Steam/Heroic (optional) | `0 MB` |
| **Android** | `.apk`, `.xapk`, `.apkm` | Waydroid multi-window (on-demand) | `0 MB` |
| **macOS (Preview)** | `.dmg`, `.pkg`, `.app` | Darling Preview (on-demand) | `0 MB` |
| **Archives** | `.zip`, `.7z`, `.rar`, `.tar.*`, `.iso`, `.cab` | `bsdtar`, `7zip`, `unrar-free`, `zstd` | `0 MB` |

---

## Keyboard Shortcuts

| Shortcut | Action |
| :--- | :--- |
| **Tap `Windows / Super`** *(or `Alt+Space`)* | Open **Gleam Search** (Spotlight) |
| **`Ctrl + Shift + Esc`** | Open **System Monitor** (Task Manager) |
| **`Win + E`** | Open **Files** |
| **`Win + I`** | Open **Settings** |
| **`Win + Shift + S`** | Take a **Screenshot** |
| **`Win + R`** | Open **Gleam Search** (Run) |
| **`Win + X`** | Open **Terminal** |

---

## `gleam` CLI

```bash
gleam status              # View active compatibility layers & RAM usage
gleam store               # Open Gleam Store (Flathub + Debian APT)
gleam update              # Open 1-click GleamOS OTA Updater
gleam wallpaper           # Open 4K Static & Live Video Wallpaper Studio
gleam lite [on|off]       # Toggle Lite / Max-FPS efficiency mode
gleam spotlight           # Open liquid-glass Gleam Search
gleam key set Alt+Space   # Customize global Spotlight hotkey
gleam enable gaming       # Install Steam, Heroic, DXVK & Proton stack
gleam enable android      # Enable on-demand Waydroid Android layer
gleam focus run <game>    # Freeze background apps for maximum FPS
gleam doctor --fix        # Hardware, ZRAM & GPU health check
gleam boot-win            # One-shot UEFI reboot into Windows
```

---

## Installation

1. Download **`gleam-os-1.0-amd64.iso`** from the [**Latest Release**](https://github.com/Spidermonkey1234/gleam-os/releases/latest).
2. Copy the ISO onto a [**Ventoy**](https://www.ventoy.net/) USB drive (recommended) or flash it with Rufus / BalenaEtcher.
3. Boot your PC from USB to try the live desktop or launch **Install GleamOS**.
4. After installing, open **Gleam Updater** anytime to receive future updates in one click.
