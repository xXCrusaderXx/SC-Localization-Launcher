#pragma once

#include <algorithm>
#include <chrono>
#include <functional>
#include <regex>
#include <set>
#include <thread>

#include "UpdateSigningKey.hpp"
#include "backend/DirectoryFinder.hpp"
#include "backend/utils/GameVersion.hpp"
#include "backend/utils/TaskQueue.hpp"
#include "backend/utils/TranslationHeader.hpp"
#include "backend/utils/paths.hpp"
#include "database/DataBase.hpp"
#include "jsonParser/LanguageCatalogParser.hpp"
#include "jsonParser/SettingsJsonParser.hpp"
#include "logging/logging.h"
#include "managers/Autostart.hpp"
#include "managers/CacheCleaner.hpp"
#include "managers/ChannelFolderManager.hpp"
#include "managers/CompanionPrograms.hpp"
#include "managers/Diagnostics.hpp"
#include "managers/GameSettings.hpp"
#include "managers/GameStatistics.hpp"
#include "managers/ProfileBackup.hpp"
#include "managers/SelfUpdateManager.hpp"
#include "managers/TextOverrides.hpp"
#include "managers/TranslationChanges.hpp"
#include "managers/UpdateManager.hpp"
#include "managers/WikiApiClient.hpp"
#include "protocol/Commands.hpp"
#include "protocol/State.hpp"

// Commands go in, the complete state comes out.
//
// All backend data lives on one thread (the TaskQueue): commands run there one after another,
// so no locking is needed. Slow work (downloads, disk search) runs in a background job that only
// sees copies of the data and posts its result back to the queue.
class BackEnd
{
   public:
    using StateCallback = std::function<void(const Protocol::State&)>;

   private:
    LoggerFramework::LogEx lg;
    Database::BackendData data;
    SettingsJsonParser settingsJsonParser;
    LanguageCatalogParser languageCatalogParser;
    UpdateManager updateManager;
    // Only used by the update job
    ItemValues itemValues;
    SelfUpdateManager selfUpdateManager;
    DirectoryFinder directoryFinder;
    CacheCleaner cacheCleaner;
    ChannelFolderManager channelFolderManager;
    Diagnostics diagnostics;
    ProfileBackup profileBackup;
    CompanionPrograms companionPrograms;
    GameStatistics gameStatistics;
    // Only used by the changes job
    TranslationChanges translationChanges;
    StateCallback stateCallback;

    std::thread languagesJob;
    std::thread updateJob;
    std::thread searchJob;
    std::thread versionCheckJob;
    std::thread selfUpdateJob;
    std::thread gameJob;
    std::thread gameWatchJob;
    std::thread checkTimerJob;
    std::thread whatsNewJob;
    std::thread cacheJob;
    std::thread channelJob;
    std::thread diagnosticsJob;
    std::thread backupJob;
    std::thread statisticsJob;
    std::thread changesJob;

    // Declared last: its thread uses all members above
    TaskQueue queue;

    // Only called on the backend thread. A job that is not running anymore is joined right away,
    // it never waits for the backend thread.
    void startJob (std::thread& job, std::function<void()> function)
    {
        if(job.joinable()) job.join();
        job = std::thread(std::move(function));
    }

    static std::string updateSigningKey ()
    {
#ifdef SC_TESTING
        // Test builds only: the tests sign their releases with a key of their own
        if(const char* key = std::getenv("SC_UPDATE_SIGNING_KEY")) return key;
#endif
        return UPDATE_SIGNING_KEY;
    }

    const Database::AvailableLanguage* findLanguage (const std::string& code) const
    {
        auto it = std::find_if(data.languages.begin(), data.languages.end(), [&] (const auto& l) { return l.code == code; });
        return it != data.languages.end() ? &*it : nullptr;
    }

    // A catalogue language, or for Protocol::CUSTOM the channel's own source as a language of this channel only
    std::optional<Database::AvailableLanguage> languageFor (const std::string& channel, const std::string& code) const
    {
        if(code == Protocol::CUSTOM)
        {
            auto it = data.channels.find(channel);
            if(it == data.channels.end() || it->second.custom.url.empty()) return std::nullopt;
            const auto& custom = it->second.custom;
            return Database::AvailableLanguage{Protocol::CUSTOM, "", custom.folder, {{channel, {custom.url}}}, {}, {}};
        }
        if(const auto* language = findLanguage(code)) return *language;
        return std::nullopt;
    }

    std::vector<std::string> availableLanguages (const std::string& channel) const
    {
        std::vector<std::string> codes{Protocol::ENGLISH};
        for(const auto& language : data.languages)
            if(language.urls.contains(channel)) codes.push_back(language.code);
        if(languageFor(channel, Protocol::CUSTOM)) codes.push_back(Protocol::CUSTOM);
        return codes;
    }

    bool isAvailable (const std::string& channel, const std::string& code) const
    {
        auto codes = availableLanguages(channel);
        return std::find(codes.begin(), codes.end(), code) != codes.end();
    }

    Database::ChannelData* findChannel (const std::string& name)
    {
        auto it = data.channels.find(name);
        if(it != data.channels.end()) return &it->second;
        LOG_ERROR(lg) << "unknown channel: " << name;
        return nullptr;
    }

    // Folders the launcher may have installed into on this channel: all catalogue folders and its own source's
    std::vector<std::string> managedFolders (const Database::ChannelData& channel) const
    {
        std::vector<std::string> folders;
        auto add = [&] (const std::string& folder)
        {
            if(!folder.empty() && std::find(folders.begin(), folders.end(), folder) == folders.end()) folders.push_back(folder);
        };
        for(const auto& language : data.languages) add(language.folder);
        add(channel.custom.folder);
        // A former own source of this channel may still be installed
        if(channel.installed.language == Protocol::CUSTOM) add(channel.installed.folder);
        return folders;
    }

    static bool hasTranslationFile (const std::filesystem::path& installPath, const std::string& folder)
    {
        std::error_code ec;
        return std::filesystem::exists(installPath / "data" / "Localization" / folder / "global.ini", ec);
    }

    Protocol::ChannelStatus channelStatus (const std::string& name, const Database::ChannelData& channel) const
    {
        using Protocol::ChannelStatus;
        if(channel.installPath.empty()) return ChannelStatus::NoPath;
        if(channel.lastUpdateFailed) return ChannelStatus::Failed;

        if(channel.language == Protocol::ENGLISH)
        {
            // English means no translation files; any left over still has to be removed
            auto folders = managedFolders(channel);
            bool leftOver =
                std::any_of(folders.begin(), folders.end(), [&] (const auto& folder) { return hasTranslationFile(channel.installPath, folder); });
            return leftOver ? ChannelStatus::UpdateAvailable : ChannelStatus::Installed;
        }

        auto language = languageFor(name, channel.language);
        if(!language || !hasTranslationFile(channel.installPath, language->folder)) return ChannelStatus::NotInstalled;
        // Installed by hand, by the former SC Deutsch Launcher or as another language of the same folder: version unknown
        if(channel.installed.language != channel.language) return ChannelStatus::UpdateAvailable;
        if(channel.damaged) return ChannelStatus::Damaged;
        // Switched on or off since the file was installed
        if(ItemValues::kinds(data.options.itemNameDetails, data.options.itemDescriptionStats) != ItemValues::kindsOf(channel.installed.itemValues))
            return ChannelStatus::UpdateAvailable;
        // Own texts added, changed or removed since
        if(TextOverrides::signatureOf(channel.textOverrides) != channel.installed.textOverrides) return ChannelStatus::UpdateAvailable;
        if(!channel.remoteEtag.empty() && channel.remoteEtag != channel.installed.etag) return ChannelStatus::UpdateAvailable;
        return ChannelStatus::Installed;
    }

    // Asks the sources whether the chosen translations changed, without downloading them, and checks that the
    // installed files are still as installed (a game update may overwrite global.ini or user.cfg)
    void checkChannels ()
    {
        struct Integrity
        {
            std::filesystem::path installPath;
            std::string folder;
            std::string fileHash;
        };
        std::map<std::string, std::vector<std::string>> urls;
        std::map<std::string, Integrity> installed;
        std::map<std::string, std::string> checkedLanguage;
        for(const auto& [name, channel] : data.channels)
        {
            if(channel.installPath.empty() || channel.language == Protocol::ENGLISH) continue;
            auto language = languageFor(name, channel.language);
            if(!language) continue;
            checkedLanguage[name] = channel.language;
            if(isAvailable(name, channel.language)) urls[name] = language->urls.at(name);
            if(channel.installed.language == channel.language) installed[name] = {channel.installPath, language->folder, channel.installed.fileHash};
        }
        if(checkedLanguage.empty())
        {
            data.checking = false;
            return;
        }

        data.checking = true;
        startJob(versionCheckJob,
                 [this, urls, installed, checkedLanguage]
                 {
                     auto etags = updateManager.remoteVersions(urls);
                     std::map<std::string, bool> damaged;
                     for(const auto& [name, files] : installed)
                         damaged[name] = !UpdateManager::isIntact(files.installPath, files.folder, files.fileHash);
                     queue.post(
                         [this, etags, damaged, checkedLanguage]
                         {
                             for(const auto& [name, language] : checkedLanguage)
                             {
                                 auto& channel = data.channels[name];
                                 // The user may have picked another language meanwhile
                                 if(channel.language != language) continue;
                                 if(etags.contains(name)) channel.remoteEtag = etags.at(name);
                                 if(damaged.contains(name)) channel.damaged = damaged.at(name);
                             }
                             data.checking = false;
                             publish();
                             // What the background update installs now is notified once it is installed
                             if(!updateInBackground() && notifyFoundVersions()) publish();
                         });
                 });
    }

    static std::chrono::seconds checkInterval ()
    {
#ifdef SC_TESTING
        // Test builds only: a test cannot wait an hour
        if(const char* seconds = std::getenv("SC_CHECK_INTERVAL_SECONDS")) return std::chrono::seconds(std::atoi(seconds));
#endif
        return std::chrono::hours(1);
    }

