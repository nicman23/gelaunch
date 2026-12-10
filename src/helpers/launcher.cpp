// SPDX-FileCopyrightText: 2026 gelaunch contributors

#include "launcher.h"
#include "icons.h"
#include "reshade.h"

#include <KConfigGroup>
#include <KLocalizedString>
#include <KSharedConfig>

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>

#include <cstdio>
#include <unistd.h>
#include <vector>

using namespace Qt::StringLiterals;

namespace
{
// Runs as: bash -c <script> install <proton dir> <release folder>, after <folder>.tar.gz and <folder>.sha512sum
// were downloaded into <proton dir>.
const auto installScript =
    uR"SH(set -euo pipefail
cd "$1"
sha512sum -c "$2.sha512sum"
tar -xzf "$2.tar.gz"
rm "$2.tar.gz" "$2.sha512sum"
test -x "$2/proton"
ln -sfn "$2" current
for d in GE-Proton*/; do [ "${d%/}" = "$2" ] || rm -rf "$d"; done
)SH"_s;

enum class GpuVendor {
    Amd,
    Nvidia,
};

bool hasGpu(GpuVendor vendor)
{
    static const QSet<QByteArray> vendors = [] {
        QSet<QByteArray> ids;
        const QStringList cards = QDir(u"/sys/class/drm"_s).entryList({u"card?"_s, u"card??"_s}, QDir::Dirs | QDir::System);
        for (const QString &card : cards) {
            QFile file(u"/sys/class/drm/"_s + card + u"/device/vendor"_s);
            if (file.open(QIODevice::ReadOnly)) {
                ids << file.readAll().trimmed();
            }
        }
        return ids;
    }();
    return vendors.contains(vendor == GpuVendor::Amd ? QByteArrayLiteral("0x1002") : QByteArrayLiteral("0x10de"));
}

bool gamescope()
{
    return qEnvironmentVariableIsSet("GAMESCOPE_WAYLAND_DISPLAY") || qEnvironmentVariable("XDG_CURRENT_DESKTOP") == u"gamescope"_s;
}

// KEY=value lines into env; # comments and lines without = are ignored.
void addEnvironment(QMap<QString, QString> &env, const QStringList &lines)
{
    for (const QString &entry : lines) {
        const qsizetype eq = entry.indexOf(u'=');
        if (eq > 0 && !entry.startsWith(u'#')) {
            env.insert(entry.left(eq).trimmed(), entry.mid(eq + 1));
        }
    }
}

QString installsFile()
{
    return Launcher::dataDir() + u"/installs.json"_s;
}
}

namespace Launcher
{

QString dataDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + u"/gelaunch"_s;
}

QString protonDir()
{
    return dataDir() + u"/proton/current"_s;
}

QString executable()
{
    // In an AppImage, applicationFilePath() is inside a mount that changes every run.
    return qEnvironmentVariable("APPIMAGE", QCoreApplication::applicationFilePath());
}

QString protonVersion()
{
    return QFileInfo(QFile::symLinkTarget(protonDir())).fileName();
}

QString desktopFilePath(const QString &id)
{
    return QStandardPaths::writableLocation(QStandardPaths::ApplicationsLocation) + u"/gelaunch-"_s + id + u".desktop"_s;
}

QString slug(const QString &text)
{
    static const QRegularExpression unsafe(u"[^A-Za-z0-9_.-]+"_s);
    QString out = QString(text).replace(unsafe, u"_"_s);
    while (out.startsWith(u'_')) {
        out.remove(0, 1);
    }
    while (out.endsWith(u'_')) {
        out.chop(1);
    }
    return out.isEmpty() ? u"game"_s : out;
}

QString uniqueName(const QString &base, const std::function<bool(const QString &)> &taken)
{
    QString name = base;
    for (int n = 2; taken(name); ++n) {
        name = base + u'-' + QString::number(n);
    }
    return name;
}

