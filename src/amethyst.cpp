// SPDX-FileCopyrightText: 2026 gelaunch contributors

#include "amethyst.h"
#include "icons.h"

#include <KConfigGroup>
#include <KSharedConfig>

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>

#include <cstdio>

using namespace Qt::StringLiterals;

namespace Amethyst
{
void log(const QString &message);
}
using Amethyst::log;

namespace
{
QString amethystConfig()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + u"/AmethystModManager"_s;
}

QString gamesCache()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + u"/gelaunch/amethyst"_s;
}

bool amethystUsed()
{
    return QFileInfo(amethystConfig()).isDir();
}

// One launcher-provider entry (see Amethyst's docs/manager-plugins.md, "Launcher providers").
QJsonObject entry(const Launcher::Install &install, const Launcher::App &app, const QString &exe, const QList<Amethyst::Game> &games)
{
    const QString root = Amethyst::gameRoot(install, app, exe, games);
    const Launcher::Settings settings = Launcher::effectiveSettings(install.environment, app.enhancements);
    // Amethyst runs the game itself with our Proton (python3 proton run), so the environment and wrappers
    // go into its %command% launch options. Wayland has a field of its own. UMU_ID is repeated here although
    // umu_id exists: Amethyst passes that as GAMEID, but GE-Proton only treats a game as non-Steam with
    // UMU_ID set. Amethyst also drops STEAM_COMPAT_CLIENT_INSTALL_PATH, which gelaunch's own launch sets.
    QMap<QString, QString> env = settings.env;
    env.insert(u"STEAM_COMPAT_CLIENT_INSTALL_PATH"_s, Launcher::dataDir());
    QStringList assignments;
    for (auto it = env.cbegin(); it != env.cend(); ++it) {
        if (it.key() != u"PROTON_ENABLE_WAYLAND"_s) {
            assignments << it.key() + u'=' + Launcher::shellQuote(it.value());
        }
    }
    QString line = app.options.trimmed();
    if (!line.contains(u"%command%"_s)) {
        line = QString(u"%command% "_s + line).trimmed();
    }
    QStringList wrapped;
    for (const QString &wrapper : settings.wrappers) {
        wrapped << Launcher::shellQuote(wrapper);
    }
    wrapped << u"%command%"_s;
    line.replace(u"%command%"_s, wrapped.join(u' '));

    return QJsonObject{
        {u"id"_s, app.id},
        {u"name"_s, app.name},
        {u"game_path"_s, root},
        {u"game_id"_s, app.amethystGame},
        {u"executable"_s, exe},
        {u"prefix_path"_s, QString(install.prefix + u"/pfx"_s)},
        {u"compat_data_path"_s, install.prefix},
        {u"runner"_s, QJsonObject{{u"kind"_s, u"proton"_s}, {u"path"_s, QString(Launcher::protonDir() + u"/proton"_s)}}},
        {u"arguments"_s, QString()},
        {u"launch_options"_s, QString(assignments.join(u' ') + u' ' + line).trimmed()},
        {u"installed"_s, true},
        {u"wayland"_s, settings.env.value(u"PROTON_ENABLE_WAYLAND"_s) == u"1"_s},
        {u"umu_id"_s, settings.env.value(u"UMU_ID"_s)},
    };
}
}