    // Tells the user once per version about a new translation of a channel with notifications on. Only the window
    // checks in the background, so a run on the command line never uses up a notification.
    bool notify (const std::string& name, Database::ChannelData& channel, const std::string& language, const std::string& etag,
                 const std::string& kind)
    {
        if(!data.backgroundChecks || !channel.notifications || etag.empty() || etag == channel.notifiedEtag) return false;
        channel.notifiedEtag = etag;
        std::uint64_t id = data.notifications.empty() ? 1 : data.notifications.back().id + 1;
        data.notifications.push_back({id, name, kind, language});
        if(data.notifications.size() > Protocol::MAX_NOTIFICATIONS) data.notifications.erase(data.notifications.begin());
        LOG_INFO(lg) << "notification - " << name << ": " << kind << " " << language;
        return true;
    }

    // Channels whose source has a newer version of the installed translation than the one installed
    bool notifyFoundVersions ()
    {
        bool notified = false;
        for(auto& [name, channel] : data.channels)
        {
            bool newer = channel.language != Protocol::ENGLISH && channel.installed.language == channel.language && !channel.installed.etag.empty() &&
                         channel.remoteEtag != channel.installed.etag;
            if(newer) notified |= notify(name, channel, channel.language, channel.remoteEtag, "found");
        }
        if(notified) saveSettings();
        return notified;
    }

    // With the option on, installs what the last check found, unless the game reads the files right now;
    // the game watcher checks again once it has been closed. Returns whether an update was started.
    bool updateInBackground ()
    {
        if(!data.backgroundChecks || !data.options.installNewTranslations) return false;
        if(data.update == Protocol::UpdateStatus::Running || data.game == Protocol::GameStart::Starting) return false;
        bool pending = std::any_of(data.channels.begin(), data.channels.end(),
                                   [this] (const auto& entry)
                                   {
                                       auto status = channelStatus(entry.first, entry.second);
                                       // A failed channel is tried again with every check
                                       return status == Protocol::ChannelStatus::NotInstalled || status == Protocol::ChannelStatus::UpdateAvailable ||
                                              status == Protocol::ChannelStatus::Damaged || status == Protocol::ChannelStatus::Failed;
                                   });
        if(!pending) return false;
        if(gamePlaying())
        {
            LOG_INFO(lg) << "background update - waiting until Star Citizen has been closed";
            return false;
        }
        LOG_INFO(lg) << "background update";
        data.startingBackgroundUpdate = true;
        handle(Protocol::StartUpdate{.allowGameStart = false});
        data.startingBackgroundUpdate = false;
        publish();
        return data.update == Protocol::UpdateStatus::Running;
    }

    // force: download even if the source reports "not modified", e.g. to repair a changed file
    std::optional<UpdateManager::Job> makeUpdateJob (const std::string& name, const Database::ChannelData& channel, bool force)
    {
        if(channel.installPath.empty()) return std::nullopt;
        // Offline or not offered right now: leave the installed translation alone instead of removing it
        if(!isAvailable(name, channel.language))
        {
            LOG_DEBUG(lg) << "update - " << name << ": " << channel.language << " is not available, channel skipped";
            return std::nullopt;
        }

        // Same language as installed and intact: the source can answer "not modified" instead of sending the file again
        bool reuse = !force && !channel.damaged && channel.installed.language == channel.language;
        UpdateManager::Job job{name, channel.installPath, channel.language, "", {}, managedFolders(channel), reuse ? channel.installed.etag : ""};
        if(channel.installed.language == channel.language)
        {
            job.installedItemValues = channel.installed.itemValues;
            job.installedTextOverrides = channel.installed.textOverrides;
            job.installedAppendedOverrides = channel.installed.appendedOverrides;
        }
        std::string error;
        if(auto overrides = TextOverrides::parse(channel.textOverrides, error))
            job.textOverrides = *overrides;
        else
            LOG_ERROR(lg) << "update - " << name << ": own texts skipped, cannot read them (" << error.size() << " bytes)";
        // Changed texts go on a fresh copy, so a removed one gets the translation's own text back
        if(TextOverrides::signature(job.textOverrides) != job.installedTextOverrides) job.etag.clear();
        if(auto language = languageFor(name, channel.language))
        {
            job.folder = language->folder;
            job.urls = language->urls.at(name);
        }
        return job;
    }

    void startGame ()
    {
        data.game = Protocol::GameStart::Starting;
        startJob(gameJob,
                 [this, rsiLauncherPath = data.rsiLauncherPath]
                 {
                     auto result = updateManager.startGame(rsiLauncherPath);
                     queue.post(
                         [this, result]
                         {
                             // It may have quit again or the game may run already; the watcher saw that
                             data.game = result == Protocol::GameStart::Running ? gameStatus() : result;
                             publish();
                         });
                 });
    }

    // How long the game watcher waits between two looks
    static std::chrono::milliseconds watchInterval ()
    {
#ifdef SC_TESTING
        // Test builds only: the tests start and end fake game processes many times
        return std::chrono::milliseconds(250);
#else
        return std::chrono::seconds(2);
#endif
    }

    // Notices when the RSI Launcher or the game starts and quits, also when it was started without this launcher
    void watchGame ()
    {
        // Known right away, so a command line update never starts while the game runs
        data.gameProcess = UpdateManager::runningGameProcess();
        data.game = gameStatus();
        startJob(gameWatchJob,
                 [this, seen = data.gameProcess] () mutable
                 {
                     while(!data.shuttingDown)
                     {
                         if(auto now = UpdateManager::runningGameProcess(); now != seen)
                         {
                             seen = now;
                             queue.post([this, now] { gameProcessChanged(now); });
                         }
                         // Short steps, so shutting down never waits for a whole interval
                         auto step = std::min(watchInterval(), std::chrono::milliseconds(250));
                         for(auto waited = step; waited <= watchInterval() && !data.shuttingDown; waited += step) std::this_thread::sleep_for(step);
                     }
                 });
    }

    // What the watcher saw, as shown to the user
    Protocol::GameStart gameStatus () const
    {
        switch(data.gameProcess)
        {
            case Database::GameProcess::Game:
                return Protocol::GameStart::Playing;
            case Database::GameProcess::Launcher:
                return Protocol::GameStart::Running;
            default:
                return Protocol::GameStart::Idle;
        }
    }

    void gameProcessChanged (Database::GameProcess process)
    {
        // A game update may have replaced the translation, and an update may have waited for the game to close
        bool gameClosed = data.gameProcess == Database::GameProcess::Game && process != Database::GameProcess::Game;
        bool gameStarted = data.gameProcess != Database::GameProcess::Game && process == Database::GameProcess::Game;
        bool appeared = data.gameProcess == Database::GameProcess::None && process != Database::GameProcess::None;
        data.gameProcess = process;
        // LIVE may be patched or read by the game while it is copied
        if(process != Database::GameProcess::None && data.channelFolders.operation == "copy")
        {
            data.channelCopyStoppedByGame = true;
            data.cancelChannelCopy = true;
        }
        if(appeared || gameStarted) data.failedPrograms = companionPrograms.start(data.programs, gameStarted);
        if(gameClosed || process == Database::GameProcess::None) companionPrograms.stop();
        if(process == Database::GameProcess::None) companionPrograms.reset();
        if(gameClosed) checkGameSettings();
        // The finished game start counts now
        if(gameClosed && data.statistics.loaded) handle(Protocol::LoadStatistics{});
        if(gameClosed)
            for(auto& [name, channel] : data.channels) applyGraphicsApi(channel);
        if(gameClosed && data.backgroundChecks) checkChannels();
        // The RSI Launcher may have installed a new test channel meanwhile
        if(gameClosed) offerLiveSettings();
        // A start in progress decides itself whether the RSI Launcher keeps running; a failed start stays visible
        bool shownRunning = data.game == Protocol::GameStart::Running || data.game == Protocol::GameStart::Playing;
        if(data.game != Protocol::GameStart::Starting && (process != Database::GameProcess::None || shownRunning)) data.game = gameStatus();
        publish();
    }

    bool gamePlaying () const { return data.gameProcess == Database::GameProcess::Game; }

    // Runs in the update job: one plan per language, and a file whose values change is downloaded again instead of
    // reused, so values are only ever added to a file as downloaded
    void prepareItemValues (std::vector<UpdateManager::Job>& jobs, bool names, bool stats)
    {
        std::map<std::string, std::shared_ptr<const ItemValues::Plan>> plans;
        for(auto& job : jobs)
        {
            if(job.folder.empty()) continue;
            std::shared_ptr<const ItemValues::Plan> plan;
            if(names || stats)
            {
                if(!plans.contains(job.language))
                {
                    auto built = itemValues.build(job.language, names, stats);
                    plans[job.language] = built ? std::make_shared<const ItemValues::Plan>(std::move(*built)) : nullptr;
                }
                plan = plans[job.language];
                // Wiki or mapping unreachable: an unchanged file keeps the values it has
                if(!plan) continue;
            }
            job.itemValues = plan;
            if((plan ? plan->signature : "") != job.installedItemValues) job.etag.clear();
        }
    }

