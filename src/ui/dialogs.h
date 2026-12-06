// SPDX-FileCopyrightText: 2026 gelaunch contributors
// The dialogs of the main window. Each returns the user's choice, or nothing when cancelled.

#pragma once

#include "helpers/amethyst.h"
#include "helpers/launcher.h"

#include <QIcon>

#include <optional>

class QWidget;

namespace Dialogs
{

/// The stock icon for a Windows program.
QIcon programIcon();

struct AppChoice {
    QStringList targets;
    bool addToMenu = false;
    bool addToSteam = false;
};
/// Which found shortcuts/programs to add, and whether to the application menu and Steam.
std::optional<AppChoice> chooseApps(QWidget *parent, const QString &installName, const QStringList &candidates);

/// A folder from the prefixes folder, the default and the Steam libraries (or any other); exclude is left out.
std::optional<QString> chooseLocation(QWidget *parent, const QString &title, const QString &text, const QString &exclude = {});

/// KEY=value lines (empty lines dropped).
std::optional<QStringList> editEnvironment(QWidget *parent, const QString &title, const QString &description, const QStringList &lines);

/// Option key -> value for the options changed from their default.
std::optional<QMap<QString, QString>> editEnhancements(QWidget *parent, const QString &prefix, const Launcher::App &app, const QStringList &installEnvironment);

struct AmethystChoice {
    QString game; ///< Amethyst game id; empty: remove the program from Amethyst
};
/// The Amethyst game for a program, preselected with the detected one.
std::optional<AmethystChoice>
chooseAmethystGame(QWidget *parent, const Launcher::App &app, const QList<Amethyst::Game> &games, const std::optional<Amethyst::Game> &detected);

}
