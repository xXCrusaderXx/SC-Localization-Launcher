#pragma once
#include <cstdint>
#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

// The complete backend state. The backend sends a fresh snapshot after every change,
// the frontend only displays it and never has to merge anything.
namespace Protocol
{

// Channels in display order
inline const std::vector<std::string> CHANNEL_NAMES{"LIVE", "PTU", "EPTU", "HOTFIX", "TECH-PREVIEW"};

// The original game text: no translation installed. Every other language code comes from languages.json,
// except CUSTOM: the source the user entered for one channel.
inline const std::string ENGLISH = "en";
inline const std::string CUSTOM = "custom";

// A global.ini the user chose for one channel instead of a catalogue language; empty url = none
struct CustomSource
{
    std::string url;
    // Star Citizen localization folder the file goes into, e.g. "german_(germany)"
    std::string folder;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(CustomSource, url, folder)

// Who made a translation and under which license; shown wherever the translation is offered
struct Credit
{
    std::string project;
    std::string authors;
    std::string url;
    std::string license;
    std::string licenseUrl;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Credit, project, authors, url, license, licenseUrl)

struct Language
{
    std::string code;
    // In the language itself, e.g. "Deutsch"
    std::string name;
    // Empty for ENGLISH, the original game text
    Credit credit;
    // Star Citizen localization folder, empty for ENGLISH
    std::string folder;
    // Names listed in the header of an installed copy of this translation; empty if none is installed or it lists none
    std::vector<std::string> contributors;
    // "owner/name" of the project on GitHub, whose releases or commits show what changed; empty if it names none
    std::string repository;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Language, code, name, credit, folder, contributors, repository)

enum class UpdateStatus
{
    Idle,
    Running,
    Succeeded,
    Failed
};

NLOHMANN_JSON_SERIALIZE_ENUM(UpdateStatus, {{UpdateStatus::Idle, "idle"},
                                            {UpdateStatus::Running, "running"},
                                            {UpdateStatus::Succeeded, "succeeded"},
                                            {UpdateStatus::Failed, "failed"}})

// The RSI Launcher: started by this launcher, or seen running
enum class GameStart
{
    Idle,
    Starting,
    // The RSI Launcher is open, also when started without this launcher
    Running,
    // StarCitizen.exe runs; translations are not updated meanwhile
    Playing,
    // Started, but the RSI Launcher did not appear or quit right away
    Failed,
    // Neither the LUG Helper's sc-launch.sh nor Lutris was found
    NoStarter
};

NLOHMANN_JSON_SERIALIZE_ENUM(GameStart, {{GameStart::Idle, "idle"},
                                         {GameStart::Starting, "starting"},
                                         {GameStart::Running, "running"},
                                         {GameStart::Playing, "playing"},
                                         {GameStart::Failed, "failed"},
                                         {GameStart::NoStarter, "noStarter"}})

struct Options
{
    bool launchGameAfterUpdate = false;
    bool updateAtStart = false;
    // Installs new translation versions found by the background check, see StartBackgroundChecks
    bool installNewTranslations = false;
    bool minimizeAfterUpdate = false;
    bool startWithSystem = false;
    bool showUpdateProgress = false;
    // Asks GitHub for a newer launcher version at start
    bool checkLauncherUpdatesAtStart = false;
    // Closing the window keeps the launcher in the system tray, so the background checks go on; only with a tray
    bool closeToTray = false;
    // Adds size, class and grade from the Star Citizen Wiki API to item names in global.ini
    bool itemNameDetails = false;
    // Puts a line of stats from the Star Citizen Wiki API in front of item descriptions in global.ini
    bool itemDescriptionStats = false;
    // Hides the user name and home folder in the paths the window shows, for streaming and recording
    bool streamerMode = false;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Options, launchGameAfterUpdate, updateAtStart, installNewTranslations, minimizeAfterUpdate,
                                                startWithSystem, showUpdateProgress, checkLauncherUpdatesAtStart, closeToTray, itemNameDetails,
                                                itemDescriptionStats, streamerMode)

enum class ChannelStatus
{
    NoPath,
    // The chosen translation is not in the game folder yet
    NotInstalled,
    // The chosen translation is installed and no newer version is known
    Installed,
    // A newer version exists, or the installed language differs from the chosen one
    UpdateAvailable,
    // The installed global.ini or the language line in user.cfg was changed, e.g. by a game update
    Damaged,
    // The last update of this channel failed
    Failed
};

NLOHMANN_JSON_SERIALIZE_ENUM(ChannelStatus, {{ChannelStatus::NoPath, "noPath"},
                                             {ChannelStatus::NotInstalled, "notInstalled"},
                                             {ChannelStatus::Installed, "installed"},
                                             {ChannelStatus::UpdateAvailable, "updateAvailable"},
                                             {ChannelStatus::Damaged, "damaged"},
                                             {ChannelStatus::Failed, "failed"}})

// Settings the launcher writes into a channel's user.cfg, see GameSettings.hpp
struct GameSettings
{
    // sys_maxFps; 0 = not set by the launcher
    int maxFps = 0;
    // sys_maxIdleFps, for menus and loading screens; 0 = not set by the launcher
    int maxIdleFps = 0;
    // Own "key = value" lines, one per line
    std::string customLines;
    // "vulkan" or "dx11", written into the game's GraphicsSettings.json instead of user.cfg; empty = the game's choice
    std::string graphicsApi;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(GameSettings, maxFps, maxIdleFps, customLines, graphicsApi)

// A program the user starts together with the game, see CompanionPrograms
struct Program
{
    // Program and arguments, split like a shell does (quotes, backslash) but without variables or pipes
    std::string command;
    bool enabled = true;
    // Ends the program when Star Citizen quits
    bool stopWithGame = false;
    // Starts it already with the RSI Launcher instead of with the game
    bool startWithLauncher = false;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Program, command, enabled, stopWithGame, startWithLauncher)

struct Channel
{
    std::string name;
    std::string installPath;
    std::string language = ENGLISH;
    // Codes the translation sources currently offer for this channel, always including ENGLISH,
    // independent of the install path
    std::vector<std::string> availableLanguages;
    ChannelStatus status = ChannelStatus::NoPath;
    // Language code -> short notice of the translation project for this channel; plain text
    std::map<std::string, std::string> notices;
    // The user's own source for this channel, offered as language CUSTOM when set
    CustomSource custom;
    GameSettings gameSettings;
    // A Game.log newer than the last change of gameSettings was read
    bool settingsChecked = false;
    // Keys of gameSettings that Game.log reports as "Not Whitelisted": the game ignores them
    std::vector<std::string> ignoredSettings;
    // Why the last SetGameSettings was refused, e.g. a custom line that is no "key = value"
    std::string settingsError;
    // gameSettings.graphicsApi is not written yet: the game runs, or this game version has not been started yet
    bool graphicsApiWaiting = false;
    // Game version of the channel's files, e.g. "4.10.2"; empty if unknown
    std::string gameVersion;
    // Game version the installed translation states it was made for, e.g. "4.10" or "4.10.2"; empty if it names none
    std::string translationVersion;
    // translationVersion is older than gameVersion: texts new in this game version show up in English
    bool translationOutdated = false;
    // The window shows a desktop notification when the background check finds or installs a new translation version
    bool notifications = false;
    // The player's own "key=value" lines for global.ini, written after every update of the translation
    std::string textOverrides;
    // Why the last SetTextOverrides was refused: "too long", or the line that is no "key=value" or repeats a key
    std::string overridesError;
    // textOverrides are not in the installed file yet; they follow with the next update of this channel
    bool overridesPending = false;
    // Keys of textOverrides the installed translation does not have; they were added at the end of its file
    std::vector<std::string> appendedOverrides;
    // A channel other than LIVE whose folder has no settings of its own yet: the window offers once to take over
    // LIVE's, see CopyLiveSettings and DismissLiveSettings
    bool liveSettingsOffer = false;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Channel, name, installPath, language, availableLanguages, status, notices, custom, gameSettings,
                                                settingsChecked, ignoredSettings, settingsError, graphicsApiWaiting, gameVersion, translationVersion,
                                                translationOutdated, notifications, textOverrides, overridesError, overridesPending,
                                                appendedOverrides, liveSettingsOffer)

// A desktop notification about a new translation version, for a channel with notifications on; each version is notified once
struct Notification
{
    // Counts up from 1 with every start of the launcher; the window shows each id once
    std::uint64_t id = 0;
    std::string channel;
    // "found": a new version is available; "installed": the background update installed it
    std::string kind;
    // Code of the translation, from State::languages or CUSTOM
    std::string language;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Notification, id, channel, kind, language)

// Notifications kept in State::notifications
inline constexpr size_t MAX_NOTIFICATIONS = 10;

// Updates of the launcher itself, from the GitHub releases of the project
enum class SelfUpdateStatus
{
    Idle,
    Checking,
    UpToDate,
    Available,
    Downloading,
    Installing,
    // Installed; the new version runs after a restart of the launcher
    Installed,
    Error
};

NLOHMANN_JSON_SERIALIZE_ENUM(SelfUpdateStatus, {{SelfUpdateStatus::Idle, "idle"},
                                                {SelfUpdateStatus::Checking, "checking"},
                                                {SelfUpdateStatus::UpToDate, "upToDate"},
                                                {SelfUpdateStatus::Available, "available"},
                                                {SelfUpdateStatus::Downloading, "downloading"},
                                                {SelfUpdateStatus::Installing, "installing"},
                                                {SelfUpdateStatus::Installed, "installed"},
                                                {SelfUpdateStatus::Error, "error"}})

struct SelfUpdate
{
    SelfUpdateStatus status = SelfUpdateStatus::Idle;
    std::string currentVersion;
    std::string latestVersion;
    // Release notes in Markdown
    std::string notes;
    // Release page with the downloads
    std::string url;
    std::string error;
    // How this launcher was installed: appimage, deb, rpm, arch, flatpak, windows or source
    std::string installType;
    // A signed package for this installation is in the release, so the launcher can update itself
    bool canInstall = false;
    // Download progress, 0..1
    double progress = 0;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(SelfUpdate, status, currentVersion, latestVersion, notes, url, error, installType, canInstall,
                                                progress)

// Release notes shown once after the launcher was updated, by whatever means
struct WhatsNew
{
    // The running version; empty while there is nothing to show
    std::string version;
    // Markdown, one "## <version>" section per release since the last version seen, newest first
    std::string notes;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(WhatsNew, version, notes)

enum class CacheResult
{
    None,
    Deleted,
    // Gone already, e.g. deleted by hand since the scan
    NotFound,
    // Not deleted, e.g. no permission
    Failed,
    // Not deleted because Star Citizen runs
    GameRunning
};

NLOHMANN_JSON_SERIALIZE_ENUM(CacheResult, {{CacheResult::None, "none"},
                                           {CacheResult::Deleted, "deleted"},
                                           {CacheResult::NotFound, "notFound"},
                                           {CacheResult::Failed, "failed"},
                                           {CacheResult::GameRunning, "gameRunning"}})

// A shader cache found by ScanCaches, see CacheCleaner
struct CacheEntry
{
    // game, dxvk, prefix (Mesa/NVIDIA cache in the Wine prefix) or user (Mesa/NVIDIA cache shared by all programs)
    std::string kind;
    std::string path;
    std::uint64_t bytes = 0;
    // Of the last ClearCaches
    CacheResult result = CacheResult::None;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(CacheEntry, kind, path, bytes, result)

// What takes the space on the game's drives, see CacheCleaner::usage
struct DiskUsage
{
    // channel (a channel's folder), prefix (a Wine prefix without the channel folders in it) or free (free space on a drive)
    std::string kind;
    // The channel's name for kind channel
    std::string name;
    std::string path;
    std::uint64_t bytes = 0;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(DiskUsage, kind, name, path, bytes)

struct Caches
{
    // Scanning or deleting
    bool busy = false;
    // A scan finished, so entries is the current list
    bool scanned = false;
    std::vector<CacheEntry> entries;
    // Of the last scan or deletion
    std::vector<DiskUsage> usage;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Caches, busy, scanned, entries, usage)

// A channel's folder in the Star Citizen library, see ChannelFolderManager
struct ChannelFolder
{
    std::string name;
    // The channel's folder, or where a copy of LIVE would go; empty if neither is known
    std::string path;
    bool exists = false;
    // Size of the folder, 0 if it does not exist
    std::uint64_t bytes = 0;
    // CreateChannel may copy LIVE here
    bool canCreate = false;
    // RemoveChannel may delete it
    bool canRemove = false;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ChannelFolder, name, path, exists, bytes, canCreate, canRemove)

struct ChannelFolders
{
    // Scanning, copying or removing
    bool busy = false;
    bool scanned = false;
    // In display order
    std::vector<ChannelFolder> folders;
    // What a copy of LIVE writes
    std::uint64_t copyBytes = 0;
    // The copy can share LIVE's data (Btrfs, XFS, bcachefs) and then needs almost no space
    bool reflink = false;
    // Free space in the library; -1 if unknown
    std::int64_t freeBytes = -1;
    // "copy" or "remove" while one runs, for `channel`; progress of a copy 0..1
    std::string operation;
    std::string channel;
    double progress = 0;
    // Of the last CreateChannel or RemoveChannel: created, removed, cancelled, or why it was refused: gameRunning,
    // updateRunning, exists, noSpace, notAllowed, live, notFound, failed
    std::string result;
    std::string resultChannel;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ChannelFolders, busy, scanned, folders, copyBytes, reflink, freeBytes, operation, channel, progress,
                                                result, resultChannel)

enum class CheckStatus
{
    Info,
    Ok,
    Warning,
    Error
};

NLOHMANN_JSON_SERIALIZE_ENUM(CheckStatus,
                             {{CheckStatus::Info, "info"}, {CheckStatus::Ok, "ok"}, {CheckStatus::Warning, "warning"}, {CheckStatus::Error, "error"}})

// One result of RunDiagnostics, see Diagnostics. The UI words it by id; detail holds paths (home shown as ~) or values.
struct DiagnosticCheck
{
    // system, launcher, catalogue, rsiLauncher, winePrefix, starter, mapCount, openFiles, gameMode, cpuGovernor, wikiApi, github,
    // unusedInstallation; per channel: folder, writable, translation, userCfg, diskSpace, translationServer, duplicate
    std::string id;
    // Empty unless the check belongs to a game channel
    std::string channel;
    CheckStatus status = CheckStatus::Info;
    std::string detail;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(DiagnosticCheck, id, channel, status, detail)

struct Diagnostics
{
    bool busy = false;
    std::vector<DiagnosticCheck> checks;
    // Written by SaveReport; empty until then
    std::string reportPath;
    // Why the report could not be written
    std::string error;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Diagnostics, busy, checks, reportPath, error)

// A profile backup of a game channel, see ProfileBackup
struct BackupEntry
{
    std::string channel;
    // File name, e.g. LIVE-20261024-203000.zip; also tells the time
    std::string name;
    std::uint64_t bytes = 0;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(BackupEntry, channel, name, bytes)

// A file of a backup that a restore would change
struct BackupFile
{
    // Relative to the channel folder, or ProfileBackup::SETTINGS_FILE for the launcher's settings
    std::string path;
    // "changed": differs from the current file; "missing": there is no such file now
    std::string change;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(BackupFile, path, change)

// A backup compared with the current files, see CompareBackup
struct BackupComparison
{
    std::string channel;
    // BackupEntry.name
    std::string name;
    bool busy = false;
    // Only the files that differ
    std::vector<BackupFile> files;
    // Files of the backup that are the same as now
    int unchanged = 0;
    // Older backups hold no launcher settings
    bool hasSettings = false;
    // Commands that restoring the launcher's settings would newly start with the game
    std::vector<std::string> programs;
    // e.g. "damaged backup"; empty if the comparison worked
    std::string error;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(BackupComparison, channel, name, busy, files, unchanged, hasSettings, programs, error)

struct Backups
{
    bool busy = false;
    // Newest first, all channels
    std::vector<BackupEntry> entries;
    // Of the last CreateBackup or RestoreBackup: "created" or "restored", or an error such as "Star Citizen is running"
    std::string result;
    std::string resultChannel;
    // Of the last CompareBackup
    BackupComparison comparison;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Backups, busy, entries, result, resultChannel, comparison)

// Of the last CopyLiveSettings
struct LiveSettings
{
    bool busy = false;
    std::string channel;
    // "copied", or an error such as "Star Citizen is running" or "no game folder"
    std::string result;
    // Keybinding and profile files copied
    int files = 0;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(LiveSettings, busy, channel, result, files)

struct NamedCount
{
    std::string name;
    int count = 0;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(NamedCount, name, count)

struct PlayDay
{
    // YYYY-MM-DD, UTC
    std::string date;
    std::int64_t seconds = 0;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(PlayDay, date, seconds)

// The computer as the game saw it at one start, from the head of its Game.log
struct SystemSnapshot
{
    // Seconds since the epoch
    std::int64_t time = 0;
    // FileVersion, e.g. 4.8.183.37006
    std::string gameVersion;
    std::string cpu;
    int threads = 0;
    int memoryMb = 0;
    // The first adapter the game lists, the one it renders with
    std::string gpu;
    int videoMemoryMb = 0;
    // "vulkan" when the game chose a Vulkan device, otherwise "dx11"
    std::string renderer;
    // Vulkan only
    std::string driverVersion;
    std::string vulkanVersion;
    // The game's own benchmark at start: higher is faster. The two use different scales and can't be compared with
    // each other, only with the same index of other starts.
    double cpuIndex = 0;
    double gpuIndex = 0;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(SystemSnapshot, time, gameVersion, cpu, threads, memoryMb, gpu, videoMemoryMb, renderer,
                                                driverVersion, vulkanVersion, cpuIndex, gpuIndex)

// Play statistics from the Game.log files of all channels, see GameStatistics; filled by LoadStatistics
struct Statistics
{
    bool busy = false;
    bool loaded = false;
    // One per game start
    int sessions = 0;
    std::int64_t playSeconds = 0;
    // Game starts that ended in a crash report of the game
    int crashes = 0;
    // Disconnection error popups, e.g. 30000
    int disconnects = 0;
    int quantumJumps = 0;
    int missionsCompleted = 0;
    int missionsFailed = 0;
    int kills = 0;
    int deaths = 0;
    // Ship entity names without instance number, e.g. AEGS_Sabre; count = game starts it was flown in; most first
    std::vector<NamedCount> ships;
    // Server regions such as euw1 or use1; count = game starts on them
    std::vector<NamedCount> regions;
    // Days with play time, oldest first
    std::vector<PlayDay> days;
    // Seconds since the epoch; 0 without any session
    std::int64_t firstPlayed = 0;
    std::int64_t lastPlayed = 0;
    // Length of the newest game start
    std::int64_t lastSessionSeconds = 0;
    // Free space on the drive of the first channel folder; -1 if unknown
    std::int64_t diskFreeBytes = -1;
    // One per game start that measured its performance, oldest first
    std::vector<SystemSnapshot> systems;
    // Written by SaveStatisticsReport
    std::string reportPath;
    std::string error;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Statistics, busy, loaded, sessions, playSeconds, crashes, disconnects, quantumJumps,
                                                missionsCompleted, missionsFailed, kills, deaths, ships, regions, days, firstPlayed, lastPlayed,
                                                lastSessionSeconds, diskFreeBytes, systems, reportPath, error)

// A release or commit of a translation project, see TranslationChanges. title and text come from the internet: plain text.
struct TranslationChange
{
    // One line
    std::string title;
    std::string text;
    // Seconds since the epoch; 0 if GitHub named no time
    std::int64_t time = 0;
    // The release or commit on github.com; empty unless it is a page of the project's repository
    std::string url;
    // Published after the installed copy was downloaded: the next update brings it
    bool pending = false;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(TranslationChange, title, text, time, url, pending)

// What the project of a channel's chosen language published on GitHub; filled by LoadTranslationChanges
struct TranslationChanges
{
    std::string channel;
    std::string language;
    // "owner/name"; empty if the language names no repository, then there is nothing to show
    std::string repository;
    bool busy = false;
    // An answer arrived, entries is the current list
    bool loaded = false;
    // "releases", or "commits" that changed the channel's file when the project has no releases; empty if neither
    std::string kind;
    // Newest first
    std::vector<TranslationChange> entries;
    // "network error", "rate limit" or "unexpected answer"
    std::string error;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(TranslationChanges, channel, language, repository, busy, loaded, kind, entries, error)

// Tile ids the dashboard knows, and the ones shown until the user chooses
inline const std::vector<std::string> DASHBOARD_TILES = {"playTime", "lastPlayed",  "topShip",      "freeSpace", "sessions",
                                                         "crashes",  "disconnects", "quantumJumps", "missions",  "killsDeaths"};
inline const std::vector<std::string> DEFAULT_DASHBOARD_TILES = {"playTime", "lastPlayed", "topShip", "freeSpace"};
// Two rows of four
inline constexpr size_t MAX_DASHBOARD_TILES = 8;

struct State
{
    // All known languages in display order, ENGLISH first
    std::vector<Language> languages;
    std::vector<Channel> channels;
    std::string rsiLauncherPath;
    Options options;
    UpdateStatus update = UpdateStatus::Idle;
    GameStart game = GameStart::Idle;
    bool searching = false;
    // The sources are asked at start whether the translations changed; channel statuses are final once this is false
    bool checking = false;
    SelfUpdate selfUpdate;
    // Commands handled so far; a client that counts what it sent knows when its last command was answered
    std::uint64_t handledCommands = 0;
    WhatsNew whatsNew;
    Caches caches;
    ChannelFolders channelFolders;
    Diagnostics diagnostics;
    Backups backups;
    // Started when StarCitizen.exe starts, also when the game was started without this launcher
    std::vector<Program> programs;
    // Commands that could not be started at the last start of the game
    std::vector<std::string> failedPrograms;
    // Code of the launcher's own interface translation, e.g. "fr"; empty = the system language
    std::string interfaceLanguage;
    // First start: the window offers the setup assistant until FinishSetup
    bool setupNeeded = false;
    // "dark" or "light"; empty = like the system
    std::string theme;
    Statistics statistics;
    // Tiles of the main window's dashboard, in order, see DASHBOARD_TILES
    std::vector<std::string> dashboardTiles;
    // The latest desktop notifications, oldest first, at most MAX_NOTIFICATIONS
    std::vector<Notification> notifications;
    TranslationChanges translationChanges;
    LiveSettings liveSettings;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(State, languages, channels, rsiLauncherPath, options, update, game, searching, checking, selfUpdate,
                                                handledCommands, whatsNew, caches, channelFolders, diagnostics, backups, programs, failedPrograms,
                                                interfaceLanguage, setupNeeded, theme, statistics, dashboardTiles, notifications, translationChanges,
                                                liveSettings)

}  // namespace Protocol