    void runUpdate (std::vector<UpdateManager::Job> jobs, bool launchGame)
    {
        data.update = Protocol::UpdateStatus::Running;
        // A repair may run while the RSI Launcher is still starting; that start reports its own result
        if(data.game != Protocol::GameStart::Starting) data.game = Protocol::GameStart::Idle;
        startJob(updateJob,
                 [this, jobs, launchGame, names = data.options.itemNameDetails, stats = data.options.itemDescriptionStats,
                  background = data.startingBackgroundUpdate] () mutable
                 {
                     prepareItemValues(jobs, names, stats);
                     auto results = updateManager.update(jobs);
                     queue.post(
                         [this, results, launchGame, background, jobCount = jobs.size()]
                         {
                             bool success = results.size() == jobCount;
                             for(const auto& result : results)
                             {
                                 success &= result.success;
                                 auto& channel = data.channels[result.channel];
                                 channel.lastUpdateFailed = !result.success;
                                 if(!result.success) continue;
                                 bool english = result.language == Protocol::ENGLISH;
                                 // A new version of the translation that was installed; not a first install or another language
                                 if(background && !english && channel.installed.language == result.language && channel.installed.etag != result.etag)
                                     notify(result.channel, channel, result.language, result.etag, "installed");
                                 channel.installed = {english ? "" : result.language,
                                                      result.etag,
                                                      result.fileHash,
                                                      result.folder,
                                                      result.itemValues,
                                                      result.textOverrides,
                                                      result.appendedOverrides};
                                 channel.damaged = false;
                                 if(channel.language == result.language) channel.remoteEtag = result.etag;
                             }
                             data.update = success ? Protocol::UpdateStatus::Succeeded : Protocol::UpdateStatus::Failed;
                             // Also after a partial failure, the other channels are still playable
                             if(launchGame && !data.shuttingDown) startGame();
                             saveSettings();
                             publish();
                         });
                 });
    }

    struct ContributorCache
    {
        std::filesystem::file_time_type modified;
        std::uintmax_t size = 0;
        std::vector<std::string> names;
    };
    // Header of each installed file read so far; read again only when the file changes (time and size, see VersionCache)
    mutable std::map<std::filesystem::path, ContributorCache> contributorCache;

    // Contributors from the header of an installed copy of this translation, the first channel in display order wins
    std::vector<std::string> contributors (const std::string& code) const
    {
        for(const auto& name : Protocol::CHANNEL_NAMES)
        {
            auto it = data.channels.find(name);
            if(it == data.channels.end() || it->second.installPath.empty() || it->second.installed.language != code) continue;
            auto file = UpdateManager::translationFile(it->second.installPath, it->second.installed.folder);
            std::error_code ec;
            auto modified = std::filesystem::last_write_time(file, ec);
            if(ec) continue;
            auto size = std::filesystem::file_size(file, ec);
            if(ec) continue;
            auto cached = contributorCache.find(file);
            if(cached == contributorCache.end() || cached->second.modified != modified || cached->second.size != size)
                cached = contributorCache.insert_or_assign(file, ContributorCache{modified, size, TranslationHeader::contributors(file)}).first;
            if(!cached->second.names.empty()) return cached->second.names;
        }
        return {};
    }

    struct VersionCache
    {
        std::filesystem::file_time_type modified;
        std::uintmax_t size = 0;
        std::string version;
    };
    // Game version read from each manifest or installed translation so far; read again only when the file changes.
    // The size is compared too: two writes within one tick of the file system's clock leave the same time.
    mutable std::map<std::filesystem::path, VersionCache> versionCache;

    std::string cachedVersion (const std::filesystem::path& file, std::string (*read)(const std::filesystem::path&)) const
    {
        std::error_code ec;
        auto modified = std::filesystem::last_write_time(file, ec);
        if(ec) return {};
        auto size = std::filesystem::file_size(file, ec);
        if(ec) return {};
        auto cached = versionCache.find(file);
        if(cached == versionCache.end() || cached->second.modified != modified || cached->second.size != size)
            cached = versionCache.insert_or_assign(file, VersionCache{modified, size, read(file)}).first;
        return cached->second.version;
    }

    // The channel's game version and the one its installed translation was made for
    std::pair<std::string, std::string> versions (const Database::ChannelData& channel) const
    {
        if(channel.installPath.empty()) return {};
        std::string game = cachedVersion(channel.installPath / "build_manifest.id",
                                         [] (const std::filesystem::path& file) { return GameVersion::ofGame(file.parent_path()); });
        if(channel.language == Protocol::ENGLISH || channel.installed.folder.empty()) return {game, {}};
        auto file = UpdateManager::translationFile(channel.installPath, channel.installed.folder);
        return {game, cachedVersion(file, GameVersion::ofTranslation)};
    }

    // Language code -> notice for this channel; a channel's own notice wins over the one for all channels
    std::map<std::string, std::string> notices (const std::string& channel) const
    {
        std::map<std::string, std::string> result;
        for(const auto& language : data.languages)
        {
            if(auto it = language.notices.find(channel); it != language.notices.end())
                result[language.code] = it->second;
            else if(auto all = language.notices.find("*"); all != language.notices.end())
                result[language.code] = all->second;
        }
        return result;
    }

    Protocol::State snapshot () const
    {
        Protocol::State state;

        state.languages.push_back({Protocol::ENGLISH, "English", {}, "", {}});
        for(const auto& language : data.languages)
            state.languages.push_back(
                {language.code, language.name, language.credit, language.folder, contributors(language.code), language.repository});

        // Known channels in display order, then whatever else the sources list
        std::vector<std::string> names = Protocol::CHANNEL_NAMES;
        for(const auto& [name, channel] : data.channels)
            if(std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);

        for(const auto& name : names)
        {
            const auto& channel = data.channels.at(name);
            auto [gameVersion, translationVersion] = versions(channel);
            bool sameLanguage = channel.installed.language == channel.language;
            auto overrides = TextOverrides::signatureOf(channel.textOverrides);
            bool overridesPending = channel.language != Protocol::ENGLISH && !channel.installPath.empty() &&
                                    (overrides != channel.installed.textOverrides || (!sameLanguage && !overrides.empty()));
            state.channels.push_back({name,
                                      channel.installPath.string(),
                                      channel.language,
                                      availableLanguages(name),
                                      channelStatus(name, channel),
                                      notices(name),
                                      channel.custom,
                                      channel.gameSettings,
                                      channel.settingsChecked,
                                      channel.ignoredSettings,
                                      channel.settingsError,
                                      channel.graphicsApiWaiting,
                                      gameVersion,
                                      translationVersion,
                                      GameVersion::older(translationVersion, gameVersion),
                                      channel.notifications,

                                      channel.textOverrides,
                                      channel.overridesError,
                                      overridesPending,
                                      sameLanguage ? channel.installed.appendedOverrides : std::vector<std::string>{},
                                      channel.liveSettingsOffer});
        }

        state.rsiLauncherPath = data.rsiLauncherPath.string();
        state.options = data.options;
        state.update = data.update;
        state.game = data.game;
        state.searching = data.searching;
        state.checking = data.checking;
        state.handledCommands = data.handledCommands;
        state.selfUpdate = data.selfUpdate;
        state.whatsNew = data.whatsNew;
        state.caches = data.caches;
        state.channelFolders = data.channelFolders;
        state.diagnostics = data.diagnostics;
        state.backups = data.backups;
        state.programs = data.programs;
        state.failedPrograms = data.failedPrograms;
        state.interfaceLanguage = data.interfaceLanguage;
        state.setupNeeded = !data.setupDone;
        state.theme = data.theme;
        state.statistics = data.statistics;
        state.dashboardTiles = data.dashboardTiles;
        state.notifications = data.notifications;
        state.translationChanges = data.translationChanges;
        state.liveSettings = data.liveSettings;
        return state;
    }

    void publish ()
    {
        if(data.shuttingDown) return;
        Protocol::State state = snapshot();
        auto logged = nlohmann::json(state);
        // The refused line is the player's text as well
        for(const char* field : {"textOverrides", "overridesError"}) TextOverrides::hideIn(logged["channels"], field);
        LOG_DEBUG(lg) << "publish() - state:\n" << logged.dump(4);
        stateCallback(state);
    }

    void loadSettings () { applySettings(settingsJsonParser.load()); }

    void applySettings (const SettingsFile& file)
    {
        for(const auto& name : Protocol::CHANNEL_NAMES) data.channels[name];
        for(const auto& [name, settings] : file.channels)
        {
            auto& channel = data.channels[name];
            if(channel.installPath != settings.installPath || channel.language != settings.language)
            {
                // The known version and the last result belonged to the previous folder or language
                channel.remoteEtag.clear();
                channel.damaged = false;
                channel.lastUpdateFailed = false;
            }
            data.channels[name].installPath = settings.installPath;
            data.channels[name].language = settings.language;
            data.channels[name].installed = settings.installed;
            data.channels[name].custom = settings.custom;
            data.channels[name].gameSettings = settings.gameSettings;
            data.channels[name].managedKeys = settings.managedKeys;
            data.channels[name].settingsWritten = settings.settingsWritten;
            data.channels[name].notifications = settings.notifications;
            data.channels[name].notifiedEtag = settings.notifiedEtag;
            data.channels[name].textOverrides = settings.textOverrides;
            data.channels[name].liveSettingsAnswered = settings.liveSettingsAnswered;
        }
        data.rsiLauncherPath = file.rsiLauncherPath;
        data.options = file.options;
        data.lastSeenVersion = file.lastSeenVersion;
        data.programs = file.programs;
        data.interfaceLanguage = file.interfaceLanguage;
        data.theme = file.theme;
        data.dashboardTiles = file.dashboardTiles;
        // Settings from before the assistant: whoever set a game folder is set up already
        data.setupDone = file.setupDone || std::any_of(file.channels.begin(), file.channels.end(),
                                                       [] (const auto& channel) { return !channel.second.installPath.empty(); });
        // Moves settings of the former SC Deutsch Launcher to the new location right away
        saveSettings();
        checkGameSettings();
        for(auto& [name, channel] : data.channels) applyGraphicsApi(channel);
        offerLiveSettings();
    }

    SettingsFile settingsFile () const
    {
        SettingsFile file;
        for(const auto& [name, channel] : data.channels)
            file.channels[name] = {channel.installPath.string(), channel.language,      channel.installed,           channel.custom,
                                   channel.gameSettings,         channel.managedKeys,   channel.settingsWritten,     channel.notifications,
                                   channel.notifiedEtag,         channel.textOverrides, channel.liveSettingsAnswered};
        file.rsiLauncherPath = data.rsiLauncherPath.string();
        file.options = data.options;
        file.lastSeenVersion = data.lastSeenVersion;
        file.programs = data.programs;
        file.interfaceLanguage = data.interfaceLanguage;
        file.setupDone = data.setupDone;
        file.theme = data.theme;
        file.dashboardTiles = data.dashboardTiles;
        return file;
    }