QString programExe(const QString &prefix, const QString &target)
{
    return target.endsWith(u".lnk"_s, Qt::CaseInsensitive) ? Icons::shortcutTarget(prefix, target) : target;
}

QString shellQuote(const QString &text)
{
    static const QRegularExpression safe(u"^[\\w@%+=:,./-]+$"_s);
    if (safe.match(text).hasMatch()) {
        return text;
    }
    return u"'"_s + QString(text).replace(u"'"_s, u"'\\''"_s) + u"'"_s;
}

namespace
{
bool isGeneric(const QString &word)
{
    static const QRegularExpression generic(
        u"^(setup|install|installer|autorun|launcher|launch|start|run|game|games|gog|galaxy|offline|x64|x86|amd64|win|win32|win64|windows|"
        u"\\d+bit|bit|en|eng|english|multi\\d*|multilang|final|full|portable|repack|update|patch|hotfix|build|version|release|gold|retail|"
        u"digital|steam|rip|iso|(cd|dvd|disc|disk|part)\\d*|copy|downloads?|desktop|documents|tmp|temp|bin|binaries|v\\d+|\\d{5,}|-+)$"_s,
        QRegularExpression::CaseInsensitiveOption);
    return generic.match(word).hasMatch();
}

QString cleanName(QString text)
{
    static const QRegularExpression brackets(u"[(\\[{][^)\\]}]*[)\\]}]"_s); // (64bit) (12345) [GOG]
    static const QRegularExpression version(u"(?<![A-Za-z])v?\\d+(\\.\\d+)+[a-z]?"_s); // 1.32, v2.6.6.0
    static const QRegularExpression camelCase(u"(?<=[a-z])(?=[A-Z])"_s); // BaldursGateSetup
    static const QRegularExpression separators(u"[\\s_.]+"_s);
    text.remove(brackets).remove(version).replace(camelCase, u" "_s);
    QStringList words;
    const QStringList parts = text.split(separators, Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        if (!isGeneric(part)) {
            words << part;
        }
    }
    QString name = words.join(u' ');
    if (name == name.toLower()) { // the_witcher_3 -> The Witcher 3
        for (QString &word : words) {
            word[0] = word[0].toUpper();
        }
        name = words.join(u' ');
    }
    return name;
}
}

QString guessName(const QString &exePath)
{
    const QFileInfo info(exePath);
    QString name = cleanName(info.completeBaseName());
    for (QDir dir = info.absoluteDir(); name.isEmpty() && !dir.isRoot() && dir != QDir::home(); dir.cdUp()) {
        name = cleanName(dir.dirName());
    }
    return name.isEmpty() ? u"Game"_s : name;
}

QStringList globalEnvironment()
{
    // GE-Proton: native Wayland (not under Gamescope) gives automatic per-monitor HDR; upscaler upgrades need the matching GPU.
    QStringList defaults;
    if (!gamescope()) {
        defaults << u"PROTON_ENABLE_WAYLAND=1"_s;
    }
    if (hasGpu(GpuVendor::Amd)) {
        defaults << u"PROTON_FSR4_UPGRADE=1"_s;
    }
    if (hasGpu(GpuVendor::Nvidia)) {
        defaults << u"PROTON_DLSS_UPGRADE=1"_s;
    }
    return KSharedConfig::openConfig()->group(u"General"_s).readEntry(u"Environment"_s, defaults);
}

void setGlobalEnvironment(const QStringList &lines)
{
    KConfigGroup group = KSharedConfig::openConfig()->group(u"General"_s);
    group.writeEntry(u"Environment"_s, lines);
    group.sync();
}

QString prefixesDir()
{
    return KSharedConfig::openConfig()->group(u"General"_s).readEntry(u"PrefixesDir"_s, QString());
}

void setPrefixesDir(const QString &dir)
{
    KConfigGroup group = KSharedConfig::openConfig()->group(u"General"_s);
    group.writeEntry(u"PrefixesDir"_s, dir);
    group.sync();
}

