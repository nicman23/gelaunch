// SPDX-FileCopyrightText: 2026 gelaunch contributors
// Data model and command building, shared by the window and `gelaunch --run`. Qt Core only.

#pragma once

#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <functional>
#include <optional>

namespace Launcher
{

struct App {
    QString name;
    QString target; ///< a .lnk (opened by wine's start.exe) or an .exe
    QString id; ///< for `gelaunch --run <id>` and the .desktop file name
    QString options; ///< Steam-style launch options, e.g. "VAR=1 %command% -arg"
    QMap<QString, QString> enhancements; ///< Option::key -> chosen value; absent = default
    QString amethystGame; ///< Amethyst game id when added to Amethyst Mod Manager, else empty
};

/// A typed per-app option from GE-Proton's README (plus MangoHud and GameMode).
struct Option {
    enum class Kind {
        Toggle, ///< default / on ("1") / off ("0")
        Choice, ///< default or one of choices
    };
    struct Value {
        QString label;
        QString value;
    };
    QString key;
    QString section; ///< heading in the dialog
    QString label;
    Kind kind;
    QStringList variables; ///< all set to the chosen value
    QString wrapper = {}; ///< Toggle only: program run in front of proton when on, e.g. gamemoderun
    QList<Value> choices = {}; ///< Choice only
    enum class Requirement {
        None,
        AmdGpu,
        NvidiaGpu,
    } requirement = Requirement::None;
    QString defaultValue = QStringLiteral("0"); ///< what applies when neither it nor the environment sets it
};
const QList<Option> &options();
/// Why an option can't be used on this machine (e.g. "needs an NVIDIA GPU"); empty if it can.
QString unmetRequirement(const Option &option);
/// The value an option has when the app doesn't set it: from the global and install environment, else Option::defaultValue.
QString effectiveDefault(const Option &option, const QStringList &installEnvironment);

struct Install {
    QString name;
    QString prefix; ///< STEAM_COMPAT_DATA_PATH; the wine prefix is <prefix>/pfx
    QList<App> apps;
    QStringList environment; ///< KEY=value lines for this prefix, applied after the global ones
};

struct Command {
    QString program;
    QStringList args;
    QMap<QString, QString> env;
    QString workingDirectory;
};

QString dataDir(); ///< $XDG_DATA_HOME/gelaunch (QStandardPaths::GenericDataLocation)
QString protonDir(); ///< <dataDir>/proton/current, a symlink to the newest GE-Proton
QString executable(); ///< what shortcuts run: the AppImage file, else this program
QString protonVersion(); ///< e.g. "GE-Proton11-17-x86_64", empty if none is installed
QString desktopFilePath(const QString &id);

/// KEY=value lines applied to every proton run, stored in $XDG_CONFIG_HOME/gelaunchrc.
/// Until edited: PROTON_ENABLE_WAYLAND=1 outside Gamescope (native Wayland, automatic HDR),
/// plus PROTON_FSR4_UPGRADE=1 with an AMD GPU and PROTON_DLSS_UPGRADE=1 with an NVIDIA GPU.
QStringList globalEnvironment();
void setGlobalEnvironment(const QStringList &lines);

/// Where new prefixes go; empty until chosen (first launch). Stored in gelaunchrc.
QString prefixesDir();
void setPrefixesDir(const QString &dir);
QString defaultPrefixesDir(); ///< <dataDir>/prefixes

QString slug(const QString &text);
/// base, else base-2, base-3, … : the first that taken() rejects.
QString uniqueName(const QString &base, const std::function<bool(const QString &)> &taken);
/// The exe a program runs: a .lnk's target (resolved inside the prefix), otherwise target itself.
QString programExe(const QString &prefix, const QString &target);
QString shellQuote(const QString &text);
/// A name for an installer: its file name without words like "setup" and versions, else its folder's name.
QString guessName(const QString &exePath);

/// `proton waitforexitandrun <target>` for a prefix, wrapped in sh -c with Steam-style launch options.
/// What a program runs with, before its launch options: environment (global, the install's, then the
/// app's enhancements; later wins, UMU_ID defaults to umu-0) and wrapper programs such as gamemoderun.
struct Settings {
    QMap<QString, QString> env;
    QStringList wrappers;
};
Settings effectiveSettings(const QStringList &installEnvironment, const QMap<QString, QString> &enhancements);

/// Environment order: global, the install's, the app's enhancements, then the launch options (later wins).
Command protonCommand(const QString &prefix,
                      const QString &target,
                      const QString &launchOptions = {},
                      const QStringList &environment = {},
                      const QMap<QString, QString> &enhancements = {});
/// Installers: leave only C: and A: (mapped to /) in the prefix's dosdevices. Call after the prefix exists.
void prepareInstallerDrives(const QString &prefix);
/// Runs an installer with GE-Proton's wine directly (Proton's launcher would add Z: and the mount drives back),
/// with the global and install environment, unarc/isdone as native,builtin and the DirectX redistributable disabled.
Command installerCommand(const QString &prefix, const QString &exe, const QStringList &environment);
/// umu id of a GOG game in the prefix (its goggame-<id>.info looked up in GE-Proton's umu database), or empty.
/// As UMU_ID it makes protonfixes apply that game's fixes (vcrun, dotnet, …) instead of only the defaults.
QString gogUmuId(const QString &prefix);
/// GE-Proton's bundled winetricks (its own window), against Proton's wine with the prefix selected.
Command winetricksCommand(const QString &prefix);
/// The tools not found in PATH; "a|b" means either one will do (reported as "a or b").
QStringList missingTools(const QStringList &tools);
/// Extracts an archive (zip, rar, 7z, tar.*, self-extracting .exe) into destination with 7-Zip.
Command extractCommand(const QString &archive, const QString &destination);
/// GitHub's description of the latest GE-Proton release (JSON).
QUrl protonReleaseApi();
/// The x86_64 build in a release: its folder name (e.g. GE-Proton11-17-x86_64), tarball and sha512 file.
struct ProtonRelease {
    QString folder;
    QUrl tarball;
    QUrl checksum;
};
std::optional<ProtonRelease> protonRelease(const QByteArray &json);
/// After <proton dir>/<folder>.tar.gz and <folder>.sha512sum are downloaded: verify, unpack, make it current and
/// remove older versions.
Command protonInstallCommand(const QString &folder);

QList<Install> load();
bool save(const QList<Install> &installs);
bool writeDesktopFile(const App &app, const QString &installName, const QString &executable);

/// <dataDir>/games: one symlink per game, to its install folder.
QString gamesDir();
/// The folder a game is installed in (C:\\<top>\\<game>, skipping wrapper folders), from its exe.
QString gameFolder(const QString &prefix, const QString &exe);
/// Rebuilds gamesDir()'s symlinks (other files there are left alone).
void syncGameLinks(const QList<Install> &installs);

int runHeadless(const QString &id); ///< execs the app's command; returns only on error

}
