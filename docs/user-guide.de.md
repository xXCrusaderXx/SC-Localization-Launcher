# Anleitung

So installierst du den SC Localization Launcher, richtest ihn ein und behebst die üblichen Probleme. [English version](user-guide.md).

- [Installieren](#installieren)
- [Erster Start](#erster-start)
- [Das Hauptfenster](#das-hauptfenster)
- [Sprachen](#sprachen)
- [Updates](#updates)
- [Werkzeuge](#werkzeuge)
- [Probleme lösen](#probleme-lösen)
- [Einen Fehler melden](#einen-fehler-melden)

## Installieren

Lade die passende Datei von der [Release-Seite](https://github.com/xXCrusaderXx/SC-Localization-Launcher/releases); das [README](../README.md#installation) nennt den Installationsbefehl für jede.

- **AppImage**: läuft auf jeder Distribution mit glibc 2.35 oder neuer und aktualisiert sich selbst.
- **Flatpak** (auch Steam Deck): wird über `flatpak update` oder dein Software-Center aktualisiert.
- **deb, rpm, Arch-Paket**: über deinen Paketmanager installiert; der Launcher bietet neue Versionen an und installiert sie mit deinem Passwort.
- **Windows-ZIP** (Windows 10 und 11): irgendwohin entpacken und `sc-localization-launcher.exe` starten. SmartScreen warnt beim ersten Start eventuell, weil das Programm nicht mit einem Code-Signing-Zertifikat signiert ist: *Weitere Informationen* → *Trotzdem ausführen*. Der Launcher zeigt an, wenn eine neue Version da ist; entpacke das neue ZIP über den alten Ordner. Die Windows-Version ist neu, bitte melde, was nicht funktioniert.

Unter Linux muss Star Citizen mit dem [LUG Helper](https://github.com/starcitizen-lug/lug-helper), Lutris oder in einem anderen Wine-Prefix installiert sein, unter Windows so, wie der RSI Launcher es installiert. Das Spiel selbst installiert der Launcher nicht.

## Erster Start

Beim ersten Start öffnet sich der Einrichtungsassistent. Er hat vier Schritte, jeder lässt sich überspringen:

1. **Willkommen**: die Sprache des Launchers selbst.
2. **Star Citizen finden**: *Automatisch suchen* durchsucht deine Laufwerke nach dem RSI Launcher und den Spielversionen (LIVE, PTU, …). Wird nichts gefunden, wähle mit *Ordner wählen …* den Ordner der Spielversion, z. B. `…/StarCitizen/LIVE`.
3. **Übersetzung wählen**: die Sprache für Star Citizen, eingestellt für jede gefundene Spielversion.
4. **Fast fertig**: automatische Updates und Infobereich. *Jetzt installieren* lädt die Übersetzung herunter; das Spiel wird nicht gestartet.

Unter Einstellungen → Hilfe → *Einrichtungsassistent …* öffnest du ihn jederzeit wieder.

## Das Hauptfenster

Jede Spielversion mit Ordner hat eine Zeile:

- Der **Punkt** zeigt den Zustand: grün = aktuell, gelb = ein Update wartet, rot = die Dateien wurden verändert oder das letzte Update ist fehlgeschlagen.
- Nach einem Spielpatch kann in der Zeile *Übersetzung für Spielversion 4.10.2, das Spiel ist 4.11.0: neue Texte bleiben Englisch* stehen. Die Übersetzung ist aktuell, ihr Projekt hat den Patch aber noch nicht nachgezogen; Texte, die im Spiel neu sind, bleiben bis dahin Englisch. Die Warnung verschwindet mit dem nächsten Übersetzungsupdate für die neue Version. Dafür muss die Übersetzung ihre Spielversion in der Datei nennen, und hat das Übersetzungsprojekt einen eigenen Hinweis, steht dieser stattdessen da.
- Die **Auswahl** legt die Übersetzung dieser Spielversion fest. *English* entfernt die Übersetzung wieder.
- **☰** zeigt, *Was sich in … geändert hat*, wenn das Projekt der Übersetzung auf GitHub veröffentlicht (das deutsche, französische, italienische und portugiesische tun das): die letzten Releases des Projekts oder, wenn es keine hat, die Änderungen an der Übersetzungsdatei der Spielversion, das Neueste zuerst. *Neuer als deine installierte Fassung* markiert, was das nächste Update bringt. Die Texte stehen so da, wie das Projekt sie geschrieben hat. Der Launcher fragt GitHub nur, wenn du die Liste öffnest, und höchstens alle zehn Minuten; ohne Konto beantwortet GitHub nur wenige Anfragen pro Stunde.
- **↻ Reparieren** lädt die Übersetzung erneut und schreibt ihre Zeilen in der `user.cfg` neu, z. B. wenn ein Spielupdate die Dateien ersetzt hat.
- **⇆** (nicht bei LIVE) übernimmt die Einstellungen von LIVE, siehe unten.
- **✎** ändert den Ordner der Spielversion.

**Eine neue Testversion** (PTU, EPTU, Tech-Preview, …) startet ohne deine Einstellungen. Findet der Launcher einen solchen Ordner, der noch keine eigene Sprache, keine Spieleinstellungen und keine Tastenbelegung hat, fragt er einmal: *Einstellungen von LIVE übernehmen*. Wähle, was übernommen wird:

- *Sprache: …* setzt die Übersetzung von LIVE für diese Spielversion und installiert sie sofort, wenn ihr Projekt sie für diese Spielversion anbietet.
- *Eigene user.cfg-Zeilen*: Bildratenbegrenzung, Grafik-API und deine eigenen Zeilen aus *Spieleinstellungen …*. Der Rest der `user.cfg` dieser Spielversion bleibt, und ihre Sprachzeilen bleiben ihre eigenen.
- *Tastenbelegung und Profil*: Tastenbelegung, Profileinstellungen, exportierte Steuerungsbelegungen und gespeicherte Charaktere.

*Übernehmen* sichert zuerst die aktuellen Dateien der Spielversion (siehe *Sicherungen …*), du kannst also zurück; solange Star Citizen läuft, wird es abgelehnt. *Nein, danke* oder Schließen des Dialogs fragt für diesen Ordner nicht mehr. Wird der Ordner am Ende einer Testphase entfernt und erscheint ein neuer, fragt der Launcher wieder. Der Button **⇆** macht dasselbe jederzeit.

Der große Button unten rechts installiert, was wartet. Ist *Star Citizen danach starten* an, startet er anschließend den RSI Launcher (unter Linux über das `sc-launch.sh` des LUG Helpers oder über Lutris); wartet nichts, startet er nur das Spiel.

Solange Star Citizen läuft, werden Übersetzungen nie verändert. Ein wartendes Update folgt, sobald das Spiel beendet ist.

Das **Dashboard** unter den Zeilen zeigt Kacheln wie Spielzeit, zuletzt gespielt, Lieblingsschiff und freien Speicher, aus den Logs des Spiels. *Anpassen …* wählt bis zu acht Kacheln und ihre Reihenfolge.

**Tastatur und Screenreader.** Tab und Umschalt+Tab wandern durch alle Buttons, Auswahllisten, Schalter und Felder; ein Rahmen zeigt, wo der Fokus gerade ist. Leertaste oder Enter löst aus, Esc schließt die Einstellungen oder einen Dialog. Solange die Einstellungen oder ein Dialog offen sind, bleibt Tab darin. Buttons, die nur ein Symbol zeigen (⚙, ☰, ↻, ⇆, ✎, ✕ …), haben einen Namen, den Screenreader wie Orca vorlesen und den die Maus als Tooltip zeigt, wenn sie darauf ruht. Links in Versionshinweisen lassen sich noch nicht mit der Tastatur öffnen.

## Sprachen

**Übersetzungen des Spiels** stammen von Community-Projekten: Deutsch, Deutsch (vollständig) und Schweizerdeutsch von [StarCitizen-Deutsch-INI](https://github.com/rjcncpt/StarCitizen-Deutsch-INI), Französisch, Italienisch und Portugiesisch (Brasilien) von [StarCitizen-Localization](https://github.com/Dymerz/StarCitizen-Localization). Einstellungen → Übersetzungen nennt Projekt, Autoren und Lizenz. Nennt die installierte Datei ihre Mitwirkenden, wie die französische, listet *Mitwirkende (…)* unter dem Credit sie auf. Falsche oder fehlende Texte meldest du dort, nicht beim Launcher.

- Eine Sprache, die eine Quelle für eine Spielversion gerade nicht anbietet, wird angezeigt, lässt sich aber nicht wählen.
- *Eigene Quelle …* in der Auswahl nimmt die HTTPS-Adresse einer beliebigen `global.ini` und den Sprachordner, in den sie gehört.

**Item-Werte** (Einstellungen → Verhalten, beide standardmäßig aus) stammen aus dem [Star Citizen Wiki](https://star-citizen.wiki) und kommen mit dem nächsten Update in die installierte Übersetzung:

- *Größe, Klasse und Grad an Gegenstandsnamen anhängen*, z. B. „Holdstrong (S4 Militär A)“. Rüstungen bekommen ihre Gewichtsklasse, z. B. „ADP Core (Schwer)“, Mining-Laser ihre Größe.
- *Werte in Gegenstandsbeschreibungen einfügen*, z. B. „HP 100.000 · Regen 19.000/s“ bei Schilden. Rüstungen und Mining-Gegenstände behalten ihre Beschreibung, denn dort stehen ihre Werte im Spiel schon.

**Eigene Texte** (Einstellungen → Übersetzungen → *Eigene Texte …*) ersetzen einzelne Texte der Übersetzung einer Spielversion durch deine eigenen, z. B. einen kürzeren Namen oder eine persönliche Korrektur:

- Ein `Schlüssel=Wert` pro Zeile, mit dem Schlüssel wie in der `global.ini` (Groß- und Kleinschreibung egal); Zeilen mit `;` am Anfang sind Kommentare. Eine Zeile, die kein `Schlüssel=Wert` ist oder einen Schlüssel wiederholt, wird abgelehnt, und nichts wird gespeichert.
- *Speichern* trägt sie sofort in die installierte Übersetzung ein; ist noch keine installiert oder läuft Star Citizen, kommen sie mit dem nächsten Update. Nach jedem Übersetzungsupdate werden sie erneut eingetragen, nach den Item-Werten, deine Texte gewinnen also.
- Ein Schlüssel, den die Übersetzung nicht hat, wird am Ende der Datei angefügt. Der Dialog listet diese Schlüssel auf, so fällt ein Tippfehler auf.
- Eine Zeile, die du entfernst, bekommt den Text der Übersetzung zurück: Der Launcher lädt die Datei neu und trägt nur die übrigen Texte ein.
- Deine Texte bleiben auf deinem Computer. Der Bericht von *Installation prüfen …* lässt sie weg.

**Die Sprache des Launchers** stellst du unter Einstellungen → Verhalten → *Sprache des Launchers* ein: *Automatisch (Systemsprache)* oder English, Deutsch, Español, Français, Italiano, Nederlands, Polski, Português. *Darstellung* wählt ein dunkles oder helles Theme oder folgt dem System. Der *Streamer-Modus* blendet deinen Benutzernamen und Home-Ordner in angezeigten Pfaden aus, während du streamst oder aufnimmst.

## Updates

- **Übersetzungen**: Solange der Launcher offen ist, prüft er stündlich. Mit *Übersetzungen automatisch aktualisieren* installiert er neue Versionen selbst und wartet, falls das Spiel läuft, bis es beendet ist.
- **Benachrichtigungen**: Unter Einstellungen → Benachrichtigungen zeigt *Neue Übersetzungsversionen für LIVE* (und für jede andere Spielversion mit Spielordner) eine Desktop-Benachrichtigung, wenn die stündliche Prüfung eine neue Version der Übersetzung dieser Spielversion findet oder *Übersetzungen automatisch aktualisieren* sie installiert hat. Jede Version wird nur einmal gemeldet. Standardmäßig aus. Hat der Desktop keinen Benachrichtigungsdienst (z. B. unter Windows), zeigt das Symbol im Infobereich die Meldung.
- **Infobereich**: Das Symbol zeigt denselben farbigen Punkt; sein Menü hat *Übersetzungen aktualisieren*, *Öffnen* und *Beenden*. Mit *Im Infobereich weiterlaufen* läuft der Launcher dort weiter, wenn du das Fenster schließt. GNOME braucht dafür die AppIndicator-Erweiterung.
- **Mit dem System starten**: öffnet den Launcher beim Anmelden; mit *Im Infobereich weiterlaufen* startet er im Infobereich, ohne das Fenster zu öffnen. Verschiebst du das AppImage oder den Windows-Ordner, starte den Launcher einmal vom neuen Ort, damit der Eintrag mitzieht.
- **Ohne Fenster**: `sc-localization-launcher --update` aktualisiert aus einem Skript oder einem `systemd --user`-Timer, siehe [Command line](../README.md#command-line).
- **Der Launcher selbst**: *Beim Start nach Launcher-Updates suchen* oder der ⇩-Button in der Titelleiste. Jedes Release ist signiert und wird vor der Installation geprüft.

## Werkzeuge

Alle unter Einstellungen → Werkzeuge.

- **Speicherplatz und Caches …**: zeigt, wie viel Platz die Spieldateien jeder Spielversion, der Wine-Prefix (ohne die Spieldateien) und die Shader-Caches belegen und wie viel auf jedem Laufwerk frei ist. Darunter entfernt es die Shader-Caches des Spiels, von DXVK/VKD3D, Mesa und NVIDIA. Hilft gegen Ruckler nach einem Spiel- oder Treiberupdate; der erste Start danach dauert länger. Grafikeinstellungen bleiben. Nicht, solange Star Citizen läuft.
- **Spielversionen …**: listet jede Spielversion mit ihrem Ordner und ihrer Größe.
  - *Aus LIVE anlegen* beginnt eine neue Spielversion PTU, EPTU oder Tech-Preview als Kopie von LIVE im StarCitizen-Ordner daneben. Öffne danach den RSI Launcher, wähle die Spielversion und lass ihn die Dateien prüfen: Er lädt nur herunter, was sich von LIVE unterscheidet. Auf Btrfs, XFS und bcachefs teilt die Kopie die Daten mit LIVE (ein Reflink) und belegt anfangs kaum zusätzlichen Platz; die Ersparnis kann nach Spielpatches schrumpfen, weil gepatchte Dateien nicht mehr geteilt sind. Auf anderen Dateisystemen ist es eine normale Kopie, und der Dialog zeigt vorher ihre Größe und den freien Platz; sie braucht die Größe von LIVE und 1 GB frei. Logs und die Anmeldung von LIVE werden nicht kopiert. Eine abgebrochene Kopie hinterlässt nichts.
  - *Entfernen …* löscht den Ordner einer Spielversion außer LIVE, nachdem es ihre Größe gezeigt hat, und der Launcher vergisst ihre Einstellungen bis auf die Sprache, die eigenen Texte und die Wahl bei den Benachrichtigungen. Der RSI Launcher kann sie wieder installieren. LIVE entfernst du mit dem RSI Launcher.
  - Beides geht nur für den Ordner von LIVE `…/StarCitizen/LIVE` und Spielversionsordner direkt daneben, und nicht, solange Star Citizen oder der RSI Launcher läuft.
- **Sicherungen …**: Tastenbelegung, Profileinstellungen, gespeicherte Charaktere und `user.cfg` pro Spielversion, dazu die Einstellungen des Launchers (Spielordner, Sprachen, Optionen, Programme). Vor einer Wiederherstellung zeigt der Dialog, welche Dateien der Sicherung von den aktuellen abweichen (geändert oder fehlt jetzt). Die Einstellungen des Launchers werden nur wiederhergestellt, wenn du **Auch die Einstellungen des Launchers wiederherstellen** einschaltest. Würde das Programme mit dem Spiel starten, die jetzt nicht starten, listet der Dialog vorher ihre Befehlszeilen unter **Diese Programme starten dann mit dem Spiel:** auf; prüfe sie, vor allem bei einer Sicherung von jemand anderem. Installierte Übersetzungen und die Spieleinstellungen der anderen Spielversionen bleiben, wie sie sind. Sicherungen älterer Versionen enthalten keine Launcher-Einstellungen und werden wie bisher wiederhergestellt. Eine Wiederherstellung sichert zuerst, was sie ersetzt; solange Star Citizen läuft, wird sie abgelehnt. Die neuesten 10 Sicherungen pro Spielversion bleiben erhalten.
- **Spieleinstellungen …** pro Spielversion:
  - Bildratenbegrenzung im Spiel und in Menüs sowie eigene `Schlüssel = Wert`-Zeilen, geschrieben in die `user.cfg`. Nach dem nächsten Spielstart zeigt der Launcher, welche davon Star Citizen ignoriert hat („not whitelisted“).
  - die Grafik-API (Vulkan oder DirectX 11), geschrieben in die `GraphicsSettings.json` des Spiels. Sie wird geschrieben, wenn das Spiel nicht läuft, und erneut nach dem ersten Start jeder neuen Spielversion, die mit den Standardwerten des Spiels beginnt.
- **Statistik …**: Spielzeit, Spielstarts, Abstürze, Verbindungsabbrüche, geflogene Schiffe, Quantensprünge, Missionen, Kills und Tode, Serverregionen und eine Heatmap der Spielzeit pro Tag, gelesen aus der `Game.log` jeder Spielversion. *Als HTML speichern* legt die Seite in deinen Download-Ordner.
- **Programme …**: eigene Programme oder Skripte, die starten, sobald Star Citizen startet, z. B. ein Head-Tracking-Tool. Mit **Mit dem RSI Launcher starten** startet ein Programm schon mit dem RSI Launcher, z. B. ein Voice-Tool, das vor dem Spiel bereit sein soll; es startet einmal, solange der RSI Launcher läuft. Jedes lässt sich mit dem Spiel wieder beenden (**Mit dem Spiel beenden**); ein mit dem RSI Launcher gestartetes Programm startet dann beim nächsten Spielstart erneut und endet mit dem RSI Launcher, falls das Spiel nie gestartet wurde. Anführungszeichen wirken wie in einer Shell; für Variablen oder Pipes ein Skript oder `sh -c '…'` starten. Der Launcher muss dafür offen sein (der Infobereich reicht).

Unter Einstellungen → Hilfe zeigt **Systeminfo …** Prozessor, Arbeitsspeicher, Grafikkarte, API, Treiber und Spielversion, wie das Spiel sie gesehen hat, und den CPU- und GPU-Leistungsindex des Spiels pro Start.

## Probleme lösen

**Nach einem Spielupdate ist das Spiel wieder englisch.**
Das Update hat die Übersetzung ersetzt; der Punkt der Spielversion ist rot. Klick auf ↻ *Reparieren* oder lass *Übersetzungen automatisch aktualisieren* das erledigen.

**Das Spiel bleibt englisch, obwohl die Übersetzung installiert ist.**
Prüfe, ob der Ordner der Spielversion der ist, aus dem das Spiel läuft (z. B. `…/StarCitizen/LIVE`, nicht `…/StarCitizen`). Einstellungen → Hilfe → *Installation prüfen …* zeigt, ob `global.ini` und die Sprachzeilen in der `user.cfg` stimmen. Starte Star Citizen komplett neu.

**„Spiel kann nicht gestartet werden: Installiere es mit dem LUG Helper oder Lutris“.**
Der Launcher startet das Spiel über das `sc-launch.sh` des LUG Helpers neben dem Wine-Prefix oder über Lutris. Bei einer anderen Installation startest du das Spiel selbst; die Übersetzung wird trotzdem installiert.

**Windows: „Spiel kann nicht gestartet werden: RSI Launcher.exe fehlt im RSI-Launcher-Ordner“.**
Der RSI-Launcher-Ordner in den Einstellungen muss der sein, in dem `RSI Launcher.exe` liegt, meist `C:\Program Files\Roberts Space Industries\RSI Launcher`. Klicke noch einmal auf *Automatisch suchen* oder wähle ihn selbst.

**„Der RSI Launcher ist nicht gestartet“.**
Der Link in der Meldung öffnet das Log. Das Ende von `sc-launch.log` (LUG Helper) sagt meist, warum. Ein Start direkt über den LUG Helper oder Lutris zeigt denselben Fehler oft deutlicher.

**Linux: Das Spiel stürzt beim Laden ab oder ruckelt stark.**
Einstellungen → Hilfe → *Installation prüfen …* prüft zwei Systemgrenzen. Bei *Speicherzuordnungs-Limit (vm.max_map_count) zu niedrig* stürzt Star Citizen beim Laden ab; der Dialog zeigt den Befehl, der es dauerhaft auf 16777216 setzt. Bei *Limit offener Dateien zu niedrig* funktionieren esync und fsync von Wine nicht; der Dialog nennt die systemd-Einstellung, die du ändern musst. Der Launcher meldet das nur und ändert nichts an deinem System.

**Eine Übersetzung lädt nicht, oder die Item-Werte bleiben leer.**
Einstellungen → Hilfe → *Installation prüfen …* fragt jede Übersetzungsquelle deiner Spielversionen, die Star Citizen Wiki API und GitHub, ob sie antworten, und zeigt, wie lange das gedauert hat. *Nicht erreichbar* heißt: keine Verbindung (offline, DNS, Firewall oder Proxy); *antwortet mit einem Fehler* heißt: Der Server ist da, gibt die Datei aber nicht heraus, z. B. weil eine Quelle umgezogen ist. Fällt nur die erste Quelle einer Spielversion aus, nimmt der Launcher die nächste. Die Prüfung fragt nur an und lädt nichts herunter.

**Das Spiel belegt doppelt so viel Platz, oder der RSI Launcher aktualisiert einen anderen Ordner.**
*Installation prüfen …* listet Spielordner mit einer `Data.p4k`, die der Launcher nicht nutzt: *Zweite Installation dieser Spielversion* (z. B. `LIVE_old` neben `LIVE` oder ein `LIVE` in einem anderen Wine-Prefix) und *Spielordner, den keine Spielversion nutzt*. Der Launcher nutzt nur die Ordner aus den Einstellungen. Eine Kopie, die du nicht mehr brauchst, löschst du selbst; der Launcher löscht nichts.

**Eine Spieleinstellung wirkt nicht.**
Steht sie im Dialog als ignoriert („not whitelisted“), nimmt Star Citizen sie aus der `user.cfg` nicht an. Die Grafik-API ändert sich nur, wenn das Spiel nicht läuft; der Dialog sagt, wenn sie noch wartet.

**Ein eigener Text erscheint nicht im Spiel.**
Listet *Eigene Texte …* seinen Schlüssel als am Ende angefügt, hat die Übersetzung diesen Schlüssel nicht; vergleiche die Schreibweise mit der `global.ini`. Star Citizen liest die Texte beim Start, starte es nach dem Speichern also neu.

**Ein Start des Launchers holt nur ein offenes Fenster nach vorne.**
Es läuft immer nur ein Launcher. Ist er im Infobereich, öffnet ein zweiter Start diesen. Um eine andere Version zu starten, beende zuerst den laufenden: Infobereich → *Beenden*.

**Das Flatpak findet das Spiel nicht.**
Nimm *Ordner wählen …*. Das Flatpak darf alle Ordner lesen und startet das Spiel außerhalb seiner Sandbox.

## Einen Fehler melden

1. Einstellungen → Hilfe → *Installation prüfen …* → *Bericht speichern (ZIP)*. Er enthält die Prüfergebnisse, die Einstellungen und die Logs des Launchers, mit ersetztem Home-Ordner und Benutzernamen; `Game.log` ist nicht dabei.
2. Öffne ein [Issue](https://github.com/xXCrusaderXx/SC-Localization-Launcher/issues) und hänge das ZIP an.

Falsche oder fehlende Texte im Spiel gehören zum Übersetzungsprojekt, das unter Einstellungen → Übersetzungen steht.