QString defaultPrefixesDir()
{
    return dataDir() + u"/prefixes"_s;
}

const QList<Option> &options()
{
    using Kind = Option::Kind;
    auto numbers = [](const QStringList &values) {
        QList<Option::Value> out;
        for (const QString &value : values) {
            out << Option::Value{value, value};
        }
        return out;
    };
    const QString overlay = i18n("Performance Overlay");
    const QString performance = i18n("Performance");
    const QString upscalers = i18n("Upscaler Upgrades");
    const QString postProcessing = i18n("Post-processing");
    const QString troubleshooting = i18n("Troubleshooting");
    static const QList<Option> list{
        {u"mangohud"_s, overlay, i18n("MangoHud"), Kind::Toggle, {u"MANGOHUD"_s}},
        {u"dxvk_hud"_s,
         overlay,
         i18n("DXVK HUD"),
         Kind::Choice,
         {u"DXVK_HUD"_s},
         {},
         {{i18n("Off"), u"0"_s},
          {i18n("FPS"), u"fps"_s},
          {i18n("FPS and frame times"), u"fps,frametimes"_s},
          {i18n("FPS, frame times, GPU load and memory"), u"fps,frametimes,gpuload,memory"_s},
          {i18n("Everything"), u"full"_s}}},
        {u"fsr4_hud"_s, overlay, i18n("FSR indicator"), Kind::Toggle, {u"PROTON_FSR4_INDICATOR"_s}, {}, {}, Option::Requirement::AmdGpu},
        {u"dlss_hud"_s, overlay, i18n("DLSS indicator"), Kind::Toggle, {u"PROTON_DLSS_INDICATOR"_s}, {}, {}, Option::Requirement::NvidiaGpu},
        {u"gamemode"_s, performance, i18n("GameMode"), Kind::Toggle, {}, u"gamemoderun"_s},
        {u"low_latency"_s, performance, i18n("Low latency layer"), Kind::Toggle, {u"LOW_LATENCY_LAYER"_s}},
        {u"fps_limit"_s,
         performance,
         i18n("FPS limit"),
         Kind::Choice,
         {u"DXVK_FRAME_RATE"_s, u"VKD3D_FRAME_RATE"_s},
         {},
         QList<Option::Value>{{i18n("Unlimited"), u"0"_s}} + numbers({u"30"_s, u"40"_s, u"45"_s, u"60"_s, u"90"_s, u"120"_s, u"144"_s, u"165"_s})},
        {u"wine_fsr"_s, performance, i18n("FSR 1 upscaling below native resolution"), Kind::Toggle, {u"WINE_FULLSCREEN_FSR"_s}},
        {u"wine_fsr_strength"_s,
         performance,
         i18n("FSR 1 sharpening (0 = sharpest)"),
         Kind::Choice,
         {u"WINE_FULLSCREEN_FSR_STRENGTH"_s},
         {},
         numbers({u"0"_s, u"1"_s, u"2"_s, u"3"_s, u"4"_s, u"5"_s}),
         Option::Requirement::None,
         u"2"_s}, // GE-Proton's default
        {u"fsr4"_s, upscalers, i18n("FSR 4 (AMD)"), Kind::Toggle, {u"PROTON_FSR4_UPGRADE"_s}, {}, {}, Option::Requirement::AmdGpu},
        {u"dlss"_s, upscalers, i18n("DLSS (NVIDIA)"), Kind::Toggle, {u"PROTON_DLSS_UPGRADE"_s}, {}, {}, Option::Requirement::NvidiaGpu},
        {u"xess"_s, upscalers, i18n("XeSS"), Kind::Toggle, {u"PROTON_XESS_UPGRADE"_s}},
        {u"optiscaler"_s, upscalers, i18n("OptiScaler (Insert opens its menu)"), Kind::Toggle, {u"PROTON_USE_OPTISCALER"_s}},
        {u"streamline"_s,
         upscalers,
         i18n("Streamline (DLSS frame generation)"),
         Kind::Toggle,
         {u"PROTON_STREAMLINE_UPGRADE"_s},
         {},
         {},
         Option::Requirement::NvidiaGpu},
        {u"reshade"_s, // handled by ReShade::apply(); the dialog relabels "auto" with the detected API
         postProcessing,
         i18n("ReShade (Home opens its menu)"),
         Kind::Choice,
         {},
         {},
         {{i18n("Off"), u"off"_s},
          {i18n("Detected API"), u"auto"_s},
          {ReShade::label(ReShade::Api::D3D9), u"d3d9"_s},
          {ReShade::label(ReShade::Api::Dxgi), u"dxgi"_s},
          {ReShade::label(ReShade::Api::OpenGL), u"opengl32"_s}},
         Option::Requirement::None,
         u"off"_s},
        {u"log"_s, troubleshooting, i18n("Write a Proton log to ~/steam-*.log"), Kind::Toggle, {u"PROTON_LOG"_s}},
    };
    return list;
}

