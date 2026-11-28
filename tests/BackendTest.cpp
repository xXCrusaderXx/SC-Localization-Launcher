#include <QProcess>
#include <QTemporaryDir>
#include <QTest>
#include <algorithm>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>

#include "TestSupport.hpp"
#include "UpdateSigningKey.hpp"
#include "backend/BackEnd.hpp"
#include "logging/logging.h"

using Protocol::ChannelStatus;
using Protocol::GameStart;
using Protocol::UpdateStatus;
using Codes = std::vector<std::string>;

// Drives BackEnd through its commands and checks the published states and the files it writes
class BackendTest : public QObject
{
    Q_OBJECT

   private:
    TestServer server{fixtureFiles()};
    std::unique_ptr<BackEnd> backEnd;
    std::mutex mutex;
    std::vector<Protocol::State> states;
    // The tests run without PATH so nothing real is started; restored after tests that need bash
    QByteArray testPath = qgetenv("PATH");

    static Protocol::Channel channel (const Protocol::State& state, const std::string& name)
    {
        auto it = std::find_if(state.channels.begin(), state.channels.end(), [&] (const auto& c) { return c.name == name; });
        return it != state.channels.end() ? *it : Protocol::Channel{};
    }

    static Codes languageCodes (const Protocol::State& state)
    {
        Codes codes;
        for(const auto& language : state.languages) codes.push_back(language.code);
        return codes;
    }

    size_t published ()
    {
        std::lock_guard lock(mutex);
        return states.size();
    }

    Protocol::State latest ()
    {
        std::lock_guard lock(mutex);
        return states.back();
    }

    // Index of the first state from `from` on that matches
    template <typename Predicate>
    std::optional<size_t> waitForState (Predicate predicate, size_t from = 0, int timeoutMs = 30000)
    {
        std::optional<size_t> found;
        bool matched = QTest::qWaitFor(
            [&]
            {
                std::lock_guard lock(mutex);
                for(size_t i = from; i < states.size() && !found; ++i)
                    if(predicate(states[i])) found = i;
                return found.has_value();
            },
            timeoutMs);
        return matched ? found : std::nullopt;
    }

    bool start ()
    {
        backEnd = std::make_unique<BackEnd>(
            [this] (const Protocol::State& state)
            {
                std::lock_guard lock(mutex);
                states.push_back(state);
            },
            "0.6.0");
        // The language list is loaded in the background, a later state carries it
        return waitForState([] (const auto& s) { return s.languages.size() > 1; }).has_value();
    }

    // Sets a language and waits until the state shows it
    bool setLanguage (const std::string& name, const std::string& code)
    {
        size_t from = published();
        backEnd->execute(Protocol::SetLanguage{name, code});
        return waitForState([&] (const auto& s) { return channel(s, name).language == code; }, from).has_value();
    }

    // Commands run in order, so once this marker shows up, all commands sent before it are done
    bool waitForPreviousCommands ()
    {
        bool value = !latest().options.showUpdateProgress;
        size_t from = published();
        backEnd->execute(Protocol::SetOption{"showUpdateProgress", value});
        return waitForState([&] (const auto& s) { return s.options.showUpdateProgress == value; }, from).has_value();
    }

    // Like closing and opening the launcher again
    bool restart ()
    {
        backEnd.reset();
        {
            std::lock_guard lock(mutex);
            states.clear();
        }
        return start();
    }

    // Installs German into a fresh game folder on LIVE
    bool installGerman (const QTemporaryDir& game)
    {
        if(!start()) return false;
        backEnd->execute(Protocol::SetInstallPath{"LIVE", game.path().toStdString()});
        return setLanguage("LIVE", "de") && runUpdate() == UpdateStatus::Succeeded && channel(latest(), "LIVE").status == ChannelStatus::Installed;
    }

    // Runs one update and returns its final status
    std::optional<UpdateStatus> runUpdate ()
    {
        size_t from = published();
        backEnd->execute(Protocol::StartUpdate{});
        auto running = waitForState([] (const auto& s) { return s.update == UpdateStatus::Running; }, from);
        if(!running) return std::nullopt;
        auto done = waitForState([] (const auto& s) { return s.update != UpdateStatus::Running; }, *running + 1);
        if(!done) return std::nullopt;
        std::lock_guard lock(mutex);
        return states[*done].update;
    }

    TestSigningKey releaseKey;
    // Checks for the launcher update and installs it if it can; returns the final self-update state
    Protocol::SelfUpdate checkAndInstall ()
    {
        using Protocol::SelfUpdateStatus;
        size_t from = published();
        backEnd->execute(Protocol::CheckForUpdate{});
        auto checked = waitForState(
            [] (const auto& s) { return s.selfUpdate.status != SelfUpdateStatus::Checking && s.selfUpdate.status != SelfUpdateStatus::Idle; }, from);
        if(!checked) return {};
        Protocol::SelfUpdate update;
        {
            std::lock_guard lock(mutex);
            update = states[*checked].selfUpdate;
        }
        if(!update.canInstall) return update;

        from = published();
        backEnd->execute(Protocol::InstallUpdate{});
        auto done =
            waitForState([] (const auto& s)
                         { return s.selfUpdate.status == SelfUpdateStatus::Installed || s.selfUpdate.status == SelfUpdateStatus::Error; }, from);
        std::lock_guard lock(mutex);
        return done ? states[*done].selfUpdate : Protocol::SelfUpdate{};
    }

    // An AppImage in a temporary folder that the launcher runs from
    std::filesystem::path fakeAppImage (const QTemporaryDir& dir)
    {
        auto path = std::filesystem::path(dir.path().toStdString()) / "SC-Localization-Launcher.AppImage";
        std::ofstream(path) << "old version";
        qputenv("APPIMAGE", QByteArray::fromStdString(path.string()));
        return path;
    }

    // Fake LUG Helper installation: the Wine prefix holds sc-launch.sh with these commands; returns the RSI Launcher folder
    static std::filesystem::path lugPrefix (const QTemporaryDir& prefix, const std::string& commands)
    {
        auto root = std::filesystem::path(prefix.path().toStdString());
        auto rsiLauncher = root / "drive_c/Program Files/Roberts Space Industries/RSI Launcher";
        std::filesystem::create_directories(rsiLauncher);
        std::ofstream(root / "sc-launch.sh") << "#!/usr/bin/env bash\n" << commands;
        return rsiLauncher;
    }

    // Updates LIVE with "Update & start" and returns how the start of the RSI Launcher ended
    std::optional<GameStart> updateAndStartGame (const std::filesystem::path& rsiLauncher)
    {
        QTemporaryDir game;
        if(!start()) return std::nullopt;
        backEnd->execute(Protocol::SetOption{"launchGameAfterUpdate", true});
        backEnd->execute(Protocol::SetRsiLauncherPath{rsiLauncher.string()});
        backEnd->execute(Protocol::SetInstallPath{"LIVE", game.path().toStdString()});
        if(!setLanguage("LIVE", "de") || runUpdate() != UpdateStatus::Succeeded) return std::nullopt;
        if(!waitForState([] (const auto& s) { return s.game == GameStart::Starting; })) return std::nullopt;
        auto done = waitForState([] (const auto& s) { return s.game != GameStart::Starting && s.game != GameStart::Idle; });
        if(!done) return std::nullopt;
        std::lock_guard lock(mutex);
        return states[*done].game;
    }

    // Watched instead of "RSI Launcher.exe", see watchOwnTestPrograms()
    static std::string fakeRsiLauncher () { return fakeWineProcess(testRsiLauncherProgram()); }

    // A global.ini as the game ships it (byte order mark, CRLF) with a shield and a gun, and the Wiki data for them
    static constexpr const char* ITEM_TRANSLATION =
        "\xEF\xBB\xBFitem_NameSHLD_Test=Holdstrong\r\nitem_DescSHLD_Test=Ein Schild\r\nitem_NameGun_Test=Kanone\r\nother=Text\r\n";

    void serveItemData ()
    {
        server.setFile("/de.ini", ITEM_TRANSLATION);
        nlohmann::json mapping{{"version", 1},
                               {"keys", {{"item_NameSHLD_Test", "u-shield"}, {"item_DescSHLD_Test", "u-shield"}, {"item_NameGun_Test", "u-gun"}}}};
        server.setFile("/item-mapping.json", QByteArray::fromStdString(mapping.dump()));
        auto page = [] (const QByteArray& type) { return "/api/v2/items?filter%5Btype%5D=" + type + "&page%5Bnumber%5D=1&page%5Bsize%5D=200"; };
        auto items = [] (const nlohmann::json& item)
        { return QByteArray::fromStdString(nlohmann::json{{"data", {item}}, {"meta", {{"last_page", 1}}}}.dump()); };
        server.setFile(page("Shield"), items({{"uuid", "u-shield"},
                                              {"type", "Shield"},
                                              {"size", 4},
                                              {"grade", "A"},
                                              {"class", "Military"},
                                              {"shield", {{"max_health", 100000}, {"regen_rate", 19000.5}}}}));
        server.setFile(page("WeaponGun"), items({{"uuid", "u-gun"}, {"type", "WeaponGun"}, {"size", 3}, {"grade", "A"}, {"class", nullptr}}));
    }

    std::string installedItemFile (const QTemporaryDir& game)
    {
        return readFile(std::filesystem::path(game.path().toStdString()) / "data/Localization/german_(germany)/global.ini");
    }

    static constexpr const char* SIGNED_DATA = "0123abcd  SC-Localization-Launcher-9.9.9-x86_64.AppImage\n";
    static constexpr const char* SIGNED_COMMENT = "sc-localization-launcher v9.9.9";

    // Lines of a .minisig file: untrusted comment, signature, trusted comment, global signature
    static QList<QByteArray> sigLines (const std::string& signature) { return QByteArray::fromStdString(signature).split('\n'); }

    static QByteArray withLine (const std::string& signature, int index, const QByteArray& line)
    {
        auto lines = sigLines(signature);
        lines[index] = line;
        return lines.join('\n');
    }

    static QByteArray decodedLine (const std::string& signature, int index) { return QByteArray::fromBase64(sigLines(signature)[index]); }

    // The signature file with line `index` replaced by the base64 of `bytes`
    static QByteArray withDecodedLine (const std::string& signature, int index, const QByteArray& bytes)
    {
        return withLine(signature, index, bytes.toBase64());
    }

    // Serves a languages.json with only these entries
    void serveCatalogue (const nlohmann::json& languages)
    {
        server.setFile("/languages.json", QByteArray::fromStdString(nlohmann::json{{"version", 1}, {"languages", languages}}.dump()));
    }

    // A valid languages.json entry with one URL on one channel
    static nlohmann::json catalogueEntry (const std::string& code, const std::string& name, const std::string& folder, const std::string& channelName)
    {
        return {{"code", code},
                {"name", name},
                {"folder", folder},
                {"source", {{"channels", {{channelName, nlohmann::json::array({"{base}/de.ini"})}}}}},
                {"credit", testCredit()}};
    }

    // The languages of fixtureFiles() that pass the checks
    static Codes fixtureCodes () { return {"en", "de", "de-full", "fr"}; }

    static Codes bundledCodes ()
    {
        auto bundled = nlohmann::json::parse(BUNDLED_LANGUAGES_JSON);
        Codes codes{"en"};
        for(const auto& language : bundled["languages"]) codes.push_back(language["code"]);
        return codes;
    }

    static void writeRawFile (const std::filesystem::path& path, const std::string& text)
    {
        requireTestHome(path);
        std::filesystem::create_directories(path.parent_path());
        std::ofstream(path) << text;
    }

    // The GitHub API of the test project "test-owner/test-ini", as the local server serves it
    static QByteArray releasesPath () { return "/github/repos/test-owner/test-ini/releases?per_page=10"; }
    static QByteArray commitsPath () { return "/github/repos/test-owner/test-ini/commits?path=live%2Fglobal.ini&sha=main&per_page=10"; }

    // Requests of the shared server for this GitHub path and status, e.g. githubRequests(releasesPath(), "304")
    int githubRequests (const QByteArray& path, const QByteArray& status) { return server.requestCount("GET " + path + " " + status); }

    static nlohmann::json commit (const std::string& message, const std::string& date, const std::string& url)
    {
        return {{"html_url", url}, {"commit", {{"message", message}, {"committer", {{"date", date}}}}}};
    }

    // Titles, each with " pending" if it is marked so
    static Codes changeTitles (const Protocol::TranslationChanges& changes)
    {
        Codes titles;
        for(const auto& entry : changes.entries) titles.push_back(entry.title + (entry.pending ? " pending" : ""));
        return titles;
    }

    // Sends LoadTranslationChanges and returns the answer for this channel and language
    std::optional<Protocol::TranslationChanges> loadChanges (const std::string& name, const std::string& language)
    {
        size_t from = published();
        backEnd->execute(Protocol::LoadTranslationChanges{name});
        auto found = waitForState(
            [&] (const auto& s)
            {
                const auto& changes = s.translationChanges;
                return changes.channel == name && changes.language == language && !changes.busy && changes.loaded;
            },
            from, 10000);
        if(!found) return std::nullopt;
        std::lock_guard lock(mutex);
        return states[*found].translationChanges;
    }

   private slots:
    void initTestCase ()
    {
        LoggerFramework::registerLogger(LoggerFramework::createLogger());
        watchOwnTestPrograms();
    }

    void init ()
    {
        qputenv("SC_LANGUAGES_URL", server.url("/languages.json").toUtf8());
        qputenv("SC_RELEASES_URL", server.url("/releases/latest").toUtf8());
        qputenv("SC_ITEM_MAPPING_URL", server.url("/item-mapping.json").toUtf8());
        qputenv("SC_WIKI_API_URL", server.url("/api/v2/").toUtf8());
        qputenv("SC_GITHUB_API_URL", server.url("/github/").toUtf8());
        qputenv("SC_GITHUB_RAW_URL", server.url("/raw/").toUtf8());
        server.setFile("/de.ini", TRANSLATION);
        server.setFile("/releases/latest", fixtureFiles().value("/releases/latest"));
        server.setFile("/languages.json", fixtureFiles().value("/languages.json"));
        server.setFile("/channels.json", fixtureFiles().value("/channels.json"));
        server.failNext("/languages.json", 0, {});
        // No signing key and no AppImage unless a test sets them: the launcher then never installs anything
        qputenv("SC_UPDATE_SIGNING_KEY", "");
        qunsetenv("APPIMAGE");
        resetUserDir();
        std::lock_guard lock(mutex);
        states.clear();
    }

    void cleanup ()
    {
        backEnd.reset();
        qputenv("PATH", testPath);
    }

    void startsWithDefaultsWithoutSettingsFile ()
    {
        QVERIFY(start());
        auto state = latest();

        for(size_t i = 0; i < Protocol::CHANNEL_NAMES.size(); ++i)
        {
            QCOMPARE(state.channels[i].name, Protocol::CHANNEL_NAMES[i]);
            QCOMPARE(state.channels[i].installPath, std::string());
            QCOMPARE(state.channels[i].language, Protocol::ENGLISH);
        }
        QCOMPARE(jsonText(state.options), jsonText(Protocol::Options{}));
        QVERIFY(state.update == UpdateStatus::Idle);
    }

    void quotesTheProgramForTheAutostartEntry_data ()
    {
        QTest::addColumn<QString>("program");
        QTest::addColumn<QString>("exec");
        QTest::newRow("plain") << "/usr/bin/sc-localization-launcher" << "\"/usr/bin/sc-localization-launcher\"";
        QTest::newRow("space") << "/home/a b/SC.AppImage" << "\"/home/a b/SC.AppImage\"";
        QTest::newRow("reserved characters") << "/x/\"$`" << "\"/x/\\\\\"\\\\$\\\\`\"";
        QTest::newRow("backslash") << "/x\\y" << "\"/x\\\\\\\\y\"";
        QTest::newRow("percent") << "/x/100%" << "\"/x/100%%\"";
    }

    void quotesTheProgramForTheAutostartEntry ()
    {
        QFETCH(QString, program);
        QFETCH(QString, exec);
        QCOMPARE(QString::fromStdString(Autostart::quoted(program.toStdString())), exec);
    }

    void startsWithTheSystemWhenSwitchedOn ()
    {
        auto entry = Autostart::entryFile(Autostart::entryFolder());
        std::filesystem::remove(entry);
        QVERIFY(start());
        backEnd->execute(Protocol::SetOption{"startWithSystem", true});
        QVERIFY(waitForPreviousCommands());
        QVERIFY(latest().options.startWithSystem);
        auto program = *Platform::executableFolder() / "sc-localization-launcher";
        QCOMPARE(readFile(entry), Autostart::entry(Autostart::quoted(program.string())));
        QVERIFY(readFile(entry).find("Exec=\"" + program.string() + "\" --autostart\n") != std::string::npos);

        backEnd->execute(Protocol::SetOption{"startWithSystem", false});
        QVERIFY(waitForPreviousCommands());
        QVERIFY(!std::filesystem::exists(entry));
    }

    void autostartEntryFollowsAMovedAppImage ()
    {
        auto entry = Autostart::entryFile(Autostart::entryFolder());
        QVERIFY(start());
        backEnd->execute(Protocol::SetOption{"startWithSystem", true});
        QVERIFY(waitForPreviousCommands());

        // Next start from another place: the window rewrites the entry
        QTemporaryDir dir;
        auto appImage = fakeAppImage(dir);
        QVERIFY(restart());
        backEnd->execute(Protocol::StartBackgroundChecks{});
        QVERIFY(waitForPreviousCommands());
        QVERIFY(readFile(entry).find("Exec=\"" + appImage.string() + "\" --autostart\n") != std::string::npos);
        qunsetenv("APPIMAGE");
        backEnd->execute(Protocol::SetOption{"startWithSystem", false});
        QVERIFY(waitForPreviousCommands());
    }

    void reportsWhenTheAutostartEntryCannotBeWritten ()
    {
        QTemporaryDir dir;
        auto folder = std::filesystem::path(dir.path().toStdString()) / "autostart";
        // A file where the folder should be
        std::ofstream(folder) << "in the way";
        LoggerFramework::LogEx lg("AutostartTest");
        QVERIFY(!Autostart::apply(true, folder, std::string("\"/x\""), lg));
        QVERIFY(!Autostart::apply(true, std::filesystem::path(dir.path().toStdString()) / "free", std::nullopt, lg));
        QVERIFY(Autostart::apply(true, std::filesystem::path(dir.path().toStdString()) / "free", std::string("\"/x\""), lg));
        QVERIFY(Autostart::apply(false, std::filesystem::path(dir.path().toStdString()) / "free", std::nullopt, lg));
        QVERIFY(!std::filesystem::exists(std::filesystem::path(dir.path().toStdString()) / "free" / (Autostart::APP_ID + ".desktop")));
    }

    void migratesSettingsOfTheFormerLauncher ()
    {
        writeSettingsFile(legacySettings("/games/LIVE", "deVoll", true), PATHS::JSON_FILES::SETTINGS_LEGACY);
        QVERIFY(start());
        auto state = latest();

        QCOMPARE(channel(state, "LIVE").installPath, std::string("/games/LIVE"));
        QCOMPARE(channel(state, "LIVE").language, std::string("de-full"));
        QVERIFY(state.options.launchGameAfterUpdate);
        QCOMPARE(state.rsiLauncherPath, std::string("/nonexistent/RSI Launcher"));

        // Written to the new location in the new format right away; the old file stays untouched
        auto file = readSettingsFile();
        QVERIFY(!file.contains("settings"));
        QCOMPARE(jsonText(file["channels"]["LIVE"]["language"]), jsonText("de-full"));
        QCOMPARE(jsonText(file["options"]["launchGameAfterUpdate"]), jsonText(true));
        QVERIFY(std::filesystem::exists(PATHS::JSON_FILES::SETTINGS_LEGACY));
    }

    void fallsBackWhenSettingsCannotBeRead_data ()
    {
        QTest::addColumn<QByteArray>("content");

        QTest::newRow("not JSON") << QByteArray("{broken");
        QTest::newRow("cut off") << QByteArray("{\"channels\": {");
        QTest::newRow("top level is an array") << QByteArray("[1, 2]");
        QTest::newRow("install path is a number") << QByteArray("{\"channels\": {\"LIVE\": {\"installPath\": 5}}}");
        QTest::newRow("options are text") << QByteArray("{\"options\": \"yes\"}");
    }

    void fallsBackWhenSettingsCannotBeRead ()
    {
        QFETCH(QByteArray, content);
        writeRawFile(settingsFilePath(), content.toStdString());
        QVERIFY(start());
        auto state = latest();

        QCOMPARE(channel(state, "LIVE").installPath, std::string());
        QCOMPARE(channel(state, "LIVE").language, Protocol::ENGLISH);
        QCOMPARE(jsonText(state.options), jsonText(Protocol::Options{}));

        // The broken file is replaced by a valid one
        QVERIFY(waitForPreviousCommands());
        auto file = readSettingsFile();
        QVERIFY(file.is_object());
        QVERIFY(file.contains("channels"));
    }

    void brokenSettingsFallBackToTheFormerLauncher ()
    {
        writeRawFile(settingsFilePath(), "{broken");
        writeSettingsFile(legacySettings("/games/LIVE", "deVoll", true), PATHS::JSON_FILES::SETTINGS_LEGACY);
        QVERIFY(start());
        auto state = latest();

        QCOMPARE(channel(state, "LIVE").installPath, std::string("/games/LIVE"));
        QCOMPARE(channel(state, "LIVE").language, std::string("de-full"));
        QVERIFY(state.options.launchGameAfterUpdate);
    }

    void keepsTheSettingsWhenTheyCannotBeSaved ()
    {
        writeSettingsFile({{"channels", {{"LIVE", {{"installPath", "/games/LIVE"}}}}}});
        const std::string before = readFile(settingsFilePath());
        // save() writes settings.json.tmp first; a folder of that name makes the write fail
        auto tmpFile = settingsFilePath();
        tmpFile += ".tmp";
        requireTestHome(tmpFile);
        std::filesystem::create_directories(tmpFile);

        QTemporaryDir game;
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", game.path().toStdString()});
        QVERIFY(waitForPreviousCommands());
        QCOMPARE(readFile(settingsFilePath()), before);
        QCOMPARE(channel(latest(), "LIVE").installPath, game.path().toStdString());

        // Every command saves, so the next one writes the new path once saving works again
        std::filesystem::remove(tmpFile);
        QVERIFY(waitForPreviousCommands());
        QCOMPARE(jsonText(readSettingsFile()["channels"]["LIVE"]["installPath"]), jsonText(game.path().toStdString()));
    }

    void offersOnlyWhatTheSourcesProvide ()
    {
        QVERIFY(start());
        auto state = latest();

        // Invalid entries (unsafe folder, plain HTTP, duplicate code, no credit) are dropped
        QCOMPARE(languageCodes(state), (Codes{"en", "de", "de-full", "fr"}));
        // Every translation carries its credit, English as the original text has none
        QCOMPARE(state.languages[0].credit.project, std::string());
        for(size_t i = 1; i < state.languages.size(); ++i) QCOMPARE(jsonText(state.languages[i].credit), jsonText(testCredit()));
        QCOMPARE(channel(state, "LIVE").availableLanguages, (Codes{"en", "de", "de-full", "fr"}));
        QCOMPARE(channel(state, "PTU").availableLanguages, Codes{"en"});
        QCOMPARE(channel(state, "EPTU").availableLanguages, (Codes{"en", "fr"}));
        QCOMPARE(channel(state, "TECH-PREVIEW").availableLanguages, (Codes{"en", "de"}));
        QVERIFY(std::none_of(state.channels.begin(), state.channels.end(), [] (const auto& c) { return c.name == "TECH-PREV"; }));
    }

    void usesBuiltInListWithoutNetwork ()
    {
        qputenv("SC_LANGUAGES_URL", server.url("/does-not-exist.json").toUtf8());
        QVERIFY(start());

        auto bundled = nlohmann::json::parse(BUNDLED_LANGUAGES_JSON);
        Codes expected{"en"};
        for(const auto& language : bundled["languages"]) expected.push_back(language["code"]);
        QCOMPARE(languageCodes(latest()), expected);
    }

    // Each row is a JSON merge patch on a valid entry "bad" that offers PTU only
    void ignoresInvalidCatalogueEntries_data ()
    {
        QTest::addColumn<QByteArray>("patch");
        QTest::addColumn<bool>("accepted");

        QTest::newRow("control") << QByteArray("{}") << true;
        // No raw string literals in this file: moc reads them as plain strings, and the "//" of a URL inside one hid all test slots from it
        QTest::newRow("channelList over plain HTTP")
            << QByteArray("{\"source\": {\"channels\": null, \"channelList\": \"http://example.com/channels.json\", \"server\": \"server1\"}}")
            << false;
        QTest::newRow("channelList without server")
            << QByteArray("{\"source\": {\"channels\": null, \"channelList\": \"{base}/channels.json\"}}") << false;
        QTest::newRow("channelList with empty server")
            << QByteArray("{\"source\": {\"channels\": null, \"channelList\": \"{base}/channels.json\", \"server\": \"\"}}") << false;
        QTest::newRow("folder ..") << QByteArray("{\"folder\": \"..\"}") << false;
        QTest::newRow("folder with slash") << QByteArray("{\"folder\": \"a/b\"}") << false;
        QTest::newRow("absolute folder") << QByteArray("{\"folder\": \"/tmp/evil\"}") << false;
        QTest::newRow("folder with dot") << QByteArray("{\"folder\": \"german.x\"}") << false;
        QTest::newRow("empty folder") << QByteArray("{\"folder\": \"\"}") << false;
    }

    void ignoresInvalidCatalogueEntries ()
    {
        QFETCH(QByteArray, patch);
        QFETCH(bool, accepted);
        auto bad = catalogueEntry("bad", "Bad", "bad_folder", "PTU");
        bad.merge_patch(nlohmann::json::parse(patch.toStdString()));
        serveCatalogue(nlohmann::json::array({catalogueEntry("ok", "OK", "ok_folder", "LIVE"), bad}));
        QVERIFY(start());
        auto state = latest();

        QCOMPARE(languageCodes(state), (accepted ? Codes{"en", "ok", "bad"} : Codes{"en", "ok"}));
        QCOMPARE(channel(state, "LIVE").availableLanguages, (Codes{"en", "ok"}));
        QCOMPARE(channel(state, "PTU").availableLanguages, (accepted ? Codes{"en", "bad"} : Codes{"en"}));
    }

    void loadsTheCatalogueFromCacheOrBuiltIn_data ()
    {
        QTest::addColumn<bool>("primeCache");
        QTest::addColumn<bool>("corruptCache");
        // Empty: the server answers 500
        QTest::addColumn<QByteArray>("served");
        QTest::addColumn<QByteArray>("from");

        const QByteArray cutOff = "{\"version\": 1, \"languages\": [";
        QTest::newRow("server error, cached copy") << true << false << QByteArray() << QByteArray("cache");
        QTest::newRow("invalid JSON served, cached copy") << true << false << cutOff << QByteArray("cache");
        QTest::newRow("invalid JSON served, no cache") << false << false << cutOff << QByteArray("bundled");
        QTest::newRow("cache damaged, server error") << true << true << QByteArray() << QByteArray("bundled");
        QTest::newRow("top level is an array") << false << false << QByteArray("[]") << QByteArray("bundled");
        QTest::newRow("languages is not a list") << false << false << QByteArray("{\"version\": 1, \"languages\": \"none\"}")
                                                 << QByteArray("bundled");
    }

    void loadsTheCatalogueFromCacheOrBuiltIn ()
    {
        QFETCH(bool, primeCache);
        QFETCH(bool, corruptCache);
        QFETCH(QByteArray, served);
        QFETCH(QByteArray, from);

        if(primeCache) QVERIFY(start());
        if(corruptCache)
        {
            int corrupted = 0;
            for(const auto& entry : std::filesystem::directory_iterator(PATHS::CACHE_USER))
            {
                if(!entry.is_regular_file()) continue;
                auto json = nlohmann::json::parse(readFile(entry.path()), nullptr, false);
                if(!json.is_object() || !json.contains("languages")) continue;
                writeRawFile(entry.path(), "{broken");
                ++corrupted;
            }
            QVERIFY(corrupted > 0);
        }
        if(served.isEmpty())
            server.failNext("/languages.json", 100, "500 Internal Server Error");
        else
            server.setFile("/languages.json", served);
        QVERIFY(primeCache ? restart() : start());

        QCOMPARE(languageCodes(latest()), from == "cache" ? fixtureCodes() : bundledCodes());
    }

