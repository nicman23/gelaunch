// SPDX-FileCopyrightText: 2026 gelaunch contributors

#pragma once

#include "dialogs.h"
#include "helpers/launcher.h"

#include <KXmlGuiWindow>

#include <functional>
#include <optional>

class QProcess;
class QTreeWidget;

class MainWindow : public KXmlGuiWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);

    /// Runs an installer in a new prefix, then offers its shortcuts. An empty path asks for a file.
    void install(const QString &installer = {});
    /// A game from an archive instead of an installer; an empty path asks for one.
    void adopt(const QString &archive = {});
    /// First launch: ask where prefixes should go (defaults to Launcher::defaultPrefixesDir()).
    void ensurePrefixesDir();
    void changePrefixesDir();

protected:
    bool queryClose() override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    struct Selection {
        int install;
        int app; ///< -1 for the install row itself
        bool single = false; ///< a one-program install: its row is both the program and the prefix
    };

    void setupActions();
    void refresh();
    void store();
    void updateActions();
    void updateTitle();
    std::optional<Selection> selection() const;
    Launcher::Install *findInstall(const QString &prefix);
    QString newPrefix(const QString &name);
    QString newId(const QString &prefix, const QString &name) const;
    QString pickProgram(const QString &title, const QString &startDir);

    enum class Output {
        Terminal, ///< pass through to gelaunch's own stdout/stderr
        Background, ///< progress in the status bar; failureMessage and the output are shown if it fails
    };
    void spawn(const Launcher::Command &command, Output output, std::function<void(int)> done = {}, const QString &failureMessage = {});
    /// Downloads with KIO: progress in the status bar and Plasma's notifications. On failure shows failureMessage
    /// with KIO's error, unless failureMessage is empty; done only runs on success.
    void fetch(const QUrl &url, std::function<void(const QByteArray &)> done, const QString &failureMessage);
    /// Each URL to its local file, one after another, then done.
    void download(QList<std::pair<QUrl, QString>> files, std::function<void()> done, const QString &failureMessage);
    void runProton(const QString &prefix,
                   const QString &target,
                   const QString &options = {},
                   std::function<void(int)> done = {},
                   const QMap<QString, QString> &enhancements = {});
    /// wineboot, trim the drive letters to C: and A:, then the installer (and a shortcut scan).
    void runInstaller(const QString &prefix, const QString &exe);
    void updateProton(std::function<void()> then = {});
    void checkForUpdate();

    /// Offers new .lnk files (and with programsFolder, the .exe files in it) as programs.
    void scanShortcuts(const QString &prefix, const QString &programsFolder = {});
    void addApps(const QString &prefix, const Dialogs::AppChoice &choice);
    void removeShortcuts(const Launcher::App &app); ///< .desktop entry and Steam shortcut

    void run();
    void editLaunchOptions();
    /// Once: MangoHud is on for a 32-bit game but lib32-mangohud is missing.
    void warnMissing32BitMangoHud(const Launcher::Install &install, const Launcher::App &app);
    void editGlobalEnvironment();
    void editInstallEnvironment();
    void editEnhancements();
    void addToAmethyst();
    void chooseAmethyst(); ///< which Amethyst (AppImage or CLI) to configure games in
    void runInPrefix();
    void rescan();
    void winetricks();
    void winecfg();
    void openDriveC();
    void openFileLocation();
    void killWine();
    void movePrefix();
    void addExisting();
    void remove(); ///< whatever is selected
    void removeApp();
    void removeInstall();

    QTreeWidget *m_tree;
    QList<QProcess *> m_processes;
    QList<Launcher::Install> m_installs;
    bool m_amethystFetchTried = false; ///< fetch Amethyst's game list at most once per run
};
