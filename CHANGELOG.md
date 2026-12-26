# Changelog

All notable releases of **GleamOS** are documented here. Every release ships both a full Live USB ISO (`gleam-os-<version>-amd64.iso`) and a 1-click over-the-air update (`manifest.json` + `gleam-update-latest.tar.gz`).

## [1.2.3] — Rock-Solid Edition
### Fixed
- **Boot, BIOS 4.6.5 Panic & UEFI Secure Boot (GitHub `#24`):** Added `zz-gleam-slim-initrd` hook shrinking `initrd.img` from 133 MB to **60 MB** (while keeping `zram`, `nvme`, `vmd`, `squashfs`, and Plymouth `frame-buffer.so`), unhid the 4-second BIOS ISOLINUX menu, rebuilt 8 MB `boot/grub/efi.img` from signed `shimx64`/`grubx64`/`mmx64`, and added signed Secure Boot packages to the offline ISO `/pool/`.
- **Prevented Cutefish 1.0 Revert on APT Upgrade (GitHub `#14`):** Pinned `cutefish-*` from `download.cutefish.org` / `trixie-nightly` to `-1`, defaulted system upgrades OFF in Gleam Updater, and added mandatory **SHA-256 + Ed25519 signature verification** + true semver checking + full rollback snapshots.
- **Gleam Store Search Crash, Uninstall & Swapped WebApp Args (GitHub `#17.1`, `#17.6`, Discord):** Rewrote `gleam-store-ui` to be 100% async (`GSubprocess` + `GCancellable` + UTF-8 validation), fixed `--user`/`--system` Flatpak uninstalls, and auto-healed inverted WebApp `.desktop` arguments.
- **Chromium White Sign-In Screen & Legacy NVIDIA Tesla 8600M GT Freeze (`#29`–`#31`, Discord):** Removed broken `--enable-zero-copy`/`VaapiIgnoreDriverChecks` flags and added `/run/gleam-legacy-gpu` + `/run/gleam-tesla-gpu` software WebKit/GL fallback while preserving Optimus iGPUs.
- **Sleep Lid-Wake Black Screen & 90-Second Shutdown Hang (Discord):** Removed forced global `mem_sleep_default=deep` and USB/Wi-Fi PCI autosuspend; rewrote `gleam-wallpaper-daemon` with `eglSwapInterval(0)`, `POLLHUP` handling, multi-monitor `wl_output` v4 + HiDPI, battery/occlusion pause, and 3-second `gleam-wallpaper.service` stop timeout.
- **Android (Waydroid) Internet, Multi-Window & Idle RAM (`#13`, YouTube, Discord):** Preinstalled `iptables` for Android NAT internet, persisted `persist.waydroid.multi_windows=false`, added atomic `.xapk`/`.apkm` split-APK + OBB install and `gleam enable android-arm` (`libndk`), and fixed `reaper.sh` so idle Wine and Waydroid sessions/containers actually stop to reclaim RAM.
- **Desktop Polish, Hardware & Security Audit:** Fixed mouse scroll (`naturalScroll=false`), GTK3/GIMP minimize/maximize buttons + Flatpak override, ASUS X515MA built-in mic quirk (`0x10431f8e`), `"Reboot into Windows Once"`, custom wallpaper persistence across reboots, removed stray `(live)` prompt and dead installer icons on disk installs, routed `Win+V` to native Cutefish Clipboard History + added `Win+L` lock, tightened input udev permissions to `0660`, hardened `gleam-boot-apply.sh` / `common.sh` / `gleam-webapps-ui.c`, and added automated pre/post-build release gate (`scripts/verify-release.sh`).