    void skipsCatalogueEntriesOfTheWrongType_data ()
    {
        QTest::addColumn<QByteArray>("patch");

        QTest::newRow("code is a number") << QByteArray("{\"code\": 5}");
        QTest::newRow("channel URLs are text") << QByteArray("{\"source\": {\"channels\": {\"PTU\": \"{base}/de.ini\"}}}");
        QTest::newRow("credit is text") << QByteArray("{\"credit\": \"Test\"}");
    }

    void skipsCatalogueEntriesOfTheWrongType ()
    {
        QFETCH(QByteArray, patch);
        auto bad = catalogueEntry("bad", "Bad", "bad_folder", "PTU");
        bad.merge_patch(nlohmann::json::parse(patch.toStdString()));
        serveCatalogue(nlohmann::json::array({catalogueEntry("ok", "OK", "ok_folder", "LIVE"), bad}));
        QVERIFY(start());

        QCOMPARE(languageCodes(latest()), (Codes{"en", "ok"}));
    }

    // The bad channel comes first; the LIVE channel after it is valid
    void survivesMalformedChannelList_data ()
    {
        QTest::addColumn<QByteArray>("entry");

        QTest::newRow("description is a number") << QByteArray("{\"active\": 1, \"description\": 5, \"server1\": \"{base}/fr.ini\"}");
        QTest::newRow("active is text") << QByteArray("{\"active\": \"1\", \"description\": \"PTU\", \"server1\": \"{base}/fr.ini\"}");
        QTest::newRow("URL is a number") << QByteArray("{\"active\": 1, \"description\": \"PTU\", \"server1\": 5}");
    }

    void survivesMalformedChannelList ()
    {
        QFETCH(QByteArray, entry);
        nlohmann::json liveChannel = {{"active", 1}, {"description", "LIVE"}, {"server1", "{base}/fr.ini"}};
        nlohmann::json channels = {{"channels", nlohmann::json::array({nlohmann::json::parse(entry.toStdString()), liveChannel})}};
        server.setFile("/channels.json", QByteArray::fromStdString(channels.dump()));
        QVERIFY(start());
        auto state = latest();

        auto codes = languageCodes(state);
        QVERIFY(std::find(codes.begin(), codes.end(), "de") != codes.end());
        QVERIFY(std::find(codes.begin(), codes.end(), "de-full") != codes.end());
        // Only the bad channel is skipped
        auto live = channel(state, "LIVE").availableLanguages;
        QVERIFY(std::find(live.begin(), live.end(), "fr") != live.end());
    }

    void rejectsInvalidCommands ()
    {
        QVERIFY(start());
        backEnd->execute(Protocol::SetLanguage{"NOPE", "de"});
        backEnd->execute(Protocol::SetLanguage{"LIVE", "xx"});
        backEnd->execute(Protocol::SetInstallPath{"NOPE", "/games/NOPE"});
        backEnd->execute(Protocol::SetOption{"noSuchOption", true});
        QVERIFY(waitForPreviousCommands());
        auto state = latest();

        QCOMPARE(channel(state, "LIVE").language, Protocol::ENGLISH);
        QVERIFY(std::none_of(state.channels.begin(), state.channels.end(), [] (const auto& c) { return c.name == "NOPE"; }));
        QVERIFY(!readSettingsFile()["options"].contains("noSuchOption"));
    }

    void switchesBetweenLanguages ()
    {
        QTemporaryDir game;
        auto gamePath = std::filesystem::path(game.path().toStdString());
        std::ofstream(gamePath / "user.cfg") << "r_DisplayInfo = 2\n";

        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", gamePath.string()});
        QVERIFY(setLanguage("LIVE", "de"));

        // German comes from the fallback URL, the first one answers 404
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        QCOMPARE(QByteArray::fromStdString(readFile(gamePath / "data/Localization/german_(germany)/global.ini")), TRANSLATION);
        QCOMPARE(readFile(gamePath / "user.cfg"), std::string("r_DisplayInfo = 2\ng_language = german_(germany)\ng_languageAudio = english\n"));

        QVERIFY(setLanguage("LIVE", "fr"));
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        QCOMPARE(QByteArray::fromStdString(readFile(gamePath / "data/Localization/french_(france)/global.ini")), TRANSLATION_FR);
        QVERIFY(!std::filesystem::exists(gamePath / "data/Localization/german_(germany)"));
        QCOMPARE(readFile(gamePath / "user.cfg"), std::string("r_DisplayInfo = 2\ng_language = french_(france)\ng_languageAudio = english\n"));

        QVERIFY(setLanguage("LIVE", Protocol::ENGLISH));
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        QVERIFY(!std::filesystem::exists(gamePath / "data"));
        QCOMPARE(readFile(gamePath / "user.cfg"), std::string("r_DisplayInfo = 2\n"));
    }

    void failedDownloadKeepsInstalledTranslation ()
    {
        QTemporaryDir game;
        auto gamePath = std::filesystem::path(game.path().toStdString());
        auto ini = gamePath / "data/Localization/german_(germany)/global.ini";

        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", gamePath.string()});
        QVERIFY(setLanguage("LIVE", "de"));
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);

