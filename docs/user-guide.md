# User guide

How to install the SC Localization Launcher, set it up, and fix the usual problems. [Deutsche Fassung](user-guide.de.md).

- [Install](#install)
- [First start](#first-start)
- [The main window](#the-main-window)
- [Languages](#languages)
- [Updates](#updates)
- [Tools](#tools)
- [Troubleshooting](#troubleshooting)
- [Reporting a problem](#reporting-a-problem)

## Install

Pick the file for your system on the [releases page](https://github.com/xXCrusaderXx/SC-Localization-Launcher/releases); the [README](../README.md#installation) lists the install command for each one.

- **AppImage**: works on every distribution with glibc 2.35 or newer and updates itself.
- **Flatpak** (also Steam Deck): updates through `flatpak update` or your software centre.
- **deb, rpm, Arch package**: installed with your package manager; the launcher offers new versions and installs them with your password.
- **Windows ZIP** (Windows 10 and 11): unpack it anywhere and start `sc-localization-launcher.exe`. SmartScreen may warn on the first start, because the program is not signed with a code signing certificate: *More info* → *Run anyway*. The launcher shows when a new version is out; unpack the new ZIP over the old folder. The Windows version is new, please report what does not work.

On Linux the launcher needs Star Citizen installed with the [LUG Helper](https://github.com/starcitizen-lug/lug-helper), Lutris, or any other Wine prefix; on Windows the game as the RSI Launcher installs it. The launcher does not install the game.

## First start

On the first start the setup assistant opens. It takes four steps, and every step can be skipped:

1. **Welcome**: the language of the launcher itself.
2. **Find Star Citizen**: *Search automatically* looks through your drives for the RSI Launcher and the game channels (LIVE, PTU, …). If nothing is found, *Choose folder …* and pick the channel folder, e.g. `…/StarCitizen/LIVE`.
3. **Choose a translation**: the language Star Citizen should use, set for every channel found.
4. **Almost done**: automatic updates and the system tray. *Install now* downloads the translation; the game is not started.

You can open the assistant again under Settings → Help → *Setup assistant …*.

## The main window

Each game channel with a folder has a row:

- The **dot** shows the state: green = up to date, amber = an update is waiting, red = the files were changed or the last update failed.
- After a game patch the line can read *Translation for game version 4.10.2, the game is 4.11.0: new texts stay in English*. The translation is up to date, but its project has not caught up with the patch yet; texts that are new in the game stay English until it does. The warning goes away with the next translation update for the new version. It needs a translation that names its game version in its file, and a translation project's own notice is shown instead when it has one.
- The **drop-down** chooses the translation for this channel. *English* removes the translation again.
- **☰** shows *What changed in …* the translation, if its project publishes on GitHub (the German, French, Italian and Portuguese ones do): the project's latest releases, or, if it has none, the changes to the channel's translation file, newest first. *Newer than your installed copy* marks what the next update brings. The texts are shown as the project wrote them. The launcher asks GitHub only when you open the list, and at most every ten minutes; without an account GitHub answers only a few requests per hour.
- **↻ Repair** downloads the translation again and rewrites its lines in `user.cfg`, e.g. after a game update replaced the files.
- **⇆** (not on LIVE) takes over the settings from LIVE, see below.
- **✎** changes the channel's folder.

**A new test channel** (PTU, EPTU, Tech-Preview, …) starts without your settings. When the launcher finds such a folder that has no language, game settings or keybindings of its own yet, it asks once: *Take over settings from LIVE*. Choose what to take over:

- *Language: …* sets the LIVE translation for this channel and installs it right away, if its project offers it for this channel.
- *Own user.cfg lines*: the frame limits, the graphics API and your own lines from *Game settings …*. The rest of the channel's `user.cfg` stays, and its language lines stay its own.
- *Keybindings and profile*: keybindings, profile settings, exported control mappings and saved characters.

*Take over* first backs up the channel's current files (see *Backups …*), so you can go back; it is refused while Star Citizen runs. *No, thanks* or closing the dialog does not ask again for this folder. When the folder is removed at the end of a test phase and a new one appears, the launcher asks again. The **⇆** button does the same at any time.

The big button at the bottom right installs what is waiting. With *Start Star Citizen afterwards* switched on, it then starts the RSI Launcher (on Linux through the LUG Helper's `sc-launch.sh` or Lutris); if nothing is waiting, it only starts the game.

While Star Citizen runs, translations are never changed. A waiting update follows when the game is closed.

The **dashboard** below the rows shows tiles such as play time, last played, favourite ship and free space, from the game's own logs. *Customize …* chooses up to eight tiles and their order.

**Keyboard and screen readers.** Tab and Shift+Tab move through every button, drop-down, switch and field, with an outline around the one that has the focus. Space or Enter uses it, and Esc closes the settings or a dialog. While the settings or a dialog are open, Tab stays inside them. Buttons that only show a symbol (⚙, ☰, ↻, ⇆, ✎, ✕ …) have a name that screen readers such as Orca read out, and show it as a tooltip when the mouse rests on them. Links inside release notes cannot be opened with the keyboard yet.

## Languages

**Game translations** come from community projects: German, German (full) and Swiss German from [StarCitizen-Deutsch-INI](https://github.com/rjcncpt/StarCitizen-Deutsch-INI), French, Italian and Portuguese (Brazil) from [StarCitizen-Localization](https://github.com/Dymerz/StarCitizen-Localization). Settings → Translations names the project, the authors and the licence of each. If the installed file names its contributors, as the French one does, *Contributors (…)* below the credit lists them. Report wrong or missing texts to that project, not to the launcher.

- A language that a source does not offer for a channel right now is shown but cannot be picked.
- *Own source …* in the drop-down takes the HTTPS address of any `global.ini` and the language folder it belongs in.

**Item values** (Settings → Behaviour, both off by default) come from the [Star Citizen Wiki](https://star-citizen.wiki) and are added to the installed translation with the next update:

- *Add size, class and grade to item names*, e.g. "Holdstrong (S4 Military A)". Armour gets its weight class, e.g. "ADP Core (Heavy)", and mining lasers their size.
- *Add item values to descriptions*, e.g. "HP 100,000 · Regen 19,000/s" for shields. Armour and mining items keep their descriptions, which list their values in the game already.

**Own texts** (Settings → Translations → *Own texts …*) replace single texts of a channel's translation with your own, e.g. a shorter name or a personal fix:

- One `key=value` per line, with the key as in `global.ini` (upper and lower case do not matter); lines starting with `;` are comments. A line that is no `key=value` or repeats a key is refused, and nothing is saved.
- *Save* writes them into the installed translation right away; if none is installed yet, or Star Citizen runs, they follow with the next update. After every translation update they are written again, after the item values, so your texts win.
- A key the translation does not have is added at the end of the file. The dialog lists those keys, so a typo shows.
- A line you remove gets the translation's own text back: the launcher downloads the file again and writes only the texts that are left.
- Your texts stay on your computer. The report of *Check installation …* leaves them out.

**The launcher's own language** is set under Settings → Behaviour → *Language of the launcher*: *Automatic (system language)* or one of English, Deutsch, Español, Français, Italiano, Nederlands, Polski, Português. *Appearance* chooses a dark or light theme, or follows the system. *Streamer mode* hides your user name and home folder in the paths the launcher shows, while you stream or record.

## Updates

- **Translations**: while the launcher is open, it checks every hour. With *Update translations automatically* it installs new versions by itself, and waits for the game to close if it runs.
- **Notifications**: under Settings → Notifications, *New translation versions for LIVE* (and for every other channel with a game folder) shows a desktop notification when the hourly check finds a new version of that channel's translation, or when *Update translations automatically* has installed it. Each version is notified once. Off by default. Without a notification service on the desktop (e.g. on Windows) the tray icon shows the message.
- **System tray**: the tray icon shows the same coloured dot; its menu has *Update translations*, *Open* and *Quit*. With *Keep running in the system tray*, closing the window leaves the launcher running there. GNOME needs the AppIndicator extension for a tray.
- **Start with the system**: opens the launcher when you log in; with *Keep running in the system tray* it starts in the tray instead of opening the window. If you move the AppImage or the Windows folder, start it once from the new place so the entry follows it.
- **Without a window**: `sc-localization-launcher --update` updates from a script or a `systemd --user` timer, see [Command line](../README.md#command-line).
- **The launcher itself**: *Check for launcher updates on start*, or the ⇩ button in the title bar. Every release is signed and checked before it is installed.

## Tools

All under Settings → Tools.

- **Disk space and caches …**: shows how much space each channel's game files, the Wine prefix (without the game files) and the shader caches take, and how much is free on each drive. Below, it removes the shader caches of the game, DXVK/VKD3D, Mesa and NVIDIA. Helps against stutter after a game or driver update; the first start afterwards takes longer. Graphics settings stay. Not while Star Citizen runs.
- **Channels …**: lists every channel with its folder and size.
  - *Create from LIVE* starts a new PTU, EPTU or Tech-Preview channel as a copy of LIVE in the StarCitizen folder next to it. Then open the RSI Launcher, choose the channel and let it verify the files: it downloads only what differs from LIVE. On Btrfs, XFS and bcachefs the copy shares LIVE's data (a reflink) and takes almost no extra space at first; the saving can shrink after game patches, as the patched files are no longer shared. On other file systems it is a normal copy, and the dialog shows its size and the free space first; it needs the size of LIVE plus 1 GB free. Logs and the login of LIVE are not copied. A copy you cancel leaves nothing behind.
  - *Remove …* deletes the folder of a channel other than LIVE after showing its size, and the launcher forgets that channel's settings except the language, your own texts and the notification choice. The RSI Launcher can install it again. LIVE is removed with the RSI Launcher.
  - Both work only for LIVE's folder `…/StarCitizen/LIVE` and channel folders directly next to it, and not while Star Citizen or the RSI Launcher runs.
- **Backups …**: keybindings, profile settings, saved characters and `user.cfg` per channel, together with the launcher's own settings (game folders, languages, options, programs). Before a restore the dialog lists which files of the backup differ from the current ones (changed, or missing now). The launcher's settings are only restored when you switch on **Also restore the launcher's settings**. If that would start programs with the game that do not start now, the dialog lists their command lines first under **These programs will start with the game:**, so check them, above all in a backup from someone else; installed translations and the game settings of the other channels stay as they are. Backups made by older versions hold no launcher settings and restore as before. A restore first backs up what it replaces; it is refused while Star Citizen runs. The newest 10 backups per channel are kept.
- **Game settings …** per channel:
  - frame limits in the game and in menus, and your own `key = value` lines, written into `user.cfg`. After the next game start the launcher shows which of them Star Citizen ignored ("not whitelisted").
  - the graphics API (Vulkan or DirectX 11), written into the game's `GraphicsSettings.json`. It is written when the game is not running, and again after the first start of every new game version, which begins with the game's defaults.
- **Statistics …**: play time, game starts, crashes, disconnects, ships flown, quantum jumps, missions, kills and deaths, server regions and a heatmap of play time per day, read from `Game.log` of every channel. *Save as HTML* writes the page into your Downloads folder.
- **Programs …**: your own programs or scripts that start when Star Citizen starts, e.g. a head-tracking tool. With **Start it with the RSI Launcher** a program starts already with the RSI Launcher, e.g. a voice tool that should be ready before the game; it starts once while the RSI Launcher runs. Each can be ended again when the game quits (**End it when the game quits**); a program started with the RSI Launcher then starts again with the next game start, and ends with the RSI Launcher if the game never started. Quotes work as in a shell; for variables or pipes, start a script or `sh -c '…'`. The launcher has to be open (the tray is enough).

Under Settings → Help, **System information …** shows the processor, memory, graphics card, API, driver and game version as the game saw them, and the game's CPU and GPU performance index per start.

## Troubleshooting

**The game is English again after a game update.**
The update replaced the translation; the channel's dot is red. Click ↻ *Repair*, or let *Update translations automatically* do it.

**The game stays English although the translation is installed.**
Check that the channel's folder is the one the game runs from (e.g. `…/StarCitizen/LIVE`, not `…/StarCitizen`). Settings → Help → *Check installation …* shows whether `global.ini` and the language lines in `user.cfg` are in place. Restart Star Citizen completely.

**"Cannot start the game: install it with the LUG Helper or Lutris".**
The launcher starts the game through the LUG Helper's `sc-launch.sh` next to the Wine prefix or through Lutris. With another setup, start the game yourself; the translation is installed all the same.

**Windows: "Cannot start the game: RSI Launcher.exe is not in the RSI Launcher folder".**
The RSI Launcher folder in the settings must be the one that contains `RSI Launcher.exe`, usually `C:\Program Files\Roberts Space Industries\RSI Launcher`. Use *Search automatically* again, or choose it yourself.

**"The RSI Launcher did not start".**
The link in the message opens the log. The end of `sc-launch.log` (LUG Helper) usually says why. Starting the game once through the LUG Helper or Lutris directly often shows the same error more clearly.

**Linux: the game crashes while loading, or stutters badly.**
Settings → Help → *Check installation …* checks two system limits. With *Memory map limit (vm.max_map_count) too low*, Star Citizen crashes while loading; the dialog shows the command that raises it to 16777216 for good. With *Open-file limit too low*, Wine's esync and fsync do not work; the dialog says which systemd setting to change. The launcher only reports this and changes nothing on your system.

**A translation does not download, or item values stay empty.**
Settings → Help → *Check installation …* asks every translation source of your channels, the Star Citizen Wiki API and GitHub whether they answer, and shows how long it took. *Not reachable* means no connection (offline, DNS, firewall or proxy); *answers with an error* means the server is there but refuses the file, for example a source that has moved. If only the first source of a channel fails, the launcher uses the next one. The check only asks; it downloads nothing.

**The game takes up twice the disk space, or the RSI Launcher updates a different folder.**
*Check installation …* lists game folders with a `Data.p4k` that the launcher does not use: *Second installation of this channel* (e.g. `LIVE_old` next to `LIVE`, or a `LIVE` in another Wine prefix) and *Game folder that no channel uses*. The launcher only uses the folders set in the settings. Delete a copy you no longer need yourself; the launcher deletes nothing.

**A setting from "Game settings" has no effect.**
If the dialog lists it as ignored ("not whitelisted"), Star Citizen does not accept it from `user.cfg`. The graphics API only changes when the game is not running; the dialog says when it is still waiting.

**An own text does not show in the game.**
If *Own texts …* lists its key as added at the end, the translation has no such key; check the spelling against `global.ini`. Star Citizen reads the texts at its start, so restart it after saving.

**Starting the launcher only brings an open window to the front.**
Only one launcher runs at a time. If it is in the tray, a second start opens that one. To start a different version, quit the running one first: tray → *Quit*.

**The Flatpak does not find the game.**
Use *Choose folder …*. The Flatpak may read all folders and starts the game outside its sandbox.

## Reporting a problem

1. Settings → Help → *Check installation …* → *Save report (ZIP)*. It contains the checks, the settings and the launcher's logs, with your home folder and user name replaced; `Game.log` is not included.
2. Open an [issue](https://github.com/xXCrusaderXx/SC-Localization-Launcher/issues) and attach the ZIP.

Wrong or missing texts in the game belong to the translation project named in Settings → Translations.
