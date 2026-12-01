#include <QAccessible>
#include <QDir>
#include <QFile>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTranslator>
#include <QXmlStreamReader>
#include <algorithm>
#include <functional>
#include <memory>

#include "TestSupport.hpp"
#include "frontend/BackendBridge.hpp"
#include "logging/logging.h"

// Clicks through the real QML GUI on top of the real backend, like a user would.
// The test functions run in order and share one window.
class GuiTest : public QObject
{
    Q_OBJECT

   private:
    TestServer server{fixtureFiles()};
    QTemporaryDir liveDir;
    QTemporaryDir ptuDir;
    std::unique_ptr<BackendBridge> bridge;
    std::unique_ptr<QQmlApplicationEngine> engine;
    QQuickWindow* window = nullptr;
    TestSigningKey releaseKey;

    QQuickItem* findButton (const QString& text) const
    {
        // Popup contents hang below the window's root object, the rest below its content item.
        // Disabled buttons don't count: a click on one is lost, e.g. "Check again" while a check is running
        auto matches = [&text] (QQuickItem* item)
        { return item->inherits("QQuickAbstractButton") && item->isVisible() && item->isEnabled() && item->property("text") == text; };
        for(QObject* root : {static_cast<QObject*>(window->contentItem()), engine->rootObjects().first()})
            for(auto* item : root->findChildren<QQuickItem*>())
                if(matches(item)) return item;
        // Items made by a Repeater are no QObject children; walk the visual tree as well
        std::function<QQuickItem*(QQuickItem*)> walk = [&] (QQuickItem* item) -> QQuickItem*
        {
            if(!item->isVisible()) return nullptr;
            if(matches(item)) return item;
            for(auto* child : item->childItems())
                if(auto* found = walk(child)) return found;
            return nullptr;
        };
        return walk(window->contentItem());
    }

    // Not inside QTRY_*: those evaluate their expression once more after it succeeded, which would click twice
    bool clickButton (const QString& text)
    {
        QQuickItem* button = findButton(text);
        if(!button) return false;
        QPointF center = button->mapToScene(QPointF(button->width() / 2, button->height() / 2));
        QTest::mouseClick(window, Qt::LeftButton, {}, center.toPoint());
        return true;
    }

    // Visible Text item showing exactly this text
    QQuickItem* findText (const QString& text) const
    {
        std::function<QQuickItem*(QQuickItem*)> walk = [&] (QQuickItem* item) -> QQuickItem*
        {
            if(!item->isVisible()) return nullptr;
            // Also QML types built on them, e.g. LinkText
            bool isText = item->inherits("QQuickText") || item->inherits("QQuickTextEdit") || item->inherits("QQuickTextInput");
            if(isText && item->property("text").toString() == text) return item;
            for(auto* child : item->childItems())
                if(auto* found = walk(child)) return found;
            return nullptr;
        };
        return walk(window->contentItem());
    }

    bool click (const QString& text)
    {
        QQuickItem* item = findText(text);
        if(!item) return false;
        QPointF center = item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
        QTest::mouseClick(window, Qt::LeftButton, {}, center.toPoint());
        return true;
    }

    // A dialog that grows or shrinks moves its buttons only when the next frame lays it out
    bool waitForFrame ()
    {
        QSignalSpy frames(window, &QQuickWindow::frameSwapped);
        window->update();
        return frames.wait(5000);
    }

    QVariantMap channel (const QString& name) const
    {
        for(const auto& c : bridge->state()["channels"].toList())
            if(c.toMap()["name"] == name) return c.toMap();
        return {};
    }

    QQuickItem* languagePicker () const
    {
        std::function<QQuickItem*(QQuickItem*)> walk = [&] (QQuickItem* item) -> QQuickItem*
        {
            if(!item->isVisible()) return nullptr;
            if(item->inherits("QQuickComboBox")) return item;
            for(auto* child : item->childItems())
                if(auto* found = walk(child)) return found;
            return nullptr;
        };
        return walk(window->contentItem());
    }

    bool launchGameOption () const { return bridge->state()["options"].toMap()["launchGameAfterUpdate"].toBool(); }

    QQuickItem* launchToggle () const
    {
        QQuickItem* item = findText("Start Star Citizen afterwards");
        while(item && !item->inherits("QQuickSwitch")) item = item->parentItem();
        return item;
    }

    // What a keyboard or screen reader user cannot use below `root`: controls without an accessible name or out of
    // reach of Tab, and mouse areas with a pointing hand, which only a mouse can click
    QStringList keyboardProblems (QQuickItem* root) const
    {
        QStringList problems;
        std::function<void(QQuickItem*)> walk = [&] (QQuickItem* item)
        {
            if(!item->isVisible()) return;
            QString where = QString("%1 \"%2\" in %3").arg(item->metaObject()->className(), item->objectName(), root->metaObject()->className());
            bool control = item->inherits("QQuickAbstractButton") || item->inherits("QQuickComboBox") || item->inherits("QQuickTextField") ||
                           item->inherits("QQuickTextArea");
            if(control && item->isEnabled())
            {
                QAccessibleInterface* accessible = QAccessible::queryAccessibleInterface(item);
                QString name = accessible ? accessible->text(QAccessible::Name).trimmed() : QString();
                if(name.isEmpty()) problems << where + " has no accessible name (text: " + item->property("text").toString() + ")";
                if(!item->activeFocusOnTab()) problems << where + " (" + name + ") cannot be reached with Tab";
            }
            if(item->inherits("QQuickMouseArea") && item->isEnabled() && item->cursor().shape() == Qt::PointingHandCursor)
                problems << where + " can only be clicked with the mouse";
            for(auto* child : item->childItems()) walk(child);
        };
        walk(root);
        return problems;
    }

    // Inside the visible part of the scrolled area it is in, if any
    static bool scrolledIntoView (QQuickItem* item)
    {
        for(QQuickItem* view = item->parentItem(); view; view = view->parentItem())
        {
            if(!view->inherits("QQuickFlickable")) continue;
            QRectF rect = item->mapRectToItem(view, item->boundingRect());
            return rect.height() > view->height() || (rect.top() >= -1 && rect.bottom() <= view->height() + 1);
        }
        return true;
    }

    // The item a popup shows, with its header and buttons
    static QQuickItem* popupItem (QObject* dialog) { return dialog->property("contentItem").value<QQuickItem*>()->parentItem(); }

   private slots:
    void initTestCase ()
    {
        LoggerFramework::registerLogger(LoggerFramework::createLogger());
        watchOwnTestPrograms();
        qputenv("SC_LANGUAGES_URL", server.url("/languages.json").toUtf8());
        qputenv("SC_RELEASES_URL", server.url("/releases/latest").toUtf8());
        // The problem analysis asks the Wiki API too
        qputenv("SC_WIKI_API_URL", server.url("/api/v2/").toUtf8());
        qputenv("SC_GITHUB_API_URL", server.url("/github/").toUtf8());
        // German names its project's GitHub repository, so its rows offer what changed
        auto languages = nlohmann::json::parse(fixtureFiles().value("/languages.json").toStdString());
        languages["languages"][0]["repository"] = "test-owner/test-ini";
        languages["languages"][0]["credit"]["url"] = "https://github.com/test-owner/test-ini";
        server.setFile("/languages.json", QByteArray::fromStdString(languages.dump()));
        nlohmann::json projectReleases = nlohmann::json::array({{{"tag_name", "v2"},
                                                                 {"name", "<b>4.11</b> LIVE"},
                                                                 {"body", "<a href=\"https://example.org\">Neue Texte</a>"},
                                                                 {"published_at", "2026-11-22T10:47:15Z"},
                                                                 {"html_url", "https://github.com/test-owner/test-ini/releases/tag/v2"}}});
        server.setFile("/github/repos/test-owner/test-ini/releases?per_page=10", QByteArray::fromStdString(projectReleases.dump()));
        qputenv("SC_UPDATE_SIGNING_KEY", QByteArray::fromStdString(releaseKey.publicKeyFile()));
        QCoreApplication::setApplicationVersion("0.6.0");
        resetUserDir();
        // Starts with the game launch switched on, the first test turns it off before any update runs
        writeSettingsFile(legacySettings(liveDir.path().toStdString(), "eng", true), PATHS::JSON_FILES::SETTINGS_LEGACY);
        // The settings come from a version before release notes were shown, so the window opens with those of 0.6.0
        nlohmann::json releases = nlohmann::json::array({{{"tag_name", "v0.6.0"}, {"body", "- Notes of this version"}}});
        server.setFile("/releases", QByteArray::fromStdString(releases.dump()));

        bridge = std::make_unique<BackendBridge>();
        engine = std::make_unique<QQmlApplicationEngine>();
        engine->rootContext()->setContextProperty("backend", bridge.get());
        bridge->followInterfaceLanguage(engine.get());
        engine->load(QUrl("qrc:/qt/qml/SCLauncher/Main.qml"));
        QVERIFY(!engine->rootObjects().isEmpty());
        window = qobject_cast<QQuickWindow*>(engine->rootObjects().first());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QTRY_COMPARE(channel("LIVE")["availableLanguages"].toList().size(), 4);
    }

