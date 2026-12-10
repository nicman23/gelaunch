// SPDX-FileCopyrightText: 2026 gelaunch contributors

#include "reshade.h"
#include "icons.h"

#include <KLocalizedString>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>

#include <cstdio>

using namespace Qt::StringLiterals;

namespace
{
// Runs as: bash -c <script> reshade <dir> <setup file name>, after setup.exe and shaders.tar.gz were downloaded into <dir>.
const auto unpackScript =
    uR"SH(set -euo pipefail
cd "$1"
bsdtar -xf setup.exe ReShade32.dll ReShade64.dll
tar -xzf shaders.tar.gz --strip-components=1
rm setup.exe shaders.tar.gz
echo "$2" > version
)SH"_s;

// Which file in the game folder gelaunch put there (so the game's own DLLs are never touched).
const auto markerName = u"gelaunch-reshade"_s;

ReShade::Api fromImports(const QStringList &imports)
{
    for (const char *dll : {"d3d12.dll", "d3d11.dll", "d3d10_1.dll", "d3d10.dll", "dxgi.dll"}) {
        if (imports.contains(QLatin1StringView(dll))) {
            return ReShade::Api::Dxgi;
        }
    }
    if (imports.contains(u"d3d9.dll"_s)) {
        return ReShade::Api::D3D9;
    }
    if (imports.contains(u"opengl32.dll"_s)) {
        return ReShade::Api::OpenGL;
    }
    if (imports.contains(u"vulkan-1.dll"_s)) {
        return ReShade::Api::Vulkan;
    }
    return ReShade::Api::Unknown;
}

QString dllName(ReShade::Api api)
{
    switch (api) {
    case ReShade::Api::D3D9:
        return u"d3d9"_s;
    case ReShade::Api::Dxgi:
        return u"dxgi"_s;
    case ReShade::Api::OpenGL:
        return u"opengl32"_s;
    case ReShade::Api::Unknown:
    case ReShade::Api::Vulkan:
        break;
    }
    return {};
}

QString programFile(const QString &prefix, const QString &target)
{
    const QString exe = Launcher::programExe(prefix, target);
    return QFileInfo(exe).isFile() ? exe : QString();
}

QString readMarker(const QString &gameDir)
{
    QFile marker(gameDir + u'/' + markerName);
    return marker.open(QIODevice::ReadOnly) ? QString::fromUtf8(marker.readAll()).trimmed() : QString();
}

QString windowsPath(const QString &unixPath) // Proton maps / to Z:
{
    return u"Z:"_s + QString(unixPath).replace(u'/', u'\\');
}
}

namespace ReShade
{

Api detect(const QString &prefix, const QString &target)
{
    const QString exe = programFile(prefix, target);
    if (exe.isEmpty()) {
        return Api::Unknown;
    }
    const auto info = Icons::peInfo(exe);
    Api api = info ? fromImports(info->imports) : Api::Unknown;
    if (api != Api::Unknown) {
        return api;
    }
    // Engines keep the renderer in a DLL next to the exe (UnityPlayer.dll, …).
    const QDir gameDir = QFileInfo(exe).absoluteDir();
    const QString ours = readMarker(gameDir.path());
    QStringList imports;
    const QStringList dlls = gameDir.entryList({u"*.dll"_s}, QDir::Files);
    for (const QString &dll : dlls.mid(0, 64)) {
        if (QFileInfo(dll).completeBaseName().compare(ours, Qt::CaseInsensitive) != 0) {
            if (const auto dllInfo = Icons::peInfo(gameDir.filePath(dll))) {
                imports << dllInfo->imports;
            }
        }
    }
    return fromImports(imports);
}

QString label(Api api)
{
    switch (api) {
    case Api::D3D9:
        return i18n("DirectX 9");
    case Api::Dxgi:
        return i18n("DirectX 10, 11 and 12");
    case Api::OpenGL:
        return i18n("OpenGL");
    case Api::Vulkan:
        return i18n("Vulkan (not supported by ReShade under Wine)");
    case Api::Unknown:
        break;
    }
    return i18n("unknown");
}

QString dir()
{
    return Launcher::dataDir() + u"/reshade"_s;
}

bool downloaded()
{
    return QFileInfo::exists(dir() + u"/ReShade64.dll"_s) && QFileInfo::exists(dir() + u"/ReShade32.dll"_s);
}

QUrl setupUrl(const QByteArray &page)
{
    static const QRegularExpression link(u"downloads/ReShade_Setup_[0-9.]*\\.exe"_s);
    const QRegularExpressionMatch match = link.match(QString::fromUtf8(page));
    return match.hasMatch() ? QUrl(u"https://reshade.me/"_s + match.captured()) : QUrl();
}

Launcher::Command unpackCommand(const QUrl &setup)
{
    return Launcher::Command{u"bash"_s, {u"-c"_s, unpackScript, u"reshade"_s, dir(), setup.fileName()}, {}, {}};
}

QString apply(const QString &prefix, const QString &target, const QString &choice)
{
    const QString exe = programFile(prefix, target);
    if (exe.isEmpty()) {
        return {};
    }
    const QString gameDir = QFileInfo(exe).absolutePath();
    const QString installed = readMarker(gameDir);
    if (choice.isEmpty() && installed.isEmpty()) {
        return {};
    }

    Api api = Api::Unknown;
    if (choice == u"auto"_s) {
        api = detect(prefix, target);
    } else if (choice == u"d3d9"_s) {
        api = Api::D3D9;
    } else if (choice == u"dxgi"_s) {
        api = Api::Dxgi;
    } else if (choice == u"opengl32"_s) {
        api = Api::OpenGL;
    }
    const QString wanted = downloaded() ? dllName(api) : QString();

    if (!installed.isEmpty() && installed != wanted) { // off, or another API: remove only what gelaunch put there
        QFile::remove(gameDir + u'/' + installed + u".dll"_s);
        QFile::remove(gameDir + u'/' + markerName);
    }
    if (wanted.isEmpty()) {
        return {};
    }
    const QString dll = gameDir + u'/' + wanted + u".dll"_s;
    if (installed != wanted && QFileInfo::exists(dll)) {
        std::fprintf(stderr, "gelaunch: not installing ReShade, the game ships its own %s\n", qPrintable(dll));
        return {};
    }

    const bool is64bit = Icons::peInfo(exe).value_or(Icons::PeInfo{true, {}}).is64bit;
    QFile::remove(dll); // refresh ours, e.g. after a ReShade update
    if (!QFile::copy(dir() + (is64bit ? u"/ReShade64.dll"_s : u"/ReShade32.dll"_s), dll)) {
        return {};
    }
    QSaveFile marker(gameDir + u'/' + markerName);
    if (marker.open(QIODevice::WriteOnly)) {
        marker.write(wanted.toUtf8());
        marker.commit();
    }

    // First time only: point ReShade at the shared shaders; afterwards the file is ReShade's (and the user's).
    const QString ini = gameDir + u"/ReShade.ini"_s;
    if (!QFileInfo::exists(ini)) {
        QSaveFile file(ini);
        if (file.open(QIODevice::WriteOnly)) {
            file.write(QString(u"[GENERAL]\r\nEffectSearchPaths="_s + windowsPath(dir()) + u"\\Shaders\\**\r\nTextureSearchPaths="_s + windowsPath(dir())
                               + u"\\Textures\\**\r\nPresetPath=.\\ReShadePreset.ini\r\n"_s)
                           .toUtf8());
            file.commit();
        }
    }
    return wanted + u"=n,b"_s;
}

}
