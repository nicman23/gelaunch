// SPDX-FileCopyrightText: 2026 gelaunch contributors
// Amethyst Mod Manager integration: a launcher-provider plugin that lists gelaunch's programs.
// Only active when Amethyst's config folder exists.

#pragma once

#include "launcher.h"

#include <optional>

namespace Amethyst
{

/// A game Amethyst supports (one of its src/Games handlers).
struct Game {
    QString id; ///< e.g. cyberpunk_2077
    QString name;
    QStringList exes; ///< executable paths relative to the game root (exe_name, exe_name_alts)
};

/// Installs or updates the bundled plugin in $XDG_CONFIG_HOME/AmethystModManager/Plugins/gelaunch.
/// force: also when Amethyst has not created its config folder yet (an AppImage never started).
void installPlugin(bool force = false);
/// Rewrites <dataDir>/amethyst.json: the programs added to Amethyst, as the plugin hands them over.
void writeLibrary(const QList<Launcher::Install> &installs);

/// Shallow sparse clone of Amethyst's src/Games into the cache (Amethyst may be an AppImage).
Launcher::Command fetchGamesCommand();
/// The cached game list is less than a day old.
bool gamesFresh();
/// Amethyst's games from the cache, by name; empty before the first fetch.
QList<Game> knownGames();
/// The game a program is, from its exe (relative paths match the end of it, or exist in gameFolder).
/// root receives the game's installation root.
std::optional<Game> detect(const QList<Game> &games, const QString &exe, const QString &gameFolder, QString *root = nullptr);
/// The installation root the chosen game's handler expects (else gelaunch's game-folder guess).
QString gameRoot(const Launcher::Install &install, const Launcher::App &app, const QString &exe, const QList<Game> &games);
/// Amethyst's own amethyst-mod-manager.desktop: its Exec program and Version (empty when not found).
struct DesktopEntry {
    QString command;
    QString version;
};
DesktopEntry desktopEntry();
/// Headless mode and plugins arrived in Amethyst 2.6.0.
inline constexpr auto minimumVersion = "2.6.0";
/// Amethyst to run in headless mode: the saved choice, the Exec of its desktop entry, amethyst-mod-manager-cli on PATH, or an
/// executable *Amethyst*.AppImage in the usual folders; empty when none is found.
QString command();
void setCommand(const QString &path);
/// Configures the game in Amethyst through its headless API (bundled configure.py, logs to stdout).
Launcher::Command configureCommand(const QString &amethyst, const QString &gameId, const QString &gameRoot, const QString &prefix, const QString &entryId);
/// One line to stdout, prefixed \"gelaunch: amethyst:\": what is written where.
void log(const QString &message);
/// The real exe of a program (.lnk resolved).
QString programExe(const Launcher::Install &install, const Launcher::App &app);

}