## [1.1.1] — Wallpapers, Icons & Shortcuts Polish
### Fixed
- **Windows Key & Global Shortcuts (`gleamd`):** Moved udev input rule from priority `90` to `65` (`65-cutefish-spotlight-input.rules`, ahead of `70-uaccess.rules`) and added dynamic Wayland/DBus environment detection + singleton locking + XDG autostart fallback so tapping **`Win`** reliably opens **Gleam Spotlight** alongside `Win+V`, `Win+B`, `Win+G`, `Win+Shift+S`, `Win+E`, `Win+I`, `Win+X`, `Win+R`, and `Ctrl+Shift+Esc`.
- **Missing App Icons:** Created 8 custom Cutefish-matched rounded-squircle SVG icons (`gleam-store`, `gleam-update`, `gleam-wallpaper`, `gleam-lite`, `gleam-webapps`, `gleam-welcome`, `gleam-bench`, `gleam-clip`), bundled `papirus-icon-theme`, and updated `Cutefish/index.theme` inheritance to `hicolor,Papirus,Adwaita` (zero missing icons OS-wide).
### Added
- **31 Curated 4K Wallpapers:** Expanded from 12 to 31 built-in 4K wallpapers (29 static + 2 live video loops), adding *Patagonia Mirror*, *Aurora Lofoten Village*, *Alpine Valley*, *Autumn Dolomites*, *Misty Coastal Cove*, *Sunlit Pine Forest*, *Peach Copper Silk*, *Yosemite Valley*, *Matterhorn Reflection*, *Lake Louise*, *Mount Shasta*, *Deep Nebula*, *Kyoto Bamboo*, *Golden Mist*, *Sunset Clouds*, *Canyon Sunrise*, *Obsidian Waves*, *Pearl Pastel Silk*, and *Aurora Glass Mesh*.
- **Dynamic Wallpaper Studio:** `gleam-wallpaper-ui` now auto-discovers every 4K wallpaper in `/usr/share/backgrounds/cutefishos/` with instant HiDPI thumbnails.

## [1.1.0] — Ultimate Edition
### Added
- Replaced Python hotkey daemon (~28 MB) with pure-C `gleamd` (~1.5 MB RSS, 19 KB binary).
- Native GTK3 C apps: **Clipboard History (`Win+V`)**, **Gleam Web Apps**, **First-Boot Welcome & Starter Packs**, **Live RAM Flex & Health Card (`Win+B`)**, and **1-Click OTA Rollback Snapshots** + quiet daily update notifier.
- 4-tier adaptive hardware tuner (`ultra`, `balanced`, `legacy-gpu`, `feather`) + `zstd` ZRAM up to 125% RAM.
- **Game Boost (`Win+G`)**, **Smart Screenshots (`Win+Shift+S`)**, auto-DXVK for Wine WoW64, socket-activated zero-driver Wi-Fi printing (`cups.socket` + `avahi` + `ipp-usb`), full GStreamer/FFmpeg/Bluetooth codecs, and Windows-metric fonts.
- 12 curated 4K wallpapers including *Emerald Aurora Fjord* and *Dolomite Lake*.

## [1.0.3] — Legacy GPU & Standalone Store
### Fixed
- Removed `nouveau.atomic=1` kernel parameter that prevented 2010–2012 NVIDIA laptops (e.g. Dell Latitude E6510) from booting cleanly.
- Added automatic frame-1 rounded Lite Mode on legacy pre-2013 GPUs.
- Replaced GNOME Software with a lightweight standalone **Gleam Store** synced to Light/Dark Mode at 0 MB idle RAM.

## [1.0.1] — Serverless OTA & Efficiency
### Added
- 1-click serverless **Gleam Updater** pulling directly from GitHub Releases with SHA-256 verification.
- Pre-loaded Intel, Realtek, Atheros, and AMD firmware + CPU microcode + MGLRU + LZ4 fast boot + **Gleam Lite Mode**.

## [1.0.0] — Initial Release
- Initial GleamOS branding on Debian 13 Trixie + Cutefish Wayland, 4K Light & Dark static + live video wallpapers, native Wayland Spotlight Search, and Universal App Compatibility (`cf-compat`).