    void cleanupTestCase ()
    {
        // QML first, it still references the bridge
        engine.reset();
        bridge.reset();
    }

    // A failed test may leave a modal dialog open, which would swallow the clicks of the next test
    void cleanup ()
    {
        for(const char* name : {"launcherUpdateDialog", "customSourceDialog", "whatsNewDialog", "cacheDialog", "channelsDialog", "diagnosticsDialog",
                                "backupDialog", "gameSettingsDialog", "textOverridesDialog", "programsDialog", "setupAssistant", "statisticsDialog",
                                "dashboardDialog", "systemInfoDialog", "translationChangesDialog", "liveSettingsDialog"})
        {
            auto* dialog = engine->rootObjects().first()->findChild<QObject*>(name);
            if(!dialog || !dialog->property("visible").toBool()) continue;
            QMetaObject::invokeMethod(dialog, "close");
            QTRY_VERIFY(!dialog->property("visible").toBool());
        }
        // The settings panel's backdrop would catch the next test's clicks as well
        if(auto* panel = engine->rootObjects().first()->findChild<QObject*>("settingsPanel"); panel && panel->property("open").toBool())
        {
            panel->setProperty("open", false);
            QTRY_VERIFY(!panel->property("visible").toBool());
        }
        qunsetenv("APPIMAGE");
    }

    void showsWhatsNewOnceAtStart ()
    {
        auto* dialog = engine->rootObjects().first()->findChild<QObject*>("whatsNewDialog");
        QVERIFY(dialog);
        QTRY_VERIFY(dialog->property("opened").toBool());
        QTRY_VERIFY(findText("What's new in version 0.6.0"));
        QVERIFY(clickButton("OK"));
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QTRY_COMPARE(QString::fromStdString(readSettingsFile().value("lastSeenVersion", "")), QString("0.6.0"));
        // The settings file is saved before the state reaches the bridge
        QTRY_VERIFY(bridge->state()["whatsNew"].toMap()["version"].toString().isEmpty());
    }

    void toggleShowsBackendState ()
    {
        QVERIFY(launchGameOption());
        QVERIFY(launchToggle() && launchToggle()->property("checked").toBool());

        // Off, on, off: the switch must follow the backend state every time
        for(bool expected : {false, true, false})
        {
            QVERIFY(click("Start Star Citizen afterwards"));
            QTRY_COMPARE(launchGameOption(), expected);
            QTRY_COMPARE(launchToggle()->property("checked").toBool(), expected);
        }
        QCOMPARE(jsonText(readSettingsFile()["options"]["launchGameAfterUpdate"]), jsonText(false));
    }