QString unmetRequirement(const Option &option)
{
    switch (option.requirement) {
    case Option::Requirement::None:
        break;
    case Option::Requirement::AmdGpu:
        return hasGpu(GpuVendor::Amd) ? QString() : i18n("needs an AMD GPU");
    case Option::Requirement::NvidiaGpu:
        return hasGpu(GpuVendor::Nvidia) ? QString() : i18n("needs an NVIDIA GPU");
    }
    if (!option.wrapper.isEmpty() && QStandardPaths::findExecutable(option.wrapper).isEmpty()) {
        return i18n("%1 is not installed", option.wrapper);
    }
    return {};
}

QString effectiveDefault(const Option &option, const QStringList &installEnvironment)
{
    QMap<QString, QString> env;
    addEnvironment(env, globalEnvironment());
    addEnvironment(env, installEnvironment);
    const QString value = option.variables.isEmpty() ? QString() : env.value(option.variables.first());
    if (value.isEmpty()) {
        return option.defaultValue;
    }
    if (option.kind == Option::Kind::Toggle) {
        return value == u"0"_s ? u"0"_s : u"1"_s;
    }
    const bool known = std::any_of(option.choices.cbegin(), option.choices.cend(), [&value](const Option::Value &choice) {
        return choice.value == value;
    });
    return known ? value : option.defaultValue;
}

Settings effectiveSettings(const QStringList &installEnvironment, const QMap<QString, QString> &enhancements)
{
    Settings settings;
    QStringList enhancementEnv;
    for (const Option &option : options()) {
        const QString value = enhancements.value(option.key);
        if (value.isEmpty() || !unmetRequirement(option).isEmpty()) {
            continue; // default, or not usable here
        }
        for (const QString &variable : option.variables) {
            enhancementEnv << variable + u'=' + value;
        }
        if (!option.wrapper.isEmpty() && value == u"1"_s) {
            settings.wrappers << option.wrapper;
        }
    }
    for (const QStringList &lines : {globalEnvironment(), installEnvironment, enhancementEnv}) {
        addEnvironment(settings.env, lines);
    }
    // protonfixes needs a game id; without one it takes digits from the prefix path and crashes when there are none.
    if (!settings.env.contains(u"UMU_ID"_s) && !qEnvironmentVariableIsSet("UMU_ID")) {
        settings.env.insert(u"UMU_ID"_s, u"umu-0"_s);
    }
    return settings;
}