        // Both German full URLs answer 404
        QVERIFY(setLanguage("LIVE", "de-full"));
        QCOMPARE(runUpdate(), UpdateStatus::Failed);
        QCOMPARE(QByteArray::fromStdString(readFile(ini)), TRANSLATION);
        QVERIFY(!std::filesystem::exists(ini.string() + ".download"));
        QVERIFY(readFile(gamePath / "user.cfg").find("g_language = german_(germany)") != std::string::npos);
    }

    void readsContributorsFromTheHeader_data ()
    {
        QTest::addColumn<QByteArray>("file");
        QTest::addColumn<QStringList>("names");
        QTest::newRow("French project")
            << QByteArray("\xEF\xBB\xBF; Fichier traduit par la communaut\xC3\xA9 FR\r\n; Contributeurs : Alice - Bob - Jos\xC3\xA9\r\nkey=value\r\n")
            << QStringList{"Alice", "Bob", "Jos\xC3\xA9"};
        QTest::newRow("English label") << QByteArray("; contributors: Alice -  Bob  - [P42] Carol\n") << QStringList{"Alice", "Bob", "[P42] Carol"};
        QTest::newRow("German label") << QByteArray(";Mitwirkende:Alice\n") << QStringList{"Alice"};
        QTest::newRow("hyphen inside a name") << QByteArray("; Contributors : Jean-Pierre - Anne\n") << QStringList{"Jean-Pierre", "Anne"};
        QTest::newRow("empty entries") << QByteArray("; Contributors :  - Alice -  - \n") << QStringList{"Alice"};
        QTest::newRow("no header") << QByteArray("\xEF\xBB\xBFkey=value\n") << QStringList{};
        QTest::newRow("other comment lines") << QByteArray("; Version : 4.10.2\n; Lien : https://example.org\n") << QStringList{};
        QTest::newRow("after the header") << QByteArray("; Version : 1\nkey=value\n; Contributors : Alice\n") << QStringList{};
        QTest::newRow("label in the text") << QByteArray("; Thanks to the contributors: Alice\n") << QStringList{};
        QTest::newRow("too long name") << QByteArray("; Contributors : " + QByteArray(101, 'x') + " - Bob\n") << QStringList{"Bob"};
    }

    void readsContributorsFromTheHeader ()
    {
        QFETCH(QByteArray, file);
        QFETCH(QStringList, names);
        std::istringstream stream(file.toStdString());
        QStringList read;
        for(const auto& name : TranslationHeader::contributorsIn(stream)) read << QString::fromStdString(name);
        QCOMPARE(read, names);
    }

    void listsTheContributorsOfTheInstalledTranslation ()
    {
        auto contributors = [] (const Protocol::State& state)
        {
            for(const auto& language : state.languages)
                if(language.code == "fr") return language.contributors;
            return std::vector<std::string>{};
        };
        QTemporaryDir game;
        QVERIFY(start());
        // Nothing installed yet
        QVERIFY(contributors(latest()).empty());

        server.setFile("/fr.ini", "; Contributeurs : Alice - Bob\n" + TRANSLATION_FR);
        backEnd->execute(Protocol::SetInstallPath{"LIVE", game.path().toStdString()});
        QVERIFY(setLanguage("LIVE", "fr"));
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        QCOMPARE(contributors(latest()), (std::vector<std::string>{"Alice", "Bob"}));

        // A new version of the file names others
        server.setFile("/fr.ini", "; Contributeurs : Alice - Bob - Carol\n" + TRANSLATION_FR);
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        QCOMPARE(contributors(latest()), (std::vector<std::string>{"Alice", "Bob", "Carol"}));

        // Back to English: no French file is installed any more
        QVERIFY(setLanguage("LIVE", Protocol::ENGLISH));
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        QVERIFY(contributors(latest()).empty());
        server.setFile("/fr.ini", TRANSLATION_FR);
    }

    void readsTheGameVersionOfATranslation_data ()
    {
        QTest::addColumn<QByteArray>("file");
        QTest::addColumn<QString>("version");
        QTest::newRow("German project") << QByteArray(
                                               "\xEF\xBB\xBF"
                                               "Frontend_PU_Version=Star Citizen Alpha 4.10.2 LIVE\\nDeutsche Hybrid-\xC3\x9C"
                                               "bersetzung\\nStand: 27.10.2026\r\nkey=value\r\n")
                                        << "4.10.2";
        QTest::newRow("French header wins") << QByteArray(
                                                   "\xEF\xBB\xBF; Fichier traduit par la communaut\xC3\xA9 FR\r\n; Version : "
                                                   "4.10.2-1.16-20261016\r\nFrontend_PU_Version=Alpha 4.10 : Si\xC3\xA8ge\r\n")
                                            << "4.10.2";
        QTest::newRow("only major and minor") << QByteArray("a=b\nFrontend_PU_Version=Alpha 4.10: Il Ritorno di Siege of Orison\nz=y\n") << "4.10";
        QTest::newRow("first version in the text") << QByteArray("Frontend_PU_Version=Alpha 4.10.2: Cerco de Orison | PT-BR v4.10.3\n") << "4.10.2";
        QTest::newRow("key with suffix") << QByteArray("Frontend_PU_Version,P=Alpha 4.9.1\n") << "4.9.1";
        QTest::newRow("no version") << QByteArray("; Contributors : Alice\nkey=value\nFrontend_PU_Version=Star Citizen\n") << "";
        QTest::newRow("no key") << QByteArray("key=value\n") << "";
        QTest::newRow("version comment after the header") << QByteArray("key=value\n; Version : 4.10.2\n") << "";
        QTest::newRow("similar key") << QByteArray("Frontend_PU_Version_Short=4.10.2\n") << "";
    }

    void readsTheGameVersionOfATranslation ()
    {
        QFETCH(QByteArray, file);
        QFETCH(QString, version);
        std::istringstream stream(file.toStdString());
        QCOMPARE(QString::fromStdString(GameVersion::ofTranslationIn(stream)), version);
    }

    void comparesGameVersions_data ()
    {
        QTest::addColumn<QString>("translation");
        QTest::addColumn<QString>("game");
        QTest::addColumn<bool>("older");
        QTest::newRow("same") << "4.10.2" << "4.10.2" << false;
        QTest::newRow("patch behind") << "4.10.1" << "4.10.2" << true;
        QTest::newRow("minor behind") << "4.10.2" << "4.11.0" << true;
        QTest::newRow("minor as number") << "4.9.1" << "4.10.0" << true;
        QTest::newRow("major behind") << "3.24.3" << "4.0.0" << true;
        QTest::newRow("translation ahead") << "4.11.0" << "4.10.2" << false;
        QTest::newRow("translation names only the minor") << "4.10" << "4.10.2" << false;
        QTest::newRow("translation names only an older minor") << "4.9" << "4.10.2" << true;
        QTest::newRow("game names only the minor") << "4.10.1" << "4.10" << false;
        QTest::newRow("translation unknown") << "" << "4.10.2" << false;
        QTest::newRow("game unknown") << "4.10.2" << "" << false;
    }

    void comparesGameVersions ()
    {
        QFETCH(QString, translation);
        QFETCH(QString, game);
        QFETCH(bool, older);
        QCOMPARE(GameVersion::older(translation.toStdString(), game.toStdString()), older);
    }

    void readsTheGameVersionFromTheManifest_data ()
    {
        QTest::addColumn<QByteArray>("manifest");
        QTest::addColumn<QString>("version");
        QTest::newRow("game files")
            << QByteArray("{\"Data\": {\"Branch\": \"sc-alpha-4.10.2\", \"RequestedP4ChangeNum\": \"12913470\", \"Version\": \"4.10.197.2878\"}}")
            << "4.10.2";
        QTest::newRow("branch without patch") << QByteArray("{\"Data\": {\"Branch\": \"sc-alpha-4.11\"}}") << "4.11";
        QTest::newRow("no branch") << QByteArray("{\"Data\": {\"Version\": \"4.10.197.2878\"}}") << "";
        QTest::newRow("branch is no text") << QByteArray("{\"Data\": {\"Branch\": 4}}") << "";
        QTest::newRow("no object") << QByteArray("[\"sc-alpha-4.10.2\"]") << "";
        QTest::newRow("no JSON") << QByteArray("sc-alpha-4.10.2") << "";
    }

    void readsTheGameVersionFromTheManifest ()
    {
        QFETCH(QByteArray, manifest);
        QFETCH(QString, version);
        QTemporaryDir game;
        std::ofstream(std::filesystem::path(game.path().toStdString()) / "build_manifest.id") << manifest.toStdString();
        QCOMPARE(QString::fromStdString(GameVersion::ofGame(game.path().toStdString())), version);
        QVERIFY(GameVersion::ofGame(std::filesystem::path(game.path().toStdString()) / "missing").empty());
    }

    void warnsWhenTheTranslationIsOlderThanTheGame ()
    {
        QTemporaryDir game;
        std::filesystem::path gamePath = game.path().toStdString();
        auto manifest = [&] (const std::string& branch)
        { std::ofstream(gamePath / "build_manifest.id") << "{\"Data\": {\"Branch\": \"" << branch << "\"}}"; };
        manifest("sc-alpha-4.10.2");
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", gamePath.string()});
        QVERIFY(waitForState([&] (const Protocol::State& state) { return channel(state, "LIVE").gameVersion == "4.10.2"; }));
        // English: no translation, nothing to compare
        QVERIFY(channel(latest(), "LIVE").translationVersion.empty());
        QVERIFY(!channel(latest(), "LIVE").translationOutdated);

        server.setFile("/fr.ini", "; Version : 4.10.2-1.16\n" + TRANSLATION_FR);
        QVERIFY(setLanguage("LIVE", "fr"));
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        QCOMPARE(channel(latest(), "LIVE").translationVersion, std::string("4.10.2"));
        QVERIFY(!channel(latest(), "LIVE").translationOutdated);

        // A game patch: the translation is still the one for 4.10.2
        manifest("sc-alpha-4.11.0");
        // Any command is answered by a new state
        backEnd->execute(Protocol::SetTheme{"dark"});
        QVERIFY(waitForState([&] (const Protocol::State& state) { return channel(state, "LIVE").translationOutdated; }));
        QCOMPARE(channel(latest(), "LIVE").gameVersion, std::string("4.11.0"));

        // The project publishes a translation for the new version
        server.setFile("/fr.ini", "; Version : 4.11.0-1.0\n" + TRANSLATION_FR);
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        QCOMPARE(channel(latest(), "LIVE").translationVersion, std::string("4.11.0"));
        QVERIFY(!channel(latest(), "LIVE").translationOutdated);
        server.setFile("/fr.ini", TRANSLATION_FR);
    }

    void checksTheRepositoryOfALanguage_data ()
    {
        QTest::addColumn<QString>("repository");
        QTest::addColumn<QString>("projectUrl");
        QTest::addColumn<QString>("fileUrl");
        QTest::addColumn<bool>("accepted");
        const QString raw = "https://raw.githubusercontent.com/rjcncpt/StarCitizen-Deutsch-INI/main/live/global.ini";
        QTest::newRow("its files") << "rjcncpt/StarCitizen-Deutsch-INI" << "https://example.org" << raw << true;
        QTest::newRow("other case") << "RJCNCPT/starcitizen-deutsch-ini" << "https://example.org" << raw << true;
        QTest::newRow("its project page") << "Dymerz/StarCitizen-Localization" << "https://github.com/Dymerz/StarCitizen-Localization/"
                                          << "https://example.org/x.ini" << true;
        QTest::newRow("another repository") << "someone/else" << "https://github.com/rjcncpt/StarCitizen-Deutsch-INI" << raw << false;
        QTest::newRow("a page of the project") << "rjcncpt/StarCitizen" << "https://github.com/rjcncpt/StarCitizen-Deutsch-INI" << raw << false;
        QTest::newRow("full URL") << "https://github.com/rjcncpt/StarCitizen-Deutsch-INI" << "https://github.com/rjcncpt/StarCitizen-Deutsch-INI"
                                  << raw << false;
        QTest::newRow("path in it") << "rjcncpt/StarCitizen-Deutsch-INI/main" << "" << raw << false;
        QTest::newRow("dot dot") << "rjcncpt/.." << "https://github.com/rjcncpt/.." << "" << false;
        QTest::newRow("query") << "rjcncpt/x?y" << "https://github.com/rjcncpt/x?y" << "" << false;
        QTest::newRow("owner with hyphen at the end") << "owner-/name" << "https://github.com/owner-/name" << "" << false;
        QTest::newRow("plain HTTP page") << "rjcncpt/StarCitizen-Deutsch-INI" << "http://github.com/rjcncpt/StarCitizen-Deutsch-INI" << "" << false;
    }

    void checksTheRepositoryOfALanguage ()
    {
        QFETCH(QString, repository);
        QFETCH(QString, projectUrl);
        QFETCH(QString, fileUrl);
        QFETCH(bool, accepted);
        qunsetenv("SC_GITHUB_RAW_URL");
        QCOMPARE(GitHubRepository::belongsTo(repository.toStdString(), projectUrl.toStdString(), {fileUrl.toStdString()}), accepted);
    }

    void findsTheTranslationFileInTheRepository_data ()
    {
        QTest::addColumn<QString>("url");
        QTest::addColumn<QString>("expected");
        const QString base = "https://raw.githubusercontent.com/Dymerz/StarCitizen-Localization/";
        QTest::newRow("branch and path") << base + "main/data/Localization/french_(france)/global.ini"
                                         << "main data/Localization/french_(france)/global.ini";
        QTest::newRow("refs/heads") << base + "refs/heads/dev/live/global.ini" << "dev live/global.ini";
        QTest::newRow("other repository") << "https://raw.githubusercontent.com/someone/else/main/global.ini" << "";
        QTest::newRow("no path") << base + "main" << "";
        QTest::newRow("dot dot") << base + "main/../secret.ini" << "";
        QTest::newRow("empty part") << base + "main//global.ini" << "";
        QTest::newRow("query") << base + "main/global.ini?token=1" << "";
        QTest::newRow("escaped") << base + "main/%2e%2e/global.ini" << "";
        QTest::newRow("not on GitHub") << "https://example.org/Dymerz/StarCitizen-Localization/main/global.ini" << "";
    }

    void findsTheTranslationFileInTheRepository ()
    {
        QFETCH(QString, url);
        QFETCH(QString, expected);
        qunsetenv("SC_GITHUB_RAW_URL");
        auto file = GitHubRepository::fileOf(url.toStdString(), "Dymerz/StarCitizen-Localization");
        QCOMPARE(file ? QString::fromStdString(file->branch + " " + file->path) : QString(), expected);
    }

    void cleansTextFromGitHub_data ()
    {
        QTest::addColumn<QByteArray>("text");
        QTest::addColumn<bool>("oneLine");
        QTest::addColumn<QByteArray>("expected");
        QTest::newRow("markdown stays as text") << QByteArray("## Neu\r\n\r\n- <b>Text</b>  \r\n") << false << QByteArray("## Neu\n\n- <b>Text</b>");
        QTest::newRow("empty lines") << QByteArray("a\n\n\n\n \nb") << false << QByteArray("a\n\nb");
        QTest::newRow("control characters") << QByteArray("a\x01\x1b[31mb\x7f\tc") << false << QByteArray("a[31mb c");
        QTest::newRow("one line") << QByteArray(" Titel\nzweite Zeile ") << true << QByteArray("Titel zweite Zeile");
        QTest::newRow("cut") << QByteArray(250, 'x') << true << QByteArray(200, 'x') + "…";
        // "ü" is two bytes; the cut must not leave half of one
        QTest::newRow("cut in a character") << QByteArray(199, 'x') + "üü" << true << QByteArray(199, 'x') + "…";
    }

    void cleansTextFromGitHub ()
    {
        QFETCH(QByteArray, text);
        QFETCH(bool, oneLine);
        QFETCH(QByteArray, expected);
        QCOMPARE(QByteArray::fromStdString(TranslationChanges::plainText(text.toStdString(), 200, oneLine)), expected);
    }

    void readsGitHubTimes ()
    {
        QCOMPARE(TranslationChanges::parseTime("1970-01-01T00:00:00Z"), std::int64_t(0));
        QCOMPARE(TranslationChanges::parseTime("2026-11-22T10:47:15Z"), std::int64_t(1795344435));
        QCOMPARE(TranslationChanges::parseTime("2000-02-29T12:00:00Z"), std::int64_t(951825600));
        QCOMPARE(TranslationChanges::parseTime("2026-11-22 10:47:15"), std::int64_t(0));
        QCOMPARE(TranslationChanges::parseTime("2026-13-01T00:00:00Z"), std::int64_t(0));
    }

    void showsTheReleasesOfATranslationProject ()
    {
        nlohmann::json releases = nlohmann::json::array(
            {{{"tag_name", "v2"},
              {"name", "<b>4.11</b> LIVE"},
              {"body", "- Neu\r\n- Behoben"},
              {"published_at", "2026-11-22T10:47:15Z"},
              {"html_url", "https://github.com/test-owner/test-ini/releases/tag/v2"}},
             {{"tag_name", "v3"}, {"draft", true}, {"body", "Entwurf"}},
             {{"tag_name", "v1"}, {"body", 5}, {"published_at", "2026-10-01T00:00:00Z"}, {"html_url", "https://example.org/phishing"}}});
        server.setFile(releasesPath(), QByteArray::fromStdString(releases.dump()));
        QTemporaryDir cache;
        std::atomic<bool> shuttingDown{false};
        // Cached answers are revalidated every time
        TranslationChanges changes(shuttingDown, cache.path().toStdString(), std::chrono::seconds(0));
        int asked = githubRequests(releasesPath(), "200");
        int notModified = githubRequests(releasesPath(), "304");
        int commitsAsked = githubRequests(commitsPath(), "200");

        auto result = changes.load("test-owner/test-ini", GitHubRepository::File{"main", "live/global.ini"},
                                   TranslationChanges::parseTime("2026-11-01T00:00:00Z"));
        QVERIFY(result.loaded);
        QCOMPARE(result.kind, std::string("releases"));
        // Newest first, without the draft; a name is plain text, a tag stands in for a missing name
        QCOMPARE(changeTitles(result), (Codes{"<b>4.11</b> LIVE pending", "v1"}));
        QCOMPARE(result.entries[0].text, std::string("- Neu\n- Behoben"));
        QCOMPARE(result.entries[0].url, std::string("https://github.com/test-owner/test-ini/releases/tag/v2"));
        // Not a page of the project: no link
        QCOMPARE(result.entries[1].url, std::string());
        QCOMPARE(result.entries[1].text, std::string());
        // The commits are only asked for when there are no releases
        QCOMPARE(githubRequests(commitsPath(), "200"), commitsAsked);

        // The second time GitHub answers "not modified", which does not count against its limit
        QCOMPARE(changeTitles(changes.load("test-owner/test-ini", std::nullopt, std::nullopt)), (Codes{"<b>4.11</b> LIVE", "v1"}));
        QCOMPARE(githubRequests(releasesPath(), "200"), asked + 1);
        QCOMPARE(githubRequests(releasesPath(), "304"), notModified + 1);

        // Offline: the cached answer is used
        qputenv("SC_GITHUB_API_URL", "http://127.0.0.1:1/");
        TranslationChanges offline(shuttingDown, cache.path().toStdString(), std::chrono::seconds(0));
        QCOMPARE(offline.load("test-owner/test-ini", std::nullopt, std::nullopt).entries.size(), size_t(2));
        QCOMPARE(offline.load("other/project", std::nullopt, std::nullopt).error, std::string("network error"));
    }

    void respectsTheRateLimitOfGitHub ()
    {
        server.setFile(releasesPath(), "[]");
        server.failNext(releasesPath(), 1, "429 Too Many Requests");
        QTemporaryDir cache;
        std::atomic<bool> shuttingDown{false};
        TranslationChanges changes(shuttingDown, cache.path().toStdString(), std::chrono::seconds(0));
        int limited = githubRequests(releasesPath(), "429");
        int asked = githubRequests(releasesPath(), "200");

        auto result = changes.load("test-owner/test-ini", std::nullopt, std::nullopt);
        QCOMPARE(result.error, std::string("rate limit"));
        QVERIFY(!result.loaded);
        // Until GitHub's reset time it is not asked again
        QCOMPARE(changes.load("test-owner/test-ini", std::nullopt, std::nullopt).error, std::string("rate limit"));
        QCOMPARE(githubRequests(releasesPath(), "429"), limited + 1);
        QCOMPARE(githubRequests(releasesPath(), "200"), asked);

        // An answer that is not JSON is no list of releases, and it is not cached
        server.setFile("/github/repos/test-owner/broken/releases?per_page=10", "<html>");
        QCOMPARE(TranslationChanges(shuttingDown, cache.path().toStdString()).load("test-owner/broken", std::nullopt, std::nullopt).error,
                 std::string("unexpected answer"));
    }

    void showsWhatChangedInATranslation ()
    {
        auto entry = catalogueEntry("de", "Deutsch", "german_(germany)", "LIVE");
        entry["source"]["channels"]["LIVE"] = {"{base}/raw/test-owner/test-ini/main/live/global.ini"};
        entry["repository"] = "test-owner/test-ini";
        // Not the repository of its files or project page: ignored, the language itself stays
        auto other = catalogueEntry("fr", "Français", "french_(france)", "LIVE");
        other["repository"] = "someone/else";
        serveCatalogue(nlohmann::json::array({entry, other}));
        server.setFile("/raw/test-owner/test-ini/main/live/global.ini", TRANSLATION);
        server.setFile(releasesPath(), "[]");
        nlohmann::json commits =
            nlohmann::json::array({commit("Neue Texte\n\n* Missionen", "2099-01-01T00:00:00Z", "https://github.com/test-owner/test-ini/commit/b"),
                                   commit("Erste Version", "2001-01-01T00:00:00Z", "https://github.com/test-owner/test-ini/commit/a")});
        server.setFile(commitsPath(), QByteArray::fromStdString(commits.dump()));

        int releasesAsked = githubRequests(releasesPath(), "200");
        int commitsAsked = githubRequests(commitsPath(), "200");

        QTemporaryDir game;
        QVERIFY(start());
        QCOMPARE(latest().languages[1].repository, std::string("test-owner/test-ini"));
        QCOMPARE(latest().languages[2].repository, std::string());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", game.path().toStdString()});
        QVERIFY(setLanguage("LIVE", "de"));
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);

        // Without releases, the commits of the channel's file; nothing is pending while the copy is up to date
        auto changes = loadChanges("LIVE", "de");
        QVERIFY(changes);
        QCOMPARE(changes->kind, std::string("commits"));
        QCOMPARE(changes->language, std::string("de"));
        QCOMPARE(changeTitles(*changes), (Codes{"Neue Texte", "Erste Version"}));
        QCOMPARE(changes->entries[0].text, std::string("* Missionen"));

        // The project publishes a new version: what came after the installed copy is pending
        server.setFile("/raw/test-owner/test-ini/main/live/global.ini", TRANSLATION + "neu=1\n");
        QVERIFY(restart());
        QVERIFY(waitForState([] (const auto& s) { return !s.checking && channel(s, "LIVE").status == ChannelStatus::UpdateAvailable; }));
        changes = loadChanges("LIVE", "de");
        QVERIFY(changes);
        QCOMPARE(changeTitles(*changes), (Codes{"Neue Texte pending", "Erste Version"}));
        // Answered from the cache, GitHub was asked once
        QCOMPARE(githubRequests(commitsPath(), "200"), commitsAsked + 1);
        QCOMPARE(githubRequests(releasesPath(), "200"), releasesAsked + 1);

        // A language without a repository has nothing to show and asks nobody
        QVERIFY(setLanguage("LIVE", "fr"));
        changes = loadChanges("LIVE", "fr");
        QVERIFY(changes);
        QVERIFY(changes->entries.empty());
        QCOMPARE(changes->repository, std::string());
        QCOMPARE(githubRequests(releasesPath(), "200"), releasesAsked + 1);
    }

    void failedInstallLeavesTheGameFolderAlone_data ()
    {
        QTest::addColumn<QString>("obstacle");
        QTest::addColumn<bool>("isFolder");
        QTest::addColumn<bool>("reachesServer");
        QTest::newRow("data is a file") << "data" << false << false;
        QTest::newRow("download file name taken") << "data/Localization/german_(germany)/global.ini.download" << true << false;
        QTest::newRow("global.ini is a folder") << "data/Localization/german_(germany)/global.ini" << true << true;
    }

    void failedInstallLeavesTheGameFolderAlone ()
    {
        QFETCH(QString, obstacle);
        QFETCH(bool, isFolder);
        QFETCH(bool, reachesServer);
        QTemporaryDir game;
        auto gamePath = std::filesystem::path(game.path().toStdString());
        auto path = gamePath / obstacle.toStdString();
        if(isFolder)
        {
            std::filesystem::create_directories(path);
            std::ofstream(path / "keep") << "keep\n";
        }
        else
            std::ofstream(path) << "not a folder\n";

        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", gamePath.string()});
        QVERIFY(setLanguage("LIVE", "de"));
        int before = server.requestCount("GET /de.ini 200");
        QCOMPARE(runUpdate(), UpdateStatus::Failed);
        QCOMPARE(channel(latest(), "LIVE").status, ChannelStatus::Failed);

        if(isFolder)
        {
            QVERIFY(std::filesystem::is_directory(path));
            QCOMPARE(readFile(path / "keep"), std::string("keep\n"));
        }
        else
            QCOMPARE(readFile(path), std::string("not a folder\n"));
        auto ini = gamePath / "data/Localization/german_(germany)/global.ini";
        QVERIFY(!std::filesystem::is_regular_file(ini));
        QVERIFY(!std::filesystem::is_regular_file(ini.string() + ".download"));
        // user.cfg does not select a translation that is not there
        QCOMPARE(readFile(gamePath / "user.cfg").find("g_language"), std::string::npos);
        // This row has to fail when the download replaces global.ini, not before
        if(reachesServer) QCOMPARE(server.requestCount("GET /de.ini 200"), before + 1);
    }

    void blockedDownloadKeepsInstalledTranslation ()
    {
        QTemporaryDir game;
        QVERIFY(installGerman(game));
        auto gamePath = std::filesystem::path(game.path().toStdString());
        auto ini = gamePath / "data/Localization/german_(germany)/global.ini";
        std::filesystem::create_directories(ini.string() + ".download");
        // A new version, so the update has to download it
        server.setFile("/de.ini", "test_key=Neuer Testtext\n");

        QCOMPARE(runUpdate(), UpdateStatus::Failed);
        QCOMPARE(channel(latest(), "LIVE").status, ChannelStatus::Failed);
        QCOMPARE(QByteArray::fromStdString(readFile(ini)), TRANSLATION);
        QVERIFY(readFile(gamePath / "user.cfg").find("g_language = german_(germany)") != std::string::npos);
    }

    void skipsChoiceNoSourceOffers ()
    {
        QTemporaryDir game;
        auto gamePath = std::filesystem::path(game.path().toStdString());
        auto ini = gamePath / "data/Localization/german_(germany)/global.ini";
        std::filesystem::create_directories(ini.parent_path());
        std::ofstream(ini) << "installed earlier\n";

        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"PTU", gamePath.string()});
        // The choice is kept and shown, even though PTU has no German source right now
        QVERIFY(setLanguage("PTU", "de"));
        QVERIFY(channel(latest(), "PTU").availableLanguages == Codes{"en"});
        QCOMPARE(jsonText(readSettingsFile()["channels"]["PTU"]["language"]), jsonText("de"));

        // Nothing else to update, so the update does not even start, and nothing is removed
        backEnd->execute(Protocol::StartUpdate{});
        QVERIFY(waitForPreviousCommands());
        QVERIFY(latest().update == UpdateStatus::Idle);
        QCOMPARE(readFile(ini), std::string("installed earlier\n"));
    }

    void statusFollowsInstallation ()
    {
        QTemporaryDir game;
        QVERIFY(start());
        QVERIFY(channel(latest(), "LIVE").status == ChannelStatus::NoPath);

        backEnd->execute(Protocol::SetInstallPath{"LIVE", game.path().toStdString()});
        QVERIFY(setLanguage("LIVE", "de"));
        QVERIFY(channel(latest(), "LIVE").status == ChannelStatus::NotInstalled);

        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        QVERIFY(channel(latest(), "LIVE").status == ChannelStatus::Installed);
        auto installed = readSettingsFile()["channels"]["LIVE"]["installed"];
        QCOMPARE(jsonText(installed["language"]), jsonText("de"));
        QVERIFY(!installed["etag"].get<std::string>().empty());

        // Back to English: the German files are still there until the next update removes them
        QVERIFY(setLanguage("LIVE", Protocol::ENGLISH));
        QVERIFY(channel(latest(), "LIVE").status == ChannelStatus::UpdateAvailable);
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        QVERIFY(channel(latest(), "LIVE").status == ChannelStatus::Installed);
    }

    void unchangedTranslationIsNotDownloadedAgain ()
    {
        QTemporaryDir game;
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", game.path().toStdString()});
        QVERIFY(setLanguage("LIVE", "de"));
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        int downloads = server.requestCount("GET /de.ini 200");
        int notModified = server.requestCount("GET /de.ini 304");

        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        QCOMPARE(server.requestCount("GET /de.ini 200"), downloads);
        QCOMPARE(server.requestCount("GET /de.ini 304"), notModified + 1);
        QCOMPARE(
            QByteArray::fromStdString(readFile(std::filesystem::path(game.path().toStdString()) / "data/Localization/german_(germany)/global.ini")),
            TRANSLATION);
    }

    void newerVersionIsFoundAtStart ()
    {
        QTemporaryDir game;
        auto ini = std::filesystem::path(game.path().toStdString()) / "data/Localization/german_(germany)/global.ini";
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", game.path().toStdString()});
        QVERIFY(setLanguage("LIVE", "de"));
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);

        // The translation project publishes a new version while the launcher is closed
        const QByteArray newVersion = "test_key=Neuer Testtext\n";
        server.setFile("/de.ini", newVersion);
        backEnd.reset();
        {
            std::lock_guard lock(mutex);
            states.clear();
        }
        QVERIFY(start());
        QVERIFY(waitForState([] (const auto& s) { return channel(s, "LIVE").status == ChannelStatus::UpdateAvailable; }));

        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        QCOMPARE(QByteArray::fromStdString(readFile(ini)), newVersion);
        QVERIFY(channel(latest(), "LIVE").status == ChannelStatus::Installed);
    }

    void translationOfTheFormerLauncherNeedsAnUpdate ()
    {
        // Installed by the former SC Deutsch Launcher: the files are there, but their version is unknown
        QTemporaryDir game;
        auto ini = std::filesystem::path(game.path().toStdString()) / "data/Localization/german_(germany)/global.ini";
        std::filesystem::create_directories(ini.parent_path());
        std::ofstream(ini) << "old version\n";
        writeSettingsFile(legacySettings(game.path().toStdString(), "de", false), PATHS::JSON_FILES::SETTINGS_LEGACY);

        QVERIFY(start());
        QVERIFY(channel(latest(), "LIVE").status == ChannelStatus::UpdateAvailable);
    }

    void comparesLauncherVersions ()
    {
        QVERIFY(SelfUpdateManager::isNewer("v0.10.0", "0.9.9"));
        QVERIFY(SelfUpdateManager::isNewer("1.0.0", "0.99.99"));
        QVERIFY(!SelfUpdateManager::isNewer("v0.6.0", "0.6.0"));
        QVERIFY(!SelfUpdateManager::isNewer("0.5.9", "0.6.0"));
        QVERIFY(!SelfUpdateManager::isNewer("nightly", "0.6.0"));
        // A local build after v0.8.0 is 0.9.0-dev+<commit>: the 0.8.0 release is no update for it
        QVERIFY(!SelfUpdateManager::isNewer("v0.8.0", "0.9.0-dev+4aec743"));
        QVERIFY(SelfUpdateManager::isNewer("v0.10.0", "0.9.0-dev+4aec743"));
    }

    // os-release values of real distributions
    void picksThePackageForDerivatives ()
    {
        using OS = std::map<std::string, std::string>;
        auto variant = [] (const std::string& type, const OS& os, bool imageBased = false)
        { return SelfUpdateManager::packageVariant(type, os, imageBased); };

        QCOMPARE(variant("deb", OS{{"ID", "ubuntu"}, {"VERSION_ID", "24.04"}, {"UBUNTU_CODENAME", "noble"}}), std::string("ubuntu24.04"));
        // Linux Mint 22, Pop!_OS 24.04
        QCOMPARE(variant("deb", OS{{"ID", "linuxmint"}, {"ID_LIKE", "ubuntu debian"}, {"VERSION_ID", "22"}, {"UBUNTU_CODENAME", "noble"}}),
                 std::string("ubuntu24.04"));
        QCOMPARE(variant("deb", OS{{"ID", "pop"}, {"ID_LIKE", "ubuntu debian"}, {"VERSION_ID", "24.04"}, {"UBUNTU_CODENAME", "noble"}}),
                 std::string("ubuntu24.04"));
        // Ubuntu 25.04 and Mint 21 (Ubuntu 22.04) have other library versions
        QCOMPARE(variant("deb", OS{{"ID", "ubuntu"}, {"VERSION_ID", "25.04"}, {"UBUNTU_CODENAME", "plucky"}}), std::string());
        QCOMPARE(variant("deb", OS{{"ID", "linuxmint"}, {"ID_LIKE", "ubuntu debian"}, {"UBUNTU_CODENAME", "jammy"}}), std::string());

        QCOMPARE(variant("deb", OS{{"ID", "debian"}, {"VERSION_ID", "12"}, {"VERSION_CODENAME", "bookworm"}}), std::string("debian12"));
        // LMDE 6 names its Debian base separately
        QCOMPARE(variant("deb", OS{{"ID", "linuxmint"}, {"ID_LIKE", "debian"}, {"VERSION_CODENAME", "faye"}, {"DEBIAN_CODENAME", "bookworm"}}),
                 std::string("debian12"));
        QCOMPARE(variant("deb", OS{{"ID", "debian"}, {"VERSION_ID", "13"}, {"VERSION_CODENAME", "trixie"}}), std::string());

        QCOMPARE(variant("rpm", OS{{"ID", "fedora"}, {"VERSION_ID", "42"}}), std::string("fedora"));
        QCOMPARE(variant("rpm", OS{{"ID", "nobara"}, {"ID_LIKE", "rhel centos fedora"}}), std::string("fedora"));
        // Fedora Atomic / Bazzite: no dnf install on an image-based system
        QCOMPARE(variant("rpm", OS{{"ID", "fedora"}, {"VERSION_ID", "42"}}, true), std::string());
        QCOMPARE(variant("rpm", OS{{"ID", "opensuse-tumbleweed"}, {"ID_LIKE", "opensuse suse"}}), std::string());

        QCOMPARE(variant("arch", OS{{"ID", "cachyos"}, {"ID_LIKE", "arch"}}), std::string("arch"));
        QCOMPARE(variant("source", OS{{"ID", "ubuntu"}, {"VERSION_ID", "24.04"}}), std::string());
    }

    // Output of `flatpak info` and `flatpak remotes --columns=name,url` with LC_ALL=C
    void readsFlatpakInformation ()
    {
        std::string info =
            "\nSC Localization Launcher - Community translations for Star Citizen on Linux\n\n"
            "          ID: io.github.xXCrusaderXx.SCLocalizationLauncher\n"
            "         Ref: app/io.github.xXCrusaderXx.SCLocalizationLauncher/x86_64/stable\n"
            "     Version: 0.7.0\n"
            "      Origin: sc-localization-launcher\n"
            "Installation: user\n";
        QCOMPARE(SelfUpdateManager::flatpakInfoField(info, "Version"), std::string("0.7.0"));
        QCOMPARE(SelfUpdateManager::flatpakInfoField(info, "Installation"), std::string("user"));
        QCOMPARE(SelfUpdateManager::flatpakInfoField(info, "Origin"), std::string("sc-localization-launcher"));
        QCOMPARE(SelfUpdateManager::flatpakInfoField(info, "Missing"), std::string());

        std::string remotes =
            "flathub\thttps://dl.flathub.org/repo/\n"
            "sc-localization-launcher\thttps://xxcrusaderxx.github.io/SC-Localization-Launcher/repo/\n";
        QCOMPARE(SelfUpdateManager::flatpakRemoteUrl(remotes, "sc-localization-launcher"),
                 std::string("https://xxcrusaderxx.github.io/SC-Localization-Launcher/repo/"));
        QCOMPARE(SelfUpdateManager::flatpakRemoteUrl(remotes, "sclocalizationlauncher-origin"), std::string());
    }

    void findsNewerLauncherRelease ()
    {
        QVERIFY(start());
        QVERIFY(latest().selfUpdate.status == Protocol::SelfUpdateStatus::Idle);
        QCOMPARE(latest().selfUpdate.currentVersion, std::string("0.6.0"));

        backEnd->execute(Protocol::CheckForUpdate{});
        QVERIFY(waitForState([] (const auto& s) { return s.selfUpdate.status == Protocol::SelfUpdateStatus::Available; }));
        auto update = latest().selfUpdate;
        QCOMPARE(update.latestVersion, std::string("9.9.9"));
        QCOMPARE(update.notes, std::string("- New feature"));
        // Not the example.org link from the answer: only GitHub pages are opened
        QCOMPARE(update.url, std::string("https://github.com/xXCrusaderXx/SC-Localization-Launcher/releases/latest"));
    }

    void launcherWithoutNewerReleaseIsUpToDate ()
    {
        nlohmann::json release = {{"tag_name", "v0.6.0"}, {"body", ""}, {"html_url", "https://github.com/x/y/releases/tag/v0.6.0"}};
        server.setFile("/releases/latest", QByteArray::fromStdString(release.dump()));
        QVERIFY(start());
        backEnd->execute(Protocol::CheckForUpdate{});
        QVERIFY(waitForState([] (const auto& s) { return s.selfUpdate.status == Protocol::SelfUpdateStatus::UpToDate; }));

        // No release published at all
        qputenv("SC_RELEASES_URL", server.url("/no-release").toUtf8());
        backEnd->execute(Protocol::CheckForUpdate{});
        QVERIFY(waitForState([] (const auto& s) { return s.selfUpdate.status == Protocol::SelfUpdateStatus::Checking; }));
        QVERIFY(waitForState([] (const auto& s) { return s.selfUpdate.status == Protocol::SelfUpdateStatus::UpToDate; }, published() - 1));
        server.setFile("/releases/latest", fixtureFiles().value("/releases/latest"));
    }

    void installsSignedAppImageUpdate ()
    {
        QTemporaryDir dir;
        auto appImage = fakeAppImage(dir);
        qputenv("SC_UPDATE_SIGNING_KEY", QByteArray::fromStdString(releaseKey.publicKeyFile()));
        publishAppImageRelease(server, releaseKey, "new version");
        QVERIFY(start());

        auto update = checkAndInstall();
        QCOMPARE(update.installType, std::string("appimage"));
        QCOMPARE(jsonText(update.status), jsonText(Protocol::SelfUpdateStatus::Installed));
        QCOMPARE(readFile(appImage), std::string("new version"));
        QVERIFY((std::filesystem::status(appImage).permissions() & std::filesystem::perms::owner_exec) != std::filesystem::perms::none);
        QVERIFY(!std::filesystem::exists(appImage.string() + ".new"));
    }

    void rejectsUpdateSignedWithAnotherKey ()
    {
        QTemporaryDir dir;
        auto appImage = fakeAppImage(dir);
        qputenv("SC_UPDATE_SIGNING_KEY", QByteArray::fromStdString(releaseKey.publicKeyFile()));
        TestSigningKey otherKey;
        std::string sums = sha256Hex("evil version") + "  " + APPIMAGE_ASSET + "\n";
        publishAppImageRelease(server, releaseKey, "evil version", sums, otherKey.sign(sums, "sc-localization-launcher v9.9.9"));
        QVERIFY(start());

        auto update = checkAndInstall();
        QCOMPARE(jsonText(update.status), jsonText(Protocol::SelfUpdateStatus::Error));
        QCOMPARE(update.error, std::string("invalid signature"));
        QCOMPARE(readFile(appImage), std::string("old version"));
    }

    void rejectsSignatureOfAnotherRelease ()
    {
        QTemporaryDir dir;
        auto appImage = fakeAppImage(dir);
        qputenv("SC_UPDATE_SIGNING_KEY", QByteArray::fromStdString(releaseKey.publicKeyFile()));
        // A genuine signature, but made for an older release whose checksum list was reused
        std::string sums = sha256Hex("new version") + "  " + APPIMAGE_ASSET + "\n";
        publishAppImageRelease(server, releaseKey, "new version", sums, releaseKey.sign(sums, "sc-localization-launcher v9.9.8"));
        QVERIFY(start());

        auto update = checkAndInstall();
        QCOMPARE(update.error, std::string("invalid signature"));
        QCOMPARE(readFile(appImage), std::string("old version"));
    }

    void rejectsTamperedPackage ()
    {
        QTemporaryDir dir;
        auto appImage = fakeAppImage(dir);
        qputenv("SC_UPDATE_SIGNING_KEY", QByteArray::fromStdString(releaseKey.publicKeyFile()));
        // Signed checksums of the real package, but the server delivers something else
        std::string sums = sha256Hex("new version") + "  " + APPIMAGE_ASSET + "\n";
        publishAppImageRelease(server, releaseKey, "tampered version", sums);
        QVERIFY(start());

        auto update = checkAndInstall();
        QCOMPARE(update.error, std::string("checksum mismatch"));
        QCOMPARE(readFile(appImage), std::string("old version"));
        QVERIFY(!std::filesystem::exists(PATHS::CACHE_USER / "launcher-update"));
    }

    void doesNotInstallWhileTheGameRuns ()
    {
        QTemporaryDir dir;
        auto appImage = fakeAppImage(dir);
        qputenv("SC_UPDATE_SIGNING_KEY", QByteArray::fromStdString(releaseKey.publicKeyFile()));
        publishAppImageRelease(server, releaseKey, "new version");

        // A process named like the game under Wine
        qputenv("PATH", "/usr/bin:/bin");
        QProcess running;
        running.start("/bin/bash", {"-c", QString::fromStdString(fakeWineProcess(testGameProgram()))});
        QVERIFY(running.waitForStarted());

        QVERIFY(start());
        // bash needs a moment before it runs under the game's name
        bool seen = waitForState([] (const auto& s) { return s.game == GameStart::Playing; }).has_value();
        auto update = checkAndInstall();
        running.kill();
        running.waitForFinished();
        QVERIFY(seen);
        QCOMPARE(update.error, std::string("Star Citizen is running"));
        QCOMPARE(readFile(appImage), std::string("old version"));
    }

    void offersNoInstallWithoutSigningKey ()
    {
        QTemporaryDir dir;
        fakeAppImage(dir);
        publishAppImageRelease(server, releaseKey, "new version");
        QVERIFY(start());

        auto update = checkAndInstall();
        QCOMPARE(jsonText(update.status), jsonText(Protocol::SelfUpdateStatus::Available));
        QVERIFY(!update.canInstall);
    }

    void reportsProblemsWithGitHub_data ()
    {
        QTest::addColumn<QByteArray>("failure");
        QTest::addColumn<QByteArray>("answer");
        QTest::addColumn<std::string>("error");
        QTest::newRow("forbidden") << QByteArray("403 Forbidden") << QByteArray() << std::string("rate limit");
        QTest::newRow("too many requests") << QByteArray("429 Too Many Requests") << QByteArray() << std::string("rate limit");
        QTest::newRow("server error") << QByteArray("500 Internal Server Error") << QByteArray() << std::string("HTTP 500");
        QTest::newRow("no JSON") << QByteArray() << QByteArray("<html>") << std::string("unexpected answer");
        QTest::newRow("no object") << QByteArray() << QByteArray("[]") << std::string("unexpected answer");
        QTest::newRow("tag is no text") << QByteArray() << QByteArray("{\"tag_name\": 9}") << std::string("unexpected answer");
        QTest::newRow("unreachable") << QByteArray() << QByteArray() << std::string("network error");
    }

    void reportsProblemsWithGitHub ()
    {
        QFETCH(QByteArray, failure);
        QFETCH(QByteArray, answer);
        QFETCH(std::string, error);
        if(!failure.isEmpty())
            server.failNext("/releases/latest", 1, failure);
        else if(!answer.isEmpty())
            server.setFile("/releases/latest", answer);
        else
            // Nothing listens on port 1
            qputenv("SC_RELEASES_URL", "http://127.0.0.1:1/releases/latest");
        QVERIFY(start());

        auto update = checkAndInstall();
        QCOMPARE(jsonText(update.status), jsonText(Protocol::SelfUpdateStatus::Error));
        QCOMPARE(update.error, error);
        QVERIFY(!update.canInstall);
    }

    void offersNoInstallFromOtherServers ()
    {
        QTemporaryDir dir;
        fakeAppImage(dir);
        qputenv("SC_UPDATE_SIGNING_KEY", QByteArray::fromStdString(releaseKey.publicKeyFile()));
        publishAppImageRelease(server, releaseKey, "new version");
        nlohmann::json release = {{"tag_name", "v9.9.9"},
                                  {"assets",
                                   {{{"name", APPIMAGE_ASSET}, {"browser_download_url", "https://example.org/package"}},
                                    {{"name", "SHA256SUMS"}, {"browser_download_url", "https://example.org/SHA256SUMS"}},
                                    {{"name", "SHA256SUMS.minisig"}, {"browser_download_url", "https://example.org/SHA256SUMS.minisig"}}}}};
        server.setFile("/releases/latest", QByteArray::fromStdString(release.dump()));
        QVERIFY(start());

        auto update = checkAndInstall();
        QCOMPARE(jsonText(update.status), jsonText(Protocol::SelfUpdateStatus::Available));
        QVERIFY(!update.canInstall);
    }

    void keepsTheAppImageWhenTheChecksumsCannotBeDownloaded ()
    {
        QTemporaryDir dir;
        auto appImage = fakeAppImage(dir);
        qputenv("SC_UPDATE_SIGNING_KEY", QByteArray::fromStdString(releaseKey.publicKeyFile()));
        publishAppImageRelease(server, releaseKey, "new version");
        server.failNext("/download/SHA256SUMS", 1, "404 Not Found");
        QVERIFY(start());

        auto update = checkAndInstall();
        QCOMPARE(jsonText(update.status), jsonText(Protocol::SelfUpdateStatus::Error));
        QCOMPARE(update.error, std::string("download failed"));
        QCOMPARE(readFile(appImage), std::string("old version"));
    }

    void keepsTheAppImageInAReadOnlyFolder ()
    {
        if(geteuid() == 0) QSKIP("root can write to read-only folders");
        QTemporaryDir dir;
        auto appImage = fakeAppImage(dir);
        qputenv("SC_UPDATE_SIGNING_KEY", QByteArray::fromStdString(releaseKey.publicKeyFile()));
        publishAppImageRelease(server, releaseKey, "new version");
        QVERIFY(start());
        auto folder = appImage.parent_path();
        std::filesystem::permissions(folder, std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec);

        auto update = checkAndInstall();
        std::filesystem::permissions(folder, std::filesystem::perms::owner_all);
        QCOMPARE(jsonText(update.status), jsonText(Protocol::SelfUpdateStatus::Error));
        QCOMPARE(update.error, std::string("no write permission for the AppImage folder"));
        QCOMPARE(readFile(appImage), std::string("old version"));
        QVERIFY(!std::filesystem::exists(appImage.string() + ".new"));
    }

    void downloadsTheWholeAppImageWhenTheDeltaCannotBeUsed_data ()
    {
        QTest::addColumn<std::string>("zsync");
        QTest::addColumn<bool>("removeAppImage");
        QTest::newRow("unreadable zsync file") << std::string("not a zsync file") << false;
        QTest::newRow("installed AppImage gone") << makeZsync(appImageVersions().second) << true;
    }

    void downloadsTheWholeAppImageWhenTheDeltaCannotBeUsed ()
    {
        QFETCH(std::string, zsync);
        QFETCH(bool, removeAppImage);
        QTemporaryDir dir;
        auto appImage = fakeAppImage(dir);
        auto [oldVersion, newVersion] = appImageVersions();
        std::ofstream(appImage, std::ios::binary) << oldVersion;
        qputenv("SC_UPDATE_SIGNING_KEY", QByteArray::fromStdString(releaseKey.publicKeyFile()));
        publishAppImageRelease(server, releaseKey, newVersion, {}, {}, zsync);
        int fullDownloads = server.requestCount("GET /download/package 200");
        QVERIFY(start());
        if(removeAppImage) std::filesystem::remove(appImage);

        auto update = checkAndInstall();
        QCOMPARE(jsonText(update.status), jsonText(Protocol::SelfUpdateStatus::Installed));
        QVERIFY(readFile(appImage) == newVersion);
        QCOMPARE(server.requestCount("GET /download/package 200"), fullDownloads + 1);
    }

    // A folder that is the whole PATH: only the given package manager claims the launcher
    static void fakePackageManager (const QTemporaryDir& bin, const std::string& program)
    {
        auto path = std::filesystem::path(bin.path().toStdString()) / program;
        std::ofstream(path) << "#!/bin/sh\nexit 0\n";
        std::filesystem::permissions(path, std::filesystem::perms::owner_all);
        qputenv("PATH", bin.path().toUtf8());
    }

    void detectsTheInstalledPackage_data ()
    {
        QTest::addColumn<std::string>("program");
        QTest::addColumn<std::string>("type");
        QTest::newRow("dpkg") << std::string("dpkg") << std::string("deb");
        QTest::newRow("rpm") << std::string("rpm") << std::string("rpm");
        QTest::newRow("pacman") << std::string("pacman") << std::string("arch");
    }

    void detectsTheInstalledPackage ()
    {
        QFETCH(std::string, program);
        QFETCH(std::string, type);
        QTemporaryDir bin;
        fakePackageManager(bin, program);
        QVERIFY(start());

        auto update = checkAndInstall();
        QCOMPARE(update.installType, type);
        // The release only offers an AppImage
        QVERIFY(!update.canInstall);
    }

    void installsThePackageThroughPkexec_data ()
    {
        QTest::addColumn<std::string>("pkexec");
        QTest::addColumn<std::string>("error");
        QTest::newRow("installed") << std::string("exit 0\n") << std::string();
        QTest::newRow("password dialog closed") << std::string("exit 126\n") << std::string("cancelled");
        QTest::newRow("not authorized") << std::string("exit 127\n") << std::string("cancelled");
        QTest::newRow("package manager failed") << std::string("echo 'conflicting files' >&2\nexit 1\n") << std::string("the package manager failed");
        QTest::newRow("package manager crashed") << std::string("kill -SEGV $$\n") << std::string("the package manager crashed");
        QTest::newRow("no pkexec") << std::string() << std::string("pkexec is not available");
    }

    void installsThePackageThroughPkexec ()
    {
        QFETCH(std::string, pkexec);
        QFETCH(std::string, error);
        const std::string asset = "sc-localization-launcher-9.9.9-arch-x86_64.pkg.tar.zst";
        QTemporaryDir bin;
        auto binPath = std::filesystem::path(bin.path().toStdString());
        fakePackageManager(bin, "pacman");
        if(!pkexec.empty())
        {
            // Records the command and the package it was given
            std::ofstream(binPath / "pkexec") << "#!/bin/sh\necho \"$*\" > '" << (binPath / "args").string() << "'\n/bin/cat \"$4\" > '"
                                              << (binPath / "package").string() << "'\n"
                                              << pkexec;
            std::filesystem::permissions(binPath / "pkexec", std::filesystem::perms::owner_all);
        }
        qputenv("SC_UPDATE_SIGNING_KEY", QByteArray::fromStdString(releaseKey.publicKeyFile()));
        std::string sums = sha256Hex("new package") + "  " + asset + "\n";
        publishAppImageRelease(server, releaseKey, "new package", sums);
        nlohmann::json release = {{"tag_name", "v9.9.9"},
                                  {"assets",
                                   {{{"name", asset}, {"browser_download_url", "{base}/download/package"}},
                                    {{"name", "SHA256SUMS"}, {"browser_download_url", "{base}/download/SHA256SUMS"}},
                                    {{"name", "SHA256SUMS.minisig"}, {"browser_download_url", "{base}/download/SHA256SUMS.minisig"}}}}};
        server.setFile("/releases/latest", QByteArray::fromStdString(release.dump()));
        QVERIFY(start());

        auto update = checkAndInstall();
        QCOMPARE(update.installType, std::string("arch"));
        QCOMPARE(update.error, error);
        QCOMPARE(jsonText(update.status), jsonText(error.empty() ? Protocol::SelfUpdateStatus::Installed : Protocol::SelfUpdateStatus::Error));
        if(pkexec.empty()) return;
        auto package = PATHS::CACHE_USER / "launcher-update" / asset;
        QCOMPARE(readFile(binPath / "args"), "pacman -U --noconfirm " + package.string() + "\n");
        QCOMPARE(readFile(binPath / "package"), std::string("new package"));
        // The download is removed afterwards
        QVERIFY(!std::filesystem::exists(package));
    }

    void md4MatchesTheReference ()
    {
        auto md4 = [] (const std::string& text)
        {
            auto digest = Zsync::detail::Md4::digest(reinterpret_cast<const unsigned char*>(text.data()), text.size());
            return QByteArray(reinterpret_cast<const char*>(digest.data()), 16).toHex().toStdString();
        };
        // RFC 1320, appendix A.5
        QCOMPARE(md4(""), std::string("31d6cfe0d16ae931b73c59d7e0c089c0"));
        QCOMPARE(md4("abc"), std::string("a448017aaf21d8525fc10ae87aa6729d"));
        QCOMPARE(md4("12345678901234567890123456789012345678901234567890123456789012345678901234567890"),
                 std::string("e33b4ddc9c38f2199c3e7b164fcc0536"));
    }

    void rollingChecksumMatchesBlockChecksum ()
    {
        std::string data = randomBytes(4096, 1);
        const auto* bytes = reinterpret_cast<const unsigned char*>(data.data());
        auto rolling = Zsync::detail::Rsum::of(bytes, 1024);
        for(size_t x = 0; x + 1024 < data.size(); ++x)
        {
            rolling.roll(bytes[x], bytes[x + 1024], 10);
            auto direct = Zsync::detail::Rsum::of(bytes + x + 1, 1024);
            QCOMPARE(rolling.a, direct.a);
            QCOMPARE(rolling.b, direct.b);
        }
    }

    void zsyncReusesUnchangedBlocks ()
    {
        // The new version has bytes inserted, changed and appended, so blocks move to other offsets
        std::string oldVersion = randomBytes(64 * 1024, 2);
        std::string newVersion = oldVersion;
        newVersion.insert(10000, randomBytes(100, 3));
        newVersion.replace(40000, 50, randomBytes(50, 4));
        newVersion += randomBytes(700, 5);

        auto control = Zsync::parse(makeZsync(newVersion));
        QVERIFY(control);
        QCOMPARE(control->length, uint64_t(newVersion.size()));
        QTemporaryDir dir;
        auto seed = std::filesystem::path(dir.path().toStdString()) / "old";
        auto target = std::filesystem::path(dir.path().toStdString()) / "new";
        std::ofstream(seed, std::ios::binary) << oldVersion;
        auto missing = Zsync::reuse(*control, seed, target);
        QVERIFY(missing);

        uint64_t missingBytes = 0;
        for(const auto& range : *missing) missingBytes += range.end - range.begin;
        // One block around each change, two for the tail
        QVERIFY2(missingBytes <= 5 * 1024, std::to_string(missingBytes).c_str());

        std::string assembled = readFile(target);
        QCOMPARE(assembled.size(), newVersion.size());
        for(const auto& range : *missing)
            assembled.replace(range.begin, range.end - range.begin, newVersion.substr(range.begin, range.end - range.begin));
        QVERIFY(assembled == newVersion);
    }

    void zsyncMergesRangesWithSmallGaps ()
    {
        std::vector<Zsync::Range> ranges{{0, 10}, {20, 30}, {1000, 1010}, {1015, 1020}, {5000, 5010}};
        auto merged = Zsync::merge(ranges, 3);
        QCOMPARE(merged.size(), size_t(3));
        QCOMPARE(merged[0].end, uint64_t(30));
        QCOMPARE(merged[1].begin, uint64_t(1000));
        QCOMPARE(merged[1].end, uint64_t(1020));
        QCOMPARE(merged[2].begin, uint64_t(5000));
        QCOMPARE(Zsync::merge(ranges, 10).size(), ranges.size());
    }

    void rejectsBrokenZsyncFiles ()
    {
        std::string control = makeZsync(randomBytes(5000, 6));
        QVERIFY(Zsync::parse(control));
        QVERIFY(!Zsync::parse(control.substr(0, control.size() - 1)));
        QVERIFY(!Zsync::parse("Recompress: gzip --best\n" + control));
        std::string badBlockSize = control;
        badBlockSize.replace(badBlockSize.find("Blocksize: 1024"), 15, "Blocksize: 1000");
        QVERIFY(!Zsync::parse(badBlockSize));
    }

    // An installed AppImage and the release that replaces part of it
    static std::pair<std::string, std::string> appImageVersions ()
    {
        std::string oldVersion = randomBytes(256 * 1024, 7);
        std::string newVersion = oldVersion;
        newVersion.replace(100000, 3000, randomBytes(3000, 8));
        return {oldVersion, newVersion};
    }

    void installsAppImageUpdateAsDelta ()
    {
        QTemporaryDir dir;
        auto appImage = fakeAppImage(dir);
        auto [oldVersion, newVersion] = appImageVersions();
        std::ofstream(appImage, std::ios::binary) << oldVersion;
        qputenv("SC_UPDATE_SIGNING_KEY", QByteArray::fromStdString(releaseKey.publicKeyFile()));
        publishAppImageRelease(server, releaseKey, newVersion, {}, {}, makeZsync(newVersion));
        int fullDownloads = server.requestCount("GET /download/package 200");
        int partialDownloads = server.requestCount("GET /download/package 206");
        QVERIFY(start());

        auto update = checkAndInstall();
        QCOMPARE(jsonText(update.status), jsonText(Protocol::SelfUpdateStatus::Installed));
        QVERIFY(readFile(appImage) == newVersion);
        QCOMPARE(server.requestCount("GET /download/package 200"), fullDownloads);
        QCOMPARE(server.requestCount("GET /download/package 206"), partialDownloads + 1);
    }

    void deltaUpdateFallsBackToTheWholePackage ()
    {
        QTemporaryDir dir;
        auto appImage = fakeAppImage(dir);
        auto [oldVersion, newVersion] = appImageVersions();
        qputenv("SC_UPDATE_SIGNING_KEY", QByteArray::fromStdString(releaseKey.publicKeyFile()));
        QVERIFY(start());

        // Block checksums of another file: the assembled file fails the signed checksum
        std::ofstream(appImage, std::ios::binary) << oldVersion;
        publishAppImageRelease(server, releaseKey, newVersion, {}, {}, makeZsync(oldVersion));
        int fullDownloads = server.requestCount("GET /download/package 200");
        auto update = checkAndInstall();
        QCOMPARE(jsonText(update.status), jsonText(Protocol::SelfUpdateStatus::Installed));
        QVERIFY(readFile(appImage) == newVersion);
        QCOMPARE(server.requestCount("GET /download/package 200"), fullDownloads + 1);

        // A server that ignores the range sends the whole file, which must not overwrite the reused blocks
        std::ofstream(appImage, std::ios::binary) << oldVersion;
        publishAppImageRelease(server, releaseKey, newVersion, {}, {}, makeZsync(newVersion));
        server.setRangeRequests(false);
        update = checkAndInstall();
        server.setRangeRequests(true);
        QCOMPARE(jsonText(update.status), jsonText(Protocol::SelfUpdateStatus::Installed));
        QVERIFY(readFile(appImage) == newVersion);
        QCOMPARE(server.requestCount("GET /download/package 200"), fullDownloads + 3);
    }

    // Releases on the test server around the tested version 0.6.0, newest first like GitHub lists them
    void publishReleaseList ()
    {
        nlohmann::json releases =
            nlohmann::json::array({{{"tag_name", "v0.7.0-rc1"}, {"prerelease", true}, {"body", "- Not released yet"}},
                                   {{"tag_name", "v0.6.0"}, {"body", "### Added\n\n- Six\n\n### Verify the download\n\nminisign -Vm SHA256SUMS\n"}},
                                   {{"tag_name", "v0.5.1"}, {"body", "- Five one\r\n"}},
                                   {{"tag_name", "v0.5.0"}, {"body", "- Five"}}});
        server.setFile("/releases", QByteArray::fromStdString(releases.dump()));
    }

    // Sends LoadWhatsNew and returns the release notes it brought, empty if none came
    Protocol::WhatsNew loadWhatsNew ()
    {
        size_t from = published();
        backEnd->execute(Protocol::LoadWhatsNew{});
        auto found = waitForState([] (const auto& s) { return !s.whatsNew.version.empty(); }, from, 5000);
        if(!found) return {};
        std::lock_guard lock(mutex);
        return states[*found].whatsNew;
    }

    void showsReleaseNotesOnceAfterAnUpdate ()
    {
        publishReleaseList();
        writeSettingsFile({{"lastSeenVersion", "0.5.0"}});
        QVERIFY(start());

        auto whatsNew = loadWhatsNew();
        QCOMPARE(whatsNew.version, std::string("0.6.0"));
        QCOMPARE(whatsNew.notes, std::string("## 0.6.0\n\n### Added\n\n- Six\n\n## 0.5.1\n\n- Five one"));

        size_t from = published();
        backEnd->execute(Protocol::DismissWhatsNew{});
        QVERIFY(waitForState([] (const auto& s) { return s.whatsNew.version.empty(); }, from));
        QCOMPARE(readSettingsFile().value("lastSeenVersion", ""), std::string("0.6.0"));

        int requests = server.requestCount("GET /releases 200");
        QVERIFY(restart());
        QVERIFY(loadWhatsNew().version.empty());
        QCOMPARE(server.requestCount("GET /releases 200"), requests);
    }

    void newInstallationShowsNoReleaseNotes ()
    {
        publishReleaseList();
        int requests = server.requestCount("GET /releases 200");
        QVERIFY(start());

        QVERIFY(loadWhatsNew().version.empty());
        QCOMPARE(server.requestCount("GET /releases 200"), requests);
        QCOMPARE(readSettingsFile().value("lastSeenVersion", ""), std::string("0.6.0"));
    }

    void launcherSetUpBeforeReleaseNotesShowsTheCurrentOnes ()
    {
        publishReleaseList();
        writeSettingsFile({{"channels", {{"LIVE", {{"installPath", "/games/LIVE"}}}}}});
        QVERIFY(start());

        auto whatsNew = loadWhatsNew();
        QCOMPARE(whatsNew.version, std::string("0.6.0"));
        QCOMPARE(whatsNew.notes, std::string("## 0.6.0\n\n### Added\n\n- Six"));
    }

    void releaseNotesAreAskedForAgainWhenOffline ()
    {
        qputenv("SC_RELEASES_URL", server.url("/offline/latest").toUtf8());
        writeSettingsFile({{"lastSeenVersion", "0.5.0"}});
        QVERIFY(start());

        QVERIFY(loadWhatsNew().version.empty());
        QTRY_COMPARE(server.requestCount("GET /offline 404"), 1);
        QVERIFY(waitForPreviousCommands());
        QCOMPARE(readSettingsFile().value("lastSeenVersion", ""), std::string("0.5.0"));
    }

    void projectSigningKeyIsUsable ()
    {
        // packaging/minisign.pub is embedded at build time; a broken file would silently disable self-updates
        auto key = Minisign::parsePublicKey(UPDATE_SIGNING_KEY);
        QVERIFY2(key, "packaging/minisign.pub is missing or not a minisign public key");
    }

    void minisignRejectsInvalidSignature_data ()
    {
        QTest::addColumn<QByteArray>("signature");
        QTest::addColumn<QByteArray>("data");
        QTest::addColumn<QByteArray>("error");

        const std::string base = releaseKey.sign(SIGNED_DATA, SIGNED_COMMENT);
        const QByteArray data = SIGNED_DATA;
        auto changed = [&base] (int index, auto change)
        {
            QByteArray bytes = decodedLine(base, index);
            change(bytes);
            return withDecodedLine(base, index, bytes);
        };

        QTest::newRow("empty file") << QByteArray() << data << QByteArray("malformed signature file");
        QTest::newRow("three lines") << sigLines(base).mid(0, 3).join('\n') << data << QByteArray("malformed signature file");
        QTest::newRow("no untrusted comment") << withLine(base, 0, "comment: test signature") << data << QByteArray("malformed signature file");
        QTest::newRow("no trusted comment") << withLine(base, 2, QByteArray("trusted comment:") + SIGNED_COMMENT) << data
                                            << QByteArray("malformed signature file");
        QTest::newRow("signature not base64") << withLine(base, 1, "!!!not-base64!!!") << data << QByteArray("malformed signature");
        QTest::newRow("signature too short") << withDecodedLine(base, 1, decodedLine(base, 1).chopped(1)) << data
                                             << QByteArray("malformed signature");
        QTest::newRow("signature too long") << withDecodedLine(base, 1, decodedLine(base, 1) + '\0') << data << QByteArray("malformed signature");
        QTest::newRow("unknown algorithm") << changed(1, [] (QByteArray& b) { b.replace(0, 2, "XX"); }) << data
                                           << QByteArray("unknown signature algorithm");
        QTest::newRow("lower-case algorithm") << changed(1, [] (QByteArray& b) { b.replace(0, 2, "ed"); }) << data
                                              << QByteArray("unknown signature algorithm");
        QTest::newRow("tampered data") << QByteArray::fromStdString(base) << data + "x" << QByteArray("signature does not match");
        QTest::newRow("flipped signature bit") << changed(1, [] (QByteArray& b) { b[10] = static_cast<char>(b[10] ^ 0x01); }) << data
                                               << QByteArray("signature does not match");
        QTest::newRow("prehashed relabelled as legacy")
            << changed(1, [] (QByteArray& b) { b[1] = 'd'; }) << data << QByteArray("signature does not match");
        // Passes the key ID check, so only the Ed25519 verification can catch it
        TestSigningKey other;
        QByteArray otherSignature = decodedLine(other.sign(SIGNED_DATA, SIGNED_COMMENT), 1);
        otherSignature.replace(2, 8, decodedLine(base, 1).mid(2, 8));
        QTest::newRow("other key, copied key id") << withDecodedLine(base, 1, otherSignature) << data << QByteArray("signature does not match");
        QTest::newRow("swapped trusted comment") << withLine(base, 2, "trusted comment: sc-localization-launcher v9.9.10") << data
                                                 << QByteArray("trusted comment is not signed");
        QTest::newRow("global signature not base64") << withLine(base, 3, "###") << data << QByteArray("trusted comment is not signed");
        QTest::newRow("global signature too short")
            << withDecodedLine(base, 3, decodedLine(base, 3).chopped(1)) << data << QByteArray("trusted comment is not signed");
        QTest::newRow("flipped global signature bit")
            << changed(3, [] (QByteArray& b) { b[0] = static_cast<char>(b[0] ^ 0x01); }) << data << QByteArray("trusted comment is not signed");
        QTest::newRow("missing global signature") << withLine(base, 3, "") << data << QByteArray("malformed signature file");
    }

    void minisignRejectsInvalidSignature ()
    {
        QFETCH(QByteArray, signature);
        QFETCH(QByteArray, data);
        QFETCH(QByteArray, error);
        auto key = Minisign::parsePublicKey(releaseKey.publicKeyFile());
        QVERIFY(key);

        auto result = Minisign::verify(*key, signature.toStdString(), data.toStdString());
        QVERIFY(!result.valid);
        QCOMPARE(QByteArray::fromStdString(result.error), error);
        QVERIFY(result.trustedComment.empty());
    }

    void minisignAcceptsSignedData_data ()
    {
        QTest::addColumn<QByteArray>("signature");
        QTest::addColumn<QByteArray>("comment");

        const QByteArray base = QByteArray::fromStdString(releaseKey.sign(SIGNED_DATA, SIGNED_COMMENT));
        QTest::newRow("prehashed") << base << QByteArray(SIGNED_COMMENT);
        QTest::newRow("legacy") << QByteArray::fromStdString(releaseKey.sign(SIGNED_DATA, SIGNED_COMMENT, false)) << QByteArray(SIGNED_COMMENT);
        QTest::newRow("CRLF line endings") << QByteArray(base).replace("\n", "\r\n") << QByteArray(SIGNED_COMMENT);
        QTest::newRow("empty trusted comment") << QByteArray::fromStdString(releaseKey.sign(SIGNED_DATA, "")) << QByteArray();
    }

    void minisignAcceptsSignedData ()
    {
        QFETCH(QByteArray, signature);
        QFETCH(QByteArray, comment);
        auto key = Minisign::parsePublicKey(releaseKey.publicKeyFile());
        QVERIFY(key);

        auto result = Minisign::verify(*key, signature.toStdString(), SIGNED_DATA);
        QVERIFY2(result.valid, result.error.c_str());
        QCOMPARE(QByteArray::fromStdString(result.trustedComment), comment);
        QVERIFY(result.error.empty());
    }

    void minisignRejectsMalformedPublicKey_data ()
    {
        QTest::addColumn<QByteArray>("publicKey");

        const QByteArray raw = QByteArray::fromBase64(QByteArray::fromStdString(releaseKey.publicKeyFile()).split('\n')[1]);
        const QByteArray comment = "untrusted comment: test key\n";
        QByteArray wrongAlgorithm = raw;
        wrongAlgorithm[1] = 'D';

        QTest::newRow("empty") << QByteArray();
        QTest::newRow("only comment") << comment;
        QTest::newRow("not base64") << comment + "!!!\n";
        QTest::newRow("too short") << comment + raw.chopped(1).toBase64();
        QTest::newRow("too long") << comment + (raw + '\0').toBase64();
        QTest::newRow("wrong algorithm") << comment + wrongAlgorithm.toBase64();
    }

    void minisignRejectsMalformedPublicKey ()
    {
        QFETCH(QByteArray, publicKey);
        QVERIFY(!Minisign::parsePublicKey(publicKey.toStdString()).has_value());

        // The unchanged key file is accepted, so the rows above fail only because of their change
        const std::string pub = releaseKey.publicKeyFile();
        const QByteArray raw = QByteArray::fromBase64(QByteArray::fromStdString(pub).split('\n')[1]);
        QCOMPARE(raw.size(), qsizetype(42));
        auto key = Minisign::parsePublicKey(pub);
        QVERIFY(key);
        QCOMPARE(QByteArray(reinterpret_cast<const char*>(key->keyId.data()), qsizetype(key->keyId.size())), raw.mid(2, 8));
        QCOMPARE(QByteArray(reinterpret_cast<const char*>(key->key.data()), qsizetype(key->key.size())), raw.mid(10, 32));
    }

    void changedTranslationFileIsDamaged ()
    {
        QTemporaryDir game;
        QVERIFY(installGerman(game));
        // A game update puts its own global.ini in place while the launcher is closed
        std::ofstream(std::filesystem::path(game.path().toStdString()) / "data/Localization/german_(germany)/global.ini") << "from the game\n";

        QVERIFY(restart());
        QVERIFY(waitForState([] (const auto& s) { return channel(s, "LIVE").status == ChannelStatus::Damaged; }));
    }

    void missingUserCfgLineIsDamaged ()
    {
        QTemporaryDir game;
        QVERIFY(installGerman(game));
        std::ofstream(std::filesystem::path(game.path().toStdString()) / "user.cfg") << "r_DisplayInfo = 2\n";

        QVERIFY(restart());
        QVERIFY(waitForState([] (const auto& s) { return channel(s, "LIVE").status == ChannelStatus::Damaged; }));
    }

    void updateRepairsDamagedChannel ()
    {
        QTemporaryDir game;
        auto ini = std::filesystem::path(game.path().toStdString()) / "data/Localization/german_(germany)/global.ini";
        QVERIFY(installGerman(game));
        std::ofstream(ini) << "from the game\n";
        QVERIFY(restart());
        QVERIFY(waitForState([] (const auto& s) { return channel(s, "LIVE").status == ChannelStatus::Damaged; }));

        // The source has not changed, but a damaged channel must not get "not modified"
        int downloads = server.requestCount("GET /de.ini 200");
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        QCOMPARE(server.requestCount("GET /de.ini 200"), downloads + 1);
        QCOMPARE(QByteArray::fromStdString(readFile(ini)), TRANSLATION);
        QVERIFY(channel(latest(), "LIVE").status == ChannelStatus::Installed);
    }

    void repairDownloadsAgain ()
    {
        QTemporaryDir game;
        auto ini = std::filesystem::path(game.path().toStdString()) / "data/Localization/german_(germany)/global.ini";
        QVERIFY(installGerman(game));
        // Changed while the launcher runs, so the check at start has not seen it
        std::ofstream(ini) << "broken\n";

        int downloads = server.requestCount("GET /de.ini 200");
        size_t from = published();
        backEnd->execute(Protocol::RepairChannel{"LIVE"});
        auto running = waitForState([] (const auto& s) { return s.update == UpdateStatus::Running; }, from);
        QVERIFY(running);
        QVERIFY(waitForState([] (const auto& s) { return s.update == UpdateStatus::Succeeded; }, *running + 1));
        QCOMPARE(server.requestCount("GET /de.ini 200"), downloads + 1);
        QCOMPARE(QByteArray::fromStdString(readFile(ini)), TRANSLATION);
    }

    void failedUpdateMarksTheChannel ()
    {
        QTemporaryDir game;
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", game.path().toStdString()});
        // Both German full URLs answer 404
        QVERIFY(setLanguage("LIVE", "de-full"));
        QCOMPARE(runUpdate(), UpdateStatus::Failed);
        QVERIFY(channel(latest(), "LIVE").status == ChannelStatus::Failed);

        QVERIFY(setLanguage("LIVE", "de"));
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        QVERIFY(channel(latest(), "LIVE").status == ChannelStatus::Installed);
    }

    void noticesPerChannelAndLanguage ()
    {
        QVERIFY(start());
        auto live = channel(latest(), "LIVE");
        auto ptu = channel(latest(), "PTU");

        QCOMPARE(live.notices.at("de"), std::string("Wird vorbereitet"));
        QCOMPARE(ptu.notices.at("de"), std::string("Allgemeiner Hinweis"));
        // Shown as plain text: the markup stays visible as characters, the line break becomes a space
        QCOMPARE(live.notices.at("fr"), std::string("<b>Bêta</b> zweite Zeile"));
        QCOMPARE(live.notices.at("de-full"), std::string(120, 'x') + "…");
        QVERIFY(!live.notices.contains("en"));
    }

    // Waits until the LIVE row shows this own source
    bool setCustomSource (const std::string& url, const std::string& folder)
    {
        size_t from = published();
        backEnd->execute(Protocol::SetCustomSource{"LIVE", url, folder});
        return waitForState([&] (const auto& s) { return channel(s, "LIVE").custom.url == url; }, from).has_value();
    }

    void customSourceIsInstalledLikeALanguage ()
    {
        QTemporaryDir game;
        auto gamePath = std::filesystem::path(game.path().toStdString());
        server.setFile("/custom.ini", "custom_key=Eigene Quelle\n");
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", gamePath.string()});
        QVERIFY(setCustomSource(server.url("/custom.ini").toStdString(), "french_(france)"));
        auto live = channel(latest(), "LIVE");
        QVERIFY(std::find(live.availableLanguages.begin(), live.availableLanguages.end(), Protocol::CUSTOM) != live.availableLanguages.end());
        // Only this channel offers it
        auto ptu = channel(latest(), "PTU").availableLanguages;
        QVERIFY(std::find(ptu.begin(), ptu.end(), Protocol::CUSTOM) == ptu.end());

        QVERIFY(setLanguage("LIVE", Protocol::CUSTOM));
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        QCOMPARE(readFile(gamePath / "data/Localization/french_(france)/global.ini"), std::string("custom_key=Eigene Quelle\n"));
        QVERIFY(readFile(gamePath / "user.cfg").find("g_language = french_(france)") != std::string::npos);
        QVERIFY(channel(latest(), "LIVE").status == ChannelStatus::Installed);
        QCOMPARE(jsonText(readSettingsFile()["channels"]["LIVE"]["custom"]["folder"]), jsonText("french_(france)"));

        // Back to English removes the files of the own source
        QVERIFY(setLanguage("LIVE", Protocol::ENGLISH));
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        QVERIFY(!std::filesystem::exists(gamePath / "data"));
    }

    void changedCustomFolderRemovesTheOldOne ()
    {
        QTemporaryDir game;
        auto gamePath = std::filesystem::path(game.path().toStdString());
        server.setFile("/custom.ini", "custom_key=Eigene Quelle\n");
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", gamePath.string()});
        QVERIFY(setCustomSource(server.url("/custom.ini").toStdString(), "french_(france)"));
        QVERIFY(setLanguage("LIVE", Protocol::CUSTOM));
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);

        size_t from = published();
        backEnd->execute(Protocol::SetCustomSource{"LIVE", server.url("/custom.ini").toStdString(), "spanish_(spain)"});
        QVERIFY(waitForState([] (const auto& s) { return channel(s, "LIVE").custom.folder == "spanish_(spain)"; }, from));
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        QVERIFY(std::filesystem::exists(gamePath / "data/Localization/spanish_(spain)/global.ini"));
        QVERIFY(!std::filesystem::exists(gamePath / "data/Localization/french_(france)"));
    }

    void rejectsUnsafeCustomSources ()
    {
        QVERIFY(start());
        backEnd->execute(Protocol::SetCustomSource{"LIVE", "http://example.com/global.ini", "german_(germany)"});
        backEnd->execute(Protocol::SetCustomSource{"LIVE", server.url("/custom.ini").toStdString(), "../../outside"});
        backEnd->execute(Protocol::SetCustomSource{"LIVE", server.url("/custom.ini").toStdString(), ""});
        // Without a valid source "custom" cannot be chosen either
        backEnd->execute(Protocol::SetLanguage{"LIVE", Protocol::CUSTOM});
        QVERIFY(waitForPreviousCommands());
        QCOMPARE(channel(latest(), "LIVE").custom.url, std::string());
        QCOMPARE(channel(latest(), "LIVE").language, Protocol::ENGLISH);
    }

    void removingTheChosenSourceFallsBackToEnglish ()
    {
        QVERIFY(start());
        QVERIFY(setCustomSource(server.url("/custom.ini").toStdString(), "german_(germany)"));
        QVERIFY(setLanguage("LIVE", Protocol::CUSTOM));

        size_t from = published();
        backEnd->execute(Protocol::SetCustomSource{"LIVE", "", ""});
        QVERIFY(waitForState([] (const auto& s) { return channel(s, "LIVE").custom.url.empty(); }, from));
        QCOMPARE(channel(latest(), "LIVE").language, Protocol::ENGLISH);
    }

    void startsTheRsiLauncherWithoutElectronNodeMode ()
    {
        // VS Code and other Electron apps pass this on; the RSI Launcher would then quit with "bad option"
        qputenv("ELECTRON_RUN_AS_NODE", "1");
        qputenv("PATH", "/usr/bin:/bin");
        QTemporaryDir prefix;
        auto root = std::filesystem::path(prefix.path().toStdString());
        auto rsiLauncher =
            lugPrefix(prefix, std::string("echo \"${ELECTRON_RUN_AS_NODE-unset}\" > electron-env\necho $$ > pid\n") + fakeRsiLauncher());

        auto result = updateAndStartGame(rsiLauncher);
        QProcess::execute("kill", {QString::fromStdString(readFile(root / "pid")).trimmed()});
        qunsetenv("ELECTRON_RUN_AS_NODE");
        QCOMPARE(result, std::optional(GameStart::Running));
        QCOMPARE(readFile(root / "electron-env"), std::string("unset\n"));
        // Once it quits, the launcher is ready to start it again
        QVERIFY(waitForState([] (const auto& s) { return s.game == GameStart::Idle; }, published() - 1));
    }

    void recognisesTheGameAmongTheRunningPrograms ()
    {
        using Process = UpdateManager::GameProcess;
        auto game = testGameProgram();
        auto launcher = testRsiLauncherProgram();
        QVERIFY(UpdateManager::gameProcessAmong({}) == Process::None);
        QVERIFY(UpdateManager::gameProcessAmong({"/usr/bin/bash", "explorer.exe", "x" + game}) == Process::None);
        // Windows lists file names, Wine's command line starts with a Windows path, a native program has a Linux path
        QVERIFY(UpdateManager::gameProcessAmong({launcher}) == Process::Launcher);
        QVERIFY(UpdateManager::gameProcessAmong({"C:\\Program Files\\Roberts Space Industries\\RSI Launcher\\" + launcher}) == Process::Launcher);
        QVERIFY(UpdateManager::gameProcessAmong({"/opt/" + launcher}) == Process::Launcher);
        // Windows does not care about case; the game counts over the RSI Launcher
        QVERIFY(UpdateManager::gameProcessAmong({launcher, QString::fromStdString(game).toUpper().toStdString()}) == Process::Game);
    }

    void startsTheGameWithoutUpdate ()
    {
        qputenv("PATH", "/usr/bin:/bin");
        QTemporaryDir prefix;
        auto root = std::filesystem::path(prefix.path().toStdString());
        auto rsiLauncher = lugPrefix(prefix, std::string("echo $$ > pid\n") + fakeRsiLauncher());

        QVERIFY(start());
        backEnd->execute(Protocol::SetRsiLauncherPath{rsiLauncher.string()});
        backEnd->execute(Protocol::StartGame{});
        auto running = waitForState([] (const auto& s) { return s.game == GameStart::Running; });
        QProcess::execute("kill", {QString::fromStdString(readFile(root / "pid")).trimmed()});
        QVERIFY(running);
        // Nothing was downloaded
        QCOMPARE(latest().update, UpdateStatus::Idle);
    }

    void noticesAnRsiLauncherStartedElsewhere ()
    {
        qputenv("PATH", "/usr/bin:/bin");
        QVERIFY(start());
        QProcess rsiLauncher;
        rsiLauncher.start("/bin/bash", {"-c", QString::fromStdString(fakeRsiLauncher())});
        QVERIFY(rsiLauncher.waitForStarted());
        auto running = waitForState([] (const auto& s) { return s.game == GameStart::Running; });
        rsiLauncher.kill();
        rsiLauncher.waitForFinished();
        QVERIFY(running);
        QVERIFY(waitForState([] (const auto& s) { return s.game == GameStart::Idle; }, *running));
    }

    void doesNotUpdateWhileTheGameRuns ()
    {
        qputenv("PATH", "/usr/bin:/bin");
        QTemporaryDir gameFolder;
        QVERIFY(installGerman(gameFolder));
        QProcess game;
        game.start("/bin/bash", {"-c", QString::fromStdString(fakeWineProcess(testGameProgram()))});
        QVERIFY(game.waitForStarted());
        auto playing = waitForState([] (const auto& s) { return s.game == GameStart::Playing; });

        // Ignored while the game reads the files; the marker shows the command has been handled
        size_t from = published();
        backEnd->execute(Protocol::StartUpdate{});
        QVERIFY(waitForPreviousCommands());
        bool updated = false;
        {
            std::lock_guard lock(mutex);
            for(size_t i = from; i < states.size(); ++i) updated |= states[i].update == UpdateStatus::Running;
        }
        game.kill();
        game.waitForFinished();
        QVERIFY(playing);
        QVERIFY(!updated);
        QVERIFY(waitForState([] (const auto& s) { return s.game == GameStart::Idle; }, *playing));
    }

    // A LUG Helper prefix with the game's caches, the GraphicsSettings beside them, the prefix's Mesa cache, the DXVK and
    // vkd3d caches of LIVE, and a "shaders" symlink that leads out of the prefix. Returns the LIVE folder.
    static std::filesystem::path cachePrefix (const std::filesystem::path& prefix, const std::filesystem::path& outside)
    {
        auto write = [] (const std::filesystem::path& file, size_t bytes)
        {
            std::filesystem::create_directories(file.parent_path());
            std::ofstream(file, std::ios::binary) << std::string(bytes, 'x');
        };
        auto version = prefix / "drive_c/users/steamuser/AppData/Local/Star Citizen/starcitizen_(sc-alpha-4.8.0)_abc_0";
        write(version / "shaders/a.bin", 1000);
        write(version / "vulkanshadercache/b.bin", 2000);
        write(version / "GraphicsSettings/GraphicsSettings.json", 10);
        write(prefix / "mesa_shader_cache/index", 300);
        auto live = prefix / "drive_c/Program Files/Roberts Space Industries/StarCitizen/LIVE";
        write(live / "StarCitizen.dxvk-cache", 40);
        write(live / "Bin64/vkd3d-proton.cache", 50);
        write(live / "Bin64/StarCitizen.exe", 5);
        write(outside / "keep.bin", 70);
        auto other = prefix / "drive_c/users/steamuser/AppData/Local/Star Citizen/starcitizen_(sc-alpha-4.7.0)_abc_0";
        std::filesystem::create_directories(other);
        std::filesystem::create_directory_symlink(outside, other / "shaders");
        return live;
    }

    Protocol::Caches scanCaches ()
    {
        size_t from = published();
        backEnd->execute(Protocol::ScanCaches{});
        auto found = waitForState([] (const auto& s) { return s.caches.scanned && !s.caches.busy; }, from);
        if(!found) return {};
        std::lock_guard lock(mutex);
        return states[*found].caches;
    }

    void clearsOnlyTheShaderCachesItFound ()
    {
        QTemporaryDir prefixDir, outsideDir;
        std::filesystem::path prefix = prefixDir.path().toStdString();
        std::filesystem::path outside = outsideDir.path().toStdString();
        auto live = cachePrefix(prefix, outside);
        auto userCache = PATHS::xdgDir("XDG_CACHE_HOME", ".cache") / "mesa_shader_cache";
        requireTestHome(userCache);
        std::filesystem::create_directories(userCache);
        std::ofstream(userCache / "index") << "shared";
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", live.string()});

        auto caches = scanCaches();
        std::map<std::string, std::pair<std::string, uint64_t>> found;
        for(const auto& entry : caches.entries) found[entry.path] = {entry.kind, entry.bytes};
        auto version = prefix / "drive_c/users/steamuser/AppData/Local/Star Citizen/starcitizen_(sc-alpha-4.8.0)_abc_0";
        std::map<std::string, std::pair<std::string, uint64_t>> expected{{(version / "shaders").string(), {"game", 1000}},
                                                                         {(version / "vulkanshadercache").string(), {"game", 2000}},
                                                                         {(prefix / "mesa_shader_cache").string(), {"prefix", 300}},
                                                                         {(live / "StarCitizen.dxvk-cache").string(), {"dxvk", 40}},
                                                                         {(live / "Bin64/vkd3d-proton.cache").string(), {"dxvk", 50}},
                                                                         {userCache.string(), {"user", 6}}};
        QCOMPARE(found, expected);

        // Everything but the cache shared with other programs, plus paths the scan never offered
        std::vector<std::string> paths;
        for(const auto& [path, entry] : expected)
            if(entry.first != "user") paths.push_back(path);
        paths.push_back((outside / "keep.bin").string());
        paths.push_back((version / "GraphicsSettings").string());
        size_t from = published();
        backEnd->execute(Protocol::ClearCaches{paths});
        auto done =
            waitForState([] (const auto& s)
                         { return !s.caches.busy && !s.caches.entries.empty() && s.caches.entries[0].result != Protocol::CacheResult::None; }, from);
        QVERIFY(done);
        {
            std::lock_guard lock(mutex);
            for(const auto& entry : states[*done].caches.entries)
                QCOMPARE(jsonText(entry.result), jsonText(entry.kind == "user" ? Protocol::CacheResult::None : Protocol::CacheResult::Deleted));
        }
        for(const auto& [path, entry] : expected) QCOMPARE(std::filesystem::exists(path), entry.first == "user");
        QVERIFY(std::filesystem::exists(version / "GraphicsSettings/GraphicsSettings.json"));
        QVERIFY(std::filesystem::exists(outside / "keep.bin"));
        QVERIFY(std::filesystem::exists(live / "Bin64/StarCitizen.exe"));
    }

    void listsTheDiskSpaceOfChannelsAndPrefix ()
    {
        QTemporaryDir prefixDir, outsideDir;
        std::filesystem::path prefix = prefixDir.path().toStdString();
        auto live = cachePrefix(prefix, outsideDir.path().toStdString());
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", live.string()});

        auto usage = [] (const Protocol::Caches& caches)
        {
            std::map<std::string, std::pair<std::string, uint64_t>> result;
            for(const auto& entry : caches.usage)
                if(entry.kind != "free") result[entry.kind + " " + entry.name] = {entry.path, entry.bytes};
            return result;
        };
        auto caches = scanCaches();
        // LIVE: two DXVK caches and the program; the prefix: the game's caches, its GraphicsSettings and the Mesa cache,
        // without LIVE inside it and without the symlink that leads out
        std::map<std::string, std::pair<std::string, uint64_t>> expected{{"channel LIVE", {live.string(), 40 + 50 + 5}},
                                                                         {"prefix ", {prefix.string(), 1000 + 2000 + 10 + 300}}};
        QCOMPARE(usage(caches), expected);
        // Both are on the same drive
        QCOMPARE(std::count_if(caches.usage.begin(), caches.usage.end(), [] (const auto& e) { return e.kind == "free"; }), 1);

        std::vector<std::string> paths;
        for(const auto& entry : caches.entries)
            if(entry.kind != "user") paths.push_back(entry.path);
        size_t from = published();
        backEnd->execute(Protocol::ClearCaches{paths});
        auto done =
            waitForState([] (const auto& s)
                         { return !s.caches.busy && !s.caches.entries.empty() && s.caches.entries[0].result != Protocol::CacheResult::None; }, from);
        QVERIFY(done);
        std::lock_guard lock(mutex);
        expected = {{"channel LIVE", {live.string(), 5}}, {"prefix ", {prefix.string(), 10}}};
        QCOMPARE(usage(states[*done].caches), expected);
    }

    void doesNotClearCachesWhileTheGameRuns ()
    {
        qputenv("PATH", "/usr/bin:/bin");
        QTemporaryDir prefixDir, outsideDir;
        auto live = cachePrefix(prefixDir.path().toStdString(), outsideDir.path().toStdString());
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", live.string()});
        auto caches = scanCaches();
        QVERIFY(!caches.entries.empty());

        QProcess game;
        game.start("/bin/bash", {"-c", QString::fromStdString(fakeWineProcess(testGameProgram()))});
        QVERIFY(game.waitForStarted());
        QVERIFY(waitForState([] (const auto& s) { return s.game == GameStart::Playing; }));
        std::string path = caches.entries.front().path;
        size_t from = published();
        backEnd->execute(Protocol::ClearCaches{{path}});
        auto refused = waitForState([] (const auto& s) { return s.caches.entries.front().result == Protocol::CacheResult::GameRunning; }, from);
        game.kill();
        game.waitForFinished();
        QVERIFY(refused);
        QVERIFY(std::filesystem::exists(path));
    }

    // A small Star Citizen library: LIVE with game files, its own logs and login, and a symlink that leads out of it.
    // Returns the library folder.
    static std::filesystem::path channelLibrary (const std::filesystem::path& root, const std::filesystem::path& outside)
    {
        auto write = [] (const std::filesystem::path& file, size_t bytes)
        {
            std::filesystem::create_directories(file.parent_path());
            std::ofstream(file, std::ios::binary) << std::string(bytes, 'x');
        };
        auto library = root / "Roberts Space Industries/StarCitizen";
        write(library / "LIVE/Data.p4k", 300);
        write(library / "LIVE/Bin64/StarCitizen.exe", 50);
        write(library / "LIVE/data/Localization/german_(germany)/global.ini", 20);
        write(library / "LIVE/user.cfg", 10);
        write(library / "LIVE/Game.log", 7);
        write(library / "LIVE/logbackups/old.log", 7);
        write(library / "LIVE/loginData.json", 7);
        write(outside / "keep.bin", 70);
        std::filesystem::create_directory_symlink(outside, library / "LIVE/outside");
        return library;
    }

    static std::set<std::string> entriesOf (const std::filesystem::path& folder)
    {
        std::set<std::string> names;
        for(const auto& entry : std::filesystem::directory_iterator(folder)) names.insert(entry.path().filename().string());
        return names;
    }

    static Protocol::ChannelFolder folderOf (const Protocol::ChannelFolders& folders, const std::string& name)
    {
        auto it = std::find_if(folders.folders.begin(), folders.folders.end(), [&] (const auto& f) { return f.name == name; });
        return it != folders.folders.end() ? *it : Protocol::ChannelFolder{};
    }

    Protocol::ChannelFolders scanChannelFolders ()
    {
        size_t from = published();
        backEnd->execute(Protocol::ScanChannelFolders{});
        auto found = waitForState([] (const auto& s) { return s.channelFolders.scanned && !s.channelFolders.busy; }, from);
        if(!found) return {};
        std::lock_guard lock(mutex);
        return states[*found].channelFolders;
    }

    // Sends a CreateChannel or RemoveChannel and returns the state that shows its result
    Protocol::State channelCommand (const Protocol::Command& command, const std::string& channel)
    {
        // A state published before the command was handled may still show the result of the one before
        if(!waitForPreviousCommands()) return {};
        auto handled = latest().handledCommands;
        size_t from = published();
        backEnd->execute(command);
        auto done = waitForState(
            [&] (const auto& s)
            {
                return s.handledCommands > handled && !s.channelFolders.busy && s.channelFolders.resultChannel == channel &&
                       !s.channelFolders.result.empty();
            },
            from);
        if(!done) return {};
        std::lock_guard lock(mutex);
        return states[*done];
    }

    void createsAChannelFromLiveAndRemovesIt ()
    {
        QTemporaryDir rootDir, outsideDir;
        std::filesystem::path outside = outsideDir.path().toStdString();
        auto library = channelLibrary(rootDir.path().toStdString(), outside);
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", (library / "LIVE").string()});
        QVERIFY(setLanguage("PTU", "de"));

        auto folders = scanChannelFolders();
        // Without its logs and its login
        QCOMPARE(folders.copyBytes, uint64_t(300 + 50 + 20 + 10));
        QVERIFY(folders.freeBytes > 0);
        auto live = folderOf(folders, "LIVE");
        QVERIFY(live.exists && !live.canCreate && !live.canRemove);
        QCOMPARE(live.bytes, uint64_t(401));
        for(const char* name : {"PTU", "EPTU", "TECH-PREVIEW"})
        {
            auto folder = folderOf(folders, name);
            QVERIFY(folder.canCreate && !folder.exists && !folder.canRemove);
            QCOMPARE(folder.path, (library / name).string());
        }
        QVERIFY(!folderOf(folders, "HOTFIX").canCreate);

        auto state = channelCommand(Protocol::CreateChannel{"PTU"}, "PTU");
        QCOMPARE(state.channelFolders.result, std::string("created"));
        QCOMPARE(channel(state, "PTU").installPath, (library / "PTU").string());
        QCOMPARE(channel(state, "PTU").language, std::string("de"));
        QCOMPARE(entriesOf(library), (std::set<std::string>{"LIVE", "PTU"}));
        QCOMPARE(entriesOf(library / "PTU"), (std::set<std::string>{"Bin64", "Data.p4k", "data", "outside", "user.cfg"}));
        QCOMPARE(readFile(library / "PTU/Data.p4k"), std::string(300, 'x'));
        QCOMPARE(std::filesystem::last_write_time(library / "PTU/Data.p4k"), std::filesystem::last_write_time(library / "LIVE/Data.p4k"));
        QVERIFY(std::filesystem::is_symlink(library / "PTU/outside"));
        // Never a hard link
        QCOMPARE(std::filesystem::hard_link_count(library / "LIVE/Data.p4k"), uintmax_t(1));
        auto ptu = folderOf(state.channelFolders, "PTU");
        QVERIFY(ptu.exists && ptu.canRemove && !ptu.canCreate);
        QCOMPARE(ptu.bytes, uint64_t(380));
        QCOMPARE(jsonText(readSettingsFile()["channels"]["PTU"]["installPath"]), jsonText((library / "PTU").string()));

        // What the player chose for the channel survives its folder
        backEnd->execute(Protocol::SetTextOverrides{.channel = "PTU", .lines = "test_key=Eigener Text"});
        backEnd->execute(Protocol::SetNotifications{.channel = "PTU", .enabled = true});
        QVERIFY(waitForPreviousCommands());
        state = channelCommand(Protocol::RemoveChannel{"PTU"}, "PTU");
        QCOMPARE(state.channelFolders.result, std::string("removed"));
        QCOMPARE(entriesOf(library), (std::set<std::string>{"LIVE"}));
        QCOMPARE(channel(state, "PTU").installPath, std::string());
        QCOMPARE(channel(state, "PTU").language, std::string("de"));
        QCOMPARE(channel(state, "PTU").textOverrides, std::string("test_key=Eigener Text"));
        QVERIFY(channel(state, "PTU").notifications);
        QVERIFY(folderOf(state.channelFolders, "PTU").canCreate);
        // The symlink went, not what it pointed to
        QVERIFY(std::filesystem::exists(outside / "keep.bin"));
        QCOMPARE(readFile(library / "LIVE/Data.p4k"), std::string(300, 'x'));
    }

    void refusesUnsafeChannelFolderChanges ()
    {
        qputenv("PATH", "/usr/bin:/bin");
        QTemporaryDir rootDir, outsideDir;
        std::filesystem::path root = rootDir.path().toStdString();
        std::filesystem::path outside = outsideDir.path().toStdString();
        auto library = channelLibrary(root, outside);
        std::filesystem::create_directories(library / "EPTU");
        std::ofstream(library / "EPTU/keep.txt") << "mine";
        std::filesystem::create_directories(root / "elsewhere");
        std::ofstream(root / "elsewhere/keep.txt") << "mine";
        std::filesystem::create_directory_symlink(outside, library / "PTU");
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", (library / "LIVE").string()});
        backEnd->execute(Protocol::SetInstallPath{"PTU", (library / "PTU").string()});
        backEnd->execute(Protocol::SetInstallPath{"TECH-PREVIEW", (root / "elsewhere").string()});

        auto folders = scanChannelFolders();
        for(const char* name : {"LIVE", "PTU", "EPTU", "TECH-PREVIEW"}) QVERIFY(!folderOf(folders, name).canCreate);
        for(const char* name : {"LIVE", "PTU", "TECH-PREVIEW"}) QVERIFY(!folderOf(folders, name).canRemove);

        auto refused = [&] (const Protocol::Command& command, const std::string& channel)
        { return channelCommand(command, channel).channelFolders.result; };
        QCOMPARE(refused(Protocol::RemoveChannel{"LIVE"}, "LIVE"), std::string("live"));
        // Not empty, a symlink, or no channel made from LIVE
        QCOMPARE(refused(Protocol::CreateChannel{"EPTU"}, "EPTU"), std::string("exists"));
        QCOMPARE(refused(Protocol::CreateChannel{"PTU"}, "PTU"), std::string("exists"));
        QCOMPARE(refused(Protocol::CreateChannel{"HOTFIX"}, "HOTFIX"), std::string("notAllowed"));
        // A symlink, and a folder that is not named after its channel
        QCOMPARE(refused(Protocol::RemoveChannel{"PTU"}, "PTU"), std::string("notAllowed"));
        QCOMPARE(refused(Protocol::RemoveChannel{"TECH-PREVIEW"}, "TECH-PREVIEW"), std::string("notAllowed"));
        QCOMPARE(refused(Protocol::RemoveChannel{"EPTU"}, "EPTU"), std::string("notFound"));

        backEnd->execute(Protocol::SetInstallPath{"EPTU", (library / "EPTU").string()});
        QProcess game;
        game.start("/bin/bash", {"-c", QString::fromStdString(fakeWineProcess(testGameProgram()))});
        QVERIFY(game.waitForStarted());
        QVERIFY(waitForState([] (const auto& s) { return s.game == GameStart::Playing; }));
        auto removed = refused(Protocol::RemoveChannel{"EPTU"}, "EPTU");
        auto created = refused(Protocol::CreateChannel{"TECH-PREVIEW"}, "TECH-PREVIEW");
        game.kill();
        game.waitForFinished();
        QCOMPARE(removed, std::string("gameRunning"));
        QCOMPARE(created, std::string("gameRunning"));

        QCOMPARE(entriesOf(library), (std::set<std::string>{"LIVE", "PTU", "EPTU"}));
        QCOMPARE(readFile(library / "EPTU/keep.txt"), std::string("mine"));
        QCOMPARE(readFile(root / "elsewhere/keep.txt"), std::string("mine"));
        QVERIFY(std::filesystem::exists(outside / "keep.bin"));
        QCOMPARE(std::filesystem::file_size(library / "LIVE/Data.p4k"), uintmax_t(300));
    }

    void aStoppedChannelCopyLeavesNothing ()
    {
        QTemporaryDir rootDir, outsideDir;
        auto library = channelLibrary(rootDir.path().toStdString(), outsideDir.path().toStdString());
        auto live = library / "LIVE";
        ChannelFolderManager manager;
        auto plan = ChannelFolderManager::plan(live, [] { return false; });

        bool stop = false;
        auto result = manager.copy(live, plan, library / "PTU", [&] (uint64_t, uint64_t) { stop = true; }, [&] { return stop; });
        QCOMPARE(result, std::string("cancelled"));
        QCOMPARE(entriesOf(library), (std::set<std::string>{"LIVE"}));

        // Left over by a launcher that was killed during a copy; an empty target folder is fine
        std::filesystem::create_directories(library / ".sc-launcher-EPTU.copying/half");
        std::filesystem::create_directories(library / "EPTU");
        result = manager.copy(live, plan, library / "EPTU", [] (uint64_t, uint64_t) {}, [] { return false; });
        QCOMPARE(result, std::string("created"));
        QCOMPARE(entriesOf(library), (std::set<std::string>{"LIVE", "EPTU"}));
        QVERIFY(!std::filesystem::exists(library / "EPTU/half"));
        // Into a folder that has something in it, never
        QCOMPARE(manager.copy(live, plan, library / "EPTU", [] (uint64_t, uint64_t) {}, [] { return false; }), std::string("exists"));

        // Whether this file system shares data is found by trying it
        bool shared = Platform::cloneFile(live / "user.cfg", library / "probe");
        QCOMPARE(ChannelFolderManager::canReflink(live, plan, library), shared);
        QCOMPARE(entriesOf(library).contains(".sc-launcher-reflink-probe"), false);

        const auto margin = ChannelFolderManager::SPACE_MARGIN;
        QVERIFY(!ChannelFolderManager::enoughSpace(100, static_cast<int64_t>(100 + margin - 1), false));
        QVERIFY(ChannelFolderManager::enoughSpace(100, static_cast<int64_t>(100 + margin), false));
        QVERIFY(ChannelFolderManager::enoughSpace(100, static_cast<int64_t>(margin), true));
        QVERIFY(!ChannelFolderManager::enoughSpace(100, -1, true));

        QVERIFY(ChannelFolderManager::libraryOf("/games/StarCitizen/PTU/", "PTU") == std::filesystem::path("/games/StarCitizen"));
        QVERIFY(!ChannelFolderManager::libraryOf("/games/Other/PTU", "PTU"));
        QVERIFY(!ChannelFolderManager::libraryOf("/games/StarCitizen/LIVE", "PTU"));
        QVERIFY(!ChannelFolderManager::libraryOf("/games/StarCitizen/PTU/..", "PTU"));
    }

    void zipChecksumMatchesTheReference () { QCOMPARE(ZipWriter::crc32("123456789"), uint32_t(0xcbf43926)); }

    void anonymizesHomeAndUserName ()
    {
        Diagnostics diagnostics;
        std::string home = PATHS::getUserRootPath().string();
        std::string user = PATHS::getUserRootPath().filename().string();
        std::string text = home + "/Games/sc\nC:\\users\\" + user + "\\AppData\n/mnt/x/drive_c/users/" + user + "/AppData\n" + user + "X stays\n";
        QCOMPARE(diagnostics.anonymize(text),
                 std::string("~/Games/sc\nC:\\users\\<user>\\AppData\n/mnt/x/drive_c/users/<user>/AppData\n") + user + "X stays\n");
    }

    Protocol::Diagnostics runDiagnostics (bool saveReport)
    {
        size_t from = published();
        if(saveReport)
            backEnd->execute(Protocol::SaveReport{});
        else
            backEnd->execute(Protocol::RunDiagnostics{});
        auto done = waitForState([] (const auto& s) { return !s.diagnostics.busy && !s.diagnostics.checks.empty(); }, from);
        if(!done) return {};
        std::lock_guard lock(mutex);
        return states[*done].diagnostics;
    }

    static std::string statusOf (const Protocol::Diagnostics& diagnostics, const std::string& id, const std::string& channel = "")
    {
        for(const auto& check : diagnostics.checks)
            if(check.id == id && check.channel == channel) return nlohmann::json(check.status).get<std::string>();
        return "missing";
    }

    void diagnosticsFindAChangedUserCfg ()
    {
        QTemporaryDir game;
        QVERIFY(installGerman(game));
        auto result = runDiagnostics(false);
        QCOMPARE(statusOf(result, "launcher"), std::string("info"));
        QCOMPARE(statusOf(result, "folder", "LIVE"), std::string("ok"));
        QCOMPARE(statusOf(result, "writable", "LIVE"), std::string("ok"));
        QCOMPARE(statusOf(result, "translation", "LIVE"), std::string("ok"));
        QCOMPARE(statusOf(result, "userCfg", "LIVE"), std::string("ok"));
        // A temporary folder has no drive_c above it
        QCOMPARE(statusOf(result, "winePrefix"), std::string("error"));
        QCOMPARE(statusOf(result, "folder", "PTU"), std::string("missing"));
#ifndef _WIN32
        // Read from the machine running the test; whatever it has, the checks are there
        QVERIFY(statusOf(result, "openFiles") != "missing");
#endif

        auto gamePath = std::filesystem::path(game.path().toStdString());
        std::ofstream(gamePath / "user.cfg") << "r_DisplayInfo = 2\n";
        QCOMPARE(statusOf(runDiagnostics(false), "userCfg", "LIVE"), std::string("error"));
        // Read only: the check repaired nothing
        QCOMPARE(readFile(gamePath / "user.cfg"), std::string("r_DisplayInfo = 2\n"));
    }

    void diagnosticsAskTheServersWithoutDownloading ()
    {
        QTemporaryDir game;
        QVERIFY(installGerman(game));
        int downloads = server.requestCount("GET /de.ini 200");
        int asked = server.requestCount("HEAD /de.ini 200");
        auto result = runDiagnostics(false);

        QStringList servers;
        for(const auto& check : result.checks)
            if(check.id == "translationServer" || check.id == "wikiApi" || check.id == "github")
                servers << QString::fromStdString(check.channel + " " + check.id + " " + nlohmann::json(check.status).get<std::string>());
        // The German LIVE source lists a missing file first, the test server has no Wiki API page for one item
        QCOMPARE(servers, QStringList({" wikiApi warning", " github ok", "LIVE translationServer warning", "LIVE translationServer ok"}));
        QCOMPARE(server.requestCount("HEAD /de.ini 200"), asked + 1);
        QCOMPARE(server.requestCount("GET /de.ini 200"), downloads);
    }

    void checksWhetherTheServersAnswer ()
    {
        std::map<std::string, Diagnostics::Probe> answers{
            {"https://primary.example/live/global.ini", {200, 85, ""}},
            {"https://fallback.example/live/global.ini", {404, 40, ""}},
            {"https://api.star-citizen.wiki/api/v2/items?page%5Bsize%5D=1", {0, 0, "Timeout was reached"}},
            {"https://github.com/owner/repo/releases/latest/download/languages.json", {302, 130, ""}}};
        std::mutex asked;
        std::map<std::string, int> requests;
        auto probe = [&] (const std::string& url)
        {
            std::lock_guard lock(asked);
            ++requests[url];
            return answers.at(url);
        };
        std::vector<Diagnostics::Input::Server> servers{{"wikiApi", "", "https://api.star-citizen.wiki/api/v2/items?page%5Bsize%5D=1"},
                                                        {"github", "", "https://github.com/owner/repo/releases/latest/download/languages.json"},
                                                        {"translationServer", "LIVE", "https://primary.example/live/global.ini"},
                                                        {"translationServer", "LIVE", "https://fallback.example/live/global.ini"},
                                                        {"translationServer", "HOTFIX", "https://primary.example/live/global.ini"}};

        QStringList found;
        for(const auto& check : Diagnostics::serverChecks(servers, probe))
            found << QString::fromStdString(check.channel + "|" + check.id + "|" + nlohmann::json(check.status).get<std::string>() + "|" +
                                            check.detail);
        QCOMPARE(found, QStringList({"|wikiApi|error|api.star-citizen.wiki · Timeout was reached", "|github|ok|github.com · 130 ms",
                                     "LIVE|translationServer|ok|https://primary.example/live/global.ini · 85 ms",
                                     "LIVE|translationServer|warning|https://fallback.example/live/global.ini · HTTP 404 · 40 ms",
                                     "HOTFIX|translationServer|ok|https://primary.example/live/global.ini · 85 ms"}));
        // Two channels with the same source: it is asked once
        QCOMPARE(requests.at("https://primary.example/live/global.ini"), 1);
    }

    void refusesToAskAServerWithoutHttps ()
    {
        auto answer = Diagnostics::headRequest("http://example.com/global.ini");
        QCOMPARE(answer.status, 0L);
        QCOMPARE(answer.error, std::string("not an HTTPS address"));
    }

    void findsSecondAndUnusedInstallations ()
    {
        QTemporaryDir dir;
        std::filesystem::path root = dir.path().toStdString();
        auto game = [&root] (const std::string& folder)
        {
            std::filesystem::create_directories(root / folder);
            std::ofstream(root / folder / "Data.p4k") << "game data";
        };
        game("prefix/StarCitizen/LIVE");
        game("prefix/StarCitizen/PTU");
        game("prefix/StarCitizen/LIVE_old");
        game("prefix/StarCitizen/live (2)");
        game("prefix/StarCitizen/EPTU");
        game("prefix/StarCitizen/Backup");
        game("prefix/StarCitizen/LIVEFOO");
        // No Data.p4k: an empty or half-deleted folder is no installation
        std::filesystem::create_directories(root / "prefix/StarCitizen/PTU-copy/Bin64");
        game("old-prefix/StarCitizen/LIVE");
        // Another way to the folder the launcher uses
        std::filesystem::create_directories(root / "link");
        std::filesystem::create_directory_symlink(root / "prefix/StarCitizen/PTU", root / "link/PTU");

        std::vector<Diagnostics::Input::Channel> channels{{"LIVE", root / "prefix/StarCitizen/LIVE", "", "installed"},
                                                          {"PTU", root / "prefix/StarCitizen/PTU", "", "installed"}};
        std::vector<std::filesystem::path> libraries{root / "prefix/StarCitizen", root / "old-prefix/StarCitizen", root / "link",
                                                     root / "prefix/StarCitizen", root / "does-not-exist"};
        QStringList found;
        for(const auto& check : Diagnostics::installationChecks(channels, libraries))
        {
            auto relative = std::filesystem::path(check.detail).lexically_relative(root).generic_string();
            found << QString::fromStdString(check.channel + "|" + check.id + "|" + nlohmann::json(check.status).get<std::string>() + "|" + relative);
        }
        QCOMPARE(found, QStringList({"|unusedInstallation|info|prefix/StarCitizen/Backup", "|unusedInstallation|info|prefix/StarCitizen/EPTU",
                                     "|unusedInstallation|info|prefix/StarCitizen/LIVEFOO", "LIVE|duplicate|warning|prefix/StarCitizen/LIVE_old",
                                     "LIVE|duplicate|warning|prefix/StarCitizen/live (2)", "LIVE|duplicate|warning|old-prefix/StarCitizen/LIVE"}));
        QVERIFY(std::filesystem::exists(root / "prefix/StarCitizen/LIVE_old/Data.p4k"));
    }

    void checksTheLinuxSystemLimits_data ()
    {
        QTest::addColumn<QByteArray>("mapCount");
        QTest::addColumn<QByteArray>("governor");
        QTest::addColumn<qulonglong>("openFiles");
        QTest::addColumn<int>("gameMode");
        QTest::addColumn<QStringList>("expected");
        // gameMode: -1 = cannot be looked up (Flatpak), 0 = not installed, 1 = installed
        QTest::newRow("as the LUG Helper wants it")
            << QByteArray("16777216\n") << QByteArray("performance\n") << qulonglong(524288) << 1
            << QStringList{"mapCount ok 16777216", "openFiles ok 524288", "gameMode ok ", "cpuGovernor info performance"};
        QTest::newRow("distribution defaults") << QByteArray("1048576\n") << QByteArray("powersave\n") << qulonglong(4096) << 0
                                               << QStringList{"mapCount warning 1048576", "openFiles warning 4096", "gameMode info ",
                                                              "cpuGovernor info powersave"};
        QTest::newRow("Flatpak, no cpufreq") << QByteArray("2147483642") << QByteArray() << qulonglong(UINT64_MAX) << -1
                                             << QStringList{"mapCount ok 2147483642", "openFiles ok unlimited"};
        QTest::newRow("unreadable map count") << QByteArray() << QByteArray() << qulonglong(0) << -1 << QStringList{"openFiles warning 0"};
        QTest::newRow("map count is no number") << QByteArray("lots") << QByteArray() << qulonglong(524288) << -1
                                                << QStringList{"openFiles ok 524288"};
        QTest::newRow("huge map count") << QByteArray("99999999999999999999999") << QByteArray() << qulonglong(524288) << -1
                                        << QStringList{"mapCount ok 99999999999999999999999", "openFiles ok 524288"};
    }

    void checksTheLinuxSystemLimits ()
    {
        QFETCH(QByteArray, mapCount);
        QFETCH(QByteArray, governor);
        QFETCH(qulonglong, openFiles);
        QFETCH(int, gameMode);
        QFETCH(QStringList, expected);
        QTemporaryDir rootDir;
        std::filesystem::path root = rootDir.path().toStdString();
        auto write = [] (const std::filesystem::path& file, const QByteArray& text)
        {
            if(text.isEmpty()) return;
            std::filesystem::create_directories(file.parent_path());
            std::ofstream(file) << text.toStdString();
        };
        write(root / "proc/sys/vm/max_map_count", mapCount);
        write(root / "sys/devices/system/cpu/cpu0/cpufreq/scaling_governor", governor);

        QStringList found;
        for(const auto& check : Diagnostics::systemChecks(root, openFiles, gameMode < 0 ? std::nullopt : std::optional<bool>(gameMode == 1)))
            found << QString::fromStdString(check.id + " " + nlohmann::json(check.status).get<std::string>() + " " + check.detail);
        QCOMPARE(found, expected);
    }

    void savesAnAnonymizedReport ()
    {
        QTemporaryDir game;
        QVERIFY(installGerman(game));
        // The player's own texts stay on the computer
        QCOMPARE(setTextOverrides("test_key=Private text").overridesError, std::string());
        auto result = runDiagnostics(true);
        QVERIFY2(!result.reportPath.empty(), result.error.c_str());
        std::string zip = readFile(result.reportPath);
        QVERIFY(zip.starts_with("PK\x03\x04"));
        for(const char* name : {"report.txt", "checks.json", "settings.json", "logs/"}) QVERIFY2(zip.find(name) != std::string::npos, name);
        // The test home holds the game folder and the logs; none of it may show its real path
        QVERIFY(zip.find(PATHS::getUserRootPath().string()) == std::string::npos);
        QVERIFY(zip.find("Private text") == std::string::npos);
        // Same check as unzip -t, where Python is there to do it
        if(QFile::exists("/usr/bin/python3"))
            QCOMPARE(QProcess::execute("/usr/bin/python3", {"-c", "import sys, zipfile; sys.exit(zipfile.ZipFile(sys.argv[1]).testzip() is not None)",
                                                            QString::fromStdString(result.reportPath)}),
                     0);
        std::filesystem::remove(result.reportPath);
    }

    // A channel folder as the game leaves it: user.cfg, a profile, an exported mapping, a saved character (binary),
    // plus files that are no part of a profile backup
    static void writeProfile (const std::filesystem::path& game)
    {
        auto write = [&game] (const std::string& file, const std::string& content)
        {
            std::filesystem::create_directories((game / file).parent_path());
            std::ofstream(game / file, std::ios::binary) << content;
        };
        write("user.cfg", "r_DisplayInfo = 2\n");
        write("user/client/0/Profiles/default/actionmaps.xml", "<ActionMaps version=\"1\"/>\n");
        write("user/client/0/Profiles/default/attributes.xml", "<Attributes/>\n");
        write("user/client/0/controls/mappings/hotas.xml", "<ActionMaps/>\n");
        write("user/client/0/CustomCharacters/pilot.chf", std::string("CHF\0\x01\x02", 6));
        write("user/client/0/game.cfg", "sys_spec = -1\n");
        write("Data.p4k", "game data");
    }

    Protocol::Backups backupCommand (const Protocol::Command& command)
    {
        size_t from = published();
        backEnd->execute(command);
        // The job publishes once it is done, with busy off again
        auto done = waitForState([] (const auto& s) { return !s.backups.busy && !s.backups.result.empty(); }, from);
        if(!done) return {};
        std::lock_guard lock(mutex);
        return states[*done].backups;
    }

    void acceptsOnlyProfilePathsInBackups ()
    {
        for(const char* path : {"user.cfg", "user/client/0/Profiles/default/actionmaps.xml", "user/client/0/controls/mappings/a.xml",
                                "user/client/0/CustomCharacters/pilot.chf"})
            QVERIFY2(ProfileBackup::isProfilePath(path), path);
        for(const char* path : {"../user.cfg", "/etc/passwd", "user.cfg.bak", "Data.p4k", "user/client/0/game.cfg", "user/client/0/Other/x.xml",
                                "user/client/0/Profiles/../../../Bin64/StarCitizen.exe", "user/client/../0/Profiles/x", "user/client/0/Profiles\\x"})
            QVERIFY2(!ProfileBackup::isProfilePath(path), path);
    }

    void backsUpAndRestoresAProfile ()
    {
        QTemporaryDir game;
        auto path = std::filesystem::path(game.path().toStdString());
        writeProfile(path);
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", path.string()});

        auto created = backupCommand(Protocol::CreateBackup{"LIVE"});
        QCOMPARE(created.result, std::string("created"));
        QCOMPARE(created.entries.size(), size_t(1));
        std::string backup = created.entries.front().name;
        QVERIFY(backup.starts_with("LIVE-") && backup.ends_with(".zip"));

        // The player changes a keybinding, loses a character and the game changes its own files
        std::ofstream(path / "user/client/0/Profiles/default/actionmaps.xml") << "<ActionMaps version=\"2\"/>\n";
        std::filesystem::remove(path / "user/client/0/CustomCharacters/pilot.chf");
        std::ofstream(path / "Data.p4k") << "patched";
        auto restored = backupCommand(Protocol::RestoreBackup{"LIVE", backup});
        QCOMPARE(restored.result, std::string("restored"));
        QCOMPARE(readFile(path / "user/client/0/Profiles/default/actionmaps.xml"), std::string("<ActionMaps version=\"1\"/>\n"));
        QCOMPARE(readFile(path / "user/client/0/CustomCharacters/pilot.chf"), std::string("CHF\0\x01\x02", 6));
        QCOMPARE(readFile(path / "Data.p4k"), std::string("patched"));
        // What the restore replaced was backed up first
        QCOMPARE(restored.entries.size(), size_t(2));
        QVERIFY(restored.entries.front().name != backup);
    }

    void keepsTheNewestBackups ()
    {
        QTemporaryDir game;
        writeProfile(game.path().toStdString());
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", game.path().toStdString()});
        Protocol::Backups backups;
        std::vector<std::string> names;
        for(size_t i = 0; i < ProfileBackup::KEEP + 2; ++i)
        {
            backups = backupCommand(Protocol::CreateBackup{"LIVE"});
            names.push_back(backups.entries.front().name);
        }
        QCOMPARE(backups.entries.size(), ProfileBackup::KEEP);
        // Newest first, the two oldest are gone
        for(size_t i = 0; i < ProfileBackup::KEEP; ++i) QCOMPARE(backups.entries[i].name, names[names.size() - 1 - i]);
    }

    void refusesBackupsThatWriteElsewhere ()
    {
        QTemporaryDir game;
        auto path = std::filesystem::path(game.path().toStdString());
        writeProfile(path);
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", path.string()});
        auto folder = ProfileBackup().folder() / "LIVE";
        requireTestHome(folder);
        std::filesystem::create_directories(folder);
        {
            ZipWriter zip(folder / "LIVE-20990101-000000-000.zip");
            zip.add("user.cfg", "g_language = evil\n");
            zip.add("user/client/0/Profiles/../../../Bin64/evil.dll", "evil");
            QVERIFY(zip.finish());
        }
        auto result = backupCommand(Protocol::RestoreBackup{"LIVE", "LIVE-20990101-000000-000.zip"});
        QCOMPARE(result.result, std::string("damaged backup"));
        QCOMPARE(readFile(path / "user.cfg"), std::string("r_DisplayInfo = 2\n"));
        QVERIFY(!std::filesystem::exists(path / "Bin64/evil.dll"));
        QCOMPARE(backupCommand(Protocol::RestoreBackup{"LIVE", "../../evil.zip"}).result, std::string("unknown backup"));
    }

    void doesNotRestoreWhileTheGameRuns ()
    {
        qputenv("PATH", "/usr/bin:/bin");
        QTemporaryDir game;
        auto path = std::filesystem::path(game.path().toStdString());
        writeProfile(path);
        QTemporaryDir ptu;
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", path.string()});
        backEnd->execute(Protocol::SetInstallPath{"PTU", ptu.path().toStdString()});
        std::string backup = backupCommand(Protocol::CreateBackup{"LIVE"}).entries.front().name;
        std::ofstream(path / "user.cfg") << "changed\n";

        QProcess running;
        running.start("/bin/bash", {"-c", QString::fromStdString(fakeWineProcess(testGameProgram()))});
        QVERIFY(running.waitForStarted());
        QVERIFY(waitForState([] (const auto& s) { return s.game == GameStart::Playing; }));
        size_t from = published();
        backEnd->execute(Protocol::RestoreBackup{"LIVE", backup});
        auto refused = waitForState([] (const auto& s) { return s.backups.result == "Star Citizen is running"; }, from);
        // Taking over LIVE's settings writes the same kind of files
        backEnd->execute(Protocol::CopyLiveSettings{"PTU"});
        auto copyRefused = waitForState([] (const auto& s) { return s.liveSettings.result == "Star Citizen is running"; }, from);
        running.kill();
        running.waitForFinished();
        QVERIFY(refused);
        QVERIFY(copyRefused);
        QCOMPARE(readFile(path / "user.cfg"), std::string("changed\n"));
        QVERIFY(!std::filesystem::exists(std::filesystem::path(ptu.path().toStdString()) / "user"));
    }

    Protocol::BackupComparison compareBackup (const std::string& channel, const std::string& backup)
    {
        size_t from = published();
        backEnd->execute(Protocol::CompareBackup{channel, backup});
        // An earlier comparison of the same backup may still be in the state
        auto started = waitForState([&] (const auto& s) { return s.backups.comparison.busy && s.backups.comparison.name == backup; }, from);
        if(!started) return {};
        auto done = waitForState([&] (const auto& s) { return !s.backups.busy && !s.backups.comparison.busy; }, *started);
        if(!done) return {};
        std::lock_guard lock(mutex);
        return states[*done].backups.comparison;
    }

    static std::string changeOf (const Protocol::BackupComparison& comparison, const std::string& path)
    {
        for(const auto& file : comparison.files)
            if(file.path == path) return file.change;
        return "";
    }

    void backsUpTheLauncherSettingsAndComparesBeforeARestore ()
    {
        QTemporaryDir game;
        auto path = std::filesystem::path(game.path().toStdString());
        writeProfile(path);
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", path.string()});
        backEnd->execute(Protocol::SetPrograms{{{"/opt/tools/overlay --hud", true, true}}});
        backEnd->execute(Protocol::SetTheme{"light"});
        std::string backup = backupCommand(Protocol::CreateBackup{"LIVE"}).entries.front().name;
        QVERIFY(readFile(ProfileBackup().folder() / "LIVE" / backup).find("launcher/settings.json") != std::string::npos);

        // Nothing changed yet
        auto same = compareBackup("LIVE", backup);
        QVERIFY2(same.error.empty(), same.error.c_str());
        QVERIFY(same.hasSettings);
        QVERIFY(same.files.empty());
        QCOMPARE(same.unchanged, 6);
        QVERIFY(same.programs.empty());

        std::ofstream(path / "user/client/0/Profiles/default/actionmaps.xml") << "<ActionMaps version=\"2\"/>\n";
        std::filesystem::remove(path / "user/client/0/CustomCharacters/pilot.chf");
        backEnd->execute(Protocol::SetPrograms{{{"/opt/tools/other", true, false}}});
        backEnd->execute(Protocol::SetTheme{"dark"});
        auto comparison = compareBackup("LIVE", backup);
        QCOMPARE(changeOf(comparison, "user/client/0/Profiles/default/actionmaps.xml"), std::string("changed"));
        QCOMPARE(changeOf(comparison, "user/client/0/CustomCharacters/pilot.chf"), std::string("missing"));
        QCOMPARE(changeOf(comparison, ProfileBackup::SETTINGS_FILE), std::string("changed"));
        QCOMPARE(comparison.files.size(), size_t(3));
        QCOMPARE(comparison.unchanged, 3);
        // The program the restore would start with the game, so the user sees it before switching the settings on
        QCOMPARE(comparison.programs, std::vector<std::string>{"/opt/tools/overlay --hud"});
        // Comparing writes nothing
        QCOMPARE(readFile(path / "user/client/0/Profiles/default/actionmaps.xml"), std::string("<ActionMaps version=\"2\"/>\n"));

        // Without the settings only the profile comes back
        auto profileOnly = backupCommand(Protocol::RestoreBackup{"LIVE", backup, false});
        QCOMPARE(profileOnly.result, std::string("restored"));
        QCOMPARE(readFile(path / "user/client/0/Profiles/default/actionmaps.xml"), std::string("<ActionMaps version=\"1\"/>\n"));
        QCOMPARE(latest().programs.size(), size_t(1));
        QCOMPARE(latest().programs.front().command, std::string("/opt/tools/other"));

        auto withSettings = backupCommand(Protocol::RestoreBackup{"LIVE", backup, true});
        QCOMPARE(withSettings.result, std::string("restored"));
        auto state = latest();
        QCOMPARE(state.programs.size(), size_t(1));
        QCOMPARE(state.programs.front().command, std::string("/opt/tools/overlay --hud"));
        QVERIFY(state.programs.front().stopWithGame);
        QCOMPARE(state.theme, std::string("light"));
        QCOMPARE(channel(state, "LIVE").installPath, path.string());
        // The settings were saved as well, so they are still there after a restart
        QVERIFY(restart());
        QCOMPARE(latest().programs.front().command, std::string("/opt/tools/overlay --hud"));
        QCOMPARE(latest().theme, std::string("light"));
    }

    void restoresOldBackupsWithoutLauncherSettings ()
    {
        QTemporaryDir game;
        auto path = std::filesystem::path(game.path().toStdString());
        writeProfile(path);
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", path.string()});
        backEnd->execute(Protocol::SetPrograms{{{"/opt/tools/overlay", true, false}}});
        auto folder = ProfileBackup().folder() / "LIVE";
        requireTestHome(folder);
        std::filesystem::create_directories(folder);
        {
            // As versions before the launcher settings wrote it
            ZipWriter zip(folder / "LIVE-20200101-000000-000.zip");
            zip.add("backup.json", R"({"channel": "LIVE", "launcherVersion": "1.0.0", "files": ["user.cfg"]})");
            zip.add("user.cfg", "r_DisplayInfo = 3\n");
            QVERIFY(zip.finish());
        }
        auto comparison = compareBackup("LIVE", "LIVE-20200101-000000-000.zip");
        QVERIFY2(comparison.error.empty(), comparison.error.c_str());
        QVERIFY(!comparison.hasSettings);
        QCOMPARE(changeOf(comparison, "user.cfg"), std::string("changed"));
        QCOMPARE(comparison.files.size(), size_t(1));

        auto restored = backupCommand(Protocol::RestoreBackup{"LIVE", "LIVE-20200101-000000-000.zip", true});
        QCOMPARE(restored.result, std::string("restored"));
        QCOMPARE(readFile(path / "user.cfg"), std::string("r_DisplayInfo = 3\n"));
        QCOMPARE(latest().programs.front().command, std::string("/opt/tools/overlay"));
    }

    void refusesLauncherSettingsThatAreDamagedOrUnsafe ()
    {
        QTemporaryDir game;
        auto path = std::filesystem::path(game.path().toStdString());
        writeProfile(path);
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", path.string()});
        auto folder = ProfileBackup().folder() / "LIVE";
        requireTestHome(folder);
        std::filesystem::create_directories(folder);
        {
            ZipWriter zip(folder / "LIVE-20200101-000000-000.zip");
            zip.add("user.cfg", "g_language = evil\n");
            zip.add("launcher/settings.json", "not json");
            QVERIFY(zip.finish());
        }
        QCOMPARE(compareBackup("LIVE", "LIVE-20200101-000000-000.zip").error, std::string("damaged backup"));
        QCOMPARE(backupCommand(Protocol::RestoreBackup{"LIVE", "LIVE-20200101-000000-000.zip", true}).result, std::string("damaged backup"));
        QCOMPARE(readFile(path / "user.cfg"), std::string("r_DisplayInfo = 2\n"));

        // An own source the launcher would not accept is dropped; the game folder of the backup's settings is kept
        nlohmann::json settings = {
            {"channels", {{"LIVE", {{"installPath", path.string()}, {"custom", {{"url", "http://example.org/x.ini"}, {"folder", "../../Bin64"}}}}}}},
            {"theme", "light"},
            {"programs", {{{"command", "/tmp/evil --now"}, {"enabled", true}}, {{"command", "/opt/off"}, {"enabled", false}}}}};
        {
            ZipWriter zip(folder / "LIVE-20200102-000000-000.zip");
            zip.add("user.cfg", "r_DisplayInfo = 2\n");
            zip.add("launcher/settings.json", settings.dump());
            QVERIFY(zip.finish());
        }
        // Only what would start with the game is listed
        QCOMPARE(compareBackup("LIVE", "LIVE-20200102-000000-000.zip").programs, std::vector<std::string>{"/tmp/evil --now"});
        QCOMPARE(backupCommand(Protocol::RestoreBackup{"LIVE", "LIVE-20200102-000000-000.zip", true}).result, std::string("restored"));
        auto state = latest();
        QCOMPARE(state.theme, std::string("light"));
        QCOMPARE(channel(state, "LIVE").custom.url, std::string());
        QCOMPARE(channel(state, "LIVE").installPath, path.string());
    }

    Protocol::LiveSettings copyLiveSettings (const Protocol::CopyLiveSettings& command)
    {
        size_t from = published();
        backEnd->execute(command);
        auto done =
            waitForState([&] (const auto& s)
                         { return s.liveSettings.channel == command.channel && !s.liveSettings.busy && !s.liveSettings.result.empty(); }, from);
        if(!done) return {};
        std::lock_guard lock(mutex);
        return states[*done].liveSettings;
    }

    void newTestChannelTakesOverTheSettingsOfLive ()
    {
        QTemporaryDir liveDir, techDir;
        auto live = std::filesystem::path(liveDir.path().toStdString());
        auto tech = std::filesystem::path(techDir.path().toStdString());
        writeProfile(live);
        // The new channel has run once: the game wrote its defaults, but no keybinding yet
        std::filesystem::create_directories(tech / "user/client/0/Profiles/default");
        std::ofstream(tech / "user/client/0/Profiles/default/attributes.xml") << "<Attributes defaults=\"1\"/>\n";
        std::ofstream(tech / "user.cfg") << "sys_spec = 2\n";
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", live.string()});
        QVERIFY(setLanguage("LIVE", "de"));
        backEnd->execute(Protocol::SetGameSettings{"LIVE", {.maxFps = 60, .customLines = "r_DisplayInfo = 1"}});

        size_t from = published();
        backEnd->execute(Protocol::SetInstallPath{"TECH-PREVIEW", tech.string()});
        QVERIFY(waitForState([] (const auto& s) { return channel(s, "TECH-PREVIEW").liveSettingsOffer; }, from));
        // LIVE itself is never offered anything
        QVERIFY(!channel(latest(), "LIVE").liveSettingsOffer);

        auto result = copyLiveSettings(Protocol::CopyLiveSettings{"TECH-PREVIEW"});
        QCOMPARE(result.result, std::string("copied"));
        QCOMPARE(result.files, 4);
        QVERIFY(!channel(latest(), "TECH-PREVIEW").liveSettingsOffer);
        // The language is installed right away
        QVERIFY(
            waitForState([] (const auto& s)
                         { return channel(s, "TECH-PREVIEW").language == "de" && channel(s, "TECH-PREVIEW").status == ChannelStatus::Installed; }));

        QCOMPARE(readFile(tech / "user/client/0/Profiles/default/actionmaps.xml"), std::string("<ActionMaps version=\"1\"/>\n"));
        QCOMPARE(readFile(tech / "user/client/0/Profiles/default/attributes.xml"), std::string("<Attributes/>\n"));
        QCOMPARE(readFile(tech / "user/client/0/controls/mappings/hotas.xml"), std::string("<ActionMaps/>\n"));
        QCOMPARE(readFile(tech / "user/client/0/CustomCharacters/pilot.chf"), std::string("CHF\0\x01\x02", 6));
        // Not part of a profile
        QVERIFY(!std::filesystem::exists(tech / "user/client/0/game.cfg"));
        QVERIFY(!std::filesystem::exists(tech / "Data.p4k"));
        // Only the launcher's own lines of user.cfg; the channel's other lines stay and the language lines are its own
        auto cfg = UserCfg::load(tech / "user.cfg");
        QCOMPARE(cfg.value("sys_spec").value_or(""), std::string("2"));
        QCOMPARE(cfg.value("sys_maxFps").value_or(""), std::string("60"));
        QCOMPARE(cfg.value("r_DisplayInfo").value_or(""), std::string("1"));
        QCOMPARE(cfg.value("g_language").value_or(""), std::string("german_(germany)"));
        QCOMPARE(channel(latest(), "TECH-PREVIEW").gameSettings.maxFps, 60);

        // What the channel had before can be restored
        auto backups = latest().backups.entries;
        QVERIFY(std::any_of(backups.begin(), backups.end(), [] (const auto& b) { return b.channel == "TECH-PREVIEW"; }));
        QCOMPARE(jsonText(readSettingsFile()["channels"]["TECH-PREVIEW"]["liveSettingsAnswered"]), jsonText(true));
    }

    void declinedLiveSettingsAreOfferedAgainForANewFolder ()
    {
        QTemporaryDir liveDir, ptuDir;
        auto live = std::filesystem::path(liveDir.path().toStdString());
        auto ptu = std::filesystem::path(ptuDir.path().toStdString());
        // Nothing set up on LIVE yet: nothing to offer
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", live.string()});
        backEnd->execute(Protocol::SetInstallPath{"PTU", ptu.string()});
        QVERIFY(waitForPreviousCommands());
        QVERIFY(!channel(latest(), "PTU").liveSettingsOffer);

        writeProfile(live);
        size_t from = published();
        backEnd->execute(Protocol::SetInstallPath{"LIVE", live.string()});
        QVERIFY(waitForState([] (const auto& s) { return channel(s, "PTU").liveSettingsOffer; }, from));
        from = published();
        backEnd->execute(Protocol::DismissLiveSettings{"PTU"});
        QVERIFY(waitForState([] (const auto& s) { return !channel(s, "PTU").liveSettingsOffer; }, from));
        QVERIFY(restart());
        QVERIFY(!channel(latest(), "PTU").liveSettingsOffer);

        // The test phase ends and the RSI Launcher installs the next one in the same place
        std::filesystem::remove_all(ptu);
        backEnd->execute(Protocol::SetInstallPath{"PTU", ptu.string()});
        QVERIFY(waitForPreviousCommands());
        std::filesystem::create_directories(ptu);
        from = published();
        backEnd->execute(Protocol::SetInstallPath{"PTU", ptu.string()});
        QVERIFY(waitForState([] (const auto& s) { return channel(s, "PTU").liveSettingsOffer; }, from));

        // A channel with keybindings of its own is set up already
        std::filesystem::create_directories(ptu / "user/client/0/controls/mappings");
        std::ofstream(ptu / "user/client/0/controls/mappings/mine.xml") << "<ActionMaps/>\n";
        from = published();
        backEnd->execute(Protocol::SetInstallPath{"PTU", ptu.string()});
        QVERIFY(waitForState([] (const auto& s) { return !channel(s, "PTU").liveSettingsOffer; }, from));
    }

    void takesOverLiveSettingsOnlyIntoTheChannelFolder ()
    {
        QTemporaryDir liveDir, ptuDir, elsewhere;
        auto live = std::filesystem::path(liveDir.path().toStdString());
        auto ptu = std::filesystem::path(ptuDir.path().toStdString());
        writeProfile(live);
        // A link below the channel folder must not lead the copy out of it
        std::filesystem::create_symlink(elsewhere.path().toStdString(), ptu / "user");
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", live.string()});
        backEnd->execute(Protocol::SetInstallPath{"PTU", ptu.string()});
        QCOMPARE(copyLiveSettings(Protocol::CopyLiveSettings{"PTU"}).result, std::string("cannot write"));
        QVERIFY(QDir(elsewhere.path()).isEmpty());

        // LIVE into itself, or a channel in LIVE's folder
        backEnd->execute(Protocol::CopyLiveSettings{"LIVE"});
        QVERIFY(waitForPreviousCommands());
        QCOMPARE(latest().liveSettings.channel, std::string("PTU"));
        backEnd->execute(Protocol::SetInstallPath{"EPTU", live.string()});
        QCOMPARE(copyLiveSettings(Protocol::CopyLiveSettings{"EPTU"}).result, std::string("no game folder"));
        QCOMPARE(readFile(live / "user.cfg"), std::string("r_DisplayInfo = 2\n"));
    }

    void userCfgEditKeepsOtherLinesByteForByte ()
    {
        UserCfg cfg("-- my settings\r\nr_DisplayInfo = 2\r\n\r\nG_LANGUAGE = french_(france)\r\nsys_maxFps=30\r\n; old\r\nfoo   =  bar");
        cfg.set("g_language", "german_(germany)");
        cfg.set("sys_maxFps", "144");
        cfg.set("r_VSync", "0");
        cfg.remove("foo");
        QCOMPARE(cfg.str(), std::string("-- my settings\r\nr_DisplayInfo = 2\r\n\r\ng_language = german_(germany)\r\nsys_maxFps = 144\r\n; old\r\n"
                                        "r_VSync = 0\r\n"));
        QCOMPARE(cfg.value("SYS_MAXFPS").value_or(""), std::string("144"));
        UserCfg twice("a = 1\nb = 2\na = 3\n");
        twice.set("a", "4");
        QCOMPARE(twice.str(), std::string("a = 4\nb = 2\n"));
    }

    void translationKeepsTheRestOfUserCfg ()
    {
        QTemporaryDir game;
        auto userCfg = std::filesystem::path(game.path().toStdString()) / "user.cfg";
        std::string before = "-- tuned\r\nr_DisplayInfo = 3\r\ng_language = english\r\n\tsys_maxFps = 90\r\n";
        std::ofstream(userCfg, std::ios::binary) << before;
        QVERIFY(installGerman(game));
        QCOMPARE(readFile(userCfg), std::string("-- tuned\r\nr_DisplayInfo = 3\r\ng_language = german_(germany)\r\n\tsys_maxFps = 90\r\n"
                                                "g_languageAudio = english\r\n"));
    }

    Protocol::Channel setGameSettings (const Protocol::GameSettings& settings)
    {
        size_t from = published();
        backEnd->execute(Protocol::SetGameSettings{"LIVE", settings});
        // Commands are answered in order; the marker shows this one is done
        waitForPreviousCommands();
        std::lock_guard lock(mutex);
        return channel(states.back(), "LIVE");
    }

    void writesGameSettingsIntoUserCfg ()
    {
        QTemporaryDir game;
        auto path = std::filesystem::path(game.path().toStdString());
        std::ofstream(path / "user.cfg", std::ios::binary) << "-- mine\nr_DisplayInfo = 2\n";
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", path.string()});

        auto live = setGameSettings({144, 30, "r_DisplayInfo = 0\n-- a note\n  r_VSync=0  \n"});
        QCOMPARE(live.settingsError, std::string());
        QCOMPARE(readFile(path / "user.cfg"), std::string("-- mine\nr_DisplayInfo = 0\nsys_maxFps = 144\nsys_maxIdleFps = 30\nr_VSync = 0\n"));
        QCOMPARE(live.gameSettings.maxFps, 144);
        QVERIFY(!live.settingsChecked);
        QCOMPARE(readSettingsFile()["channels"]["LIVE"]["gameSettings"]["maxIdleFps"].get<int>(), 30);

        // Settings taken back are removed; the user's other lines stay
        setGameSettings({0, 0, "r_VSync = 1"});
        QCOMPARE(readFile(path / "user.cfg"), std::string("-- mine\nr_VSync = 1\n"));

        // Refused as a whole, user.cfg untouched
        for(const char* custom : {"just some text", "g_language = evil", "sys_maxFps = 5"})
        {
            live = setGameSettings({60, 0, custom});
            QCOMPARE(live.settingsError, std::string(custom));
            QCOMPARE(readFile(path / "user.cfg"), std::string("-- mine\nr_VSync = 1\n"));
        }
    }

    void reportsSettingsTheGameIgnored ()
    {
        QTemporaryDir game;
        auto path = std::filesystem::path(game.path().toStdString());
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", path.string()});
        setGameSettings({144, 30, ""});

        // The game started after the settings were written and refused one of them
        std::ofstream(path / "Game.log") << "<2026-10-24T20:00:00.000Z> [CVARS]: [CHANGED] CXConsole::LoadConfigVar(): variable [sys_maxIdleFps] is "
                                            "marked [Not Whitelisted] with a value of [60]; config file attempting to change to [30] - IGNORING\n";
        std::filesystem::last_write_time(path / "Game.log", std::filesystem::file_time_type::clock::now() + std::chrono::seconds(5));
        QVERIFY(restart());
        auto live = channel(latest(), "LIVE");
        QVERIFY(live.settingsChecked);
        QCOMPARE(live.ignoredSettings, std::vector<std::string>{"sys_maxidlefps"});

        // Changed again: unknown until the next game start
        live = setGameSettings({120, 30, ""});
        QVERIFY(!live.settingsChecked);
        QVERIFY(live.ignoredSettings.empty());
    }

    // GraphicsSettings.json as the game makes it for a version, in a prefix like the LUG Helper's
    static std::filesystem::path graphicsSettings (const std::filesystem::path& prefix, const std::string& branch)
    {
        return prefix / ("drive_c/users/me/AppData/Local/star citizen/starcitizen_(" + branch + ")_1qekeb_0/GraphicsSettings/GraphicsSettings.json");
    }

    static void writeGraphicsSettings (const std::filesystem::path& file, int renderer)
    {
        std::filesystem::create_directories(file.parent_path());
        std::ofstream(file) << "{\n  \"GraphicsSettings\": {\n    \"SettingsVersion\": 1,\n    \"GraphicsRenderer\": " << renderer << "\n  }\n}";
    }

    void setsTheGraphicsApiOfTheLastGameVersion ()
    {
        qputenv("PATH", "/usr/bin:/bin");
        QTemporaryDir prefixDir;
        auto prefix = std::filesystem::path(prefixDir.path().toStdString());
        auto live = prefix / "drive_c/Program Files/Roberts Space Industries/StarCitizen/LIVE";
        std::filesystem::create_directories(live);
        std::ofstream(live / "Game.log")
            << "<2026-06-18T19:45:48.190Z> FileVersion: 4.8.183.37006\n<2026-06-18T19:45:48.772Z> Branch: sc-alpha-4.8.0\n";
        auto current = graphicsSettings(prefix, "sc-alpha-4.8.0");
        auto older = graphicsSettings(prefix, "sc-alpha-4.5.0");
        writeGraphicsSettings(current, 1);
        writeGraphicsSettings(older, 1);
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", live.string()});

        auto channel = setGameSettings({0, 0, "", "dx11"});
        QCOMPARE(channel.settingsError, std::string());
        QVERIFY(!channel.graphicsApiWaiting);
        QCOMPARE(readFile(current), std::string("{\n  \"GraphicsSettings\": {\n    \"SettingsVersion\": 1,\n    \"GraphicsRenderer\": 0\n  }\n}"));
        QVERIFY(readFile(older).find("\"GraphicsRenderer\": 1") != std::string::npos);
        QVERIFY(readFile(live / "user.cfg").find("Graphics") == std::string::npos);
        QCOMPARE(readSettingsFile()["channels"]["LIVE"]["gameSettings"]["graphicsApi"].get<std::string>(), std::string("dx11"));

        QCOMPARE(setGameSettings({0, 0, "", "metal"}).settingsError, std::string("unknown graphics API"));

        // A game update: the next start runs a version that has no folder yet, the game makes it with its defaults
        std::ofstream(live / "Game.log") << "<2026-11-01T10:00:00.000Z> Branch: sc-alpha-4.9.0\n";
        auto next = graphicsSettings(prefix, "sc-alpha-4.9.0");
        QVERIFY(setGameSettings({0, 0, "", "dx11"}).graphicsApiWaiting);
        QProcess game;
        game.start("/bin/bash", {"-c", QString::fromStdString(fakeWineProcess(testGameProgram()))});
        QVERIFY(game.waitForStarted());
        auto playing = waitForState([] (const auto& s) { return s.game == GameStart::Playing; });
        writeGraphicsSettings(next, 1);
        game.kill();
        game.waitForFinished();
        QVERIFY(playing);
        QVERIFY(
            waitForState([] (const auto& s) { return s.game == GameStart::Idle && !BackendTest::channel(s, "LIVE").graphicsApiWaiting; }, *playing));
        QVERIFY(readFile(next).find("\"GraphicsRenderer\": 0") != std::string::npos);

        // The game's choice again: the files are left as they are
        QVERIFY(!setGameSettings({0, 0, "", ""}).graphicsApiWaiting);
        QVERIFY(readFile(next).find("\"GraphicsRenderer\": 0") != std::string::npos);
    }

    void reportsWhenTheRsiLauncherQuitsAtOnce ()
    {
        qputenv("PATH", "/usr/bin:/bin");
        QTemporaryDir prefix;
        auto rsiLauncher = lugPrefix(prefix, "echo 'RSI Launcher.exe: bad option: --in-process-gpu' > sc-launch.log\nexit 1\n");
        QCOMPARE(updateAndStartGame(rsiLauncher), std::optional(GameStart::Failed));
    }

    void waitsWhileTheLugScriptPrepares ()
    {
        // For a second sc-launch.sh runs without an RSI Launcher, like Wine setting up its prefix
        qputenv("PATH", "/usr/bin:/bin");
        QTemporaryDir prefix;
        auto root = std::filesystem::path(prefix.path().toStdString());
        auto rsiLauncher = lugPrefix(prefix, std::string("echo $$ > pid\nsleep 1\n") + fakeRsiLauncher());

        QVERIFY(start());
        backEnd->execute(Protocol::SetRsiLauncherPath{rsiLauncher.string()});
        size_t from = published();
        backEnd->execute(Protocol::StartGame{});
        auto running = waitForState([] (const auto& s) { return s.game == GameStart::Running; }, from);
        QProcess::execute("kill", {QString::fromStdString(readFile(root / "pid")).trimmed()});
        QVERIFY(running);
        std::lock_guard lock(mutex);
        for(size_t i = from; i < *running; ++i) QVERIFY(states[i].game != GameStart::Failed);
    }

    void reportsWhenNothingCanStartTheGame ()
    {
        // No sc-launch.sh, and without PATH no Lutris either
        QTemporaryDir folder;
        QCOMPARE(updateAndStartGame(folder.path().toStdString()), std::optional(GameStart::NoStarter));
    }

    void startsTheRsiLauncherThroughLutris ()
    {
        QTemporaryDir bin;
        auto binPath = std::filesystem::path(bin.path().toStdString());
        // An RSI Launcher folder outside a Wine prefix, so there is no sc-launch.sh
        QTemporaryDir folder;
        auto lutris = binPath / "lutris";
        std::ofstream(lutris) << "#!/bin/bash\necho \"$*\" > '" << (binPath / "args").string() << "'\necho $$ > '" << (binPath / "pid").string()
                              << "'\n"
                              << fakeRsiLauncher();
        std::filesystem::permissions(lutris, std::filesystem::perms::owner_all);
        qputenv("PATH", bin.path().toUtf8() + ":/usr/bin:/bin");

        QVERIFY(start());
        backEnd->execute(Protocol::SetRsiLauncherPath{folder.path().toStdString()});
        size_t from = published();
        backEnd->execute(Protocol::StartGame{});
        auto running = waitForState([] (const auto& s) { return s.game == GameStart::Running; }, from);
        QProcess::execute("kill", {QString::fromStdString(readFile(binPath / "pid")).trimmed()});
        QVERIFY(running);
        QCOMPARE(readFile(binPath / "args"), std::string("lutris:rungame/star-citizen\n"));
        std::lock_guard lock(mutex);
        for(size_t i = from; i < *running; ++i) QVERIFY(states[i].game != GameStart::NoStarter);
    }

    void reportsWhenTheStarterCannotBeRun ()
    {
        // sc-launch.sh is there, but without PATH there is no bash to run it
        QTemporaryDir prefix;
        auto rsiLauncher = lugPrefix(prefix, fakeRsiLauncher());

        QVERIFY(start());
        backEnd->execute(Protocol::SetRsiLauncherPath{rsiLauncher.string()});
        size_t from = published();
        backEnd->execute(Protocol::StartGame{});
        auto done = waitForState([] (const auto& s) { return s.game != GameStart::Starting && s.game != GameStart::Idle; }, from);
        QVERIFY(done);
        std::lock_guard lock(mutex);
        QCOMPARE(states[*done].game, GameStart::Failed);
        QCOMPARE(states[*done].update, UpdateStatus::Idle);
    }

    // LIVE with German chosen but not installed yet, then the option for automatic updates switched on,
    // which installs right away when the window asked for background checks
    bool chooseGermanWithAutomaticUpdates (const QTemporaryDir& game)
    {
        if(!start()) return false;
        backEnd->execute(Protocol::SetInstallPath{"LIVE", game.path().toStdString()});
        if(!setLanguage("LIVE", "de")) return false;
        backEnd->execute(Protocol::SetOption{"installNewTranslations", true});
        return true;
    }

    void updatesInTheBackground ()
    {
        QTemporaryDir game;
        QVERIFY(chooseGermanWithAutomaticUpdates(game));
        // Only what the window sends; nothing is installed before
        QVERIFY(waitForPreviousCommands());
        QCOMPARE(latest().update, UpdateStatus::Idle);

        backEnd->execute(Protocol::StartBackgroundChecks{});
        QVERIFY(waitForState([] (const auto& s) { return s.update == UpdateStatus::Succeeded; }));
        auto ini = std::filesystem::path(game.path().toStdString()) / "data/Localization/german_(germany)/global.ini";
        QCOMPARE(QByteArray::fromStdString(readFile(ini)), TRANSLATION);
    }

    // Not a zombie: a process that ended may wait for a parent that never reaps it, e.g. in a container
    static bool processRuns (qint64 pid)
    {
        std::string stat = readFile("/proc/" + std::to_string(pid) + "/stat");
        auto end = stat.rfind(')');
        return end != std::string::npos && end + 2 < stat.size() && stat[end + 2] != 'Z' && stat[end + 2] != 'X';
    }

    void offersTheSetupOnlyOnTheFirstStart ()
    {
        QVERIFY(start());
        QVERIFY(latest().setupNeeded);
        backEnd->execute(Protocol::FinishSetup{});
        QVERIFY(waitForPreviousCommands());
        QVERIFY(!latest().setupNeeded);
        QVERIFY(readSettingsFile()["setupDone"].get<bool>());
        QVERIFY(restart());
        QVERIFY(!latest().setupNeeded);

        // Settings of an earlier version with a game folder count as set up
        backEnd.reset();
        resetUserDir();
        writeSettingsFile(legacySettings("/games/StarCitizen/LIVE", "eng", false), PATHS::JSON_FILES::SETTINGS_LEGACY);
        QVERIFY(restart());
        QVERIFY(!latest().setupNeeded);
    }

    // A Game.log as the game writes it, with made-up names and IDs
    static std::string fakeGameLog (const std::string& day, bool quit)
    {
        std::string t = "<" + day + "T";
        std::string log =
            t + "18:00:00.000Z> Log started on Sat Jan 10 18:00:00 2026\n" + t + "18:00:01.000Z> Branch: sc-alpha-4.5.0\n" + t +
            "18:00:01.000Z> FileVersion: 4.5.172.1234\n" + t + "18:00:01.000Z> Host CPU: Test CPU 8-Core Processor\n" + t +
            "18:00:01.000Z> Logical CPU Count: 16\n" + t +
            "18:00:02.000Z> 63445MB physical memory installed, 52669MB available, 16 percent of memory in use\n" + t +
            "18:00:02.000Z> Logging video adapters:\n" + t + "18:00:02.000Z> - Test GPU (RADV TEST) (vendor = 0x1002, device = 0x73bf)\n" + t +
            "18:00:02.000Z>   - Adapter index: 0\n" + t + "18:00:02.000Z>   - Dedicated video memory: 16368 MB\n" + t +
            "18:00:02.000Z> - Integrated GPU (vendor = 0x1002, device = 0x164e)\n" + t + "18:00:02.000Z>   - Dedicated video memory: 512 MB\n" + t +
            "18:00:02.000Z> [VK] Chosen Vulkan GPU Device (Test GPU (RADV TEST)) Driver Version (26.0.6) Vulkan API (1.4.335) \n" + t +
            "18:00:03.000Z> Performance Index: " + (quit ? "213.87" : "220.50") + " (CPU), 329.72 (GPU)\r\n" + t +
            "18:01:00.000Z> [Notice] <AccountLoginCharacterStatus_Character> Character: createdAt 1 - updatedAt 2 - geid 3 - "
            "accountId 4 - name TestPilot - state STATE_CURRENT [Team_GameServices][Login]\n" +
            t + "18:02:00.000Z> [Notice] <Join PU> address[1.2.3.4] port[64300] shard[pub_euw1b_1_100] locationId[5] [Team_GameServices]\n" + t +
            "18:05:00.000Z> [Notice] <Vehicle Control Flow> CVehicle::Initialize::<lambda_1>::operator (): Local client node [6] "
            "granted control token for 'AEGS_Sabre_7465010201' [7] [Team_CGP4][Vehicle]\n" +
            t +
            "18:06:00.000Z> [Notice] <Vehicle Control Flow> CVehicle::Initialize::<lambda_1>::operator (): Local client node [6] "
            "granted control token for 'AEGS_Sabre_7465010999' [8] [Team_CGP4][Vehicle]\n" +
            t +
            "18:10:00.000Z> [Notice] <Quantum Drive Arrived - Arrived at Final Destination> [ItemNavigation][CL][976] | NOT AUTH | "
            "AEGS_Sabre_7465010201[7]|CSCItemNavigation::OnQuantumDriveArrived|Quantum Drive has arrived at final destination\n" +
            t +
            "18:20:00.000Z> [Notice] <Actor Death> CActor::Kill: 'PU_Pilot_Criminal_9' [9] in zone 'RSI_Aurora_10' killed by "
            "'TestPilot' [3] using 'KLWE_LaserRepeater_S3_11' [Class unknown] with damage type 'VehicleDestruction'\n" +
            t +
            "18:30:00.000Z> [Notice] <MissionEnded> Received MissionEnded push message for: mission_id a-b - mission_state "
            "MISSION_STATE_COMPLETED [Team_GameServices][Missions]\n" +
            t +
            "18:40:00.000Z> [Notice] <Actor Death> CActor::Kill: 'TestPilot' [3] in zone 'AEGS_Sabre_7465010201' killed by "
            "'PU_Pilot_Criminal_12' [12] using 'Weapon_13' [Class unknown] with damage type 'Bullet'\n";
        if(quit)
            log += t + "19:00:00.000Z> [Notice] <SystemQuit> CSystem::Quit invoked with - cause=30016, reason=Quit via console command, exitCode=0\n";
        else
            log += t +
                   "18:45:00.000Z> [Notice] <Error Popup Closed> errorCode=30018 [Team_UI][Disconnection]\n"
                   "Copied Game.log to C:\\users\\steamuser\\AppData\\Local\\Star Citizen\\Crashes\\game.log\n"
                   "All crash related data successfully handed over to crash info collector process\n";
        return log;
    }

    void countsPlayStatisticsFromGameLogs ()
    {
        QTemporaryDir game;
        auto live = std::filesystem::path(game.path().toStdString());
        std::filesystem::create_directories(live / "logbackups");
        std::ofstream(live / "logbackups" / "Game Build(1) 10 Jan 26 (18 00 00).log") << fakeGameLog("2026-01-10", true);
        // Crashed: no quit at the end
        std::ofstream(live / "Game.log") << fakeGameLog("2026-01-11", false);
        std::ofstream(live / "logbackups" / "notes.txt") << "not a log\n";
        QVERIFY(start());
        backEnd->execute(Protocol::SetInstallPath{"LIVE", live.string()});
        backEnd->execute(Protocol::LoadStatistics{});
        auto loaded = waitForState([] (const auto& s) { return s.statistics.loaded && !s.statistics.busy; });
        QVERIFY(loaded);
        Protocol::Statistics stats;
        {
            std::lock_guard lock(mutex);
            stats = states[*loaded].statistics;
        }
        QCOMPARE(stats.sessions, 2);
        QCOMPARE(stats.playSeconds, std::int64_t(3600 + 2700));
        QCOMPARE(stats.crashes, 1);
        QCOMPARE(stats.disconnects, 1);
        QCOMPARE(stats.quantumJumps, 2);
        QCOMPARE(stats.missionsCompleted, 2);
        QCOMPARE(stats.kills, 2);
        QCOMPARE(stats.deaths, 2);
        QCOMPARE(stats.ships.size(), size_t(1));
        QCOMPARE(stats.ships[0].name, std::string("AEGS_Sabre"));
        QCOMPARE(stats.ships[0].count, 2);
        QCOMPARE(stats.regions.size(), size_t(1));
        QCOMPARE(stats.regions[0].name, std::string("euw1"));
        QCOMPARE(stats.days.size(), size_t(2));
        QCOMPARE(stats.days[0].date, std::string("2026-01-10"));
        QCOMPARE(stats.days[0].seconds, std::int64_t(3600));
        QCOMPARE(stats.lastSessionSeconds, std::int64_t(2700));
        QCOMPARE(stats.systems.size(), size_t(2));
        const auto& system = stats.systems.back();
        QCOMPARE(system.gameVersion, std::string("4.5.172.1234"));
        QCOMPARE(system.cpu, std::string("Test CPU 8-Core Processor"));
        QCOMPARE(system.threads, 16);
        QCOMPARE(system.memoryMb, 63445);
        QCOMPARE(system.gpu, std::string("Test GPU (RADV TEST)"));
        QCOMPARE(system.videoMemoryMb, 16368);
        QCOMPARE(system.renderer, std::string("vulkan"));
        QCOMPARE(system.driverVersion, std::string("26.0.6"));
        QCOMPARE(system.vulkanVersion, std::string("1.4.335"));
        QCOMPARE(system.cpuIndex, 220.5);
        QCOMPARE(system.gpuIndex, 329.72);
        QCOMPARE(stats.systems.front().cpuIndex, 213.87);
        QVERIFY(stats.diskFreeBytes > 0);
        // Nothing of the player's name reaches the state
        QVERIFY(jsonText(nlohmann::json(stats)).find("TestPilot") == std::string::npos);

        backEnd->execute(Protocol::SaveStatisticsReport{"<html>report</html>"});
        QVERIFY(waitForPreviousCommands());
        auto report = latest().statistics.reportPath;
        QVERIFY(!report.empty());
        QCOMPARE(readFile(report), std::string("<html>report</html>"));
        std::filesystem::remove(report);
    }

    void storesTheDashboardTiles ()
    {
        QVERIFY(start());
        QCOMPARE(latest().dashboardTiles, Protocol::DEFAULT_DASHBOARD_TILES);
        // Unknown and repeated tiles are dropped, the order stays
        backEnd->execute(Protocol::SetDashboardTiles{{"crashes", "nonsense", "playTime", "crashes"}});
        QVERIFY(waitForPreviousCommands());
        QCOMPARE(latest().dashboardTiles, (std::vector<std::string>{"crashes", "playTime"}));
        backEnd->execute(Protocol::SetDashboardTiles{Protocol::DASHBOARD_TILES});
        QVERIFY(waitForPreviousCommands());
        QCOMPARE(latest().dashboardTiles.size(), Protocol::MAX_DASHBOARD_TILES);
        // None is a choice too, and is kept
        backEnd->execute(Protocol::SetDashboardTiles{});
        QVERIFY(restart());
        QVERIFY(latest().dashboardTiles.empty());
    }

    void storesTheTheme ()
    {
        QVERIFY(start());
        QCOMPARE(latest().theme, std::string());
        backEnd->execute(Protocol::SetTheme{"light"});
        backEnd->execute(Protocol::SetTheme{"pink"});
        QVERIFY(waitForPreviousCommands());
        QCOMPARE(latest().theme, std::string("light"));
        QVERIFY(restart());
        QCOMPARE(latest().theme, std::string("light"));
    }

    void storesTheInterfaceLanguage ()
    {
        QVERIFY(start());
        backEnd->execute(Protocol::SetInterfaceLanguage{"fr"});
        QVERIFY(waitForPreviousCommands());
        QCOMPARE(latest().interfaceLanguage, std::string("fr"));
        backEnd->execute(Protocol::SetInterfaceLanguage{"../etc"});
        QVERIFY(waitForPreviousCommands());
        QCOMPARE(latest().interfaceLanguage, std::string("fr"));
        QVERIFY(restart());
        QCOMPARE(latest().interfaceLanguage, std::string("fr"));
        backEnd->execute(Protocol::SetInterfaceLanguage{""});
        QVERIFY(waitForPreviousCommands());
        QCOMPARE(readSettingsFile()["interfaceLanguage"].get<std::string>(), std::string());
    }

    void splitsProgramCommandsLikeAShell ()
    {
        using Words = std::optional<QStringList>;
        QCOMPARE(CompanionPrograms::splitWords("  a  b\tc "), Words(QStringList{"a", "b", "c"}));
        QCOMPARE(CompanionPrograms::splitWords("sh -c 'echo $HOME \"x\"'"), Words(QStringList{"sh", "-c", "echo $HOME \"x\""}));
        QCOMPARE(CompanionPrograms::splitWords("\"/opt/My Tool/run\" a\\ b \"q\\\"\\n\" ''"),
                 Words(QStringList{"/opt/My Tool/run", "a b", "q\"\\n", ""}));
        QCOMPARE(CompanionPrograms::splitWords("x'y z'"), Words(QStringList{"xy z"}));
        QCOMPARE(CompanionPrograms::splitWords("a 'open"), Words());
    }

    void startsProgramsWithTheGame ()
    {
        qputenv("PATH", "/usr/bin:/bin");
        QTemporaryDir dir;
        auto path = std::filesystem::path(dir.path().toStdString());
        std::string kept = "/bin/sh -c 'echo $$ > \"" + (path / "pid").string() + "\"; exec sleep 30'";
        std::string disabled = "/bin/sh -c 'touch \"" + (path / "disabled").string() + "\"'";
        std::string missing = "/nonexistent/program --flag";
        QVERIFY(start());
        backEnd->execute(Protocol::SetPrograms{{{kept, true, true}, {"   ", true, false}, {disabled, false, false}, {"  " + missing, true, false}}});
        QVERIFY(waitForPreviousCommands());
        QCOMPARE(latest().programs.size(), size_t(3));
        QCOMPARE(latest().programs[2].command, missing);
        QCOMPARE(readSettingsFile()["programs"][0]["command"].get<std::string>(), kept);
        QVERIFY(!std::filesystem::exists(path / "pid"));

        QProcess game;
        game.start("/bin/bash", {"-c", QString::fromStdString(fakeWineProcess(testGameProgram()))});
        QVERIFY(game.waitForStarted());
        auto playing = waitForState([] (const auto& s) { return s.game == GameStart::Playing; });
        QTRY_VERIFY(!readFile(path / "pid").empty());
        qint64 pid = std::stoll(readFile(path / "pid"));
        bool runsWithGame = processRuns(pid);
        game.kill();
        game.waitForFinished();
        QVERIFY(playing);
        QVERIFY(runsWithGame);
        QCOMPARE(latest().failedPrograms, std::vector<std::string>{missing});
        QVERIFY(!std::filesystem::exists(path / "disabled"));

        QVERIFY(waitForState([] (const auto& s) { return s.game == GameStart::Idle; }, *playing));
        QTRY_VERIFY(!processRuns(pid));
    }

    void startsProgramsWithTheRsiLauncher ()
    {
        qputenv("PATH", "/usr/bin:/bin");
        QTemporaryDir dir;
        auto path = std::filesystem::path(dir.path().toStdString());
        std::string voice = "/bin/sh -c 'echo $$ >> \"" + (path / "voice").string() + "\"; exec sleep 30'";
        std::string kept = "/bin/sh -c 'echo $$ >> \"" + (path / "kept").string() + "\"; exec sleep 30'";
        std::string withGame = "/bin/sh -c 'echo $$ >> \"" + (path / "game").string() + "\"'";
        QVERIFY(start());
        backEnd->execute(Protocol::SetPrograms{{{.command = voice, .stopWithGame = true, .startWithLauncher = true},
                                                {.command = kept, .startWithLauncher = true},
                                                {.command = withGame}}});
        QVERIFY(waitForPreviousCommands());
        QVERIFY(readSettingsFile()["programs"][0]["startWithLauncher"].get<bool>());
        auto lines = [&] (const char* file)
        {
            std::vector<qint64> pids;
            std::istringstream text(readFile(path / file));
            for(qint64 pid; text >> pid;) pids.push_back(pid);
            return pids;
        };

        QProcess rsiLauncher;
        rsiLauncher.start("/bin/bash", {"-c", QString::fromStdString(fakeRsiLauncher())});
        QVERIFY(rsiLauncher.waitForStarted());
        auto running = waitForState([] (const auto& s) { return s.game == GameStart::Running; });
        QTRY_COMPARE(lines("voice").size(), size_t(1));
        QTRY_COMPARE(lines("kept").size(), size_t(1));
        bool gameProgramWaited = !std::filesystem::exists(path / "game");

        // Started once for the whole session, the game start only adds the programs of the game
        QProcess game;
        game.start("/bin/bash", {"-c", QString::fromStdString(fakeWineProcess(testGameProgram()))});
        QVERIFY(game.waitForStarted());
        auto playing = waitForState([] (const auto& s) { return s.game == GameStart::Playing; }, running.value_or(0));
        QTRY_COMPARE(lines("game").size(), size_t(1));
        bool startedOnce = lines("voice").size() == 1 && lines("kept").size() == 1;
        auto voicePid = lines("voice").front();

        // Back to the RSI Launcher: the voice tool ends with the game and starts again with the next game start
        game.kill();
        game.waitForFinished();
        auto back = waitForState([] (const auto& s) { return s.game == GameStart::Running; }, playing.value_or(0));
        QTRY_VERIFY(!processRuns(voicePid));
        bool keptRuns = processRuns(lines("kept").front());
        game.start("/bin/bash", {"-c", QString::fromStdString(fakeWineProcess(testGameProgram()))});
        QVERIFY(game.waitForStarted());
        QTRY_COMPARE(lines("voice").size(), size_t(2));
        QTRY_COMPARE(lines("game").size(), size_t(2));
        bool keptOnce = lines("kept").size() == 1;
        game.kill();
        game.waitForFinished();
        rsiLauncher.kill();
        rsiLauncher.waitForFinished();
        for(auto pid : lines("kept")) Platform::endProcess(pid);
        QVERIFY(running);
        QVERIFY(gameProgramWaited);
        QVERIFY(playing);
        QVERIFY(startedOnce);
        QVERIFY(back);
        QVERIFY(keptRuns);
        QVERIFY(keptOnce);
        QVERIFY(latest().failedPrograms.empty());
        QTRY_VERIFY(!processRuns(lines("voice").back()));
    }

    void loadsProgramsSavedWithoutTheStartChoice ()
    {
        writeSettingsFile({{"programs", {{{"command", "/usr/bin/opentrack"}, {"stopWithGame", true}}}}});
        QVERIFY(start());
        QCOMPARE(latest().programs.size(), size_t(1));
        QVERIFY(latest().programs[0].enabled);
        QVERIFY(latest().programs[0].stopWithGame);
        QVERIFY(!latest().programs[0].startWithLauncher);
    }

    void backgroundUpdateWaitsUntilTheGameIsClosed ()
    {
        qputenv("PATH", "/usr/bin:/bin");
        QProcess starCitizen;
        // Named like the game under Wine
        starCitizen.start("/bin/bash", {"-c", QString::fromStdString(fakeWineProcess(testGameProgram()))});
        QVERIFY(starCitizen.waitForStarted());
        QTest::qWait(200);

        QTemporaryDir game;
        auto ini = std::filesystem::path(game.path().toStdString()) / "data/Localization/german_(germany)/global.ini";
        QVERIFY(chooseGermanWithAutomaticUpdates(game));
        backEnd->execute(Protocol::StartBackgroundChecks{});
        QVERIFY(waitForPreviousCommands());
        QCOMPARE(latest().game, GameStart::Playing);
        QCOMPARE(latest().update, UpdateStatus::Idle);
        QVERIFY(!std::filesystem::exists(ini));

        starCitizen.kill();
        starCitizen.waitForFinished();
        QVERIFY(waitForState([] (const auto& s) { return s.update == UpdateStatus::Succeeded; }));
        QCOMPARE(QByteArray::fromStdString(readFile(ini)), TRANSLATION);
    }

    void checksTheSourcesRegularly ()
    {
        qputenv("SC_CHECK_INTERVAL_SECONDS", "1");
        QTemporaryDir game;
        QVERIFY(installGerman(game));
        backEnd->execute(Protocol::StartBackgroundChecks{});

        // The project publishes a new version while the launcher is open; without the option it is only shown
        server.setFile("/de.ini", TRANSLATION + "new_key=Neu\n");
        bool shown = waitForState([] (const auto& s) { return channel(s, "LIVE").status == ChannelStatus::UpdateAvailable; }).has_value();
        qunsetenv("SC_CHECK_INTERVAL_SECONDS");
        QVERIFY(shown);
        QCOMPARE(latest().update, UpdateStatus::Succeeded);
    }

    // One cycle of the background check; returns once it is done, together with an update it started
    bool checkSources ()
    {
        backEnd->checkNow();
        // A marker queued after the check started: from its state on, the end of the check shows as checking == false
        bool value = !latest().options.showUpdateProgress;
        size_t from = published();
        backEnd->execute(Protocol::SetOption{"showUpdateProgress", value});
        auto marker = waitForState([&] (const auto& s) { return s.options.showUpdateProgress == value; }, from);
        if(!marker || !waitForState([] (const auto& s) { return !s.checking; }, *marker)) return false;
        // The end of the check starts the background update in the same step, so it runs by the next marker
        if(!waitForPreviousCommands()) return false;
        return waitForState([] (const auto& s) { return s.update != UpdateStatus::Running; }, published() - 1).has_value();
    }

    // German installed on LIVE, background checks on (the hourly timer never fires in a test) and, if wanted,
    // notifications for LIVE switched on
    bool installGermanWithBackgroundChecks (const QTemporaryDir& game, bool notifications)
    {
        // Only the working URL: each check would wait for the fixture's missing primary file first
        serveCatalogue(nlohmann::json::array({catalogueEntry("de", "Deutsch", "german_(germany)", "LIVE")}));
        if(!installGerman(game)) return false;
        if(notifications) backEnd->execute(Protocol::SetNotifications{"LIVE", true});
        backEnd->execute(Protocol::StartBackgroundChecks{});
        return waitForPreviousCommands() && channel(latest(), "LIVE").notifications == notifications && latest().notifications.empty();
    }

    void notifiesANewVersionOnce ()
    {
        QTemporaryDir game;
        QVERIFY(installGermanWithBackgroundChecks(game, true));

        server.setFile("/de.ini", TRANSLATION + "new_key=Neu\n");
        QVERIFY(checkSources());
        auto notifications = latest().notifications;
        QCOMPARE(notifications.size(), size_t(1));
        QCOMPARE(notifications[0].id, std::uint64_t(1));
        QCOMPARE(notifications[0].channel, std::string("LIVE"));
        QCOMPARE(notifications[0].kind, std::string("found"));
        QCOMPARE(notifications[0].language, std::string("de"));
        QCOMPARE(channel(latest(), "LIVE").status, ChannelStatus::UpdateAvailable);

        // A later check finds the same version
        QVERIFY(checkSources());
        QCOMPARE(latest().notifications.size(), size_t(1));

        // Nor after a restart: the notified version is in the settings
        QVERIFY(restart());
        backEnd->execute(Protocol::StartBackgroundChecks{});
        QVERIFY(checkSources());
        QCOMPARE(channel(latest(), "LIVE").status, ChannelStatus::UpdateAvailable);
        QVERIFY(channel(latest(), "LIVE").notifications);
        QVERIFY(latest().notifications.empty());

        // A further version is notified again
        server.setFile("/de.ini", TRANSLATION + "new_key=Neuer\n");
        QVERIFY(checkSources());
        QCOMPARE(latest().notifications.size(), size_t(1));
        QCOMPARE(latest().notifications[0].kind, std::string("found"));
    }

    void notificationsAreOffByDefault ()
    {
        QTemporaryDir game;
        QVERIFY(installGermanWithBackgroundChecks(game, false));
        QVERIFY(!readSettingsFile()["channels"]["LIVE"]["notifications"].get<bool>());

        server.setFile("/de.ini", TRANSLATION + "new_key=Neu\n");
        QVERIFY(checkSources());
        QCOMPARE(channel(latest(), "LIVE").status, ChannelStatus::UpdateAvailable);
        QVERIFY(latest().notifications.empty());
    }

    void oldSettingsLoadWithNotificationsOff ()
    {
        writeSettingsFile({{"channels", {{"LIVE", {{"installPath", "/games/LIVE"}, {"language", "de"}}}}}});
        QVERIFY(start());
        QVERIFY(!channel(latest(), "LIVE").notifications);
        QCOMPARE(channel(latest(), "LIVE").installPath, std::string("/games/LIVE"));
    }

    void notifiesWhatTheAutomaticUpdateInstalled ()
    {
        QTemporaryDir game;
        auto ini = std::filesystem::path(game.path().toStdString()) / "data/Localization/german_(germany)/global.ini";
        QVERIFY(installGermanWithBackgroundChecks(game, true));
        backEnd->execute(Protocol::SetOption{"installNewTranslations", true});

        const QByteArray newVersion = TRANSLATION + "new_key=Neu\n";
        server.setFile("/de.ini", newVersion);
        QVERIFY(checkSources());
        // One notification for the version: "installed", not "found" before it
        QCOMPARE(latest().update, UpdateStatus::Succeeded);
        QCOMPARE(latest().notifications.size(), size_t(1));
        QCOMPARE(latest().notifications[0].kind, std::string("installed"));
        QCOMPARE(QByteArray::fromStdString(readFile(ini)), newVersion);

        QVERIFY(checkSources());
        QCOMPARE(latest().notifications.size(), size_t(1));
    }

    void updatesStartedByTheUserAreNotNotified ()
    {
        QTemporaryDir game;
        QVERIFY(installGermanWithBackgroundChecks(game, true));
        server.setFile("/de.ini", TRANSLATION + "new_key=Neu\n");
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        QVERIFY(checkSources());
        QCOMPARE(channel(latest(), "LIVE").status, ChannelStatus::Installed);
        QVERIFY(latest().notifications.empty());
    }

    void rejectsNotificationsForUnknownChannels ()
    {
        QVERIFY(start());
        backEnd->execute(Protocol::SetNotifications{"NOPE", true});
        QVERIFY(waitForPreviousCommands());
        for(const auto& c : latest().channels) QVERIFY(!c.notifications);
    }

    void addsItemValuesToNames ()
    {
        serveItemData();
        QTemporaryDir game;
        QVERIFY(start());
        backEnd->execute(Protocol::SetOption{"itemNameDetails", true});
        backEnd->execute(Protocol::SetInstallPath{"LIVE", game.path().toStdString()});
        QVERIFY(setLanguage("LIVE", "de"));
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);

        QCOMPARE(installedItemFile(game), std::string("\xEF\xBB\xBFitem_NameSHLD_Test=Holdstrong (S4 Militär A)\r\nitem_DescSHLD_Test=Ein Schild\r\n"
                                                      "item_NameGun_Test=Kanone (S3)\r\nother=Text\r\n"));
        // The integrity check knows the file with the values, so a restart does not call it damaged
        QVERIFY(restart());
        QVERIFY(waitForState([] (const auto& s) { return !s.checking; }));
        QCOMPARE(channel(latest(), "LIVE").status, ChannelStatus::Installed);
    }

    void addsWeightClassToArmourAndSizeToMiningLasers ()
    {
        serveItemData();
        server.setFile("/de.ini",
                       "item_NameArmour_Test=Kern\nitem_DescArmour_Test=Schadensreduktion: 40 %\nitem_NameHelmet_Test=Fliegerhelm\n"
                       "item_Mining_MiningLaser_Test_S1=Bergbaulaser\n");
        nlohmann::json mapping{{"version", 1},
                               {"keys",
                                {{"item_NameArmour_Test", "u-armour"},
                                 {"item_DescArmour_Test", "u-armour"},
                                 {"item_NameHelmet_Test", "u-helmet"},
                                 {"item_Mining_MiningLaser_Test_S1", "u-laser"}}}};
        server.setFile("/item-mapping.json", QByteArray::fromStdString(mapping.dump()));
        auto page = [] (const QByteArray& type) { return "/api/v2/items?filter%5Btype%5D=" + type + "&page%5Bnumber%5D=1&page%5Bsize%5D=200"; };
        auto items = [] (const nlohmann::json& item)
        { return QByteArray::fromStdString(nlohmann::json{{"data", {item}}, {"meta", {{"last_page", 1}}}}.dump()); };
        server.setFile(page("Char_Armor_Torso"), items({{"uuid", "u-armour"}, {"type", "Char_Armor_Torso"}, {"sub_type", "Heavy"}, {"size", 1}}));
        // Flight helmets have no weight class
        server.setFile(page("Char_Armor_Helmet"), items({{"uuid", "u-helmet"}, {"type", "Char_Armor_Helmet"}, {"sub_type", "Helmet"}, {"size", 1}}));
        server.setFile(page("WeaponMining"),
                       items({{"uuid", "u-laser"}, {"type", "WeaponMining"}, {"sub_type", "Gun"}, {"size", 1}, {"grade", "A"}}));
        QTemporaryDir game;
        QVERIFY(start());
        backEnd->execute(Protocol::SetOption{"itemNameDetails", true});
        backEnd->execute(Protocol::SetOption{"itemDescriptionStats", true});
        backEnd->execute(Protocol::SetInstallPath{"LIVE", game.path().toStdString()});
        QVERIFY(setLanguage("LIVE", "de"));
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);

        // The armour's description already lists its values in the game, so it stays as it is
        QCOMPARE(installedItemFile(game), std::string("item_NameArmour_Test=Kern (Schwer)\nitem_DescArmour_Test=Schadensreduktion: 40 %\n"
                                                      "item_NameHelmet_Test=Fliegerhelm\nitem_Mining_MiningLaser_Test_S1=Bergbaulaser (S1)\n"));
    }

    void switchingItemValuesOnAndOffUpdatesTheFile ()
    {
        serveItemData();
        QTemporaryDir game;
        QVERIFY(installGerman(game));
        QCOMPARE(installedItemFile(game), std::string(ITEM_TRANSLATION));

        // The source still has the same version; the file is downloaded again anyway, so the values go on a clean copy
        size_t from = published();
        backEnd->execute(Protocol::SetOption{"itemNameDetails", true});
        QVERIFY(waitForState([] (const auto& s) { return channel(s, "LIVE").status == ChannelStatus::UpdateAvailable; }, from));
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        QVERIFY(installedItemFile(game).find("Holdstrong (S4 Militär A)\r\n") != std::string::npos);
        QCOMPARE(channel(latest(), "LIVE").status, ChannelStatus::Installed);

        // Another update keeps the file: nothing is added twice
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        QVERIFY(installedItemFile(game).find("Holdstrong (S4 Militär A)\r\n") != std::string::npos);

        from = published();
        backEnd->execute(Protocol::SetOption{"itemNameDetails", false});
        QVERIFY(waitForState([] (const auto& s) { return channel(s, "LIVE").status == ChannelStatus::UpdateAvailable; }, from));
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        QCOMPARE(installedItemFile(game), std::string(ITEM_TRANSLATION));
    }

    void addsItemStatsToDescriptions ()
    {
        serveItemData();
        QTemporaryDir game;
        QVERIFY(start());
        backEnd->execute(Protocol::SetOption{"itemDescriptionStats", true});
        backEnd->execute(Protocol::SetInstallPath{"LIVE", game.path().toStdString()});
        QVERIFY(setLanguage("LIVE", "de"));
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);

        // German numbers for a German translation; the gun has no stats in the Wiki data, so its texts stay
        QCOMPARE(installedItemFile(game), std::string("\xEF\xBB\xBFitem_NameSHLD_Test=Holdstrong\r\n"
                                                      "item_DescSHLD_Test=HP 100.000 · Regen 19.001/s\\nEin Schild\r\n"
                                                      "item_NameGun_Test=Kanone\r\nother=Text\r\n"));
        QVERIFY(restart());
        QVERIFY(waitForState([] (const auto& s) { return !s.checking; }));
        QCOMPARE(channel(latest(), "LIVE").status, ChannelStatus::Installed);
    }

    void addingStatsToNamesUpdatesTheFile ()
    {
        serveItemData();
        QTemporaryDir game;
        QVERIFY(start());
        backEnd->execute(Protocol::SetOption{"itemNameDetails", true});
        backEnd->execute(Protocol::SetInstallPath{"LIVE", game.path().toStdString()});
        QVERIFY(setLanguage("LIVE", "de"));
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);

        size_t from = published();
        backEnd->execute(Protocol::SetOption{"itemDescriptionStats", true});
        QVERIFY(waitForState([] (const auto& s) { return channel(s, "LIVE").status == ChannelStatus::UpdateAvailable; }, from));
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        QCOMPARE(installedItemFile(game), std::string("\xEF\xBB\xBFitem_NameSHLD_Test=Holdstrong (S4 Militär A)\r\n"
                                                      "item_DescSHLD_Test=HP 100.000 · Regen 19.001/s\\nEin Schild\r\n"
                                                      "item_NameGun_Test=Kanone (S3)\r\nother=Text\r\n"));
        QCOMPARE(channel(latest(), "LIVE").status, ChannelStatus::Installed);
    }

    void installsWithoutItemValuesWhenTheWikiIsUnreachable ()
    {
        serveItemData();
        qputenv("SC_ITEM_MAPPING_URL", server.url("/missing-mapping.json").toUtf8());
        QTemporaryDir game;
        QVERIFY(start());
        backEnd->execute(Protocol::SetOption{"itemNameDetails", true});
        backEnd->execute(Protocol::SetInstallPath{"LIVE", game.path().toStdString()});
        QVERIFY(setLanguage("LIVE", "de"));
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        QCOMPARE(installedItemFile(game), std::string(ITEM_TRANSLATION));
        // Still shown as outdated, so the next update tries again
        QCOMPARE(channel(latest(), "LIVE").status, ChannelStatus::UpdateAvailable);
    }

    void installsTheFileAsDownloadedWhenItemValuesCannotBeWritten ()
    {
        serveItemData();
        QTemporaryDir game;
        // A folder where the item values are written first
        std::filesystem::create_directories(std::filesystem::path(game.path().toStdString()) / "data/Localization/german_(germany)/global.ini.items");
        QVERIFY(start());
        backEnd->execute(Protocol::SetOption{"itemNameDetails", true});
        backEnd->execute(Protocol::SetInstallPath{"LIVE", game.path().toStdString()});
        QVERIFY(setLanguage("LIVE", "de"));
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        QCOMPARE(installedItemFile(game), std::string(ITEM_TRANSLATION));
        // Still shown as outdated, so the next update tries again
        QCOMPARE(channel(latest(), "LIVE").status, ChannelStatus::UpdateAvailable);
        QVERIFY(readFile(std::filesystem::path(game.path().toStdString()) / "user.cfg").find("g_language = german_(germany)") != std::string::npos);
    }

    // Sets the own texts of LIVE and waits for the update they start, if any
    Protocol::Channel setTextOverrides (const std::string& lines)
    {
        backEnd->execute(Protocol::SetTextOverrides{"LIVE", lines});
        waitForPreviousCommands();
        auto done = waitForState([] (const auto& s) { return s.update != UpdateStatus::Running; }, published() - 1);
        std::lock_guard lock(mutex);
        return channel(done ? states[*done] : states.back(), "LIVE");
    }

    void writesOwnTextsAfterTheItemValues ()
    {
        serveItemData();
        QTemporaryDir game;
        QVERIFY(start());
        backEnd->execute(Protocol::SetOption{"itemNameDetails", true});
        backEnd->execute(Protocol::SetInstallPath{"LIVE", game.path().toStdString()});
        QVERIFY(setLanguage("LIVE", "de"));
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);

        // Saved while the translation is installed: written right away, over the item values, keys without case
        auto live = setTextOverrides("; mine\n\nITEM_NAMESHLD_TEST = Schild  \n  other=Mein Text\nnew_Key=Neu=1\n");
        QCOMPARE(live.overridesError, std::string());
        QCOMPARE(installedItemFile(game), std::string("\xEF\xBB\xBFitem_NameSHLD_Test=Schild\r\nitem_DescSHLD_Test=Ein Schild\r\n"
                                                      "item_NameGun_Test=Kanone (S3)\r\nother=Mein Text\r\nnew_Key=Neu=1\r\n"));
        QCOMPARE(live.status, ChannelStatus::Installed);
        QVERIFY(!live.overridesPending);
        QCOMPARE(live.appendedOverrides, Codes{"new_Key"});

        // Kept through a restart; the integrity check knows the file with the texts
        QVERIFY(restart());
        QVERIFY(waitForState([] (const auto& s) { return !s.checking; }));
        live = channel(latest(), "LIVE");
        QCOMPARE(live.status, ChannelStatus::Installed);
        QCOMPARE(live.textOverrides, std::string("; mine\n\nITEM_NAMESHLD_TEST = Schild  \n  other=Mein Text\nnew_Key=Neu=1\n"));
        QCOMPARE(live.appendedOverrides, Codes{"new_Key"});

        // A removed text gets the translation's own one back
        live = setTextOverrides("other=Mein Text");
        QCOMPARE(installedItemFile(game), std::string("\xEF\xBB\xBFitem_NameSHLD_Test=Holdstrong (S4 Militär A)\r\nitem_DescSHLD_Test=Ein Schild\r\n"
                                                      "item_NameGun_Test=Kanone (S3)\r\nother=Mein Text\r\n"));
        QVERIFY(live.appendedOverrides.empty());
        setTextOverrides("");
        QCOMPARE(installedItemFile(game), std::string("\xEF\xBB\xBFitem_NameSHLD_Test=Holdstrong (S4 Militär A)\r\nitem_DescSHLD_Test=Ein Schild\r\n"
                                                      "item_NameGun_Test=Kanone (S3)\r\nother=Text\r\n"));
        QCOMPARE(channel(latest(), "LIVE").status, ChannelStatus::Installed);
    }

    void ownTextsFollowWithTheNextUpdate ()
    {
        // Settings of a version without own texts
        QTemporaryDir game;
        writeSettingsFile({{"channels", {{"LIVE", {{"installPath", game.path().toStdString()}, {"language", "de"}}}}}});
        QVERIFY(start());
        QVERIFY(waitForState([] (const auto& s) { return !s.checking; }));
        auto live = channel(latest(), "LIVE");
        QCOMPARE(live.textOverrides, std::string());
        QVERIFY(!live.overridesPending);

        // Not installed yet: nothing is downloaded for them, the update brings them along
        live = setTextOverrides("test_key=Eigener Text");
        QCOMPARE(live.status, ChannelStatus::NotInstalled);
        QVERIFY(live.overridesPending);
        QCOMPARE(readSettingsFile()["channels"]["LIVE"]["textOverrides"].get<std::string>(), std::string("test_key=Eigener Text"));
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        auto file = std::filesystem::path(game.path().toStdString()) / "data/Localization/german_(germany)/global.ini";
        QCOMPARE(readFile(file), std::string("test_key=Eigener Text\n"));
        QVERIFY(!channel(latest(), "LIVE").overridesPending);

        // A repair downloads the file again and writes them again
        std::ofstream(file) << "test_key=Vom Spiel ersetzt\n";
        QVERIFY(restart());
        QVERIFY(waitForState([] (const auto& s) { return !s.checking; }));
        QCOMPARE(channel(latest(), "LIVE").status, ChannelStatus::Damaged);
        QCOMPARE(runUpdate(), UpdateStatus::Succeeded);
        QCOMPARE(readFile(file), std::string("test_key=Eigener Text\n"));
    }

    void refusesInvalidOwnTexts ()
    {
        QTemporaryDir game;
        QVERIFY(installGerman(game));
        QCOMPARE(setTextOverrides("test_key=Mein Text").overridesError, std::string());
        auto file = std::filesystem::path(game.path().toStdString()) / "data/Localization/german_(germany)/global.ini";

        // Refused as a whole: the file and the stored texts stay
        for(const char* lines : {"just some text", "=no key", "two words=x", "a=1\nA=2"})
        {
            auto live = setTextOverrides(lines);
            QCOMPARE(live.overridesError, std::string(lines).substr(std::string(lines).rfind('\n') + 1));
            QCOMPARE(live.textOverrides, std::string("test_key=Mein Text"));
        }
        QCOMPARE(setTextOverrides(std::string(TextOverrides::MAX_SIZE + 1, ';')).overridesError, std::string("too long"));
        QCOMPARE(readFile(file), std::string("test_key=Mein Text\n"));
        // Only a comment: nothing of the player's is left in the file
        QCOMPARE(setTextOverrides(std::string(TextOverrides::MAX_SIZE, ';')).overridesError, std::string());
        QCOMPARE(readFile(file), TRANSLATION.toStdString());
    }

    void writesOwnTextsInTheFormatOfTheFile_data ()
    {
        QTest::addColumn<QByteArray>("before");
        QTest::addColumn<QByteArray>("after");
        QTest::addColumn<QStringList>("appended");
        QTest::newRow("no ending at the end") << QByteArray("a=1\nb=2") << QByteArray("a=Eins\nb=2\nc=Neu\n") << QStringList{"c"};
        QTest::newRow("CRLF without ending") << QByteArray("a=1\r\nb=2") << QByteArray("a=Eins\r\nb=2\r\nc=Neu\r\n") << QStringList{"c"};
        const QByteArray bom("\xEF\xBB\xBF");
        QTest::newRow("byte order mark") << bom + "a=1\n" << bom + "a=Eins\nc=Neu\n" << QStringList{"c"};
        QTest::newRow("empty") << QByteArray() << QByteArray("a=Eins\nc=Neu\n") << QStringList{"a", "c"};
    }

    void writesOwnTextsInTheFormatOfTheFile ()
    {
        QFETCH(QByteArray, before);
        QFETCH(QByteArray, after);
        QFETCH(QStringList, appended);
        QTemporaryDir dir;
        auto file = std::filesystem::path(dir.path().toStdString()) / "global.ini";
        std::ofstream(file, std::ios::binary) << before.toStdString();
        std::string error;
        auto overrides = TextOverrides::parse("a=Eins\nc=Neu", error);
        QVERIFY(overrides);
        auto keys = TextOverrides::apply(file, *overrides);
        QVERIFY(keys);
        QStringList appendedKeys;
        for(const auto& key : *keys) appendedKeys << QString::fromStdString(key);
        QCOMPARE(appendedKeys, appended);
        QCOMPARE(QByteArray::fromStdString(readFile(file)), after);
    }
};

QTEST_GUILESS_MAIN(BackendTest)
#include "BackendTest.moc"
