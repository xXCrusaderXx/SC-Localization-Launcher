# SC Localization Launcher

[![CI](https://github.com/xXCrusaderXx/SC-Localization-Launcher/actions/workflows/ci.yml/badge.svg)](https://github.com/xXCrusaderXx/SC-Localization-Launcher/actions/workflows/ci.yml)
[![License: GPL-3.0-or-later](https://img.shields.io/badge/license-GPL--3.0--or--later-blue.svg)](LICENSE)
[![Release](https://img.shields.io/github/v/release/xXCrusaderXx/SC-Localization-Launcher)](https://github.com/xXCrusaderXx/SC-Localization-Launcher/releases)

A launcher for Linux and Windows that installs and updates **community translations for Star Citizen**, separately for each game channel (LIVE, PTU, EPTU, HOTFIX, TECH-PREVIEW). On Linux it works with installations made by the [LUG Helper](https://github.com/starcitizen-lug/lug-helper), Lutris or any other Wine prefix; on Windows with the game as the RSI Launcher installs it.

Available today: German (standard, complete and Swiss German), French, Italian and Portuguese (Brazil). More languages are being added. Each language is listed in [`languages.json`](languages.json); adding one needs no programming, see [Adding a game language](CONTRIBUTING.md#adding-a-game-language).

What comes next — blueprints and more — is in the [roadmap](ROADMAP.md). It is open for proposals.

New here? The [user guide](docs/user-guide.md) ([Deutsch](docs/user-guide.de.md)) explains installation, the first start and common problems.

> This is an unofficial fan project. It is not affiliated with Cloud Imperium Games or Roberts Space Industries. See [LEGAL.md](LEGAL.md).

## Features

- A setup assistant on the first start finds the game and sets the translation in four steps.
- Choose the translation for each channel, or switch a channel back to English.
- Optionally adds size, class and grade to item names (the weight class to armour, the size to mining lasers) and a line of values to item descriptions, from the [Star Citizen Wiki](https://star-citizen.wiki).
- Your own texts for single entries of a channel's translation, e.g. a shorter name or a personal fix (Settings → Translations → "Own texts …"). They are written into the installed `global.ini` after the item values and again after every translation update, and they stay on your computer.
- Shows the credit and license of every translation in the settings, and the contributors a translation names in its file.
- Finds Star Citizen installations automatically, or lets you pick the folder.
- Downloads the translation safely: a failed download never replaces a working one, and only the language lines in your `user.cfg` are changed.
- Optionally starts Star Citizen after the update: on Linux through the LUG Helper's `sc-launch.sh` or Lutris, on Windows through the RSI Launcher.
- Warns when a game patch is newer than the game version the installed translation was made for, so you know why new texts are in English. This works for translations that name their game version in the file; the German, French, Italian and Portuguese ones do.
- Shows what changed in a translation (☰ in the channel row): the release notes the translation project publishes on GitHub, or the changes to the channel's file if it has no releases, with what the next update brings marked. GitHub is only asked when you open the list, without an account; projects that don't publish on GitHub show nothing.
- Keeps working offline with the last known channel list.
- Checks and updates from the command line, e.g. from a `systemd --user` timer, without opening a window.
- Checks for new translation versions every hour while it is open. With "Update translations automatically" it installs them, and waits until Star Citizen has been closed if the game runs.
- Tells you with a desktop notification when the hourly check finds a new translation version or the automatic update installs it, once per version. Switched on per channel under Settings → Notifications (off by default). It uses the desktop's notification service; without one, e.g. on Windows, the tray icon shows it.
- Shows the overall status as a coloured light in the system tray, with "Update translations" and "Open" in its menu. With "Keep running in the system tray", closing the window leaves the launcher running there. Desktops without a tray (GNOME without the AppIndicator extension) simply don't show it.
- Starts with the system if you want: with *Start with the system* it opens at login, straight into the tray when *Keep running in the system tray* is on. This works for the packages, the AppImage, the Flatpak and on Windows.
- Shows the disk space of each channel, the Wine prefix and the shader caches, and the free space of each drive (Settings → Tools → "Disk space and caches …").
- Creates a PTU, EPTU or Tech-Preview channel as a copy of LIVE, so the RSI Launcher only downloads what differs, and removes a channel you no longer play after showing its size (Settings → Tools → "Channels …"). On Btrfs, XFS and bcachefs the copy shares LIVE's data (a reflink) and takes almost no extra space at first; elsewhere it is a normal copy, checked against the free space first. Nothing is copied or deleted while Star Citizen or the RSI Launcher runs.
- Clears shader caches (Settings → Tools): the game's own cache (in the Wine prefix, on Windows in `%LOCALAPPDATA%\Star Citizen`), and on Linux DXVK/VKD3D and the Mesa and NVIDIA caches, with the size and the result per entry. Graphics settings are kept, and nothing is deleted while Star Citizen runs.
- Checks the installation without changing anything (Settings → Help → "Check installation …"): Wine prefix, folders, write permissions, `global.ini` and `user.cfg` per channel, free disk space, and on Linux the system limits Star Citizen needs (`vm.max_map_count`, the open-file limit) with the command to raise them, GameMode and the CPU governor. It also asks the translation sources, the Star Citizen Wiki API and GitHub whether they answer over HTTPS (with the time it took; a HEAD request, nothing is downloaded), and lists game folders that look like a second or unused installation of a channel, such as a `LIVE_old` next to `LIVE` or a `LIVE` in an old Wine prefix. "Save report (ZIP)" puts the results, the settings and the launcher's logs into your Downloads folder for a bug report, with your home folder and user name replaced; `Game.log` is not included.
- Backs up keybindings, profile settings, saved characters and `user.cfg` per channel together with the launcher's own settings (Settings → Tools → "Backups …"). Before a restore it lists which files differ from the current ones, and the launcher's settings are only restored when you switch that on; a restore first backs up what it replaces, and nothing is restored while Star Citizen runs. The newest 10 backups per channel are kept in `~/.local/share/sc-localization-launcher/backups` (Windows: `%LOCALAPPDATA%\sc-localization-launcher\data\backups`).
- When a new PTU, EPTU or Tech-Preview folder appears, offers once to take over what you set up on LIVE: the language (installed right away), the launcher's own `user.cfg` lines and the keybindings, profile settings and characters. The channel's own files are backed up first, its language lines in `user.cfg` stay its own, and nothing is copied while Star Citizen runs. The ⇆ button on a channel's row does the same at any time.
- Sets the frame limit (in game and in menus), your own `key = value` lines and the graphics API (Vulkan or DirectX 11) per channel (Settings → Tools → "Game settings …"). Every other line of `user.cfg` stays byte for byte, the language lines included. After the next game start the launcher reads `Game.log` and shows which of these settings Star Citizen ignored because they are not whitelisted.
- Starts your own programs or scripts together with the game or already with the RSI Launcher, and ends them with the game if you like (Settings → Tools → "Programs …").
- Statistics from the game's `Game.log` (Settings → Tools → "Statistics …"): play time, game starts, crashes, ships flown, quantum jumps, missions and more, and a dashboard with chosen tiles on the main window.
- System information as the game saw it (Settings → Help → "System information …"), with the game's CPU and GPU performance index per start.
- Streamer mode hides your user name and home folder in the paths the launcher shows.
- Works with the keyboard alone (Tab, Space or Enter, Esc) with a visible focus, and every button has a name for screen readers such as Orca.
- The interface is available in English, German, French, Spanish, Italian, Polish, Dutch and Portuguese, following the system language or the choice in the settings, with a light or dark theme.

More is planned; see the [roadmap](ROADMAP.md).

The translation texts are maintained by community projects such as [StarCitizen-Deutsch-INI](https://github.com/rjcncpt/StarCitizen-Deutsch-INI). Report wrong or missing texts there, not here.

## Installation

Download the file for your system from the [releases page](https://github.com/xXCrusaderXx/SC-Localization-Launcher/releases). Every package is installed and started on a fresh system before a release is published.

| System | File | Install |
| ------ | ---- | ------- |
| Any distribution | `SC-Localization-Launcher-*-x86_64.AppImage` | `chmod +x SC-Localization-Launcher-*.AppImage && ./SC-Localization-Launcher-*.AppImage` |
| Any distribution, Steam Deck | Flatpak repository (updates through `flatpak update`) | `flatpak install --user https://xxcrusaderxx.github.io/SC-Localization-Launcher/io.github.xXCrusaderXx.SCLocalizationLauncher.flatpakref` |
| Ubuntu 24.04 or newer | `sc-localization-launcher-*-ubuntu24.04-x86_64.deb` | `sudo apt install ./sc-localization-launcher-*-ubuntu24.04-x86_64.deb` |
| Debian 12 or newer | `sc-localization-launcher-*-debian12-x86_64.deb` | `sudo apt install ./sc-localization-launcher-*-debian12-x86_64.deb` |
| Fedora | `sc-localization-launcher-*-fedora-x86_64.rpm` | `sudo dnf install ./sc-localization-launcher-*-fedora-x86_64.rpm` |
| Arch Linux, Manjaro, CachyOS | `sc-localization-launcher-*-arch-x86_64.pkg.tar.zst` | `sudo pacman -U ./sc-localization-launcher-*-arch-x86_64.pkg.tar.zst` |
| Windows 10 and 11 | `SC-Localization-Launcher-*-windows-x86_64.zip` | Unpack the ZIP and start `sc-localization-launcher.exe` |

For openSUSE, Ubuntu 22.04 and other distributions, use the AppImage or the Flatpak. The AppImage brings its own Qt and runs on every distribution with glibc 2.35 or newer.

The Flatpak repository is signed with [`packaging/flatpak-signing-key.asc`](packaging/flatpak-signing-key.asc); the `.flatpakref` carries that key and pulls the KDE runtime from Flathub. Every release also has a single-file bundle (`SC-Localization-Launcher-*-x86_64.flatpak`) for offline installs, which does not update by itself.

The Flatpak can read game folders anywhere (`--filesystem=host`) starts the game outside the sandbox through `flatpak-spawn --host` (`--talk-name=org.freedesktop.Flatpak`) and shows desktop notifications (`--talk-name=org.freedesktop.Notifications`).

The Windows version is new; please report what does not work. The program is not signed with a code signing certificate, so Windows SmartScreen may warn on the first start (*More info* → *Run anyway*); `SHA256SUMS` below proves the file is the one from the release. It does not update itself yet: the launcher shows when a new version is out, and you unpack the new ZIP over the old folder.

### Verifying a download

Every release has a `SHA256SUMS` file signed with [minisign](https://jedisct1.github.io/minisign/). The public key is [`packaging/minisign.pub`](packaging/minisign.pub):

```sh
minisign -Vm SHA256SUMS -p minisign.pub
sha256sum --check --ignore-missing SHA256SUMS
```

The launcher updates its AppImage itself and downloads only the blocks that changed (usually about 1 % of the file), using the release's `.zsync` file. The same update information also works with [AppImageUpdate](https://github.com/AppImageCommunity/AppImageUpdate).

### Where your data is stored

| What | Path |
| ---- | ---- |
| Settings | `~/.config/sc-localization-launcher/settings.json` |
| Cache (language and channel lists) | `~/.cache/sc-localization-launcher/` |
| Logs | `~/.local/state/sc-localization-launcher/logs/` |

On Windows the settings are in `%APPDATA%\sc-localization-launcher\`, the cache, data and logs in `%LOCALAPPDATA%\sc-localization-launcher\`.

The `XDG_*_HOME` variables are respected. The Flatpak keeps its data under `~/.var/app/io.github.xXCrusaderXx.SCLocalizationLauncher/`. Settings from the old `~/SC-Deutsch-Launcher` folder are taken over on the first start.

## Command line

Without options the launcher opens its window. With one of these options it works without a window and needs no display:

```sh
sc-localization-launcher --check               # which channels need an update; changes nothing
sc-localization-launcher --update              # update every channel that has a game folder
sc-localization-launcher --update --channel LIVE --channel PTU
sc-localization-launcher --version
```

It uses the channels, languages and game folders set in the window. It never starts the game, even with "Start Star Citizen afterwards" switched on.

| Exit code | Meaning |
| --------- | ------- |
| 0 | Every channel is up to date, or the update succeeded |
| 1 | `--check` only: at least one channel needs an update |
| 2 | Error: no game folder set, unknown channel, update failed, the launcher window is open, or Star Citizen is running |

While the window is open or Star Citizen runs, the command line changes nothing and exits with 2.

In the Flatpak, call it as `flatpak run io.github.xXCrusaderXx.SCLocalizationLauncher --update`, for the AppImage as `./SC-Localization-Launcher-*.AppImage --update`, and on Windows as `sc-localization-launcher.exe --update`.

### Updating daily with a systemd timer

A user service and timer run `--update` once a day and catch up after the computer was off. The `.deb`, `.rpm` and Arch packages install them, switched off; enable the timer for your user:

```sh
systemctl --user enable --now sc-localization-launcher-update.timer
```

For other installations, copy them from [`packaging/systemd`](packaging/systemd) to `~/.config/systemd/user/` first:

```sh
cp packaging/systemd/sc-localization-launcher-update.* ~/.config/systemd/user/
systemctl --user daemon-reload
systemctl --user enable --now sc-localization-launcher-update.timer
```

The service runs `/usr/bin/sc-localization-launcher`, as installed by the `.deb`, `.rpm` and Arch packages. For the Flatpak or the AppImage, replace the command with `systemctl --user edit sc-localization-launcher-update.service`:

```ini
[Service]
ExecStart=
ExecStart=/usr/bin/flatpak run io.github.xXCrusaderXx.SCLocalizationLauncher --update
```

`systemctl --user status sc-localization-launcher-update.service` shows the last result; the log is in the folder named under [Where your data is stored](#where-your-data-is-stored).

## Building from source

Requirements: CMake 3.16 or newer, a C++20 compiler, Qt 6.4 or newer (Quick/QML), libcurl, libsodium 1.0.18 or newer and nlohmann_json 3.11 or newer and spdlog 1.12 or newer (both downloaded automatically if missing). The Qt Linguist tools are optional; without them the interface is English only.

```sh
# Arch Linux
sudo pacman -S --needed base-devel cmake ninja qt6-declarative qt6-tools curl libsodium nlohmann-json spdlog
# Debian / Ubuntu
sudo apt install build-essential cmake ninja-build pkg-config libgl-dev libcurl4-openssl-dev libsodium-dev nlohmann-json3-dev libspdlog-dev \
    qt6-base-dev qt6-declarative-dev qt6-declarative-dev-tools qt6-tools-dev qt6-l10n-tools \
    qml6-module-qtquick-controls qml6-module-qtquick-dialogs qml6-module-qtquick-layouts
# Fedora
sudo dnf install gcc-c++ cmake ninja-build libcurl-devel libsodium-devel json-devel spdlog-devel \
    qt6-qtbase-devel qt6-qtdeclarative-devel qt6-qttools-devel qt6-linguist

cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/sc-localization-launcher
```

### Tests

```sh
cmake -B build -G Ninja -DSC_BUILD_TESTS=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

The tests need no internet connection and run without a display.

### Packages

The release pipeline builds every package with the scripts in [`packaging/`](packaging). You can run them locally with Docker:

```sh
packaging/appimage/build-in-docker.sh     # AppImage, built on Ubuntu 22.04
packaging/native/build-in-docker.sh       # .deb (Ubuntu 24.04, Debian 12) and .rpm (Fedora)
flatpak-builder --user --install build-flatpak flatpak/io.github.xXCrusaderXx.SCLocalizationLauncher.json
packaging/flatpak/build-repo.sh . 0.0.0-dev flatpak-out  # repository + bundle as in a release (unsigned without the key)
```

The Windows ZIP is built on Windows in an [MSYS2](https://www.msys2.org) UCRT64 shell with the packages listed in `.github/workflows/release.yml`: `packaging/windows/build.sh . 0.0.0-dev`. `packaging/windows/smoke-test.sh` starts it with a PATH that has only Windows itself.

Every release also updates the AUR package `sc-localization-launcher` through [`packaging/aur/publish.sh`](packaging/aur/publish.sh). It needs the secret `AUR_SSH_PRIVATE_KEY` (the SSH key of the AUR account); without it the step is skipped with a warning.

For your own distribution package, use the FHS layout:

```sh
cmake -B build -DSC_SYSTEM_INSTALL=ON -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build
cd build && cpack -G DEB       # or -G RPM
```

## Contributing

Contributions are welcome. Read [CONTRIBUTING.md](CONTRIBUTING.md) first. Every commit needs a DCO sign-off (`git commit -s`). Pull requests are checked by CI; a maintainer reviews and merges them.

- Security problems: [SECURITY.md](SECURITY.md)
- Code of conduct: [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md)
- Legal and trademark notes: [LEGAL.md](LEGAL.md)

## License

The launcher is licensed under the [GNU General Public License v3.0 or later](LICENSE). The translation texts it downloads have their own licenses (see [LEGAL.md](LEGAL.md)).