Command protonCommand(const QString &prefix,
                      const QString &target,
                      const QString &launchOptions,
                      const QStringList &environment,
                      const QMap<QString, QString> &enhancements)
{
    // waitforexitandrun, like Steam and umu: GE-Proton only runs protonfixes and the upscaler setup
    // (FSR4/DLSS/XeSS/OptiScaler) with this verb. It waits for anything else in the prefix to exit first.
    QStringList proton{protonDir() + u"/proton"_s, u"waitforexitandrun"_s};
    QString workingDirectory;
    if (target.endsWith(u".lnk"_s, Qt::CaseInsensitive)) {
        proton << u"start.exe"_s << u"/wait"_s << u"/unix"_s; // wine resolves the shortcut itself
    } else if (target.contains(u'/')) {
        workingDirectory = QFileInfo(target).absolutePath(); // games expect their own folder as cwd
    }
    proton << target;

    QStringList quoted;
    for (const QString &part : std::as_const(proton)) {
        quoted << shellQuote(part);
    }
    // Like Steam: %command% is the game; options without it are appended as arguments.
    QString line = launchOptions.trimmed();
    if (!line.contains(u"%command%"_s)) {
        line = QString(u"%command% "_s + line).trimmed();
    }
    const Settings settings = effectiveSettings(environment, enhancements);
    for (const QString &wrapper : settings.wrappers) {
        quoted.prepend(shellQuote(wrapper));
    }
    line.replace(u"%command%"_s, quoted.join(u' '));

    QMap<QString, QString> env = settings.env;
    if (const QString reshade = ReShade::apply(prefix, target, enhancements.value(u"reshade"_s)); !reshade.isEmpty()) {
        const QString overrides = env.value(u"WINEDLLOVERRIDES"_s, qEnvironmentVariable("WINEDLLOVERRIDES"));
        env.insert(u"WINEDLLOVERRIDES"_s, overrides.isEmpty() ? reshade : overrides + u';' + reshade);
    }
    env.insert(u"STEAM_COMPAT_DATA_PATH"_s, prefix);
    env.insert(u"STEAM_COMPAT_CLIENT_INSTALL_PATH"_s, dataDir());
    return Command{u"sh"_s, {u"-c"_s, line}, env, workingDirectory};
}

void prepareInstallerDrives(const QString &prefix)
{
    static const QRegularExpression driveLetter(u"^([a-z]):{1,2}$"_s); // "u:" and raw devices like "u::"
    const QDir dosdevices(prefix + u"/pfx/dosdevices"_s);
    const QFileInfoList entries = dosdevices.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::System);
    for (const QFileInfo &entry : entries) {
        const auto match = driveLetter.match(entry.fileName());
        if (match.hasMatch() && match.captured(1) != u"a"_s && match.captured(1) != u"c"_s) {
            QFile::remove(entry.filePath());
        }
    }
    const QString a = dosdevices.filePath(u"a:"_s);
    if (QFile::symLinkTarget(a) != u"/"_s) {
        QFile::remove(a);
        QFile::link(u"/"_s, a);
    }
}

Command installerCommand(const QString &prefix, const QString &exe, const QStringList &environment)
{
    QMap<QString, QString> env;
    addEnvironment(env, globalEnvironment());
    addEnvironment(env, environment);
    // Repack installers ship unarc.dll and ISDone.dll: always use their own copies.
    // The DirectX redistributable is never started (DXVK/VKD3D-Proton provide DirectX): a disabled exe fails to launch.
    const QString overrides = env.value(u"WINEDLLOVERRIDES"_s, qEnvironmentVariable("WINEDLLOVERRIDES"));
    env.insert(u"WINEDLLOVERRIDES"_s, (overrides.isEmpty() ? QString() : overrides + u';') + u"unarc=n,b;isdone=n,b;dxsetup.exe=d;dxwebsetup.exe=d"_s);
    env.insert(u"WINEPREFIX"_s, prefix + u"/pfx"_s);
    return Command{protonDir() + u"/files/bin/wine"_s, {exe}, env, QFileInfo(exe).absolutePath()};
}