    void pickLanguage ()
    {
        // LIVE is the only row with a path, so its picker is the only one on screen
        QQuickItem* picker = languagePicker();
        QVERIFY(picker);
        QVERIFY(findText("English"));

        QVERIFY(click("English"));
        QTRY_VERIFY(picker->property("popup").value<QObject*>()->property("opened").toBool());
        // The list creates its entries with the next frame; each translation shows its credit
        QTRY_VERIFY(findText("Deutsch"));
        QVERIFY(findText("Test-INI · CC BY-NC-SA 4.0"));
        QVERIFY(click("Deutsch"));
        QTRY_COMPARE(channel("LIVE")["language"].toString(), QString("de"));
        // The notice of the chosen language replaces the path in the row
        QTRY_VERIFY(findText("Wird vorbereitet"));
        QCOMPARE(jsonText(readSettingsFile()["channels"]["LIVE"]["language"]), jsonText("de"));

        // The picker shows the confirmed choice, and opening it again highlights it
        QTRY_VERIFY(!picker->property("popup").value<QObject*>()->property("visible").toBool());
        QTRY_VERIFY(findText("Deutsch"));
        QVERIFY(click("Deutsch"));
        QTRY_VERIFY(picker->property("popup").value<QObject*>()->property("opened").toBool());
        QCOMPARE(picker->property("highlightedIndex").toInt(), 1);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!picker->property("popup").value<QObject*>()->property("visible").toBool());
    }

    void choosePathWithDialog ()
    {
        // Channels without a folder are only listed in the settings, not on the main page
        auto* panel = engine->rootObjects().first()->findChild<QObject*>("settingsPanel");
        QVERIFY(panel);
        QVERIFY(!findText("PTU"));

        QVERIFY(click("⚙"));
        QTRY_VERIFY(panel->property("open").toBool());

        // The ✎ next to the "PTU" label in the settings' install path list
        QQuickItem* label = findText("PTU");
        QVERIFY(label);
        QQuickItem* row = label;
        while(row && !row->property("changeRequested").isValid() && row->property("label").toString() != "PTU") row = row->parentItem();
        QVERIFY(row);
        std::function<QQuickItem*(QQuickItem*)> findEdit = [&] (QQuickItem* item) -> QQuickItem*
        {
            if(QString(item->metaObject()->className()).startsWith("QQuickText") && item->property("text").toString() == "✎") return item;
            for(auto* child : item->childItems())
                if(auto* found = findEdit(child)) return found;
            return nullptr;
        };
        QQuickItem* edit = findEdit(row);
        QVERIFY(edit);

        // The path list may start below the visible part of the panel: scroll the row into view
        QQuickItem* flickable = row;
        while(flickable && !flickable->inherits("QQuickFlickable")) flickable = flickable->parentItem();
        QVERIFY(flickable);
        QQuickItem* content = flickable->property("contentItem").value<QQuickItem*>();
        qreal rowY = row->mapToItem(content, QPointF(0, 0)).y();
        qreal maxY = std::max(0.0, flickable->property("contentHeight").toReal() - flickable->height());
        flickable->setProperty("contentY", std::clamp(rowY - flickable->height() / 2, 0.0, maxY));

        // The panel slides in; click only once the button stays put inside the window (slow CI machines need longer)
        QPointF last(-1, -1);
        auto settled = [&]
        {
            QPointF pos = edit->mapToScene(QPointF(edit->width() / 2, edit->height() / 2));
            bool inside = pos.x() >= 0 && pos.x() < window->width() && pos.y() >= 0 && pos.y() < window->height();
            bool stable = pos == last && inside;
            last = pos;
            return stable;
        };
        QTRY_VERIFY_WITH_TIMEOUT(settled(), 10000);
        QTest::mouseClick(window, Qt::LeftButton, {}, last.toPoint());

        auto* dialog = engine->rootObjects().first()->findChild<QObject*>("folderDialog");
        QVERIFY(dialog);
        QTRY_COMPARE(dialog->property("target").toString(), QString("PTU"));
        // Fails here (instead of crashing in accept()) when the dialog implementation is missing,
        // e.g. on Debian/Ubuntu without qml6-module-qt-labs-folderlistmodel
        QTRY_VERIFY(dialog->property("visible").toBool());

        dialog->setProperty("selectedFolder", QUrl::fromLocalFile(ptuDir.path()));
        QMetaObject::invokeMethod(dialog, "accept");
        QTRY_COMPARE(channel("PTU")["installPath"].toString(), ptuDir.path());
        QCOMPARE(jsonText(readSettingsFile()["channels"]["PTU"]["installPath"]), jsonText(ptuDir.path().toStdString()));

        // With a folder, PTU shows up on the main page
        // (the panel is gone, so the text can only come from the main page)
        panel->setProperty("open", false);
        QTRY_VERIFY_WITH_TIMEOUT(!panel->property("visible").toBool(), 10000);
        QTRY_VERIFY(findText("PTU"));
    }

    void settingsOfferItemValuesAndCreditTheWiki ()
    {
        auto* panel = engine->rootObjects().first()->findChild<QObject*>("settingsPanel");
        QVERIFY(click("⚙"));
        QTRY_VERIFY(panel->property("open").toBool());
        QTRY_VERIFY(findText("Add size, class and grade to item names"));
        QVERIFY(findText("Add item values to descriptions"));
        // Credited next to the translations, with its licence
        QVERIFY(findText("Item values"));
        QVERIFY(findText("License: <a href=\"https://creativecommons.org/licenses/by-nc-sa/4.0/\">CC BY-NC-SA 4.0</a>"));
        panel->setProperty("open", false);
        QTRY_VERIFY_WITH_TIMEOUT(!panel->property("visible").toBool(), 10000);
    }

    void startsWithTheSystemFromTheSettings ()
    {
        auto* panel = engine->rootObjects().first()->findChild<QObject*>("settingsPanel");
        QVERIFY(click("⚙"));
        QTRY_VERIFY(panel->property("open").toBool());
        QQuickItem* toggle = nullptr;
        QTRY_VERIFY((toggle = findButton("Start with the system")));
        // The offscreen platform has no tray, so the window opens at login
        QCOMPARE(toggle->property("description").toString(), QString("Opens the launcher when you log in"));
        auto entry = Autostart::entryFile(Autostart::entryFolder());

        // Below the visible part of the panel, so no mouse click reaches it
        QVERIFY(QMetaObject::invokeMethod(toggle, "clicked"));
        QTRY_VERIFY(toggle->property("checked").toBool());
        QTRY_VERIFY(std::filesystem::exists(entry));
        QVERIFY(readFile(entry).find(" --autostart\n") != std::string::npos);
        QVERIFY(QMetaObject::invokeMethod(toggle, "clicked"));
        QTRY_VERIFY(!toggle->property("checked").toBool());
        QTRY_VERIFY(!std::filesystem::exists(entry));

        panel->setProperty("open", false);
        QTRY_VERIFY_WITH_TIMEOUT(!panel->property("visible").toBool(), 10000);
    }

    void runUpdate ()
    {
        QVERIFY(!launchGameOption());

        // The local download is too fast to catch "running" by polling, so record every state
        QStringList statuses;
        auto connection = connect(bridge.get(), &BackendBridge::stateChanged, this, [&] { statuses << bridge->state()["update"].toString(); });

        QVERIFY(click("Update translations"));
        QTRY_VERIFY_WITH_TIMEOUT(statuses.contains("succeeded"), 30000);
        disconnect(connection);
        QCOMPARE(statuses, (QStringList{"running", "succeeded"}));
        QTRY_VERIFY(findText("Translations updated"));
        QVERIFY(QFile::exists(liveDir.filePath("data/Localization/german_(germany)/global.ini")));
    }

    void settingsListTheContributorsOfTheInstalledTranslation ()
    {
        // runUpdate() installed German on LIVE; its header now names contributors, as the French project does
        auto ini = std::filesystem::path(liveDir.path().toStdString()) / "data/Localization/german_(germany)/global.ini";
        std::string installed = readFile(ini);
        std::ofstream(ini, std::ios::binary) << "; Mitwirkende : Alice - Bob\r\n" << installed;
        // The next state reads the changed file
        bool progress = bridge->state()["options"].toMap()["showUpdateProgress"].toBool();
        bridge->setOption("showUpdateProgress", !progress);

        auto* panel = engine->rootObjects().first()->findChild<QObject*>("settingsPanel");
        QVERIFY(click("⚙"));
        QTRY_VERIFY(panel->property("open").toBool());
        // Folded until asked for: some projects list hundreds of names
        QQuickItem* button = nullptr;
        QTRY_VERIFY((button = findButton("Contributors (2)")));
        QVERIFY(!findText("Alice, Bob"));
        // Below the visible part of the panel, so no mouse click reaches it
        QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
        QTRY_VERIFY(findText("Alice, Bob"));
        panel->setProperty("open", false);
        QTRY_VERIFY_WITH_TIMEOUT(!panel->property("visible").toBool(), 10000);

        std::ofstream(ini, std::ios::binary) << installed;
        bridge->setOption("showUpdateProgress", progress);
    }

    void warnsWhenTheTranslationIsOlderThanTheGame ()
    {
        auto liveRow = [&] () -> QQuickItem*
        {
            std::function<QQuickItem*(QQuickItem*)> walk = [&] (QQuickItem* item) -> QQuickItem*
            {
                if(QString(item->metaObject()->className()).startsWith("ChannelRow") &&
                   item->property("channel").toMap()["name"].toString() == "LIVE")
                    return item;
                for(auto* child : item->childItems())
                    if(auto* found = walk(child)) return found;
                return nullptr;
            };
            return walk(window->contentItem());
        };
        QQuickItem* row = liveRow();
        QVERIFY(row);
        QVERIFY(!row->property("outdated").toBool());

        // Publishes a new state and waits until it arrived, so the launcher has read the files as they are now
        auto refresh = [&] ()
        {
            bool progress = bridge->state()["options"].toMap()["showUpdateProgress"].toBool();
            bridge->setOption("showUpdateProgress", !progress);
            QTRY_COMPARE(bridge->state()["options"].toMap()["showUpdateProgress"].toBool(), !progress);
        };

        // runUpdate() installed German on LIVE; now it names its game version, and a game patch brought 4.11.0
        auto live = std::filesystem::path(liveDir.path().toStdString());
        auto ini = live / "data/Localization/german_(germany)/global.ini";
        std::string installed = readFile(ini);
        bool progress = bridge->state()["options"].toMap()["showUpdateProgress"].toBool();
        refresh();
        // Two writes within one tick of the file system's clock leave the same time; the launcher must still see the change
        auto written = std::filesystem::last_write_time(ini);
        std::ofstream(ini, std::ios::binary) << "Frontend_PU_Version=Star Citizen Alpha 4.10.2 LIVE\r\n" << installed;
        std::filesystem::last_write_time(ini, written);
        std::ofstream(live / "build_manifest.id") << "{\"Data\": {\"Branch\": \"sc-alpha-4.11.0\"}}";
        refresh();
        QTRY_VERIFY(row->property("outdated").toBool());
        // The test catalogue gives German on LIVE a notice of its own, which the row shows first
        QVERIFY(findText("Wird vorbereitet"));

        std::ofstream(ini, std::ios::binary) << installed;
        std::filesystem::last_write_time(ini, written);
        std::filesystem::remove(live / "build_manifest.id");
        refresh();
        QTRY_VERIFY(!row->property("outdated").toBool());
        bridge->setOption("showUpdateProgress", progress);
        QTRY_COMPARE(bridge->state()["options"].toMap()["showUpdateProgress"].toBool(), progress);
    }

    void showsWhatChangedInTheTranslation ()
    {
        // German is installed on LIVE, and its project names a repository
        // Rows are made by a Repeater, so the button is found in the visual tree
        QQuickItem* button = nullptr;
        std::function<QQuickItem*(QQuickItem*)> walk = [&] (QQuickItem* item) -> QQuickItem*
        {
            if(item->objectName() == "changesButton" && item->isVisible()) return item;
            for(auto* child : item->childItems())
                if(auto* found = walk(child)) return found;
            return nullptr;
        };
        QTRY_VERIFY((button = walk(window->contentItem())));
        QPointF center = button->mapToScene(QPointF(button->width() / 2, button->height() / 2));
        QTest::mouseClick(window, Qt::LeftButton, {}, center.toPoint());

        auto* dialog = engine->rootObjects().first()->findChild<QObject*>("translationChangesDialog");
        QVERIFY(dialog);
        QTRY_VERIFY(dialog->property("opened").toBool());
        QTRY_VERIFY(findText("What changed in Deutsch"));
        QTRY_VERIFY(findText("Releases of test-owner/test-ini on GitHub"));
        // Texts from the internet are shown as they are, never as markup
        QVERIFY(findText("<b>4.11</b> LIVE"));
        QVERIFY(findText("<a href=\"https://example.org\">Neue Texte</a>"));
        QVERIFY(findText("Open on GitHub"));
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!dialog->property("visible").toBool());
    }

    void showsWhenTheGameCannotStart ()
    {
        // Everything is up to date after runUpdate(), so the button only starts the game
        // The RSI Launcher folder has no LUG script, and without PATH there is no Lutris either
        QTemporaryDir rsiLauncher;
        bridge->setRsiLauncherPath(QUrl::fromLocalFile(rsiLauncher.path()));
        bridge->setOption("launchGameAfterUpdate", true);
        QTRY_VERIFY(launchGameOption());

        QTRY_VERIFY(findText("Start"));
        QVERIFY(click("Start"));
        QTRY_VERIFY_WITH_TIMEOUT(findText("Cannot start the game: install it with the LUG Helper or Lutris"), 30000);
        bridge->setOption("launchGameAfterUpdate", false);
        QTRY_VERIFY(!launchGameOption());
    }

    void launcherUpdateButton ()
    {
        auto* button = engine->rootObjects().first()->findChild<QQuickItem*>("launcherUpdateButton");
        QVERIFY(button);
        QPointF center = button->mapToScene(QPointF(button->width() / 2, button->height() / 2));
        QTest::mouseClick(window, Qt::LeftButton, {}, center.toPoint());

        auto* dialog = engine->rootObjects().first()->findChild<QObject*>("launcherUpdateDialog");
        QVERIFY(dialog);
        QTRY_VERIFY(dialog->property("opened").toBool());
        QTRY_VERIFY(findText("Version 9.9.9 is available. You are using 0.6.0."));
        // Buttons draw their label without a Text item, so look for the button itself
        auto buttons = window->contentItem()->findChildren<QQuickItem*>();
        QVERIFY(
            std::any_of(buttons.begin(), buttons.end(), [] (QQuickItem* item)
                        { return item->inherits("QQuickAbstractButton") && item->isVisible() && item->property("text") == "Open download page"; }));
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!dialog->property("visible").toBool());
    }

    void installsLauncherUpdateFromTheDialog ()
    {
        QTemporaryDir dir;
        auto appImage = std::filesystem::path(dir.path().toStdString()) / "SC-Localization-Launcher.AppImage";
        std::ofstream(appImage) << "old version";
        qputenv("APPIMAGE", QByteArray::fromStdString(appImage.string()));
        publishAppImageRelease(server, releaseKey, "new version");

        auto* button = engine->rootObjects().first()->findChild<QQuickItem*>("launcherUpdateButton");
        QVERIFY(button);
        QPointF center = button->mapToScene(QPointF(button->width() / 2, button->height() / 2));
        QTest::mouseClick(window, Qt::LeftButton, {}, center.toPoint());
        auto* dialog = engine->rootObjects().first()->findChild<QObject*>("launcherUpdateDialog");
        QTRY_VERIFY(dialog->property("opened").toBool());

        // The earlier check knew no package for this installation; checking again finds the signed AppImage
        QTRY_VERIFY(findButton("Check again"));
        QVERIFY(clickButton("Check again"));
        QTRY_VERIFY(findButton("Install update"));
        QVERIFY(clickButton("Install update"));
        QTRY_VERIFY_WITH_TIMEOUT(findButton("Restart now"), 30000);
        QCOMPARE(readFile(appImage), std::string("new version"));

        // Restarting would start the fake AppImage, so the test stops here
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        qunsetenv("APPIMAGE");
    }

    void repairButtonRestoresTheTranslation ()
    {
        // LIVE got German in runUpdate(); something overwrites it
        auto ini = std::filesystem::path(liveDir.path().toStdString()) / "data/Localization/german_(germany)/global.ini";
        QVERIFY(std::filesystem::exists(ini));
        std::ofstream(ini) << "from the game\n";

        // Repeater delegates only hang in the visual tree, so walk that to the LIVE row and its button
        std::function<QQuickItem*(QQuickItem*, const char*)> find = [&] (QQuickItem* item, const char* name) -> QQuickItem*
        {
            if(item->objectName() == name && item->isVisible()) return item;
            for(auto* child : item->childItems())
                if(auto* found = find(child, name)) return found;
            return nullptr;
        };
        QQuickItem* liveRow = nullptr;
        std::function<void(QQuickItem*)> findRow = [&] (QQuickItem* item)
        {
            if(!liveRow && item->property("channel").toMap().value("name") == "LIVE") liveRow = item;
            for(auto* child : item->childItems()) findRow(child);
        };
        findRow(window->contentItem());
        QVERIFY(liveRow);
        auto* repair = find(liveRow, "repairButton");
        QVERIFY(repair);
        QPointF center = repair->mapToScene(QPointF(repair->width() / 2, repair->height() / 2));
        QTest::mouseClick(window, Qt::LeftButton, {}, center.toPoint());
        QTRY_COMPARE_WITH_TIMEOUT(QByteArray::fromStdString(readFile(ini)), TRANSLATION, 30000);
        // The file is written before the update reports back; until then the channel rows stay locked
        QTRY_COMPARE(bridge->state()["update"].toString(), QString("succeeded"));
    }

    // The offscreen platform has no system tray, like GNOME without the AppIndicator extension
    void closeToTrayNeedsATray ()
    {
        QObject* root = engine->rootObjects().first();
        QVERIFY(!root->findChild<QObject*>("settingsPanel")->property("trayAvailable").toBool());
        bridge->setOption("closeToTray", true);
        QTRY_VERIFY(bridge->state()["options"].toMap()["closeToTray"].toBool());
        // Closing must still quit, or the window would be gone with no icon to bring it back
        QVERIFY(!root->property("closesToTray").toBool());
        QVERIFY(!findText("Keep running in the system tray"));
        bridge->setOption("closeToTray", false);
        QTRY_VERIFY(!bridge->state()["options"].toMap()["closeToTray"].toBool());
    }

    void trayStatusFollowsTheChannels ()
    {
        QObject* root = engine->rootObjects().first();
        auto expected = [this]
        {
            QString status = "ok";
            for(const auto& c : bridge->state()["channels"].toList())
            {
                QString s = c.toMap()["status"].toString();
                if(c.toMap()["installPath"].toString().isEmpty()) continue;
                if(s == "damaged" || s == "failed") return QString("error");
                if(s == "notInstalled" || s == "updateAvailable") status = "pending";
            }
            return status;
        };
        QTRY_COMPARE(root->property("overallStatus").toString(), expected());
        QVERIFY(QFile::exists(":/tray/" + root->property("overallStatus").toString() + ".png"));
    }

    void clearsCachesFromTheSettings ()
    {
        // LIVE points to liveDir; a DXVK cache there is the only cache this test has
        QString cache = liveDir.filePath("StarCitizen.dxvk-cache");
        QVERIFY(QFile(cache).open(QIODevice::WriteOnly));
        auto* panel = engine->rootObjects().first()->findChild<QObject*>("settingsPanel");
        panel->setProperty("open", true);
        // The button sits below the visible part of the panel; its signal is what it would send
        QMetaObject::invokeMethod(panel, "cacheCleanerRequested");

        auto* dialog = engine->rootObjects().first()->findChild<QObject*>("cacheDialog");
        QVERIFY(dialog);
        QTRY_VERIFY(dialog->property("opened").toBool());
        QTRY_VERIFY(findText("DXVK/VKD3D cache"));
        // Above the caches: what LIVE, the caches and the free space take
        QVERIFY(findText("Game files LIVE"));
        QVERIFY(findText("Shader caches listed below"));
        QVERIFY(findText("Free on this drive"));
        QTRY_VERIFY(findButton("Delete 1 KB"));
        QVERIFY(clickButton("Delete 1 KB"));
        QTRY_VERIFY(!QFile::exists(cache));
        QTRY_VERIFY(findText("Deleted"));
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        panel->setProperty("open", false);
        // Its backdrop would catch the next test's clicks until it has slid out
        QTRY_VERIFY(!panel->property("visible").toBool());
    }

    void switchesNotificationsPerChannel ()
    {
        auto* panel = engine->rootObjects().first()->findChild<QObject*>("settingsPanel");
        panel->setProperty("open", true);
        // Made by a Repeater, so only found in the visual tree; they may sit below the visible part of the panel
        std::function<QQuickItem*(QQuickItem*, const QString&)> named = [&] (QQuickItem* item, const QString& name) -> QQuickItem*
        {
            if(item->objectName() == name) return item;
            for(auto* child : item->childItems())
                if(auto* found = named(child, name)) return found;
            return nullptr;
        };
        QQuickItem* toggle = nullptr;
        QTRY_VERIFY((toggle = named(window->contentItem(), "notificationsLIVE")));
        // Off by default, and only offered for channels with a game folder
        QVERIFY(!channel("LIVE")["notifications"].toBool());
        QCOMPARE(toggle->property("text").toString(), QString("New translation versions for LIVE"));
        QVERIFY(toggle->isVisible());
        QVERIFY(channel("EPTU")["installPath"].toString().isEmpty());
        QQuickItem* eptu = named(window->contentItem(), "notificationsEPTU");
        QVERIFY(eptu && !eptu->isVisible());

        QMetaObject::invokeMethod(toggle, "clicked");
        QTRY_VERIFY(channel("LIVE")["notifications"].toBool());
        QTRY_VERIFY(toggle->property("checked").toBool());
        QMetaObject::invokeMethod(toggle, "clicked");
        QTRY_VERIFY(!channel("LIVE")["notifications"].toBool());
        panel->setProperty("open", false);
        QTRY_VERIFY(!panel->property("visible").toBool());
    }

    // The test has no session bus, so the notification service is unreachable and the window falls back to the tray
    void wordsTheNotificationsInTheInterfaceLanguage ()
    {
        QObject* root = engine->rootObjects().first();
        QSignalSpy undelivered(bridge.get(), &BackendBridge::notificationUndelivered);
        QVariantMap found{{"id", 1}, {"channel", "LIVE"}, {"kind", "found"}, {"language", "de"}};
        QMetaObject::invokeMethod(root, "showNotification", Q_ARG(QVariant, found));
        QCOMPARE(root->property("lastNotificationTitle").toString(), QString("New translation: LIVE"));
        QTRY_COMPARE(undelivered.count(), 1);
        QCOMPARE(undelivered[0][0].toString(), QString("New translation: LIVE"));
        QVERIFY(undelivered[0][1].toString().contains("Deutsch"));

        QVariantMap installed{{"id", 2}, {"channel", "PTU"}, {"kind", "installed"}, {"language", "custom"}};
        QMetaObject::invokeMethod(root, "showNotification", Q_ARG(QVariant, installed));
        QTRY_COMPARE(undelivered.count(), 2);
        QCOMPARE(undelivered[1][0].toString(), QString("Translation updated: PTU"));
        QCOMPARE(undelivered[1][1].toString(), QString("The new version of your own translation is installed."));
    }

    void savesAReportFromTheSettings ()
    {
        auto* panel = engine->rootObjects().first()->findChild<QObject*>("settingsPanel");
        panel->setProperty("open", true);
        // Like the cache cleaner, the button sits below the visible part of the panel
        QMetaObject::invokeMethod(panel, "diagnosticsRequested");

        auto* dialog = engine->rootObjects().first()->findChild<QObject*>("diagnosticsDialog");
        QVERIFY(dialog);
        QTRY_VERIFY(dialog->property("opened").toBool());
        QTRY_VERIFY(findText("LIVE · Game folder"));
        QVERIFY(findText("GitHub reachable"));
        QTRY_VERIFY(findButton("Save report (ZIP)"));
        QVERIFY(clickButton("Save report (ZIP)"));
        QTRY_VERIFY(!bridge->state()["diagnostics"].toMap()["reportPath"].toString().isEmpty());
        QString report = bridge->state()["diagnostics"].toMap()["reportPath"].toString();
        QVERIFY(QFile::exists(report));
        // Not clicked: it would open the file manager
        QTRY_VERIFY(findButton("Show in folder"));
        QFile::remove(report);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        panel->setProperty("open", false);
        QTRY_VERIFY(!panel->property("visible").toBool());
    }

    void backsUpAndRestoresFromTheSettings ()
    {
        QDir(liveDir.path()).mkpath("user/client/0/Profiles/default");
        QString actionmaps = liveDir.filePath("user/client/0/Profiles/default/actionmaps.xml");
        auto write = [] (const QString& file, const QByteArray& content)
        {
            QFile out(file);
            QVERIFY(out.open(QIODevice::WriteOnly | QIODevice::Truncate));
            out.write(content);
        };
        write(actionmaps, "<ActionMaps version=\"1\"/>");
        // The backup's settings carry a program that is gone by the time of the restore
        bridge->setPrograms({QVariantMap{{"command", "/opt/tools/overlay --hud"}, {"enabled", true}}});
        QTRY_COMPARE(bridge->state()["programs"].toList().size(), 1);

        auto* panel = engine->rootObjects().first()->findChild<QObject*>("settingsPanel");
        panel->setProperty("open", true);
        // The button sits below the visible part of the panel
        QMetaObject::invokeMethod(panel, "backupsRequested");
        auto* dialog = engine->rootObjects().first()->findChild<QObject*>("backupDialog");
        QVERIFY(dialog);
        QTRY_VERIFY(dialog->property("opened").toBool());
        QTRY_VERIFY(findButton("Back up LIVE"));
        // Rows made by a Repeater are laid out on the next polish; a grab runs it, so the click hits their final place
        window->grabWindow();
        QVERIFY(clickButton("Back up LIVE"));
        QTRY_VERIFY(findText("Backup saved."));

        write(actionmaps, "<ActionMaps version=\"2\"/>");
        bridge->setPrograms({});
        QTRY_COMPARE(bridge->state()["programs"].toList().size(), 0);
        QTRY_VERIFY(findButton("Restore"));
        window->grabWindow();
        QVERIFY(clickButton("Restore"));
        // Nothing happens before the confirmation, which lists what differs from the current files
        QTRY_VERIFY(findButton("Restore now"));
        QVERIFY(findText("user/client/0/Profiles/default/actionmaps.xml"));
        QVERIFY(findText("changed"));
        QVERIFY(findButton("Also restore the launcher's settings"));
        QVERIFY(findText("Launcher settings (channels, options, programs)"));
        // Shown before the settings can be restored at all
        QVERIFY(findText("These programs will start with the game:"));
        QVERIFY(findText("/opt/tools/overlay --hud"));
        {
            QFile unchanged(actionmaps);
            QVERIFY(unchanged.open(QIODevice::ReadOnly));
            QCOMPARE(unchanged.readAll(), QByteArray("<ActionMaps version=\"2\"/>"));
        }
        window->grabWindow();
        QVERIFY(clickButton("Restore now"));
        QTRY_VERIFY(findText("Backup restored. The files it replaced were backed up first."));
        QFile restored(actionmaps);
        QVERIFY(restored.open(QIODevice::ReadOnly));
        QCOMPARE(restored.readAll(), QByteArray("<ActionMaps version=\"1\"/>"));

        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        panel->setProperty("open", false);
        QTRY_VERIFY(!panel->property("visible").toBool());
    }

    // LIVE has keybindings now (see the backup test), the PTU folder has nothing of its own
    void offersLiveSettingsForANewTestChannel ()
    {
        bridge->setInstallPath("PTU", QUrl::fromLocalFile(ptuDir.path()));
        auto* dialog = engine->rootObjects().first()->findChild<QObject*>("liveSettingsDialog");
        QVERIFY(dialog);
        QTRY_VERIFY(dialog->property("opened").toBool());
        QCOMPARE(dialog->property("channelName").toString(), QString("PTU"));
        QVERIFY(findText("Take over settings from LIVE"));
        // The test catalogue has no German for PTU
        QVERIFY(findText("Deutsch is currently not available for this channel"));
        QVERIFY(findText("LIVE has no own lines yet."));
        window->grabWindow();
        QVERIFY(clickButton("Take over"));
        QTRY_VERIFY(findText("Taken over from LIVE. The previous files of PTU were backed up first."));
        QCOMPARE(bridge->state()["liveSettings"].toMap()["files"].toInt(), 1);
        QVERIFY(QFile::exists(ptuDir.filePath("user/client/0/Profiles/default/actionmaps.xml")));
        QVERIFY(!channel("PTU")["liveSettingsOffer"].toBool());
        QCOMPARE(channel("PTU")["language"].toString(), QString("en"));
        QVERIFY(clickButton("Close"));
        QTRY_VERIFY(!dialog->property("visible").toBool());
    }

    void savesGameSettingsFromTheSettings ()
    {
        auto* panel = engine->rootObjects().first()->findChild<QObject*>("settingsPanel");
        panel->setProperty("open", true);
        // The button sits below the visible part of the panel
        QMetaObject::invokeMethod(panel, "gameSettingsRequested");
        auto* dialog = engine->rootObjects().first()->findChild<QObject*>("gameSettingsDialog");
        QVERIFY(dialog);
        QTRY_VERIFY(dialog->property("opened").toBool());
        dialog->setProperty("channelName", "LIVE");
        auto* custom = engine->rootObjects().first()->findChild<QQuickItem*>("gameSettingsCustom");
        QVERIFY(custom);
        custom->setProperty("text", "r_DisplayInfo = 1");
        window->grabWindow();
        QVERIFY(clickButton("Save"));
        QTRY_COMPARE(channel("LIVE")["gameSettings"].toMap()["customLines"].toString(), QString("r_DisplayInfo = 1"));
        QTRY_VERIFY(findText("Takes effect at the next game start; afterwards the launcher shows whether Star Citizen accepted it."));
        QFile cfg(liveDir.filePath("user.cfg"));
        QVERIFY(cfg.open(QIODevice::ReadOnly));
        QVERIFY(cfg.readAll().contains("r_DisplayInfo = 1"));

        // No Wine prefix and no Game.log in the test folder: the API waits for the game
        auto* graphicsApi = engine->rootObjects().first()->findChild<QObject*>("graphicsApiBox");
        QVERIFY(graphicsApi);
        graphicsApi->setProperty("currentIndex", 2);
        QVERIFY(clickButton("Save"));
        QTRY_COMPARE(channel("LIVE")["gameSettings"].toMap()["graphicsApi"].toString(), QString("dx11"));
        QTRY_VERIFY(findText("The graphics API is set after Star Citizen quits, or after the first start of a new game version."));
        graphicsApi->setProperty("currentIndex", 0);

        custom->setProperty("text", "not a setting");
        QVERIFY(clickButton("Save"));
        QTRY_VERIFY(findText("Not saved – this line is no \"key = value\" or sets something the launcher manages itself: not a setting"));

        // Leaves user.cfg as the other tests expect it
        custom->setProperty("text", "");
        QVERIFY(clickButton("Save"));
        QTRY_VERIFY(channel("LIVE")["gameSettings"].toMap()["customLines"].toString().isEmpty());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        panel->setProperty("open", false);
        QTRY_VERIFY(!panel->property("visible").toBool());
    }

    void savesOwnTextsFromTheSettings ()
    {
        auto* panel = engine->rootObjects().first()->findChild<QObject*>("settingsPanel");
        panel->setProperty("open", true);
        QMetaObject::invokeMethod(panel, "textOverridesRequested");
        auto* dialog = engine->rootObjects().first()->findChild<QObject*>("textOverridesDialog");
        QVERIFY(dialog);
        QTRY_VERIFY(dialog->property("opened").toBool());
        dialog->setProperty("channelName", "LIVE");
        auto* lines = engine->rootObjects().first()->findChild<QQuickItem*>("textOverridesLines");
        QVERIFY(lines);
        lines->setProperty("text", "test_key=Mein Text");
        window->grabWindow();
        QVERIFY(clickButton("Save"));
        QTRY_COMPARE(channel("LIVE")["textOverrides"].toString(), QString("test_key=Mein Text"));

        lines->setProperty("text", "not a text");
        QVERIFY(clickButton("Save"));
        QTRY_VERIFY(findText("Not saved – this line is no \"key=value\" or repeats a key: not a text"));
        QCOMPARE(channel("LIVE")["textOverrides"].toString(), QString("test_key=Mein Text"));

        // Leaves the translation as the other tests expect it
        lines->setProperty("text", "");
        QVERIFY(clickButton("Save"));
        QTRY_VERIFY(channel("LIVE")["textOverrides"].toString().isEmpty());
        QTRY_COMPARE(bridge->state()["update"].toString() == "running", false);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        panel->setProperty("open", false);
        QTRY_VERIFY(!panel->property("visible").toBool());
    }

    void savesProgramsFromTheSettings ()
    {
        auto* panel = engine->rootObjects().first()->findChild<QObject*>("settingsPanel");
        panel->setProperty("open", true);
        // The button sits below the visible part of the panel
        QMetaObject::invokeMethod(panel, "programsRequested");
        auto* dialog = engine->rootObjects().first()->findChild<QObject*>("programsDialog");
        QVERIFY(dialog);
        QTRY_VERIFY(dialog->property("opened").toBool());
        QVERIFY(findText("No programs yet."));
        QVERIFY(clickButton("Add command"));

        // Made by a Repeater, so only found in the visual tree
        std::function<QQuickItem*(QQuickItem*, const QString&)> walk = [&] (QQuickItem* item, const QString& name) -> QQuickItem*
        {
            if(item->objectName() == name) return item;
            for(auto* child : item->childItems())
                if(auto* found = walk(child, name)) return found;
            return nullptr;
        };
        QQuickItem* field = nullptr;
        QTRY_VERIFY((field = walk(window->contentItem(), "programCommand0")) && field->isVisible() && field->width() > 0);
        // As typing does; the offscreen window gives no reliable keyboard focus to a field in a popup
        field->setProperty("text", "true");
        QMetaObject::invokeMethod(field, "textEdited");
        auto* withLauncher = walk(window->contentItem(), "programWithLauncher0");
        QVERIFY(withLauncher);
        QVERIFY(!withLauncher->property("checked").toBool());
        QVERIFY(QMetaObject::invokeMethod(withLauncher, "clicked"));
        // A changed row replaces the rows, and with them the switch
        QTRY_VERIFY((withLauncher = walk(window->contentItem(), "programWithLauncher0")) && withLauncher->property("checked").toBool());
        QVERIFY(clickButton("Save"));
        QTRY_COMPARE(bridge->state()["programs"].toList().size(), 1);
        auto program = bridge->state()["programs"].toList().first().toMap();
        QCOMPARE(program["command"].toString(), QString("true"));
        QVERIFY(program["enabled"].toBool());
        QVERIFY(!program["stopWithGame"].toBool());
        QVERIFY(program["startWithLauncher"].toBool());

        // Leaves no program behind for the other tests
        QVERIFY(click("−"));
        QTRY_VERIFY(findText("No programs yet."));
        QVERIFY(clickButton("Save"));
        QTRY_VERIFY(bridge->state()["programs"].toList().isEmpty());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        panel->setProperty("open", false);
        QTRY_VERIFY(!panel->property("visible").toBool());
    }

    void setupAssistantFromTheSettings ()
    {
        QString previous = channel("LIVE")["language"].toString();
        auto* panel = engine->rootObjects().first()->findChild<QObject*>("settingsPanel");
        panel->setProperty("open", true);
        QMetaObject::invokeMethod(panel, "setupRequested");
        auto* assistant = engine->rootObjects().first()->findChild<QObject*>("setupAssistant");
        QVERIFY(assistant);
        QTRY_VERIFY(assistant->property("opened").toBool());
        QTRY_VERIFY(!panel->property("visible").toBool());
        QVERIFY(findText("Step 1 of 4"));

        QVERIFY(clickButton("Next"));
        QTRY_VERIFY(findText("Step 2 of 4"));
        // The channels with a game folder from the test settings
        QStringList found;
        for(const auto& c : bridge->state()["channels"].toList())
            if(!c.toMap()["installPath"].toString().isEmpty()) found << c.toMap()["name"].toString();
        QVERIFY(found.contains("LIVE"));
        QTRY_VERIFY(findText("Found: " + found.join(", ")));
        QVERIFY(clickButton("Next"));
        QTRY_VERIFY(findText("Step 3 of 4"));
        auto* translation = engine->rootObjects().first()->findChild<QObject*>("setupTranslationBox");
        QVERIFY(translation);
        QStringList names = translation->property("model").toStringList();
        QVERIFY(names.contains("Deutsch"));
        // As a pick from the list does
        QMetaObject::invokeMethod(translation, "activated", Q_ARG(int, int(names.indexOf("Deutsch"))));
        QTRY_COMPARE(channel("LIVE")["language"].toString(), QString("de"));

        QVERIFY(clickButton("Next"));
        QTRY_VERIFY(findText("Step 4 of 4"));
        QVERIFY(clickButton("Done"));
        QTRY_VERIFY(!assistant->property("visible").toBool());
        QTRY_VERIFY(readSettingsFile()["setupDone"].get<bool>());
        QVERIFY(!bridge->state()["setupNeeded"].toBool());

        // Leaves LIVE as the other tests expect it
        bridge->setLanguage("LIVE", previous);
        QTRY_COMPARE(channel("LIVE")["language"].toString(), previous);
    }

    void showsStatisticsFromTheSettings ()
    {
        // A finished session in the LIVE folder of the test settings
        std::filesystem::path live = liveDir.path().toStdString();
        std::filesystem::create_directories(live / "logbackups");
        std::ofstream(live / "logbackups" / "Game Build(1) 10 Jan 26 (18 00 00).log")
            << "<2026-01-10T18:00:00.000Z> Log started\n"
               "<2026-01-10T18:10:00.000Z> [Notice] <Vehicle Control Flow> CVehicle::Initialize: Local client node [1] granted control token for "
               "'AEGS_Sabre_123' [2] [Team_CGP4][Vehicle]\n"
               "<2026-01-10T20:00:00.000Z> [Notice] <SystemQuit> CSystem::Quit invoked with - cause=30016, exitCode=0\n";

        auto* panel = engine->rootObjects().first()->findChild<QObject*>("settingsPanel");
        panel->setProperty("open", true);
        QMetaObject::invokeMethod(panel, "statisticsRequested");
        auto* dialog = engine->rootObjects().first()->findChild<QObject*>("statisticsDialog");
        QVERIFY(dialog);
        QTRY_VERIFY(dialog->property("opened").toBool());
        QTRY_VERIFY(bridge->state()["statistics"].toMap()["loaded"].toBool());
        QTRY_VERIFY(findText("2.0 h") || findText("2,0 h"));
        QVERIFY(findText("Game starts"));

        QVERIFY(clickButton("Save as HTML"));
        QTRY_VERIFY(!bridge->state()["statistics"].toMap()["reportPath"].toString().isEmpty());
        QFile report(bridge->state()["statistics"].toMap()["reportPath"].toString());
        QVERIFY(report.open(QIODevice::ReadOnly));
        QByteArray html = report.readAll();
        QVERIFY(html.contains("AEGS Sabre"));
        QVERIFY(html.startsWith("<!DOCTYPE html>"));
        report.remove();

        std::filesystem::remove_all(live / "logbackups");
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        panel->setProperty("open", false);
        QTRY_VERIFY(!panel->property("visible").toBool());
    }

    void showsSystemInformationFromTheSettings ()
    {
        std::filesystem::path live = liveDir.path().toStdString();
        std::filesystem::create_directories(live / "logbackups");
        std::ofstream(live / "logbackups" / "Game Build(1) 10 Jan 26 (18 00 00).log")
            << "<2026-01-10T18:00:00.000Z> FileVersion: 4.5.172.1234\n"
               "<2026-01-10T18:00:00.000Z> Host CPU: Test CPU\n"
               "<2026-01-10T18:00:01.000Z> Logging video adapters:\n"
               "<2026-01-10T18:00:01.000Z> - Test GPU (vendor = 0x1002, device = 0x73bf)\n"
               "<2026-01-10T18:00:02.000Z> Performance Index: 213.87 (CPU), 329.72 (GPU)\n";

        auto* panel = engine->rootObjects().first()->findChild<QObject*>("settingsPanel");
        panel->setProperty("open", true);
        QMetaObject::invokeMethod(panel, "systemInfoRequested");
        auto* dialog = engine->rootObjects().first()->findChild<QObject*>("systemInfoDialog");
        QVERIFY(dialog);
        QTRY_VERIFY(dialog->property("opened").toBool());
        QTRY_VERIFY(findText("Test GPU"));
        QVERIFY(findText("Graphics card"));

        QVERIFY(clickButton("Save as HTML"));
        QTRY_VERIFY(bridge->state()["statistics"].toMap()["reportPath"].toString().contains("sc-system-info-"));
        QFile report(bridge->state()["statistics"].toMap()["reportPath"].toString());
        QVERIFY(report.open(QIODevice::ReadOnly));
        QVERIFY(report.readAll().contains("Test CPU"));
        report.remove();

        std::filesystem::remove_all(live / "logbackups");
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        panel->setProperty("open", false);
        QTRY_VERIFY(!panel->property("visible").toBool());
    }

    void dashboardTilesCanBeChosen ()
    {
        auto* dashboard = engine->rootObjects().first()->findChild<QQuickItem*>("dashboard");
        QVERIFY(dashboard);
        QTRY_VERIFY(dashboard->isVisible());
        // Default tiles; their values come from the statistics loaded at start
        QTRY_VERIFY(bridge->state()["statistics"].toMap()["loaded"].toBool());
        QVERIFY(findText("Play time"));
        QVERIFY(findText("Free space"));

        QVERIFY(click("Customize …"));
        auto* dialog = engine->rootObjects().first()->findChild<QObject*>("dashboardDialog");
        QVERIFY(dialog);
        QTRY_VERIFY(dialog->property("opened").toBool());
        // Adds "Crashes" at the end through its "+" button
        std::function<QQuickItem*(QQuickItem*)> walk = [&] (QQuickItem* item) -> QQuickItem*
        {
            if(item->objectName() == "addTile_crashes") return item;
            for(auto* child : item->childItems())
                if(auto* found = walk(child)) return found;
            return nullptr;
        };
        QQuickItem* add = nullptr;
        QTRY_VERIFY((add = walk(window->contentItem())) && add->width() > 0);
        QMetaObject::invokeMethod(add, "clicked");
        QVERIFY(clickButton("Save"));
        QTRY_COMPARE(bridge->state()["dashboardTiles"].toStringList(), (QStringList{"playTime", "lastPlayed", "topShip", "freeSpace", "crashes"}));
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QCOMPARE(readSettingsFile()["dashboardTiles"].size(), size_t(5));

        // Back to the default for the other tests
        bridge->setDashboardTiles({"playTime", "lastPlayed", "topShip", "freeSpace"});
        QTRY_COMPARE(bridge->state()["dashboardTiles"].toStringList().size(), 4);
    }

    void streamerModeHidesTheHomeFolder ()
    {
        auto* panel = engine->rootObjects().first()->findChild<QObject*>("settingsPanel");
        panel->setProperty("open", true);
        QTRY_VERIFY(panel->property("visible").toBool());
        QString logs = bridge->logFolder();
        QVERIFY(logs.startsWith(QDir::homePath()));
        QVERIFY(findText(logs));

        bridge->setOption("streamerMode", true);
        QString hidden = "~" + logs.mid(QDir::homePath().size());
        QTRY_VERIFY(findText(hidden));
        QVERIFY(!findText(logs));
        auto shown = [this] (const QString& path)
        {
            QVariant result;
            QMetaObject::invokeMethod(window, "shownPath", Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, path));
            return result.toString();
        };
        QCOMPARE(shown("/opt/games/drive_c/users/steamuser/AppData"), QString("/opt/games/drive_c/users/…/AppData"));

        bridge->setOption("streamerMode", false);
        QTRY_VERIFY(findText(logs));
        QCOMPARE(shown("/opt/games/drive_c/users/steamuser/AppData"), QString("/opt/games/drive_c/users/steamuser/AppData"));
        panel->setProperty("open", false);
        QTRY_VERIFY(!panel->property("visible").toBool());
    }

    void switchesTheTheme ()
    {
        auto* panel = engine->rootObjects().first()->findChild<QObject*>("settingsPanel");
        panel->setProperty("open", true);
        QTRY_VERIFY(panel->property("visible").toBool());
        auto* box = engine->rootObjects().first()->findChild<QObject*>("themeBox");
        QVERIFY(box);

        // As a pick from the list does: 1 = dark, 2 = light, 0 = like the system
        QMetaObject::invokeMethod(box, "activated", Q_ARG(int, 2));
        QTRY_COMPARE(bridge->state()["theme"].toString(), QString("light"));
        QTRY_VERIFY(!window->property("darkTheme").toBool());
        QCOMPARE(window->color(), QColor("#eef2f7"));
        QMetaObject::invokeMethod(box, "activated", Q_ARG(int, 1));
        QTRY_VERIFY(window->property("darkTheme").toBool());
        QCOMPARE(window->color(), QColor("#0b1220"));

        QMetaObject::invokeMethod(box, "activated", Q_ARG(int, 0));
        QTRY_COMPARE(bridge->state()["theme"].toString(), QString());
        QCOMPARE(window->property("darkTheme").toBool(), BackendBridge::systemDark());
        panel->setProperty("open", false);
        QTRY_VERIFY(!panel->property("visible").toBool());
    }

    void switchesTheInterfaceLanguage ()
    {
        QStringList codes;
        for(const auto& language : BackendBridge::interfaceLanguages()) codes << language.toMap()["code"].toString();
        if(!codes.contains("de")) QSKIP("Built without Qt Linguist, no translations");
        QCOMPARE(codes.first(), QString("en"));

        auto* panel = engine->rootObjects().first()->findChild<QObject*>("settingsPanel");
        panel->setProperty("open", true);
        QTRY_VERIFY(panel->property("visible").toBool());
        QTRY_VERIFY(findText("Start Star Citizen after the update"));
        auto* box = engine->rootObjects().first()->findChild<QObject*>("interfaceLanguageBox");
        QVERIFY(box);
        // As a pick from the list does; index 0 is the system language
        QMetaObject::invokeMethod(box, "activated", Q_ARG(int, int(codes.indexOf("de")) + 1));
        QTRY_COMPARE(bridge->state()["interfaceLanguage"].toString(), QString("de"));
        QTRY_VERIFY(findText("Star Citizen nach dem Update starten"));
        QCOMPARE(readSettingsFile()["interfaceLanguage"].get<std::string>(), std::string("de"));

        // Back to the system language, which is English in the tests (LANGUAGE=en)
        QMetaObject::invokeMethod(box, "activated", Q_ARG(int, 0));
        QTRY_COMPARE(bridge->state()["interfaceLanguage"].toString(), QString());
        QTRY_VERIFY(findText("Start Star Citizen after the update"));
        panel->setProperty("open", false);
        QTRY_VERIFY(!panel->property("visible").toBool());
    }

    // Every shipped interface language loads, is complete and keeps the placeholders of the English text
    void shipsCompleteInterfaceLanguages ()
    {
        QStringList codes;
        for(const auto& language : BackendBridge::interfaceLanguages()) codes << language.toMap()["code"].toString();
        if(!codes.contains("de")) QSKIP("Built without Qt Linguist, no translations");
        QStringList tsFiles = QDir(SC_TRANSLATIONS_DIR).entryList({"sc-localization-launcher_*.ts"});
        QCOMPARE(codes.size(), tsFiles.size());
        static const QRegularExpression placeholder("%(\\d|n)");
        for(const auto& code : codes)
        {
            QTranslator translator;
            QVERIFY2(translator.load("sc-localization-launcher_" + code, ":/i18n"), qPrintable(code));
            // English only translates plural forms, everything else is the source text
            if(code == "en") continue;
            QFile file(QString(SC_TRANSLATIONS_DIR) + "/sc-localization-launcher_" + code + ".ts");
            QVERIFY(file.open(QIODevice::ReadOnly));
            QXmlStreamReader xml(&file);
            QString source;
            while(xml.readNext() != QXmlStreamReader::EndDocument && !xml.hasError())
            {
                if(!xml.isStartElement()) continue;
                if(xml.name() == QLatin1String("source")) source = xml.readElementText();
                if(xml.name() != QLatin1String("translation")) continue;
                QVERIFY2(xml.attributes().value("type").isEmpty(), qPrintable(code + ": " + source));
                QString text = xml.readElementText(QXmlStreamReader::IncludeChildElements);
                QVERIFY2(!text.trimmed().isEmpty(), qPrintable(code + ": " + source));
                for(auto it = placeholder.globalMatch(source); it.hasNext();)
                {
                    QString wanted = it.next().captured();
                    QVERIFY2(text.contains(wanted), qPrintable(code + ": " + wanted + " missing in " + text));
                }
            }
            QVERIFY2(!xml.hasError(), qPrintable(code + ": " + xml.errorString()));
        }
    }

    void ownSourceThroughTheDialog ()
    {
        // The dialog only accepts HTTPS; nothing is downloaded in this test
        QString url = "https://example.org/test/global.ini";

        // Open the LIVE picker (the topmost one) and choose the entry for an own source
        QQuickItem* picker = languagePicker();
        QVERIFY(picker);
        // Locked while an update runs, a click would be lost
        QTRY_VERIFY(picker->isEnabled());
        QPointF center = picker->mapToScene(QPointF(picker->width() / 2, picker->height() / 2));
        QTest::mouseClick(window, Qt::LeftButton, {}, center.toPoint());
        QTRY_VERIFY(findText("Own source …"));
        QVERIFY(click("Own source …"));

        auto* dialog = engine->rootObjects().first()->findChild<QObject*>("customSourceDialog");
        QVERIFY(dialog);
        QTRY_VERIFY(dialog->property("opened").toBool());
        QCOMPARE(dialog->property("channelName").toString(), QString("LIVE"));

        // The address field takes the keyboard focus when the dialog opens
        auto* urlField = engine->rootObjects().first()->findChild<QQuickItem*>("customSourceUrl");
        QVERIFY(urlField);
        QTRY_VERIFY(urlField->hasActiveFocus());
        // keyClicks() only exists for widgets
        for(QChar character : url) QTest::keyClick(window, character.toLatin1());
        QTRY_COMPARE(urlField->property("text").toString(), url);
        QTRY_VERIFY(findButton("Save and use"));
        QVERIFY(clickButton("Save and use"));
        QTRY_COMPARE(channel("LIVE")["language"].toString(), QString("custom"));
        QCOMPARE(channel("LIVE")["custom"].toMap()["url"].toString(), url);
        QCOMPARE(channel("LIVE")["custom"].toMap()["folder"].toString(), QString("german_(germany)"));
        QTRY_VERIFY(!dialog->property("visible").toBool());
    }

    // Last: LIVE points to a folder of its own meanwhile
    void createsAndRemovesAChannelFromTheSettings ()
    {
        QTemporaryDir root;
        QString library = root.filePath("Roberts Space Industries/StarCitizen");
        QVERIFY(QDir().mkpath(library + "/LIVE/Bin64"));
        QFile exe(library + "/LIVE/Bin64/StarCitizen.exe");
        QVERIFY(exe.open(QIODevice::WriteOnly) && exe.write("game") == 4);
        exe.close();
        bridge->setInstallPath("LIVE", QUrl::fromLocalFile(library + "/LIVE"));
        QTRY_COMPARE(channel("LIVE")["installPath"].toString(), library + "/LIVE");

        auto* panel = engine->rootObjects().first()->findChild<QObject*>("settingsPanel");
        panel->setProperty("open", true);
        // The button sits below the visible part of the panel; its signal is what it would send
        QMetaObject::invokeMethod(panel, "channelsRequested");
        auto* dialog = engine->rootObjects().first()->findChild<QObject*>("channelsDialog");
        QVERIFY(dialog);
        QTRY_VERIFY(dialog->property("opened").toBool());
        // PTU points to a folder of the earlier tests, so the first channel offered may be EPTU
        QTRY_VERIFY(findButton("Create from LIVE"));
        QVERIFY(waitForFrame());
        QVERIFY(clickButton("Create from LIVE"));
        QTRY_VERIFY(findButton("Copy LIVE"));
        QVERIFY(waitForFrame());
        QVERIFY(clickButton("Copy LIVE"));
        QTRY_VERIFY(findButton("Start RSI Launcher"));
        QString created = bridge->state()["channelFolders"].toMap()["resultChannel"].toString();
        QVERIFY(created == "PTU" || created == "EPTU");
        QVERIFY(findText(created + " was created. Open the RSI Launcher, choose " + created +
                         " and let it verify the files; it downloads only what differs from LIVE."));
        QVERIFY(QFile::exists(library + "/" + created + "/Bin64/StarCitizen.exe"));
        QCOMPARE(channel(created)["installPath"].toString(), library + "/" + created);

        // Only the new channel lies in the StarCitizen folder, so it is the only one that can be removed
        QTRY_VERIFY(findButton("Remove …"));
        QVERIFY(waitForFrame());
        QVERIFY(clickButton("Remove …"));
        QTRY_VERIFY(findButton("Delete 1 KB"));
        QVERIFY(waitForFrame());
        QVERIFY(clickButton("Delete 1 KB"));
        QTRY_VERIFY(findText(created + " was removed."));
        QVERIFY(!QFile::exists(library + "/" + created));
        QVERIFY(channel(created)["installPath"].toString().isEmpty());

        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        panel->setProperty("open", false);
        QTRY_VERIFY(!panel->property("visible").toBool());
        bridge->setInstallPath("LIVE", QUrl::fromLocalFile(liveDir.path()));
        QTRY_COMPARE(channel("LIVE")["installPath"].toString(), liveDir.path());
    }
    void everyControlHasANameAndTheKeyboard ()
    {
        // Controls name themselves (text, Accessible.name) once a screen reader is there
        QAccessible::setActive(true);
        QStringList problems = keyboardProblems(window->contentItem());

        auto* panel = engine->rootObjects().first()->findChild<QQuickItem*>("settingsPanel");
        panel->setProperty("open", true);
        QTRY_VERIFY(panel->isVisible());
        problems << keyboardProblems(panel);
        panel->setProperty("open", false);
        QTRY_VERIFY(!panel->isVisible());

        for(const char* name : {"launcherUpdateDialog", "customSourceDialog", "whatsNewDialog", "cacheDialog", "channelsDialog", "diagnosticsDialog",
                                "backupDialog", "gameSettingsDialog", "textOverridesDialog", "programsDialog", "setupAssistant", "statisticsDialog",
                                "dashboardDialog", "systemInfoDialog", "translationChangesDialog", "liveSettingsDialog"})
        {
            auto* dialog = engine->rootObjects().first()->findChild<QObject*>(name);
            QVERIFY2(dialog, name);
            QMetaObject::invokeMethod(dialog, "open");
            QTRY_VERIFY2(dialog->property("opened").toBool(), name);
            problems << keyboardProblems(popupItem(dialog));
            QMetaObject::invokeMethod(dialog, "close");
            QTRY_VERIFY2(!dialog->property("visible").toBool(), name);
        }
        QVERIFY2(problems.isEmpty(), qPrintable("\n" + problems.join("\n")));
    }

    void worksWithTheKeyboardAlone ()
    {
        auto* settingsButton = engine->rootObjects().first()->findChild<QQuickItem*>("settingsButton");
        auto* updateButton = engine->rootObjects().first()->findChild<QQuickItem*>("updateButton");
        QVERIFY(settingsButton && updateButton);
        QTRY_VERIFY(updateButton->isEnabled());
        // Keyboard focus only reaches an active window
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        // Tab goes through the header, the channels and the footer and comes back to where it started
        // Closing the settings in an earlier test left the focus there, as if by mouse
        updateButton->forceActiveFocus();
        settingsButton->forceActiveFocus(Qt::TabFocusReason);
        QVERIFY(settingsButton->property("visualFocus").toBool());
        QSet<QQuickItem*> reached{settingsButton};
        bool backAtStart = false;
        for(int i = 0; i < 100 && !backAtStart; ++i)
        {
            QTest::keyClick(window, Qt::Key_Tab);
            QVERIFY(window->activeFocusItem());
            backAtStart = window->activeFocusItem() == settingsButton;
            reached.insert(window->activeFocusItem());
        }
        QVERIFY(backAtStart);
        QVERIFY(reached.contains(updateButton));
        QVERIFY(std::any_of(reached.begin(), reached.end(), [] (QQuickItem* item) { return item->inherits("QQuickComboBox"); }));
        QVERIFY(std::any_of(reached.begin(), reached.end(), [] (QQuickItem* item) { return item->objectName().startsWith("dashboardTile_"); }));

        // Space on the settings button opens the settings with the focus in them, and Tab stays there
        auto* panel = engine->rootObjects().first()->findChild<QQuickItem*>("settingsPanel");
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_VERIFY(panel->property("open").toBool());
        QVERIFY(panel->isAncestorOf(window->activeFocusItem()));
        for(int i = 0; i < 60; ++i)
        {
            QTest::keyClick(window, Qt::Key_Tab);
            QVERIFY2(panel->isAncestorOf(window->activeFocusItem()), qPrintable(QString("Tab %1 left the settings").arg(i + 1)));
            QVERIFY2(scrolledIntoView(window->activeFocusItem()), qPrintable(QString("Tab %1 is out of view").arg(i + 1)));
        }
        // Esc closes them and gives the focus back
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!panel->property("open").toBool());
        QCOMPARE(window->activeFocusItem(), settingsButton);

        // Enter opens a dialog from the dashboard; Tab stays in it, and Esc closes it
        QQuickItem* customize = findButton("Customize …");
        QVERIFY(customize);
        customize->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, Qt::Key_Return);
        auto* dialog = engine->rootObjects().first()->findChild<QObject*>("dashboardDialog");
        QTRY_VERIFY(dialog->property("opened").toBool());
        for(int i = 0; i < 30; ++i)
        {
            QTest::keyClick(window, Qt::Key_Tab);
            QVERIFY2(popupItem(dialog)->isAncestorOf(window->activeFocusItem()), qPrintable(QString("Tab %1 left the dialog").arg(i + 1)));
        }
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QCOMPARE(window->activeFocusItem(), customize);

        // Tab leaves a multi-line field instead of typing a tab
        dialog = engine->rootObjects().first()->findChild<QObject*>("textOverridesDialog");
        QMetaObject::invokeMethod(dialog, "open");
        QTRY_VERIFY(dialog->property("opened").toBool());
        auto* lines = dialog->findChild<QQuickItem*>("textOverridesLines");
        QVERIFY(lines);
        lines->forceActiveFocus(Qt::TabFocusReason);
        QString before = lines->property("text").toString();
        QTest::keyClick(window, Qt::Key_Tab);
        QCOMPARE(lines->property("text").toString(), before);
        QVERIFY(window->activeFocusItem() != lines);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!dialog->property("visible").toBool());
    }
};

QTEST_MAIN(GuiTest)
#include "GuiTest.moc"
