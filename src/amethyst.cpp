// SPDX-FileCopyrightText: 2026 gelaunch contributors

#include "amethyst.h"
#include "icons.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

using namespace Qt::StringLiterals;

namespace
{
QString amethystConfig()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + u"/AmethystModManager"_s;
}

bool amethystUsed()
{
    return QFileInfo(amethystConfig()).isDir();
}

// One launcher-provider entry (see Amethyst's docs/manager-plugins.md, "Launcher providers").
QJsonObject entry(const Launcher::Install &install, const Launcher::App &app, const QString &exe)
{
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
        {u"game_path"_s, Launcher::gameFolder(install.prefix, exe)},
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

void installPlugin()
{
    if (!amethystUsed()) {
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
    QJsonArray entries;
    for (const Launcher::Install &install : installs) {
        for (const Launcher::App &app : install.apps) {
            const QString exe = app.target.endsWith(u".lnk"_s, Qt::CaseInsensitive) ? Icons::shortcutTarget(install.prefix, app.target) : app.target;
            if (!exe.isEmpty() && QFileInfo(exe).isFile()) {
                entries << entry(install, app, exe);
            }
        }
    }
    QSaveFile file(Launcher::dataDir() + u"/amethyst.json"_s);
    if (file.open(QIODevice::WriteOnly)) {
        file.write(QJsonDocument(entries).toJson());
        file.commit();
    }
}

}