namespace Amethyst
{

void log(const QString &message)
{
    std::fprintf(stdout, "gelaunch: amethyst: %s\n", qPrintable(message));
    std::fflush(stdout);
}

void installPlugin(bool force)
{
    if (!force && !amethystUsed()) {
        log(u"plugin: not installing, %1 does not exist (Amethyst not used yet)"_s.arg(amethystConfig()));
        return;
    }
    const QString dir = amethystConfig() + u"/Plugins/gelaunch"_s;
    log(u"plugin: %1 into %2"_s.arg(force ? u"installing (forced)"_s : u"installing"_s, dir));
    if (!QDir().mkpath(dir)) {
        log(u"plugin: could not create %1"_s.arg(dir));
        return;
    }
    for (const QString &name : {u"plugin.json"_s, u"provider.py"_s}) {
        QFile bundled(u":/amethyst/"_s + name);
        if (!bundled.open(QIODevice::ReadOnly)) {
            log(u"plugin: bundled %1 is missing from the gelaunch binary"_s.arg(name));
            continue;
        }
        const QByteArray content = bundled.readAll();
        QFile current(dir + u'/' + name);
        if (current.open(QIODevice::ReadOnly) && current.readAll() == content) {
            log(u"plugin: %1 up to date"_s.arg(current.fileName()));
            continue;
        }
        current.close();
        QSaveFile file(dir + u'/' + name);
        const bool ok = file.open(QIODevice::WriteOnly) && file.write(content) == content.size() && file.commit();
        log(ok ? u"plugin: wrote %1"_s.arg(file.fileName()) : u"plugin: could not write %1: %2"_s.arg(file.fileName(), file.errorString()));
    }
}

void writeLibrary(const QList<Launcher::Install> &installs)
{
    if (!amethystUsed()) {
        log(u"library: not writing, %1 does not exist"_s.arg(amethystConfig()));
        return;
    }
    const QList<Game> games = knownGames();
    QJsonArray entries;
    for (const Launcher::Install &install : installs) {
        for (const Launcher::App &app : install.apps) {
            if (app.amethystGame.isEmpty()) {
                continue; // only programs the user added to Amethyst
            }
            const QString exe = programExe(install, app);
            if (exe.isEmpty() || !QFileInfo(exe).isFile()) {
                log(u"library: skipping %1 (%2): its exe could not be resolved from %3 (got \"%4\")"_s.arg(app.name, app.amethystGame, app.target, exe));
                continue;
            }
            const QJsonObject object = entry(install, app, exe, games);
            log(u"library: entry %1 \"%2\" game_id=%3 game_path=%4 executable=%5 prefix_path=%6 runner=%7 launch_options=%8"_s.arg(
                object[u"id"].toString(),
                object[u"name"].toString(),
                object[u"game_id"].toString(),
                object[u"game_path"].toString(),
                object[u"executable"].toString(),
                object[u"prefix_path"].toString(),
                object[u"runner"].toObject()[u"path"].toString(),
                object[u"launch_options"].toString()));
            entries << object;
        }
    }
    QSaveFile file(Launcher::dataDir() + u"/amethyst.json"_s);
    const QByteArray json = QJsonDocument(entries).toJson();
    const bool ok = file.open(QIODevice::WriteOnly) && file.write(json) == json.size() && file.commit();
    log(ok ? u"library: wrote %1 with %2 entr%3"_s.arg(file.fileName()).arg(entries.size()).arg(entries.size() == 1 ? u"y"_s : u"ies"_s)
           : u"library: could not write %1: %2"_s.arg(file.fileName(), file.errorString()));
}

QString programExe(const Launcher::Install &install, const Launcher::App &app)
{
    return app.target.endsWith(u".lnk"_s, Qt::CaseInsensitive) ? Icons::shortcutTarget(install.prefix, app.target) : app.target;
}

Launcher::Command fetchGamesCommand()
{
    // Fresh shallow sparse clone next to the cache, swapped in only when complete (the old copy stays if offline).
    static const auto script =
        uR"SH(set -euo pipefail
dir="$1"; rm -rf "$dir.new"; mkdir -p "$(dirname "$dir")"
git clone -q --depth 1 --filter=blob:none --sparse https://github.com/ChrisDKN/Amethyst-Mod-Manager.git "$dir.new"
git -C "$dir.new" sparse-checkout set src/Games
rm -rf "$dir"; mv "$dir.new" "$dir"
)SH"_s;
    return Launcher::Command{u"bash"_s, {u"-c"_s, script, u"amethyst-games"_s, gamesCache()}, {}, {}};
}

bool gamesFresh()
{
    const QFileInfo games(gamesCache() + u"/src/Games"_s);
    return games.isDir() && games.lastModified().secsTo(QDateTime::currentDateTime()) < 24 * 3600;
}

