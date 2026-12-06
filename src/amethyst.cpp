// SPDX-FileCopyrightText: 2026 gelaunch contributors

#include "amethyst.h"
#include "icons.h"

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

using namespace Qt::StringLiterals;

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
    // The installation root as Amethyst's handler sees it, when the chosen game matches; else gelaunch's own guess.
    QString root = Launcher::gameFolder(install.prefix, exe);
    for (const Amethyst::Game &game : games) {
        if (game.id == app.amethystGame) {
            Amethyst::detect({game}, exe, root, &root);
        }
    }
    const Launcher::Settings settings = Launcher::effectiveSettings(install.environment, app.enhancements);
    // Amethyst runs the game itself with our Proton, so the environment and wrappers go into its
    // %command% launch options; UMU_ID and Wayland have fields of their own.
    QStringList assignments;
    for (auto it = settings.env.cbegin(); it != settings.env.cend(); ++it) {
        if (it.key() != u"UMU_ID"_s && it.key() != u"PROTON_ENABLE_WAYLAND"_s) {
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

void installPlugin(bool force)
{
    if (!force && !amethystUsed()) {
        return;
    }
    const QString dir = amethystConfig() + u"/Plugins/gelaunch"_s;
    QDir().mkpath(dir);
    for (const QString &name : {u"plugin.json"_s, u"provider.py"_s}) {
        QFile bundled(u":/amethyst/"_s + name);
        if (!bundled.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QByteArray content = bundled.readAll();
        QFile current(dir + u'/' + name);
        if (current.open(QIODevice::ReadOnly) && current.readAll() == content) {
            continue; // up to date
        }
        current.close();
        QSaveFile file(dir + u'/' + name);
        if (file.open(QIODevice::WriteOnly)) {
            file.write(content);
            file.commit();
        }
    }
}

void writeLibrary(const QList<Launcher::Install> &installs)
{
    if (!amethystUsed()) {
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
            if (!exe.isEmpty() && QFileInfo(exe).isFile()) {
                entries << entry(install, app, exe, games);
            }
        }
    }
    QSaveFile file(Launcher::dataDir() + u"/amethyst.json"_s);
    if (file.open(QIODevice::WriteOnly)) {
        file.write(QJsonDocument(entries).toJson());
        file.commit();
    }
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

}
