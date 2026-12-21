<div align="center">

<img src="assets/gleam-logo.png" alt="GleamOS Logo" width="128" />

# GleamOS 1.1

### *One desktop. Every app.*

A fast, lightweight, liquid-glass Linux desktop built on **Debian 13 (Trixie)** — engineered to run smoothly on everything from 2 GB legacy laptops to modern gaming rigs.

[![Latest Release](https://img.shields.io/github/v/release/Spidermonkey1234/gleam-os?style=for-the-badge&color=2B8ADA)](https://github.com/Spidermonkey1234/gleam-os/releases/latest)
[![Watch Trailer](https://img.shields.io/badge/YouTube-Watch%20Trailer-FF0000?style=for-the-badge&logo=youtube&logoColor=white)](https://youtu.be/p-rgWZuPN74)
[![Base](https://img.shields.io/badge/Base-Debian%2013%20Trixie-A81D33?style=for-the-badge&logo=debian&logoColor=white)](https://www.debian.org/)
[![Display](https://img.shields.io/badge/Display-Native%20Wayland-2B8ADA?style=for-the-badge)](https://wayland.freedesktop.org/)
[![Idle Overhead](https://img.shields.io/badge/Compat%20Idle%20RAM-0%20MB-248F59?style=for-the-badge)](#universal-app-compatibility)

[**Download Latest ISO**](https://github.com/Spidermonkey1234/gleam-os/releases/latest) • [**Watch Launch Trailer**](https://youtu.be/p-rgWZuPN74) • [**Features**](#highlights) • [**Shortcuts**](#keyboard-shortcuts) • [**CLI Reference**](#gleam-cli) • [**Install Guide**](#installation)

</div>

---

## Visuals — 12 Curated 4K Wallpapers & Live Video Studio

GleamOS pairs a frosted liquid-glass desktop with **10 flagship 4K static wallpapers** (including Emerald Aurora Fjord, Dolomite Lake, Mojave Dunes, Twilight Peaks, Mount Fuji Dawn, Sapphire & Arctic Glass, Pacific Coast, and Signature Light/Dark) plus **2 seamless 4K live video wallpapers** and custom `.mp4`/`.webm`/`.mkv` video uploads inside **Gleam Wallpaper Studio**.

| Light Mode (Frosted Pearl) | Dark Mode (Deep Obsidian) |
| :---: | :---: |
| <img src="assets/gleam-light-preview.jpg" alt="GleamOS Light Mode 4K Wallpaper" /> | <img src="assets/gleam-dark-preview.jpg" alt="GleamOS Dark Mode 4K Wallpaper" /> |
| **Emerald Aurora Fjord (4K)** | **Dolomite Alpine Lake (4K)** |
| <img src="assets/gleam-aurora-preview.jpg" alt="GleamOS Aurora Fjord 4K Wallpaper" /> | <img src="assets/gleam-alpine-preview.jpg" alt="GleamOS Dolomite Lake 4K Wallpaper" /> |

---

## Highlights (What's New in GleamOS 1.1)

- **Pure-C Hotkey Daemon (`gleamd`):** Replaces Python background listeners with a 19 KB pure-C `evdev` daemon (~1.5 MB RSS, 0% idle CPU) supporting instant Windows-familiar shortcuts out of the box.
- **Native Clipboard History (`Win+V`):** Searchable Wayland clipboard history powered by `wl-paste --watch` (0% idle CPU) and a crisp native GTK3 picker.
- **Gleam Web Apps Studio:** Turn ChatGPT, YouTube, Spotify, Netflix, Discord, Google Docs, Xbox Cloud, or any custom URL into a standalone Dock & Spotlight app at **0 MB idle RAM** — no Electron bloat.
- **First-Boot Welcome & Starter Packs:** Pick Light/Dark Mode, your 4K wallpaper, and optional 1-click packs (*Everyday Essentials*, *PC Gaming Stack*, *Creator Studio*, or *Developer Pack*) while keeping the base OS 100% bloat-free.
- **Live RAM Flex & Health Card (`Win+B`):** Real-time RAM comparison vs Windows 11, cold boot time, ZRAM `zstd` compression pool, hardware performance tier, privacy verification, and 1-click **Copy Flex Stats** + **Auto-Repair**.
- **1-Click OTA Updates + Automatic Rollback Snapshots:** Open **Gleam Updater** to verify (SHA-256) and install updates directly from GitHub Releases — every update automatically saves a 1-click rollback snapshot first, paired with a quiet daily update notifier.
- **Universal App Compatibility (0 MB Idle RAM):** Double-click `.deb`, `.AppImage`, `.flatpakref`, `.rpm`, `.exe`, `.msi`, `.apk`, `.dmg`, `.jar`, or archives directly in Files. Wine WoW64 auto-enables DXVK on Vulkan GPUs and indexes Windows shortcuts straight into Spotlight.
- **4-Tier Adaptive Hardware Tuner:** Automatically classifies your PC (`ultra`, `balanced`, `legacy-gpu`, or `feather` for ≤1.6 GB RAM), activates `zstd` ZRAM up to 125% RAM, enables socket-activated zero-driver Wi-Fi printing (`cups.socket` + `avahi`), full media/Bluetooth codecs, and frame-1 Lite Mode on pre-2013 GPUs.
- **One-Key Game Boost (`Win+G`) & Smart Screenshots (`Win+Shift+S`):** Pause live wallpapers, freeze background noise, and wrap games with `gamemoderun` in one tap — or snap screenshots straight to `~/Pictures/Screenshots` and your clipboard simultaneously.

---

## Universal App Compatibility

| Ecosystem | Formats Supported | Runtime | Idle RAM |
| :--- | :--- | :--- | :--- |
| **Linux Native** | `.deb`, `.AppImage`, `.flatpak`, `.flatpakref`, `.rpm`, `.jar`, `.sh` | APT, Flatpak/Flathub, FUSE2/3, Distrobox | `0 MB` |
| **Windows & PC Games** | `.exe`, `.msi`, `.bat`, `.cmd`, `.lnk` | Wine 10 WoW64, DXVK, GameMode, Steam/Heroic (optional) | `0 MB` |
| **Android** | `.apk`, `.xapk`, `.apkm` | Waydroid multi-window (on-demand) | `0 MB` |
| **macOS (Preview)** | `.dmg`, `.pkg`, `.app` | Darling Preview (on-demand) | `0 MB` |
| **Web Apps** | Any URL (`ChatGPT`, `Spotify`, `YouTube`, `Netflix`…) | Standalone Chromium `--app` | `0 MB` |
| **Archives** | `.zip`, `.7z`, `.rar`, `.tar.*`, `.iso`, `.cab` | `bsdtar`, `7zip`, `unrar-free`, `zstd` | `0 MB` |

---

## Keyboard Shortcuts

| Shortcut | Action |
| :--- | :--- |
| **Tap `Windows / Super`** *(or `Alt+Space`)* | Open **Gleam Search** (Spotlight) |
| **`Win + V`** | Open **Clipboard History** |
| **`Win + B`** | Open **Gleam Flex & Health Card** |
| **`Win + G`** | Toggle **Game Boost** (Max FPS) |
| **`Win + Shift + S`** | **Smart Screenshot** (Save + Copy to Clipboard) |
| **`Ctrl + Shift + Esc`** | Open **System Monitor** (Task Manager) |
| **`Win + E`** | Open **Files** |
| **`Win + I`** | Open **Settings** |
| **`Win + R`** | Open **Gleam Search** (Run) |
| **`Win + X`** | Open **Terminal** |

---

## `gleam` CLI

```bash
gleam status              # View active compatibility layers & RAM usage
gleam bench [--cli]       # Open Live RAM vs Windows 11 Flex & Health Card (Win+B)
gleam clip                # Open Wayland Clipboard History (Win+V)
gleam webapps             # Turn any website into a standalone Dock app (0 MB idle)
gleam welcome             # Open First-Boot Welcome & Starter App Packs
gleam boost [on|off|run]  # Toggle Game Boost / Max-FPS Mode (Win+G)
gleam shot [--full]       # Smart Screenshot to ~/Pictures/Screenshots + Clipboard
gleam store               # Open native Gleam Store (Flathub + Debian APT)
gleam update [rollback]   # 1-click OTA Updater & Rollback Snapshots
gleam wallpaper           # Open 12-Wallpaper 4K Static & Live Video Studio
gleam lite [on|off]       # Toggle Lite / Max-FPS efficiency mode
gleam spotlight           # Open liquid-glass Gleam Search
gleam enable gaming       # Install Steam, Heroic, DXVK & Proton stack
gleam enable android      # Enable on-demand Waydroid Android layer
gleam doctor --fix        # Self-healing audio, Wi-Fi, GPU, ZRAM & package doctor
gleam boot-win            # One-shot UEFI reboot into Windows
```

---

## Installation

1. Download **`gleam-os-1.1.0-amd64.iso`** from the [**Latest Release**](https://github.com/Spidermonkey1234/gleam-os/releases/latest).
2. Copy the ISO onto a [**Ventoy**](https://www.ventoy.net/) USB drive (recommended) or flash it with Rufus / BalenaEtcher.
3. Boot your PC from USB to try the live desktop or launch **Install GleamOS**.
4. After installing, open **Gleam Updater** anytime to receive future updates in one click — with automatic pre-update rollback snapshots.