QList<Game> knownGames()
{
    // Each handler class returns literals: def name(self) -> str: return "…", likewise game_id, exe_name and
    // exe_name_alts (a list). Classes whose values are computed have no literal and are skipped.
    auto literal = [](const QString &code, const QString &property) {
        const QRegularExpression re(u"def "_s + property + uR"RE(\(self\)[^:]*:\s*return\s*(?:"([^"]+)"|'([^']+)'))RE"_s);
        const auto match = re.match(code);
        return match.hasMatch() ? match.captured(1) + match.captured(2) : QString();
    };
    static const QRegularExpression altsList(uR"RE(def exe_name_alts\(self\)[^:]*:\s*return\s*\[([^\]]*)\])RE"_s);
    static const QRegularExpression quoted(uR"RE("([^"]+)"|'([^']+)')RE"_s);
    QMap<QString, Game> byId;
    QDirIterator it(gamesCache() + u"/src/Games"_s, {u"*.py"_s}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (path.contains(u"/Custom/"_s)) {
            continue; // user-defined games
        }
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QStringList classes = QString::fromUtf8(file.readAll()).split(u"\nclass "_s);
        for (const QString &code : classes) {
            Game game{literal(code, u"game_id"_s), literal(code, u"name"_s), {}};
            if (game.id.isEmpty() || game.name.isEmpty()) {
                continue;
            }
            if (const QString exe = literal(code, u"exe_name"_s); !exe.isEmpty()) {
                game.exes << exe;
            }
            if (const auto alts = altsList.match(code); alts.hasMatch()) {
                for (auto q = quoted.globalMatch(alts.captured(1)); q.hasNext();) {
                    const auto m = q.next();
                    game.exes << m.captured(1) + m.captured(2);
                }
            }
            byId.insert(game.id, game);
        }
    }
    QList<Game> games = byId.values();
    std::sort(games.begin(), games.end(), [](const Game &a, const Game &b) {
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    log(u"games: %1 from %2"_s.arg(games.size()).arg(gamesCache() + u"/src/Games"_s));
    return games;
}

std::optional<Game> detect(const QList<Game> &games, const QString &exe, const QString &gameFolder, QString *root)
{
    for (const Game &game : games) { // the program's own exe first: it also gives the exact root
        for (const QString &relative : game.exes) {
            if (exe.endsWith(u'/' + relative, Qt::CaseInsensitive)) {
                if (root) {
                    *root = exe.left(exe.size() - relative.size() - 1);
                }
                return game;
            }
        }
    }
    for (const Game &game : games) { // e.g. a game exe started directly while the handler names its launcher
        for (const QString &relative : game.exes) {
            if (!gameFolder.isEmpty() && QFileInfo::exists(gameFolder + u'/' + relative)) {
                if (root) {
                    *root = gameFolder;
                }
                return game;
            }
        }
    }
    return std::nullopt;
}

QString gameRoot(const Launcher::Install &install, const Launcher::App &app, const QString &exe, const QList<Game> &games)
{
    // The installation root as the chosen game's handler sees it; else gelaunch's own guess.
    QString root = Launcher::gameFolder(install.prefix, exe);
    for (const Game &game : games) {
        if (game.id == app.amethystGame) {
            detect({game}, exe, root, &root);
        }
    }
    return root;
}

DesktopEntry desktopEntry()
{
    // Amethyst writes its own launcher entry, with the AppImage in Exec= and its version in Version=.
    const QStringList found = QStandardPaths::locateAll(QStandardPaths::ApplicationsLocation, u"amethyst-mod-manager.desktop"_s, QStandardPaths::LocateFile);
    for (const QString &path : found) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            continue;
        }
        DesktopEntry entry;
        bool inMain = false;
        while (!file.atEnd()) {
            const QString line = QString::fromUtf8(file.readLine()).trimmed();
            if (line.startsWith(u'[')) {
                inMain = line == u"[Desktop Entry]"_s;
            } else if (inMain && line.startsWith(u"Exec="_s)) {
                // first word of Exec, without quotes or field codes such as %U
                const QString exec = line.mid(5).trimmed();
                entry.command = exec.startsWith(u'"') ? exec.mid(1, exec.indexOf(u'"', 1) - 1) : exec.section(u' ', 0, 0);
            } else if (inMain && line.startsWith(u"Version="_s)) {
                entry.version = line.mid(8).trimmed();
            }
        }
        if (!entry.command.isEmpty()) {
            log(u"command: %1 says %2 (version %3)"_s.arg(path, entry.command, entry.version.isEmpty() ? u"unknown"_s : entry.version));
            return entry;
        }
    }
    return {};
}

QString command()
{
    const QString saved = KSharedConfig::openConfig()->group(u"Amethyst"_s).readEntry(u"Command"_s, QString());
    if (!saved.isEmpty() && QFileInfo(saved).isExecutable()) {
        return saved;
    }
    if (const DesktopEntry entry = desktopEntry(); !entry.command.isEmpty() && QFileInfo(entry.command).isExecutable()) {
        return entry.command;
    }
    if (const QString cli = QStandardPaths::findExecutable(u"amethyst-mod-manager-cli"_s); !cli.isEmpty()) {
        return cli;
    }
    const QString home = QDir::homePath();
    const QString downloads = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    const QStringList dirs{QString(home + u"/Applications"_s),
                           QString(home + u"/AppImages"_s),
                           QString(home + u"/.local/bin"_s),
                           downloads,
                           QStandardPaths::writableLocation(QStandardPaths::DesktopLocation),
                           home};
    for (const QString &dir : dirs) {
        const QFileInfoList found = QDir(dir).entryInfoList({u"*amethyst*.AppImage"_s, u"*Amethyst*.AppImage"_s}, QDir::Files, QDir::Time);
        for (const QFileInfo &appImage : found) {
            if (appImage.isExecutable()) {
                log(u"command: found %1"_s.arg(appImage.filePath()));
                return appImage.filePath();
            }
            log(u"command: %1 is not executable (chmod +x it)"_s.arg(appImage.filePath()));
        }
    }
    return {};
}

void setCommand(const QString &path)
{
    KConfigGroup group = KSharedConfig::openConfig()->group(u"Amethyst"_s);
    group.writeEntry(u"Command"_s, path);
    group.sync();
    log(u"command: saved %1"_s.arg(path));
}

Launcher::Command configureCommand(const QString &amethyst, const QString &gameId, const QString &gameRoot, const QString &prefix, const QString &entryId)
{
    QFile script(u":/amethyst/configure.py"_s);
    if (!script.open(QIODevice::ReadOnly)) {
        log(u"configure: bundled configure.py is missing from the gelaunch binary"_s);
    }
    return Launcher::Command{u"python3"_s,
                             {u"-I"_s,
                              u"-c"_s,
                              QString::fromUtf8(script.readAll()),
                              amethyst,
                              gameId,
                              gameRoot,
                              QString(prefix + u"/pfx"_s),
                              entryId,
                              QString(prefix + u"/amethyst"_s)}, // staging: the mods Amethyst manages for this game
                             {},
                             {}};
}

}