    void saveSettings () { settingsJsonParser.save(settingsFile()); }

    static std::string settingsText (const SettingsFile& file) { return nlohmann::json(file).dump(4) + "\n"; }

    // The settings of a backup of `channel` as a restore applies them. What describes the files on disk now stays:
    // the installed translations, and for the other channels their game settings, whose user.cfg is not restored.
    // A custom source that SetCustomSource would refuse is dropped.
    static SettingsFile restoredSettings (SettingsFile backup, const SettingsFile& current, const std::string& channel)
    {
        for(const auto& [name, now] : current.channels)
        {
            auto [it, added] = backup.channels.try_emplace(name, now);
            if(added) continue;
            auto& restored = it->second;
            restored.installed = restored.installPath == now.installPath ? now.installed : Database::InstalledTranslation{};
            if(name != channel)
            {
                restored.gameSettings = now.gameSettings;
                restored.managedKeys = now.managedKeys;
                restored.settingsWritten = now.settingsWritten;
            }
        }
        for(auto& [name, restored] : backup.channels)
        {
            if(!current.channels.contains(name)) restored.installed = {};
            const auto& custom = restored.custom;
            if(!custom.url.empty() && (custom.url.size() > 2048 || !LanguageCatalogParser::isAllowedUrl(custom.url) ||
                                       !LanguageCatalogParser::isSafeFolderName(custom.folder)))
                restored.custom = {};
        }
        backup.lastSeenVersion = current.lastSeenVersion;
        backup.setupDone = current.setupDone;
        return backup;
    }

    // Applies the launcher settings that a restore of `channel` read from its backup
    void applyRestoredSettings (const std::string& channel, const std::string& text)
    {
        auto file = SettingsJsonParser::parse(text);
        if(!file) return;
        bool startWithSystem = data.options.startWithSystem;
        applySettings(restoredSettings(*file, settingsFile(), channel));
        data.failedPrograms.clear();
        if(data.options.startWithSystem != startWithSystem) Autostart::apply(data.options.startWithSystem, lg);
        LOG_INFO(lg) << "applyRestoredSettings() - launcher settings restored from a backup of " << channel;
    }

