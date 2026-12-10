// SPDX-FileCopyrightText: 2026 gelaunch contributors
// ReShade for a game: API detection from the exe's imports, download, and placing its DLL next to the game.

#pragma once

#include "launcher.h"

#include <QString>

namespace ReShade
{

enum class Api {
    Unknown,
    D3D9,
    Dxgi, ///< Direct3D 10, 11 and 12
    OpenGL,
    Vulkan, ///< ReShade's Vulkan layer is not loaded under Wine
};

/// The graphics API a program uses, from the imports of its exe (or, for engines, the DLLs next to it).
Api detect(const QString &prefix, const QString &target);
QString label(Api api);

/// <dataDir>/reshade: ReShade32.dll, ReShade64.dll, Shaders/, Textures/
QString dir();
bool downloaded();
/// Where the latest ReShade setup is linked from, and the setup in that page (invalid if not found).
inline const QUrl homePage{QStringLiteral("https://reshade.me/")};
QUrl setupUrl(const QByteArray &page);
/// The slim shader set (tar.gz).
inline const QUrl shaders{QStringLiteral("https://codeload.github.com/crosire/reshade-shaders/tar.gz/refs/heads/slim")};
/// After setup.exe and shaders.tar.gz are downloaded into dir(): unpack the DLLs and shaders.
Launcher::Command unpackCommand(const QUrl &setup);

/// choice: empty (off), "auto", "d3d9", "dxgi" or "opengl32". Places or removes ReShade next to the game
/// and returns the DLL override to add to WINEDLLOVERRIDES ("dxgi=n,b"), or empty.
QString apply(const QString &prefix, const QString &target, const QString &choice);

}
