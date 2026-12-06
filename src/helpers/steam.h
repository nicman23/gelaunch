// SPDX-FileCopyrightText: 2026 gelaunch contributors
// Steam "non-Steam game" shortcuts (userdata/<id>/config/shortcuts.vdf). Qt Core only.

#pragma once

#include <QString>
#include <QStringList>

namespace Steam
{

/// A Steam Deck (LCD "Jupiter" or OLED "Galileo"), whatever OS it runs.
bool steamDeck();
/// Running inside Steam or on SteamOS / Steam Deck: then Steam shortcuts are on by default.
bool detected();
/// Steam library folders from libraryfolders.vdf (existing ones only).
QStringList libraryFolders();
/// shortcuts.vdf of every Steam user on this machine (the files may not exist yet).
QStringList shortcutFiles();
/// Steam only reads shortcuts at startup.
bool running();

/// Adds (or replaces) a shortcut running `exe launchOptions` for every Steam user.
bool addShortcut(const QString &name, const QString &exe, const QString &launchOptions, const QString &icon, QString *error);
/// Removes the shortcuts gelaunch made with these launch options.
bool removeShortcut(const QString &exe, const QString &launchOptions, QString *error);

}
