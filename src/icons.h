// SPDX-FileCopyrightText: 2026 gelaunch contributors
// Windows files: icons from shortcuts (.lnk) and programs (.exe/.dll resources, .ico), shortcut targets, PE imports.

#pragma once

#include <QString>
#include <QStringList>

#include <optional>

namespace Icons
{

struct PeInfo {
    bool is64bit;
    QStringList imports; ///< lower-case DLL names, including delay-loaded ones
};
/// Bitness and imported DLLs of an .exe/.dll.
std::optional<PeInfo> peInfo(const QString &file);

/// <dataDir>/icons/<id>.png (may not exist).
QString path(const QString &id);
/// The file a .lnk inside a prefix points to (Unix path); empty if it can't be resolved.
QString shortcutTarget(const QString &prefix, const QString &lnk);
/// Extracts the icon of a .lnk or program inside a prefix to path(id). Returns false if none was found.
bool extract(const QString &prefix, const QString &target, const QString &id);

}
