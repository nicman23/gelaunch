// SPDX-FileCopyrightText: 2026 gelaunch contributors

#include "helpers/launcher.h"
#include "helpers/steam.h"
#include "ui/mainwindow.h"

#include <KAboutData>
#include <KColorSchemeManager>
#include <KConfigGroup>
#include <KIconTheme>
#include <KLocalizedString>
#include <KSharedConfig>
#include <KStyleManager>

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QIcon>
#include <QModelIndex>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>
#include <QVersionNumber>

#include <cstdio>
#include <unistd.h>
#include <vector>

using namespace Qt::StringLiterals;

// AppImage: the copy in ~/.local/bin is the one that runs. Any other copy installs itself there (first run,
// or when it is newer than the installed one) and hands over to it. The installed copy keeps the desktop
// entries ("Open With" for installers, Dolphin's "Adopt with gelaunch") pointing at itself.
static void settleAppImage(int argc, char **argv)
{
    const QString self = qEnvironmentVariable("APPIMAGE");
    if (self.isEmpty()) {
        return;
    }
    const QString home = QStandardPaths::writableLocation(QStandardPaths::HomeLocation) + u"/.local/bin/gelaunch.AppImage"_s;
    if (QFileInfo(self).canonicalFilePath() != QFileInfo(home).canonicalFilePath()) {
        QVersionNumber installed;
        if (QFileInfo(home).isExecutable()) {
            QProcess probe; // prints "gelaunch <version>"
            probe.start(home, {u"--version"_s});
            probe.waitForFinished(30000);
            installed = QVersionNumber::fromString(QString::fromLocal8Bit(probe.readAllStandardOutput()).trimmed().section(u' ', -1));
        }
        if (installed.isNull() || installed < QVersionNumber::fromString(QCoreApplication::applicationVersion())) {
            const QString part = home + u".part"_s;
            QDir().mkpath(QFileInfo(home).path());
            QFile::remove(part);
            if (!QFile::copy(self, part) || !QFile::setPermissions(part, QFile::permissions(part) | QFile::ExeOwner | QFile::ExeGroup | QFile::ExeOther)
                || std::rename(QFile::encodeName(part).constData(), QFile::encodeName(home).constData()) != 0) {
                std::fprintf(stderr, "gelaunch: could not install %s, running from here\n", qPrintable(home));
                QFile::remove(part);
                return;
            }
        }
        const QByteArray program = QFile::encodeName(home);
        std::vector<char *> args{const_cast<char *>(program.constData())};
        args.insert(args.end(), argv + 1, argv + argc);
        args.push_back(nullptr);
        execv(args.front(), args.data());
        std::perror("gelaunch: exec");
        return; // keep running this copy
    }
    const QString appDir = qEnvironmentVariable("APPDIR");
    const QString data = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    const QByteArray exec = "Exec=\"" + QFile::encodeName(home) + "\" ";
    const auto install = [&](const QString &from, const QString &to, bool executable) {
        QFile source(appDir + from);
        if (!source.open(QIODevice::ReadOnly)) {
            return;
        }
        const QByteArray text = source.readAll().replace("Exec=gelaunch ", exec);
        if (QFile current(to); current.open(QIODevice::ReadOnly) && current.readAll() == text) {
            return;
        }
        QDir().mkpath(QFileInfo(to).path());
        QSaveFile file(to);
        if (file.open(QIODevice::WriteOnly) && file.write(text) == text.size() && file.commit() && executable) {
            QFile::setPermissions(to, QFile::permissions(to) | QFile::ExeOwner); // Plasma runs only executable user service menus
        }
    };
    install(u"/usr/share/applications/gelaunch.desktop"_s, data + u"/applications/gelaunch.desktop"_s, false);
    install(u"/usr/share/kio/servicemenus/gelaunch-adopt.desktop"_s, data + u"/kio/servicemenus/gelaunch-adopt.desktop"_s, true);
}

int main(int argc, char **argv)
{
    // `gelaunch --run <id>` (the .desktop entries) launches without creating any window.
    if (argc == 3 && qstrcmp(argv[1], "--run") == 0) {
        QCoreApplication app(argc, argv);
        return Launcher::runHeadless(QString::fromLocal8Bit(argv[2]));
    }

    // Steam Deck: a fixed 1.5 scale instead of whatever the session reports (must be set before QApplication).
    const bool deck = Steam::steamDeck();
    if (deck && !qEnvironmentVariableIsSet("QT_SCALE_FACTOR")) {
        qputenv("QT_ENABLE_HIGHDPI_SCALING", "0");
        qputenv("QT_SCALE_FACTOR", "1.5");
    }
    // Outside Plasma (AppImage, other desktops) there is no KDE platform theme. initTheme() routes QIcon::fromTheme
    // through KDE's icon engine (the kiconthemes6/iconengines plugin; the AppImage carries it next to the binary),
    // which uses Breeze and recolours its monochrome icons for the colour scheme. On Plasma these calls are no-ops.
    KIconTheme::initTheme();
    QApplication app(argc, argv);
    // Colours: the scheme Plasma recorded in kdeglobals (e.g. BreezeDark), else the system's light/dark.
    KColorSchemeManager *schemes = KColorSchemeManager::instance();
    schemes->setAutosaveChanges(false); // a mirror of the desktop's choice, not an app setting
    if (const QString scheme = KSharedConfig::openConfig(u"kdeglobals"_s)->group(u"General"_s).readEntry(u"ColorScheme"_s); !scheme.isEmpty()) {
        if (const QModelIndex index = schemes->indexForSchemeId(scheme); index.isValid()) {
            schemes->activateScheme(index);
        }
    }
    // Style: the user's configured one, else Breeze (bundled in the AppImage).
    KStyleManager::initStyle();
    KLocalizedString::setApplicationDomain("gelaunch");

    KAboutData about(u"gelaunch"_s, i18n("gelaunch"), u"1.0.5"_s, i18n("Install and run Windows games with the latest GE-Proton"), KAboutLicense::Unknown);
    about.setLicenseText(u"Zero-Clause BSD (0BSD): use, copy, modify and distribute freely, with or without fee. No warranty."_s);
    about.setDesktopFileName(u"gelaunch"_s);
    KAboutData::setApplicationData(about);
    QApplication::setWindowIcon(QIcon::fromTheme(u"application-x-ms-dos-executable"_s));

    QCommandLineParser parser;
    about.setupCommandLine(&parser);
    parser.addOption({u"run"_s, i18n("Launch a program by its id, without a window."), u"id"_s});
    parser.addOption({u"adopt"_s, i18n("Adopt a game from this archive (zip, rar, 7z, tar)."), u"archive"_s});
    parser.addPositionalArgument(u"installer"_s, i18n("A Windows installer to run in a new prefix."), u"[installer]"_s);
    parser.process(app);
    about.processCommandLine(&parser);
    settleAppImage(argc, argv);

    auto *window = new MainWindow;
    if (deck) {
        window->showMaximized();
    } else {
        window->show();
    }
    window->ensurePrefixesDir();
    if (parser.isSet(u"adopt"_s)) { // Dolphin's "Adopt with gelaunch" action
        const QString archive = QFileInfo(parser.value(u"adopt"_s)).absoluteFilePath();
        QTimer::singleShot(0, window, [window, archive] {
            window->adopt(archive);
        });
    } else if (!parser.positionalArguments().isEmpty()) {
        const QString installer = QFileInfo(parser.positionalArguments().constFirst()).absoluteFilePath();
        QTimer::singleShot(0, window, [window, installer] {
            window->install(installer);
        });
    }
    return app.exec();
}