QString gogUmuId(const QString &prefix)
{
    QString gogId;
    QDirIterator it(prefix + u"/pfx/drive_c"_s, {u"goggame-*.info"_s}, QDir::Files, QDirIterator::Subdirectories);
    while (gogId.isEmpty() && it.hasNext()) {
        const QString name = QFileInfo(it.next()).completeBaseName(); // goggame-1207658883
        gogId = name.mid(name.indexOf(u'-') + 1);
    }
    QFile database(protonDir() + u"/protonfixes/umu-database.csv"_s);
    if (gogId.isEmpty() || !database.open(QIODevice::ReadOnly)) {
        return {};
    }
    // TITLE,STORE,CODENAME,UMU_ID,…; titles may be quoted and contain commas.
    while (!database.atEnd()) {
        const QString line = QString::fromUtf8(database.readLine()).trimmed();
        QStringList fields{QString()};
        bool quoted = false;
        for (const QChar c : line) {
            if (c == u'"') {
                quoted = !quoted;
            } else if (c == u',' && !quoted) {
                fields << QString();
            } else {
                fields.last() += c;
            }
        }
        if (fields.size() > 3 && fields.at(1) == u"gog"_s && fields.at(2) == gogId) {
            return fields.at(3);
        }
    }
    return {};
}

QStringList missingTools(const QStringList &tools)
{
    QStringList missing;
    for (const QString &tool : tools) {
        const QStringList any = tool.split(u'|');
        if (std::all_of(any.cbegin(), any.cend(), [](const QString &name) {
                return QStandardPaths::findExecutable(name).isEmpty();
            })) {
            missing << any.join(i18n(" or "));
        }
    }
    return missing;
}

Command winetricksCommand(const QString &prefix)
{
    const QString bin = protonDir() + u"/files/bin/"_s;
    return Command{protonDir() + u"/protonfixes/winetricks"_s,
                   {},
                   {{u"WINEPREFIX"_s, prefix + u"/pfx"_s},
                    {u"WINE"_s, bin + u"wine"_s},
                    {u"WINELOADER"_s, bin + u"wine"_s},
                    {u"WINESERVER"_s, bin + u"wineserver"_s},
                    {u"WINETRICKS_LATEST_VERSION_CHECK"_s, u"disabled"_s},
                    {u"LD_PRELOAD"_s, QString()}},
                   {}};
}

Command extractCommand(const QString &archive, const QString &destination)
{
    return Command{u"7z"_s, {u"x"_s, u"-y"_s, u"-bso0"_s, u"-bsp0"_s, u"-o"_s + destination, archive}, {}, {}};
}

QUrl protonReleaseApi()
{
    return QUrl(u"https://api.github.com/repos/GloriousEggroll/proton-ge-custom/releases/latest"_s);
}

std::optional<ProtonRelease> protonRelease(const QByteArray &json)
{
    ProtonRelease release;
    const QJsonArray assets = QJsonDocument::fromJson(json).object().value(u"assets").toArray();
    for (const QJsonValue &asset : assets) {
        const QUrl url(asset.toObject().value(u"browser_download_url").toString());
        const QString name = url.fileName();
        if (name.contains(u"aarch64"_s)) {
            continue;
        }
        if (name.endsWith(u".tar.gz"_s)) {
            release.tarball = url;
            release.folder = name.chopped(7);
        } else if (name.endsWith(u".sha512sum"_s)) {
            release.checksum = url;
        }
    }
    if (release.folder.isEmpty() || !release.checksum.isValid()) {
        return std::nullopt;
    }
    return release;
}

Command protonInstallCommand(const QString &folder)
{
    return Command{u"bash"_s, {u"-c"_s, installScript, u"install"_s, dataDir() + u"/proton"_s, folder}, {}, {}};
}