    // Reads Game.log of every channel with own settings: once the game started after they were written, it tells which
    // of them it ignored. Game.log is rewritten at every game start.
    void checkGameSettings ()
    {
        for(auto& [name, channel] : data.channels)
        {
            if(channel.installPath.empty() || channel.managedKeys.empty()) continue;
            std::error_code ec;
            auto log = channel.installPath / "Game.log";
            auto modified = std::filesystem::last_write_time(log, ec);
            if(ec) continue;
            // file_clock::to_sys, not clock_cast: GCC 12 (Debian 12) lacks the latter for file_clock
            auto seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::file_clock::to_sys(modified).time_since_epoch()).count();
            if(seconds <= channel.settingsWritten) continue;
            auto ignored = GameSettings::notWhitelisted(log);
            channel.ignoredSettings.clear();
            for(const auto& key : channel.managedKeys)
                if(ignored.contains(key)) channel.ignoredSettings.push_back(key);
            channel.settingsChecked = true;
        }
    }

    // The game makes a new GraphicsSettings.json with its defaults for every game version, and its own menu may change
    // it; so the choice is written again whenever the game quits. Never while the game runs.
    void applyGraphicsApi (Database::ChannelData& channel)
    {
        channel.graphicsApiWaiting = false;
        if(channel.gameSettings.graphicsApi.empty() || channel.installPath.empty()) return;
        auto prefix = UpdateManager::findWinePrefix(channel.installPath);
        channel.graphicsApiWaiting =
            gamePlaying() || !prefix ||
            !GameSettings::applyGraphicsApi(*prefix, GameSettings::branchOf(channel.installPath / "Game.log"), channel.gameSettings.graphicsApi);
    }

    static bool hasGameSettings (const Protocol::GameSettings& settings)
    {
        return settings.maxFps > 0 || settings.maxIdleFps > 0 || !settings.customLines.empty() || !settings.graphicsApi.empty();
    }

    // The language of LIVE that `channel` can take over: a catalogue language it offers too, or English
    std::optional<std::string> liveLanguageFor (const std::string& channel) const
    {
        auto live = data.channels.find("LIVE");
        if(live == data.channels.end()) return std::nullopt;
        const auto& code = live->second.language;
        if(code == Protocol::ENGLISH || (code != Protocol::CUSTOM && isAvailable(channel, code))) return code;
        return std::nullopt;
    }

    // A new test channel (PTU, EPTU, Tech-Preview, ...) is a folder with nothing of its own yet: English, no game
    // settings and no keybindings. It is offered LIVE's settings once, if LIVE has some to take over. The answer is
    // forgotten when the folder is gone, so the next test phase in the same place is offered them again.
    // Returns whether an offer changed.
    bool offerLiveSettings ()
    {
        bool changed = false;
        auto live = data.channels.find("LIVE");
        std::optional<bool> liveProfile;
        for(auto& [name, channel] : data.channels)
        {
            bool offer = false;
            std::error_code ec;
            if(name == "LIVE" || channel.installPath.empty() || !std::filesystem::is_directory(channel.installPath, ec))
                channel.liveSettingsAnswered = false;
            else if(!channel.liveSettingsAnswered && live != data.channels.end() && !live->second.installPath.empty() &&
                    channel.language == Protocol::ENGLISH && !hasGameSettings(channel.gameSettings) &&
                    !std::filesystem::equivalent(channel.installPath, live->second.installPath, ec) &&
                    !ProfileBackup::hasKeybindings(channel.installPath))
            {
                auto language = liveLanguageFor(name);
                if(!liveProfile) liveProfile = !ProfileBackup::clientFiles(live->second.installPath).empty();
                offer = (language && *language != Protocol::ENGLISH) || hasGameSettings(live->second.gameSettings) || *liveProfile;
            }
            changed |= channel.liveSettingsOffer != offer;
            channel.liveSettingsOffer = offer;
        }
        return changed;
    }

    void loadLanguages ()
    {
        startJob(languagesJob,
                 [this]
                 {
                     auto languages = languageCatalogParser.getLanguages();
                     queue.post(
                         [this, languages = std::move(languages)]
                         {
                             data.languages = languages;
                             // Channels only a source knows about (e.g. a new test channel) get a row too
                             for(const auto& language : data.languages)
                                 for(const auto& [channel, urls] : language.urls) data.channels[channel];
                             // Before publishing: without channels to ask, the check is done right here
                             checkChannels();
                             publish();
                         });
                 });
    }

    // --- Command handlers, all on the backend thread ---

    void handle (const Protocol::SetLanguage& command)
    {
        if(command.language != Protocol::ENGLISH && !languageFor(command.channel, command.language))
        {
            LOG_ERROR(lg) << "unknown language: " << command.language;
            return;
        }
        if(auto* channel = findChannel(command.channel))
        {
            channel->language = command.language;
            // The known version and the last result belonged to the previous language
            channel->remoteEtag.clear();
            channel->damaged = false;
            channel->lastUpdateFailed = false;
        }
    }

    void handle (const Protocol::SetInstallPath& command)
    {
        if(auto* channel = findChannel(command.channel))
        {
            if(channel->installPath != command.path) channel->liveSettingsAnswered = false;
            channel->installPath = command.path;
            // The record described the previous folder
            channel->installed = {};
            channel->remoteEtag.clear();
            channel->damaged = false;
            channel->lastUpdateFailed = false;
        }
        offerLiveSettings();
    }

    void handle (const Protocol::SetRsiLauncherPath& command) { data.rsiLauncherPath = command.path; }

    void handle (const Protocol::SetOption& command)
    {
        // The field names of Options are the valid option names
        nlohmann::json options = data.options;
        if(!options.contains(command.option))
        {
            LOG_ERROR(lg) << "unknown option: " << command.option;
            return;
        }
        options[command.option] = command.value;
        data.options = options.get<Protocol::Options>();
        if(command.option == "startWithSystem") Autostart::apply(command.value, lg);
        // Switched on: what the last check found is installed right away
        if((command.option == "installNewTranslations" && command.value) || command.option == "itemNameDetails" ||
           command.option == "itemDescriptionStats")
            updateInBackground();
    }

    void handle (const Protocol::StartUpdate& command)
    {
        if(data.update == Protocol::UpdateStatus::Running || data.game == Protocol::GameStart::Starting)
        {
            LOG_DEBUG(lg) << "startUpdate - update or game start already running";
            return;
        }
        // The running game reads the translation files
        if(gamePlaying())
        {
            LOG_DEBUG(lg) << "startUpdate - Star Citizen is running";
            return;
        }
        // An update would write into a folder that is copied or deleted right now
        if(!data.channelFolders.operation.empty())
        {
            LOG_DEBUG(lg) << "startUpdate - a channel folder is being copied or removed";
            return;
        }

        // The jobs work on copies, the user may change settings while they run
        std::vector<UpdateManager::Job> jobs;
        for(const auto& [name, channel] : data.channels)
        {
            bool chosen = command.channels.empty() || std::find(command.channels.begin(), command.channels.end(), name) != command.channels.end();
            if(!chosen) continue;
            if(auto job = makeUpdateJob(name, channel, false)) jobs.push_back(std::move(*job));
        }

        if(jobs.empty())
        {
            LOG_DEBUG(lg) << "startUpdate - nothing to update";
            return;
        }
        runUpdate(std::move(jobs), command.allowGameStart && data.options.launchGameAfterUpdate);
    }

    void handle (const Protocol::StartGame&)
    {
        if(data.update == Protocol::UpdateStatus::Running || data.game == Protocol::GameStart::Starting ||
           data.gameProcess != Database::GameProcess::None)
        {
            LOG_DEBUG(lg) << "startGame - update, game start or game already running";
            return;
        }
        if(!data.channelFolders.operation.empty())
        {
            LOG_DEBUG(lg) << "startGame - a channel folder is being copied or removed";
            return;
        }
        startGame();
    }

    void handle (const Protocol::StartBackgroundChecks&)
    {
        if(data.backgroundChecks) return;
        data.backgroundChecks = true;
        // Only the window starts at login; written again so the entry follows a moved AppImage
        if(data.options.startWithSystem) Autostart::apply(true, lg);
        // The first check runs when the languages have loaded; an earlier one has found something to install
        if(!data.checking) updateInBackground();
        startJob(checkTimerJob,
                 [this, interval = checkInterval()]
                 {
                     auto next = std::chrono::steady_clock::now() + interval;
                     while(!data.shuttingDown)
                     {
                         std::this_thread::sleep_for(std::chrono::milliseconds(250));
                         if(std::chrono::steady_clock::now() < next) continue;
                         next += interval;
                         queue.post(
                             [this]
                             {
                                 checkChannels();
                                 if(offerLiveSettings()) publish();
                             });
                     }
                 });
    }

    void handle (const Protocol::SetCustomSource& command)
    {
        auto* channel = findChannel(command.channel);
        if(!channel) return;
        if(!command.url.empty() && (command.url.size() > 2048 || !LanguageCatalogParser::isAllowedUrl(command.url) ||
                                    !LanguageCatalogParser::isSafeFolderName(command.folder)))
        {
            LOG_ERROR(lg) << "setCustomSource - rejected: " << command.url << " -> " << command.folder;
            return;
        }

        channel->custom = {command.url, command.url.empty() ? "" : command.folder};
        if(channel->language != Protocol::CUSTOM) return;
        // Removing the source while it is chosen falls back to English, so the next update removes its files
        if(command.url.empty()) channel->language = Protocol::ENGLISH;
        channel->remoteEtag.clear();
        channel->damaged = false;
        channel->lastUpdateFailed = false;
    }

    void handle (const Protocol::SetNotifications& command)
    {
        auto* channel = findChannel(command.channel);
        if(!channel) return;
        channel->notifications = command.enabled;
        // The window shows already that a new version is available
        if(command.enabled && !channel->remoteEtag.empty() && channel->remoteEtag != channel->installed.etag)
            channel->notifiedEtag = channel->remoteEtag;
    }

    void handle (const Protocol::RepairChannel& command)
    {
        if(data.update == Protocol::UpdateStatus::Running || gamePlaying() || !data.channelFolders.operation.empty())
        {
            LOG_DEBUG(lg) << "repairChannel - an update, Star Citizen or a channel copy or removal is running";
            return;
        }
        const auto* channel = findChannel(command.channel);
        if(!channel) return;
        auto job = makeUpdateJob(command.channel, *channel, true);
        if(!job) return;
        // A repair never starts the game
        runUpdate({std::move(*job)}, false);
    }

    void handle (const Protocol::CheckForUpdate&)
    {
        using Protocol::SelfUpdateStatus;
        auto status = data.selfUpdate.status;
        if(status == SelfUpdateStatus::Checking || status == SelfUpdateStatus::Downloading || status == SelfUpdateStatus::Installing) return;
        data.selfUpdate.status = SelfUpdateStatus::Checking;
        startJob(selfUpdateJob,
                 [this, version = data.selfUpdate.currentVersion]
                 {
                     auto installation = SelfUpdateManager::detectInstallation();
                     auto result = selfUpdateManager.check(version, installation);
                     queue.post(
                         [this, result, installation]
                         {
                             data.selfUpdate = result.update;
                             data.releaseAssets = result.assets;
                             data.installation = installation;
                             publish();
                         });
                 });
    }

    void handle (const Protocol::InstallUpdate&)
    {
        using Protocol::SelfUpdateStatus;
        if(data.selfUpdate.status != SelfUpdateStatus::Available || !data.selfUpdate.canInstall || !data.releaseAssets)
        {
            LOG_ERROR(lg) << "installUpdate - no installable update";
            return;
        }

        data.selfUpdate.status = SelfUpdateStatus::Downloading;
        data.selfUpdate.progress = 0;
        data.selfUpdate.error.clear();
        startJob(selfUpdateJob,
                 [this, release = *data.releaseAssets, installation = data.installation, version = data.selfUpdate.currentVersion]
                 {
                     // Whole percents are enough for the GUI and keep the state updates few
                     auto lastPercent = std::make_shared<int>(-1);
                     auto error = selfUpdateManager.install(release, installation, version,
                                                            [this, lastPercent] (double progress)
                                                            {
                                                                int percent = static_cast<int>(progress * 100);
                                                                if(percent == *lastPercent) return;
                                                                *lastPercent = percent;
                                                                queue.post(
                                                                    [this, progress]
                                                                    {
                                                                        data.selfUpdate.progress = progress;
                                                                        // After the download only the installation is left
                                                                        if(progress >= 1)
                                                                            data.selfUpdate.status = Protocol::SelfUpdateStatus::Installing;
                                                                        publish();
                                                                    });
                                                            });
                     queue.post(
                         [this, error]
                         {
                             data.selfUpdate.status = error ? Protocol::SelfUpdateStatus::Error : Protocol::SelfUpdateStatus::Installed;
                             data.selfUpdate.error = error.value_or("");
                             // A failed attempt can be retried after checking again
                             data.selfUpdate.canInstall = false;
                             publish();
                         });
                 });
    }

    void handle (const Protocol::AutoSearch&)
    {
        if(data.searching)
        {
            LOG_DEBUG(lg) << "autoSearch - search already running";
            return;
        }

        data.searching = true;
        startJob(searchJob,
                 [this]
                 {
                     auto result = directoryFinder.findRsiInstallation(data.shuttingDown);
                     queue.post(
                         [this, result]
                         {
                             if(result)
                             {
                                 data.rsiLauncherPath = result->rsiLauncherPath;
                                 for(const auto& [name, path] : result->channelPaths)
                                 {
                                     auto& channel = data.channels[name];
                                     if(channel.installPath != path) channel.liveSettingsAnswered = false;
                                     channel.installPath = path;
                                 }
                                 offerLiveSettings();
                                 saveSettings();
                             }
                             data.searching = false;
                             publish();
                         });
                 });
    }

    void handle (const Protocol::LoadWhatsNew&)
    {
        const std::string current = data.selfUpdate.currentVersion;
        const std::string since = data.lastSeenVersion;
        if(!data.whatsNew.version.empty()) return;
        // A local development build (0.9.0-dev+<commit>) is no release: it must not mark 0.9.0's notes as seen
        if(current.find("-dev") != std::string::npos) return;
        if(since.empty())
        {
            // A new installation has nothing to catch up on; a launcher that is already set up came from a version
            // before release notes were shown and gets the notes of this one
            bool setUp = !data.rsiLauncherPath.empty() ||
                         std::any_of(data.channels.begin(), data.channels.end(), [] (const auto& c) { return !c.second.installPath.empty(); });
            if(!setUp)
            {
                data.lastSeenVersion = current;
                return;
            }
        }
        // Also after a downgrade or with a build from source, which is not a release
        else if(!SelfUpdateManager::isNewer(current, since))
            return;

        startJob(whatsNewJob,
                 [this, since, current]
                 {
                     auto notes = selfUpdateManager.notesSince(since, current);
                     queue.post(
                         [this, notes, current]
                         {
                             // Offline: asked again at the next start
                             if(!notes) return;
                             if(notes->empty())
                             {
                                 // No release with notes for this version, e.g. a test build
                                 data.lastSeenVersion = current;
                                 saveSettings();
                             }
                             else
                                 data.whatsNew = {current, *notes};
                             publish();
                         });
                 });
    }

    struct CacheTargets
    {
        // (name, folder) of every configured channel, in display order
        std::vector<std::pair<std::string, std::filesystem::path>> channels;
        std::vector<std::filesystem::path> folders;
        // The Wine prefixes around them and the RSI Launcher
        std::vector<std::filesystem::path> prefixes;
    };

    CacheTargets cacheTargets () const
    {
        CacheTargets targets;
        auto addPrefix = [&targets] (const std::filesystem::path& path)
        {
            if(path.empty()) return;
            auto prefix = UpdateManager::findWinePrefix(path);
            if(prefix && std::find(targets.prefixes.begin(), targets.prefixes.end(), *prefix) == targets.prefixes.end())
                targets.prefixes.push_back(*prefix);
        };
        std::vector<std::string> names = Protocol::CHANNEL_NAMES;
        for(const auto& [name, channel] : data.channels)
            if(std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
        for(const auto& name : names)
        {
            auto it = data.channels.find(name);
            if(it == data.channels.end() || it->second.installPath.empty()) continue;
            targets.channels.emplace_back(name, it->second.installPath);
            targets.folders.push_back(it->second.installPath);
            addPrefix(it->second.installPath);
        }
        addPrefix(data.rsiLauncherPath);
        return targets;
    }

    void handle (const Protocol::ScanCaches&)
    {
        if(data.caches.busy) return;
        data.caches.busy = true;
        startJob(cacheJob,
                 [this, targets = cacheTargets()]
                 {
                     auto entries = cacheCleaner.find(targets.prefixes, targets.folders, data.shuttingDown);
                     auto usage = cacheCleaner.usage(targets.channels, targets.prefixes, data.shuttingDown);
                     queue.post(
                         [this, entries = std::move(entries), usage = std::move(usage)]
                         {
                             data.caches = {false, true, entries, usage};
                             publish();
                         });
                 });
    }

    void handle (const Protocol::ClearCaches& command)
    {
        if(data.caches.busy || !data.caches.scanned) return;
        std::set<std::string> paths(command.paths.begin(), command.paths.end());
        // The game reads its shader cache while it runs
        if(gamePlaying())
        {
            for(auto& entry : data.caches.entries)
                if(paths.contains(entry.path)) entry.result = Protocol::CacheResult::GameRunning;
            return;
        }

        data.caches.busy = true;
        startJob(cacheJob,
                 [this, entries = data.caches.entries, paths, targets = cacheTargets()] () mutable
                 {
                     cacheCleaner.clear(entries, paths, data.shuttingDown);
                     // The prefix is smaller and the drive has more space now
                     auto usage = cacheCleaner.usage(targets.channels, targets.prefixes, data.shuttingDown);
                     queue.post(
                         [this, entries = std::move(entries), usage = std::move(usage)]
                         {
                             data.caches.entries = entries;
                             data.caches.usage = usage;
                             data.caches.busy = false;
                             publish();
                         });
                 });
    }

    // Known channels in display order, then whatever else the sources list, with their folders
    std::vector<std::pair<std::string, std::filesystem::path>> channelFolderTargets () const
    {
        std::vector<std::string> names = Protocol::CHANNEL_NAMES;
        for(const auto& [name, channel] : data.channels)
            if(std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
        std::vector<std::pair<std::string, std::filesystem::path>> targets;
        for(const auto& name : names)
            if(auto it = data.channels.find(name); it != data.channels.end()) targets.emplace_back(name, it->second.installPath);
        return targets;
    }

    // Runs in the channel job: sizes of the channel folders, and what a copy of LIVE needs
    Protocol::ChannelFolders scanChannelFolders (const std::vector<std::pair<std::string, std::filesystem::path>>& targets,
                                                 const std::filesystem::path& rsiLauncherPath) const
    {
        using Manager = ChannelFolderManager;
        auto stopped = [this] { return data.shuttingDown.load(); };
        Protocol::ChannelFolders result;
        result.scanned = true;
        std::filesystem::path live;
        for(const auto& [name, path] : targets)
            if(name == "LIVE") live = path;
        std::error_code ec;
        auto library = live.empty() ? std::nullopt : Manager::libraryOf(live, "LIVE");
        bool liveThere = library && std::filesystem::is_directory(live, ec);
        if(liveThere)
        {
            auto plan = Manager::plan(live, stopped);
            result.copyBytes = plan.bytes;
            result.reflink = Manager::canReflink(live, plan, *library);
            if(auto space = std::filesystem::space(*library, ec); !ec) result.freeBytes = static_cast<std::int64_t>(space.available);
        }
        for(const auto& [name, path] : targets)
        {
            Protocol::ChannelFolder folder{name};
            bool creatable = std::find(Manager::CREATABLE.begin(), Manager::CREATABLE.end(), name) != Manager::CREATABLE.end();
            auto target = library ? *library / name : std::filesystem::path();
            // Set up elsewhere already: only a copy into an empty or missing folder replaces that
            folder.canCreate = liveThere && creatable && Manager::isFreeTarget(target) &&
                               (path.empty() || path.lexically_normal() == target.lexically_normal() || Manager::isFreeTarget(path));
            auto shown = folder.canCreate || (path.empty() && creatable) ? target : path;
            folder.path = shown.string();
            folder.exists = !shown.empty() && std::filesystem::is_directory(shown, ec);
            if(folder.exists) folder.bytes = Manager::size(shown, stopped);
            if(folder.exists && !path.empty())
            {
                std::vector<std::filesystem::path> keep{rsiLauncherPath};
                for(const auto& [other, otherPath] : targets)
                    if(other != name) keep.push_back(otherPath);
                folder.canRemove = Manager::whyNotRemovable(path, name, keep).empty();
            }
            result.folders.push_back(std::move(folder));
        }
        return result;
    }

    // After a copy or removal: the record and settings described the folder that is gone or was replaced
    void resetChannelFolder (const std::string& name, const std::filesystem::path& installPath)
    {
        auto& channel = data.channels[name];
        // What the player chose for the channel stays; what belongs to the old folder goes
        Database::ChannelData fresh;
        fresh.language = channel.language;
        fresh.custom = channel.custom;
        fresh.textOverrides = channel.textOverrides;
        fresh.notifications = channel.notifications;
        fresh.installPath = installPath;
        channel = fresh;
    }

    // Ends a channel job: the new scan, and the result of the copy or removal
    void finishChannelJob (Protocol::ChannelFolders scan, const std::string& result, const std::string& channel)
    {
        data.channelFolders = std::move(scan);
        data.channelFolders.result = result;
        data.channelFolders.resultChannel = channel;
        saveSettings();
        publish();
    }

    // Refuses a CreateChannel or RemoveChannel; the dialog shows why
    void refuseChannelCommand (const std::string& command, const std::string& channel, const std::string& why)
    {
        LOG_INFO(lg) << command << " - " << channel << " refused: " << why;
        data.channelFolders.result = why;
        data.channelFolders.resultChannel = channel;
    }

    void handle (const Protocol::ScanChannelFolders&)
    {
        if(data.channelFolders.busy) return;
        data.channelFolders.busy = true;
        startJob(channelJob,
                 [this, targets = channelFolderTargets(), rsiLauncherPath = data.rsiLauncherPath]
                 {
                     auto scan = scanChannelFolders(targets, rsiLauncherPath);
                     queue.post(
                         [this, scan = std::move(scan)]
                         {
                             // A new scan starts without the result of an earlier copy or removal
                             data.channelFolders = scan;
                             publish();
                         });
                 });
    }

    // Star Citizen or the RSI Launcher runs, or an update writes into the channel folders
    std::string channelFoldersBlocked () const
    {
        if(data.gameProcess != Database::GameProcess::None || data.game == Protocol::GameStart::Starting) return "gameRunning";
        if(data.update == Protocol::UpdateStatus::Running) return "updateRunning";
        return "";
    }

    void handle (const Protocol::CreateChannel& command)
    {
        using Manager = ChannelFolderManager;
        if(data.channelFolders.busy) return;
        const std::string name = command.channel;
        if(std::find(Manager::CREATABLE.begin(), Manager::CREATABLE.end(), name) == Manager::CREATABLE.end())
            return refuseChannelCommand("createChannel", name, "notAllowed");
        if(auto why = channelFoldersBlocked(); !why.empty()) return refuseChannelCommand("createChannel", name, why);
        auto live = data.channels["LIVE"].installPath;
        auto library = live.empty() ? std::nullopt : Manager::libraryOf(live, "LIVE");
        std::error_code ec;
        if(!library || !std::filesystem::is_directory(live, ec)) return refuseChannelCommand("createChannel", name, "notAllowed");
        auto target = *library / name;
        auto configured = data.channels[name].installPath;
        if(!Manager::isFreeTarget(target) ||
           (!configured.empty() && configured.lexically_normal() != target.lexically_normal() && !Manager::isFreeTarget(configured)))
            return refuseChannelCommand("createChannel", name, "exists");

        data.cancelChannelCopy = false;
        data.channelCopyStoppedByGame = false;
        data.channelFolders.busy = true;
        data.channelFolders.operation = "copy";
        data.channelFolders.channel = name;
        data.channelFolders.progress = 0;
        data.channelFolders.result.clear();
        data.channelFolders.resultChannel = name;
        startJob(channelJob,
                 [this, name, live, target, targets = channelFolderTargets(), rsiLauncherPath = data.rsiLauncherPath] () mutable
                 {
                     auto stopped = [this] { return data.cancelChannelCopy || data.shuttingDown; };
                     auto plan = Manager::plan(live, stopped);
                     bool reflink = Manager::canReflink(live, plan, target.parent_path());
                     std::error_code ec;
                     auto space = std::filesystem::space(target.parent_path(), ec);
                     std::string result;
                     if(stopped())
                         result = "cancelled";
                     else if(!Manager::enoughSpace(plan.bytes, ec ? -1 : static_cast<std::int64_t>(space.available), reflink))
                         result = "noSpace";
                     else
                     {
                         // Whole percents are enough for the dialog and keep the state updates few
                         int lastPercent = -1;
                         result = channelFolderManager.copy(
                             live, plan, target,
                             [this, &lastPercent] (std::uint64_t done, std::uint64_t total)
                             {
                                 int percent = total ? static_cast<int>(done * 100 / total) : 100;
                                 if(percent == lastPercent) return;
                                 lastPercent = percent;
                                 queue.post(
                                     [this, percent]
                                     {
                                         data.channelFolders.progress = percent / 100.0;
                                         publish();
                                     });
                             },
                             stopped);
                     }
                     for(auto& [channel, path] : targets)
                         if(channel == name && result == "created") path = target;
                     auto scan = scanChannelFolders(targets, rsiLauncherPath);
                     queue.post(
                         [this, scan = std::move(scan), result, name, target] () mutable
                         {
                             if(result == "created") resetChannelFolder(name, target);
                             if(result == "cancelled" && data.channelCopyStoppedByGame) result = "gameRunning";
                             finishChannelJob(std::move(scan), result, name);
                         });
                 });
    }

    void handle (const Protocol::CancelChannelCopy&)
    {
        if(data.channelFolders.operation == "copy") data.cancelChannelCopy = true;
    }

    void handle (const Protocol::RemoveChannel& command)
    {
        if(data.channelFolders.busy) return;
        const std::string name = command.channel;
        auto* channel = findChannel(name);
        if(!channel) return;
        if(name == "LIVE") return refuseChannelCommand("removeChannel", name, "live");
        if(auto why = channelFoldersBlocked(); !why.empty()) return refuseChannelCommand("removeChannel", name, why);
        if(channel->installPath.empty()) return refuseChannelCommand("removeChannel", name, "notFound");
        std::vector<std::filesystem::path> keep{data.rsiLauncherPath};
        for(const auto& [other, otherChannel] : data.channels)
            if(other != name) keep.push_back(otherChannel.installPath);
        if(auto why = ChannelFolderManager::whyNotRemovable(channel->installPath, name, keep); !why.empty())
            return refuseChannelCommand("removeChannel", name, why);

        data.channelFolders.busy = true;
        data.channelFolders.operation = "remove";
        data.channelFolders.channel = name;
        data.channelFolders.progress = 0;
        data.channelFolders.result.clear();
        data.channelFolders.resultChannel = name;
        startJob(channelJob,
                 [this, name, folder = channel->installPath, targets = channelFolderTargets(), rsiLauncherPath = data.rsiLauncherPath] () mutable
                 {
                     auto result = channelFolderManager.remove(folder);
                     for(auto& [other, path] : targets)
                         if(other == name && result == "removed") path.clear();
                     auto scan = scanChannelFolders(targets, rsiLauncherPath);
                     queue.post(
                         [this, scan = std::move(scan), result, name] () mutable
                         {
                             if(result == "removed") resetChannelFolder(name, {});
                             finishChannelJob(std::move(scan), result, name);
                         });
                 });
    }

    // Copies what the checks need, so they can run on their own thread
    Diagnostics::Input diagnosticsInput () const
    {
        Diagnostics::Input input;
        input.version = data.selfUpdate.currentVersion;
        input.catalogueLoaded = !data.languages.empty();
        input.rsiLauncherPath = data.rsiLauncherPath;
        for(const auto& [name, channel] : data.channels)
        {
            if(channel.installPath.empty()) continue;
            std::string folder;
            if(channel.language != Protocol::ENGLISH)
            {
                auto language = languageFor(name, channel.language);
                folder = language ? language->folder : channel.installed.folder;
                if(language && language->urls.contains(name))
                    for(const auto& url : language->urls.at(name)) input.servers.push_back({"translationServer", name, url});
            }
            input.channels.push_back({name, channel.installPath, folder, nlohmann::json(channelStatus(name, channel)).get<std::string>()});
        }
        // The hosts the launcher downloads from besides the translations: item values and its own releases
        input.servers.push_back({"wikiApi", "", WikiApiClient::probeUrl()});
        input.servers.push_back({"github", "", LanguageCatalogParser::languagesUrl()});
        // The player's own texts stay on this computer, also when the report is shared
        auto settings = nlohmann::json(settingsFile());
        TextOverrides::hideIn(settings["channels"], "textOverrides");
        input.settings = settings.dump(2) + "\n";
        return input;
    }

    // saveReport: also writes the ZIP
    void runDiagnostics (bool saveReport)
    {
        if(data.diagnostics.busy) return;
        data.diagnostics.busy = true;
        data.diagnostics.reportPath.clear();
        data.diagnostics.error.clear();
        startJob(diagnosticsJob,
                 [this, input = diagnosticsInput(), saveReport] () mutable
                 {
                     input.installType = SelfUpdateManager::detectInstallation().type;
                     auto checks = diagnostics.run(input);
                     std::optional<std::filesystem::path> report;
                     if(saveReport) report = diagnostics.writeReport(input, checks, Diagnostics::reportFolder());
                     queue.post(
                         [this, checks = std::move(checks), report, saveReport]
                         {
                             data.diagnostics.checks = checks;
                             data.diagnostics.busy = false;
                             if(report) data.diagnostics.reportPath = report->string();
                             if(saveReport && !report) data.diagnostics.error = "cannot write the report";
                             publish();
                         });
                 });
    }

    void handle (const Protocol::RunDiagnostics&) { runDiagnostics(false); }
    void handle (const Protocol::SaveReport&) { runDiagnostics(true); }

    // Runs a backup job; `work` returns the result text, the list is read again afterwards
    void backupJobFor (const std::string& channel, std::function<std::string()> work)
    {
        data.backups.busy = true;
        data.backups.result.clear();
        data.backups.resultChannel = channel;
        startJob(backupJob,
                 [this, work = std::move(work)]
                 {
                     std::string result = work ? work() : "";
                     auto entries = profileBackup.list();
                     queue.post(
                         [this, result, entries]
                         {
                             data.backups.busy = false;
                             data.backups.result = result;
                             data.backups.entries = entries;
                             // A restored user.cfg may select another language than the one installed
                             if(result == "restored") checkChannels();
                             publish();
                         });
                 });
    }

    // Writes the settings into the channel's user.cfg; false and settingsError set if they were refused
    bool applyGameSettings (Database::ChannelData& channel, const Protocol::GameSettings& settings)
    {
        channel.settingsError.clear();
        std::string error;
        auto lines = GameSettings::linesOf(settings, error);
        if(!lines)
        {
            channel.settingsError = error;
            return false;
        }
        if(channel.installPath.empty())
        {
            channel.settingsError = "no game folder";
            return false;
        }
        auto keys = GameSettings::apply(channel.installPath / "user.cfg", *lines, channel.managedKeys);
        if(!keys)
        {
            channel.settingsError = "cannot write user.cfg";
            return false;
        }
        channel.gameSettings = settings;
        channel.managedKeys = *keys;
        channel.settingsWritten = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        channel.settingsChecked = false;
        channel.ignoredSettings.clear();
        applyGraphicsApi(channel);
        return true;
    }

    void handle (const Protocol::SetGameSettings& command)
    {
        if(auto* channel = findChannel(command.channel)) applyGameSettings(*channel, command.settings);
    }

    void handle (const Protocol::CopyLiveSettings& command)
    {
        auto* channel = findChannel(command.channel);
        auto live = data.channels.find("LIVE");
        if(!channel || command.channel == "LIVE" || live == data.channels.end()) return;
        // The backup job writes the same backups, an update the same user.cfg
        if(data.backups.busy || data.liveSettings.busy || data.update == Protocol::UpdateStatus::Running)
        {
            LOG_DEBUG(lg) << "copyLiveSettings - a backup, a copy or an update is running";
            return;
        }
        channel->liveSettingsAnswered = true;
        channel->liveSettingsOffer = false;
        data.liveSettings = {.channel = command.channel};
        // The game rewrites these files while it runs and when it quits
        if(gamePlaying())
        {
            data.liveSettings.result = "Star Citizen is running";
            return;
        }
        std::error_code ec;
        const auto& from = live->second.installPath;
        const auto& to = channel->installPath;
        if(from.empty() || to.empty() || !std::filesystem::is_directory(from, ec) || !std::filesystem::is_directory(to, ec) ||
           std::filesystem::equivalent(from, to, ec))
        {
            data.liveSettings.result = "no game folder";
            return;
        }

        data.liveSettings.busy = true;
        data.backups.busy = true;
        startJob(backupJob,
                 [this, command, from, to, version = data.selfUpdate.currentVersion, settings = settingsText(settingsFile())]
                 {
                     // What is replaced can be restored from the profile backups
                     profileBackup.create(command.channel, to, version, settings);
                     std::optional<int> copied = 0;
                     if(command.profile) copied = ProfileBackup::copyClientFiles(from, to);
                     auto entries = profileBackup.list();
                     queue.post([this, command, copied, entries] { finishLiveSettings(command, copied, entries); });
                 });
    }

    // On the backend thread, after the backup and the copied files: the settings kept by the launcher itself
    void finishLiveSettings (const Protocol::CopyLiveSettings& command, std::optional<int> copied, const std::vector<Protocol::BackupEntry>& entries)
    {
        data.backups.busy = false;
        data.backups.entries = entries;
        data.liveSettings.busy = false;
        data.liveSettings.files = copied.value_or(0);
        data.liveSettings.result = copied ? "copied" : "cannot write";
        auto* channel = findChannel(command.channel);
        const auto& live = data.channels["LIVE"];
        // A failed copy leaves the rest as it was
        if(channel && copied && command.gameSettings && !applyGameSettings(*channel, live.gameSettings)) data.liveSettings.result = "cannot write";
        bool install = false;
        auto language = liveLanguageFor(command.channel);
        if(channel && data.liveSettings.result == "copied" && command.language && language && channel->language != *language)
        {
            handle(Protocol::SetLanguage{command.channel, *language});
            install = true;
        }
        LOG_INFO(lg) << "copyLiveSettings - " << command.channel << ": " << data.liveSettings.result << ", " << data.liveSettings.files
                     << " profile files";
        saveSettings();
        if(install) handle(Protocol::StartUpdate{.channels = {command.channel}, .allowGameStart = false});
        publish();
    }

    void handle (const Protocol::DismissLiveSettings& command)
    {
        if(auto* channel = findChannel(command.channel))
        {
            channel->liveSettingsAnswered = true;
            channel->liveSettingsOffer = false;
        }
    }

    void handle (const Protocol::SetTextOverrides& command)
    {
        auto* channel = findChannel(command.channel);
        if(!channel) return;
        channel->overridesError.clear();
        std::string error;
        if(!TextOverrides::parse(command.lines, error))
        {
            channel->overridesError = error;
            return;
        }
        channel->textOverrides = command.lines;
        // An installed translation gets them right away; otherwise, or while an update or the game runs, the
        // channel shows an update and they follow with it
        bool installed = !channel->installPath.empty() && channel->language != Protocol::ENGLISH && channel->installed.language == channel->language;
        if(installed && TextOverrides::signatureOf(channel->textOverrides) != channel->installed.textOverrides)
            handle(Protocol::StartUpdate{.channels = {command.channel}, .allowGameStart = false});
    }

    void handle (const Protocol::LoadBackups&)
    {
        if(!data.backups.busy) backupJobFor("", nullptr);
    }

    void handle (const Protocol::CreateBackup& command)
    {
        auto* channel = findChannel(command.channel);
        if(!channel || channel->installPath.empty() || data.backups.busy) return;
        backupJobFor(command.channel, [this, name = command.channel, path = channel->installPath, version = data.selfUpdate.currentVersion,
                                       settings = settingsText(settingsFile())]
                     { return profileBackup.create(name, path, version, settings) ? std::string("created") : std::string("nothing to back up"); });
    }

    void handle (const Protocol::CompareBackup& command)
    {
        auto* channel = findChannel(command.channel);
        if(!channel || data.backups.busy) return;
        data.backups.busy = true;
        data.backups.comparison = {.channel = command.channel, .name = command.backup, .busy = true};
        startJob(backupJob,
                 [this, name = command.channel, backup = command.backup, path = channel->installPath, current = settingsFile()]
                 {
                     Protocol::BackupComparison comparison{.channel = name, .name = backup};
                     ProfileBackup::Comparison found;
                     if(auto error = profileBackup.compare(name, backup, path, found))
                         comparison.error = *error;
                     else
                     {
                         comparison.files = found.files;
                         comparison.unchanged = found.unchanged;
                         comparison.hasSettings = found.settings.has_value();
                         // Compared as they would be applied, so a mere difference in layout or bookkeeping is no change
                         auto file = found.settings ? SettingsJsonParser::parse(*found.settings) : std::nullopt;
                         if(file && nlohmann::json(restoredSettings(*file, current, name)) == nlohmann::json(current))
                             ++comparison.unchanged;
                         else if(file)
                             comparison.files.push_back({ProfileBackup::SETTINGS_FILE, "changed"});
                         // A backup may come from someone else; whatever it would run must be shown before it is restored
                         if(file)
                             for(const auto& program : file->programs)
                             {
                                 bool startsNow = std::any_of(current.programs.begin(), current.programs.end(),
                                                              [&] (const auto& p) { return p.enabled && p.command == program.command; });
                                 if(program.enabled && !startsNow) comparison.programs.push_back(program.command);
                             }
                     }
                     auto entries = profileBackup.list();
                     queue.post(
                         [this, comparison, entries]
                         {
                             data.backups.busy = false;
                             data.backups.entries = entries;
                             data.backups.comparison = comparison;
                             publish();
                         });
                 });
    }

    void handle (const Protocol::RestoreBackup& command)
    {
        auto* channel = findChannel(command.channel);
        if(!channel || channel->installPath.empty() || data.backups.busy) return;
        // The game rewrites these files while it runs and when it quits
        if(gamePlaying())
        {
            data.backups.result = "Star Citizen is running";
            data.backups.resultChannel = command.channel;
            return;
        }
        data.backups.comparison = {};
        backupJobFor(command.channel,
                     [this, name = command.channel, backup = command.backup, path = channel->installPath, version = data.selfUpdate.currentVersion,
                      withSettings = command.settings, current = settingsText(settingsFile())]
                     {
                         std::optional<std::string> settings;
                         if(auto error = profileBackup.restore(name, backup, path, version, current, withSettings ? &settings : nullptr))
                             return *error;
                         // Posted before the result, so the published state already holds the restored settings
                         if(settings) queue.post([this, name, text = *settings] { applyRestoredSettings(name, text); });
                         return std::string("restored");
                     });
    }

    void handle (const Protocol::SetPrograms& command)
    {
        data.programs.clear();
        for(auto program : command.programs)
        {
            auto first = program.command.find_first_not_of(" \t");
            if(first == std::string::npos) continue;
            program.command = program.command.substr(first, program.command.find_last_not_of(" \t") - first + 1);
            data.programs.push_back(std::move(program));
        }
        data.failedPrograms.clear();
    }

    // Only the code is checked; the window falls back to English for a language it does not ship
    void handle (const Protocol::SetInterfaceLanguage& command)
    {
        static const std::regex code("[a-z]{2,3}(_[A-Z]{2})?");
        if(command.language.empty() || std::regex_match(command.language, code)) data.interfaceLanguage = command.language;
    }

    void handle (const Protocol::FinishSetup&) { data.setupDone = true; }

    void handle (const Protocol::LoadStatistics&)
    {
        if(data.statistics.busy) return;
        std::vector<std::filesystem::path> folders;
        for(const auto& [name, channel] : data.channels)
            if(!channel.installPath.empty()) folders.push_back(channel.installPath);
        data.statistics.busy = true;
        // The running game's Game.log is not a finished session yet
        startJob(statisticsJob,
                 [this, folders, logs = GameStatistics::logsOf(folders, gamePlaying())]
                 {
                     auto stats = gameStatistics.collect(logs, data.shuttingDown);
                     std::error_code ec;
                     if(!folders.empty())
                         if(auto space = std::filesystem::space(folders.front(), ec); !ec)
                             stats.diskFreeBytes = static_cast<std::int64_t>(space.available);
                     queue.post(
                         [this, stats]
                         {
                             data.statistics = stats;
                             data.statistics.loaded = true;
                             publish();
                         });
                 });
    }

    void handle (const Protocol::SetDashboardTiles& command)
    {
        std::vector<std::string> tiles;
        for(const auto& tile : command.tiles)
            if(tiles.size() < Protocol::MAX_DASHBOARD_TILES && std::find(tiles.begin(), tiles.end(), tile) == tiles.end() &&
               std::find(Protocol::DASHBOARD_TILES.begin(), Protocol::DASHBOARD_TILES.end(), tile) != Protocol::DASHBOARD_TILES.end())
                tiles.push_back(tile);
        data.dashboardTiles = tiles;
    }

    void handle (const Protocol::SaveStatisticsReport& command)
    {
        data.statistics.reportPath.clear();
        data.statistics.error.clear();
        char stamp[32];
        std::time_t now = std::time(nullptr);
        std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", std::localtime(&now));
        std::string kind = command.kind == "system-info" ? "system-info" : "statistics";
        auto file = Diagnostics::reportFolder() / ("sc-" + kind + "-" + std::string(stamp) + ".html");
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << command.html;
        if(out.flush())
            data.statistics.reportPath = file.string();
        else
            data.statistics.error = "cannot write the report";
    }

    void handle (const Protocol::LoadTranslationChanges& command)
    {
        const auto* channel = findChannel(command.channel);
        if(!channel) return;
        // One request at a time; the last channel asked for meanwhile follows
        if(data.translationChanges.busy)
        {
            data.pendingChangesChannel = command.channel;
            return;
        }
        const auto* language = findLanguage(channel->language);
        data.translationChanges = {command.channel, channel->language, language ? language->repository : ""};
        if(!language || language->repository.empty())
        {
            data.translationChanges.loaded = true;
            return;
        }

        // The commits of the channel's own file, if it comes from the repository's files
        std::optional<GitHubRepository::File> file;
        if(auto urls = language->urls.find(command.channel); urls != language->urls.end())
            for(const auto& url : urls->second)
                if((file = GitHubRepository::fileOf(url, language->repository))) break;
        // Only what an update would bring is pending; an up-to-date copy has everything that was published
        std::optional<std::int64_t> installedAt;
        if(channelStatus(command.channel, *channel) == Protocol::ChannelStatus::UpdateAvailable && channel->installed.language == channel->language)
        {
            std::error_code ec;
            auto modified = std::filesystem::last_write_time(UpdateManager::translationFile(channel->installPath, channel->installed.folder), ec);
            if(!ec)
                installedAt = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::file_clock::to_sys(modified).time_since_epoch()).count();
        }

        data.translationChanges.busy = true;
        startJob(changesJob,
                 [this, repository = language->repository, file, installedAt, name = command.channel, code = channel->language]
                 {
                     auto result = translationChanges.load(repository, file, installedAt);
                     queue.post(
                         [this, result, name, code]
                         {
                             data.translationChanges = result;
                             data.translationChanges.channel = name;
                             data.translationChanges.language = code;
                             if(auto next = std::exchange(data.pendingChangesChannel, ""); !next.empty())
                                 handle(Protocol::LoadTranslationChanges{next});
                             publish();
                         });
                 });
    }

    void handle (const Protocol::SetTheme& command)
    {
        if(command.theme.empty() || command.theme == "dark" || command.theme == "light") data.theme = command.theme;
    }

    void handle (const Protocol::DismissWhatsNew&)
    {
        if(data.whatsNew.version.empty()) return;
        data.lastSeenVersion = data.whatsNew.version;
        data.whatsNew = {};
    }

   public:
    // The callback is called on the backend thread
    // version: of this launcher, compared with the published releases
    BackEnd (StateCallback stateCallback, std::string version)
        : lg("BackEnd")
        , settingsJsonParser(PATHS::JSON_FILES::SETTINGS_USER)
        , updateManager(data.shuttingDown)
        , itemValues(data.shuttingDown)
        , selfUpdateManager(data.shuttingDown, updateSigningKey())
        , translationChanges(data.shuttingDown)
        , stateCallback(std::move(stateCallback))
    {
        data.selfUpdate.currentVersion = std::move(version);
        // Settings first, so the GUI can show them while the language list is still downloading
        queue.post(
            [this]
            {
                loadSettings();
                watchGame();
                publish();
                loadLanguages();
                if(data.options.checkLauncherUpdatesAtStart) handle(Protocol::CheckForUpdate{});
            });
        LOG_DEBUG(lg) << "instanziated";
    }

    ~BackEnd ()
    {
        data.shuttingDown = true;
        // Runs the commands still waiting, then no one starts new jobs
        queue.stop();
        for(auto* job : {&languagesJob, &updateJob, &searchJob, &versionCheckJob, &selfUpdateJob, &gameJob, &gameWatchJob, &checkTimerJob,
                         &whatsNewJob, &cacheJob, &channelJob, &diagnosticsJob, &backupJob, &statisticsJob, &changesJob})
            if(job->joinable()) job->join();
        LOG_DEBUG(lg) << "destructed";
    }

#ifdef SC_TESTING
    // Test builds only: one cycle of the hourly background check right away, as the timer runs it
    void checkNow ()
    {
        queue.post([this] { checkChannels(); });
    }
#endif

    // Thread safe, returns immediately
    void execute (Protocol::Command command)
    {
        queue.post(
            [this, command = std::move(command)]
            {
                LOG_DEBUG(lg) << "execute() - " << Protocol::toString(command);
                std::visit([this] (const auto& c) { handle(c); }, command);
                ++data.handledCommands;
                saveSettings();
                publish();
            });
    }
};
