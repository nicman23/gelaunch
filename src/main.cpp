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
#include <QFileInfo>
#include <QIcon>
#include <QModelIndex>
#include <QTimer>

using namespace Qt::StringLiterals;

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

    KAboutData about(u"gelaunch"_s, i18n("gelaunch"), u"1.0.3"_s, i18n("Install and run Windows games with the latest GE-Proton"), KAboutLicense::Unknown);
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