QList<Install> load()
{
    QFile file(installsFile());
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    QList<Install> installs;
    const QJsonArray array = QJsonDocument::fromJson(file.readAll()).array();
    for (const QJsonValue &installValue : array) {
        const QJsonObject object = installValue.toObject();
        Install install{object[u"name"].toString(), object[u"prefix"].toString(), {}, {}};
        const QJsonArray environment = object[u"environment"].toArray();
        for (const QJsonValue &line : environment) {
            install.environment << line.toString();
        }
        const QJsonArray apps = object[u"apps"].toArray();
        for (const QJsonValue &appValue : apps) {
            const QJsonObject app = appValue.toObject();
            QMap<QString, QString> chosen;
            const QJsonObject enhancementObject = app[u"enhancements"].toObject();
            for (auto it = enhancementObject.constBegin(); it != enhancementObject.constEnd(); ++it) {
                chosen.insert(it.key(), it.value().toString());
            }
            install.apps << App{app[u"name"].toString(),
                                app[u"target"].toString(),
                                app[u"id"].toString(),
                                app[u"options"].toString(),
                                chosen,
                                app[u"amethyst"].toString()};
        }
        installs << install;
    }
    return installs;
}

namespace
{
QVariantMap toVariantMap(const QMap<QString, QString> &map)
{
    QVariantMap out;
    for (auto it = map.cbegin(); it != map.cend(); ++it) {
        out.insert(it.key(), it.value());
    }
    return out;
}
}

bool save(const QList<Install> &installs)
{
    QJsonArray array;
    for (const Install &install : installs) {
        QJsonArray apps;
        for (const App &app : install.apps) {
            QJsonObject object{{u"name"_s, app.name},
                               {u"target"_s, app.target},
                               {u"id"_s, app.id},
                               {u"options"_s, app.options},
                               {u"enhancements"_s, QJsonObject::fromVariantMap(toVariantMap(app.enhancements))}};
            if (!app.amethystGame.isEmpty()) {
                object.insert(u"amethyst"_s, app.amethystGame);
            }
            apps << object;
        }
        array << QJsonObject{{u"name"_s, install.name},
                             {u"prefix"_s, install.prefix},
                             {u"environment"_s, QJsonArray::fromStringList(install.environment)},
                             {u"apps"_s, apps}};
    }
    QDir().mkpath(dataDir());
    QSaveFile file(installsFile());
    return file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(array).toJson()) >= 0 && file.commit();
}

bool writeDesktopFile(const App &app, const QString &installName, const QString &executable)
{
    // Desktop Entry Exec quoting: inside "...", escape " ` $ \ with a backslash, then escape backslashes again.
    QString exec;
    for (const QChar c : executable) {
        if (c == u'\\') {
            exec += u"\\\\\\\\"_s;
        } else {
            if (c == u'"' || c == u'`' || c == u'$') {
                exec += u"\\\\"_s;
            }
            exec += c;
        }
    }
    const QString path = desktopFilePath(app.id);
    QDir().mkpath(QFileInfo(path).absolutePath());
    const QString text = u"[Desktop Entry]\nType=Application\nName="_s + QString(app.name).remove(u'\n') + u"\nComment="_s + QString(installName).remove(u'\n')
        + u" (gelaunch, GE-Proton)\nExec=\""_s + exec + u"\" --run "_s + app.id + u"\nIcon="_s
        + (QFile::exists(Icons::path(app.id)) ? Icons::path(app.id) : u"application-x-ms-dos-executable"_s) + u"\nCategories=Game;\n"_s;
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(text.toUtf8()) >= 0 && file.commit();
}

QString gamesDir()
{
    return dataDir() + u"/games"_s;
}

// The folder a game is installed in: C:\<top>\<game>\… where <top> is Program Files, Program Files (x86),
// GOG Games, Games…; per-user installs live in users\<user>\AppData\Local\Programs\<game> (or Local, Roaming).
QString gameFolder(const QString &prefix, const QString &exe)
{
    const QString driveC = QFileInfo(prefix + u"/pfx/drive_c"_s).canonicalFilePath();
    const QString path = QFileInfo(exe).canonicalFilePath();
    if (driveC.isEmpty() || !path.startsWith(driveC + u'/')) {
        return QFileInfo(path).absolutePath(); // a program outside the prefix: its own folder
    }
    const QStringList parts = path.mid(driveC.size() + 1).split(u'/');
    qsizetype depth = 2;
    if (parts.size() > 4 && parts.at(0) == u"users"_s && parts.at(2) == u"AppData"_s) {
        depth = parts.at(3) == u"Local"_s && parts.at(4) == u"Programs"_s ? 6 : 5;
    }
    depth = std::min(depth, parts.size() - 1); // never the exe itself
    QString folder = driveC + u'/' + parts.mid(0, depth).join(u'/');
    // Wrapper folders (C:\Games\GOG Games\Foobar, C:\Program Files\Vendor\Foobar): while a folder holds only the next
    // folder towards the exe, go into it, but never into a generic one like bin or x64.
    for (qsizetype next = depth; next < parts.size() - 1; ++next) {
        const QStringList entries = QDir(folder).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
        if (entries.size() != 1 || entries.first() != parts.at(next) || isGeneric(parts.at(next))) {
            break;
        }
        folder += u'/' + parts.at(next);
    }
    return folder;
}

void syncGameLinks(const QList<Install> &installs)
{
    QDir dir(gamesDir());
    dir.mkpath(u"."_s);
    const QFileInfoList entries = dir.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::System);
    for (const QFileInfo &entry : entries) {
        if (entry.isSymLink()) { // only the links are ours
            QFile::remove(entry.filePath());
        }
    }
    QMap<QString, QString> links; // name -> folder
    for (const Install &install : installs) {
        for (const App &app : install.apps) {
            const QString exe = programExe(install.prefix, app.target);
            if (exe.isEmpty() || !QFileInfo::exists(exe)) {
                continue;
            }
            const QString folder = gameFolder(install.prefix, exe);
            if (folder.isEmpty() || links.values().contains(folder)) {
                continue; // several shortcuts into one game
            }
            QString name = QFileInfo(folder).fileName();
            for (int n = 2; links.contains(name) || (QFileInfo::exists(dir.filePath(name)) && !QFileInfo(dir.filePath(name)).isSymLink()); ++n) {
                name = QFileInfo(folder).fileName() + u" ("_s + install.name + (n > 2 ? u' ' + QString::number(n - 1) : QString()) + u')';
            }
            links.insert(name, folder);
        }
    }
    for (auto it = links.cbegin(); it != links.cend(); ++it) {
        QFile::link(it.value(), dir.filePath(it.key()));
    }
}

int runHeadless(const QString &id)
{
    const QList<Install> installs = load();
    for (const Install &install : installs) {
        for (const App &app : install.apps) {
            if (app.id != id) {
                continue;
            }
            const Command command = protonCommand(install.prefix, app.target, app.options, install.environment, app.enhancements);
            for (auto it = command.env.cbegin(); it != command.env.cend(); ++it) {
                qputenv(qPrintable(it.key()), it.value().toLocal8Bit());
            }
            if (!command.workingDirectory.isEmpty() && chdir(QFile::encodeName(command.workingDirectory).constData()) != 0) {
                std::perror("gelaunch: chdir");
                return 1;
            }
            std::vector<QByteArray> storage{QFile::encodeName(command.program)};
            for (const QString &arg : command.args) {
                storage.push_back(arg.toLocal8Bit());
            }
            std::vector<char *> argv;
            for (QByteArray &arg : storage) {
                argv.push_back(arg.data());
            }
            argv.push_back(nullptr);
            execvp(argv[0], argv.data());
            std::perror("gelaunch: exec");
            return 127;
        }
    }
    std::fprintf(stderr, "gelaunch: no app with id %s\n", qPrintable(id));
    return 2;
}

}
