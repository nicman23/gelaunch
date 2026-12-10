// SPDX-FileCopyrightText: 2026 gelaunch contributors

#include "mainwindow.h"
#include "dialogs.h"
#include "helpers/amethyst.h"
#include "helpers/icons.h"
#include "helpers/reshade.h"
#include "helpers/steam.h"

#include <KActionCollection>
#include <KIO/FileCopyJob>
#include <KIO/StoredTransferJob>
#include <KJobWidgets>
#include <KLocalizedString>
#include <KMessageBox>
#include <KStandardAction>
#include <KXMLGUIFactory>

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QMenu>
#include <QMimeData>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTreeWidget>
#include <QUrl>
#include <QVersionNumber>

#include <memory>

using namespace Qt::StringLiterals;

namespace
{
constexpr int InstallRole = Qt::UserRole;
constexpr int AppRole = Qt::UserRole + 1;
constexpr int SingleRole = Qt::UserRole + 2; // one-program install: the row is program and prefix

enum class DropKind {
    None,
    Installer,
    Archive,
};

// Dropped files: .exe/.msi/.bat are installers (never self-extracting archives here), the rest by extension.
DropKind dropKind(const QUrl &url)
{
    static const QRegularExpression installer(u"\\.(exe|msi|bat)$"_s, QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression archive(u"\\.(zip|rar|7z|tar|tgz|txz|tzst|tar\\.(gz|xz|zst|bz2))$"_s, QRegularExpression::CaseInsensitiveOption);
    if (!url.isLocalFile() || !QFileInfo(url.toLocalFile()).isFile()) {
        return DropKind::None;
    }
    const QString path = url.toLocalFile();
    return installer.match(path).hasMatch() ? DropKind::Installer : archive.match(path).hasMatch() ? DropKind::Archive : DropKind::None;
}

QString downloadsDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
}

QString gameDir(const QString &prefix)
{
    const QString driveC = prefix + u"/pfx/drive_c"_s;
    for (const QString &dir : {u"/GOG Games"_s, u"/Program Files (x86)"_s, u"/Program Files"_s}) {
        if (QFileInfo(driveC + dir).isDir()) {
            return driveC + dir;
        }
    }
    return driveC;
}
}

MainWindow::MainWindow(QWidget *parent)
    : KXmlGuiWindow(parent)
    , m_tree(new QTreeWidget(this))
    , m_installs(Launcher::load())
{
    m_tree->setHeaderHidden(true);
    m_tree->setIconSize({32, 32});
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem *item) {
        if (item->parent() || item->data(0, SingleRole).toBool()) {
            run();
        }
    });
    connect(m_tree, &QTreeWidget::currentItemChanged, this, &MainWindow::updateActions);
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        const QTreeWidgetItem *item = m_tree->itemAt(pos);
        if (!item) {
            return;
        }
        // A program row gets the program's actions, an install row the prefix's.
        const QString container = item->parent() ? u"app_context"_s : item->data(0, SingleRole).toBool() ? u"single_context"_s : u"install_context"_s;
        if (auto *menu = qobject_cast<QMenu *>(factory()->container(container, this))) {
            menu->exec(m_tree->viewport()->mapToGlobal(pos));
        }
    });

    setCentralWidget(m_tree);
    setAcceptDrops(true); // installers and archives can be dropped on the window

    Amethyst::installPlugin(); // only when Amethyst Mod Manager is used
    Amethyst::writeLibrary(m_installs);

    setupActions();
    setupGUI(QSize(800, 600));
    refresh();
    updateTitle();
    checkForUpdate();
}

void MainWindow::setupActions()
{
    KActionCollection *ac = actionCollection();
    auto add = [this, ac](const QString &name, const QString &text, const QString &icon, auto slot) {
        QAction *action = ac->addAction(name);
        action->setText(text);
        action->setIcon(QIcon::fromTheme(icon));
        connect(action, &QAction::triggered, this, slot);
        return action;
    };

    ac->setDefaultShortcut(add(u"install"_s,
                               i18n("&Install…"),
                               u"document-open"_s,
                               [this] {
                                   install();
                               }),
                           QKeySequence::Open);
    add(u"adopt"_s, i18n("&Adopt Archive…"), u"archive-extract"_s, [this] {
        adopt();
    });
    add(u"add_existing"_s, i18n("Add &Existing Program…"), u"list-add"_s, &MainWindow::addExisting);
    add(u"open_games_folder"_s, i18n("Open &Games Folder"), u"folder-games"_s, [this] {
        Launcher::syncGameLinks(m_installs);
        QDesktopServices::openUrl(QUrl::fromLocalFile(Launcher::gamesDir()));
    });
    KStandardAction::quit(this, &MainWindow::close, ac);

    add(u"run"_s, i18n("&Run"), u"media-playback-start"_s, &MainWindow::run);
    add(u"launch_options"_s, i18n("&Launch Options…"), u"configure"_s, &MainWindow::editLaunchOptions);
    add(u"run_in_prefix"_s, i18n("Run Program in &Prefix…"), u"system-run"_s, &MainWindow::runInPrefix);
    add(u"winetricks"_s, i18n("Wine&tricks…"), u"applications-utilities"_s, &MainWindow::winetricks);
    add(u"rescan"_s, i18n("Re&scan Shortcuts"), u"view-refresh"_s, &MainWindow::rescan);
    add(u"winecfg"_s, i18n("&Wine Configuration"), u"preferences-other"_s, &MainWindow::winecfg);
    add(u"open_drive_c"_s, i18n("&Open drive_c"), u"folder-open"_s, &MainWindow::openDriveC);
    add(u"open_location"_s, i18n("Open &File Location"), u"document-open-folder"_s, &MainWindow::openFileLocation);
    add(u"kill_wine"_s, i18n("&Kill Wine Processes"), u"process-stop"_s, &MainWindow::killWine);
    ac->setDefaultShortcut(add(u"remove"_s, i18n("Re&move…"), u"edit-delete"_s, &MainWindow::remove), QKeySequence::Delete);
    add(u"remove_app"_s, i18n("Remove &Shortcut"), u"list-remove"_s, &MainWindow::removeApp);
    add(u"remove_install"_s, i18n("Remove &Install…"), u"edit-delete"_s, &MainWindow::removeInstall);

    add(u"install_environment"_s, i18n("&Environment…"), u"code-variable"_s, &MainWindow::editInstallEnvironment);
    add(u"add_amethyst"_s, i18n("Add to &Amethyst…"), u"applications-games"_s, &MainWindow::addToAmethyst);
    add(u"enhancements"_s, i18n("En&hancements…"), u"games-config-options"_s, &MainWindow::editEnhancements);
    add(u"move_prefix"_s, i18n("Mo&ve Prefix…"), u"folder-move"_s, &MainWindow::movePrefix);
    add(u"prefixes_folder"_s, i18n("&Prefixes Folder…"), u"folder"_s, &MainWindow::changePrefixesDir);
    add(u"amethyst_location"_s, i18n("&Amethyst Mod Manager…"), u"applications-games"_s, &MainWindow::chooseAmethyst);
    add(u"global_environment"_s, i18n("Global &Environment…"), u"configure"_s, &MainWindow::editGlobalEnvironment);
    add(u"update_proton"_s, i18n("&Update GE-Proton"), u"download"_s, [this] {
        updateProton();
    });
}

void MainWindow::install(const QString &installer)
{
    const QString exe = installer.isEmpty() ? pickProgram(i18n("Choose an Installer"), downloadsDir()) : installer;
    if (exe.isEmpty()) {
        return;
    }
    bool ok = false;
    const QString name = QInputDialog::getText(this, i18n("Install"), i18n("Name:"), QLineEdit::Normal, Launcher::guessName(exe), &ok).trimmed();
    if (!ok || name.isEmpty()) {
        return;
    }
    const QString prefix = newPrefix(name);
    m_installs << Launcher::Install{name, prefix, {}, {}}; // listed right away, so the prefix is never orphaned
    store();
    // Installers often exit non-zero even when they worked, so scan regardless.
    runInstaller(prefix, exe);
}

void MainWindow::ensurePrefixesDir()
{
    if (!Launcher::prefixesDir().isEmpty()) {
        return;
    }
    const QString fallback = Launcher::defaultPrefixesDir();
    KMessageBox::information(this,
                             i18n("Choose the folder for game prefixes: every installer gets its own folder there, often several GB each.\n\n"
                                  "Cancel to use the default:\n%1",
                                  fallback),
                             i18n("Welcome to gelaunch"));
    changePrefixesDir();
    if (Launcher::prefixesDir().isEmpty()) {
        Launcher::setPrefixesDir(fallback);
    }
}

void MainWindow::changePrefixesDir()
{
    if (const auto chosen = Dialogs::chooseLocation(this, i18n("Prefixes Folder"), i18n("Where should new installs go?"))) {
        QDir().mkpath(*chosen);
        Launcher::setPrefixesDir(*chosen);
        statusBar()->showMessage(i18n("New installs go to %1. Existing ones can be moved with Move Prefix….", *chosen), 8000);
    }
}

void MainWindow::runInstaller(const QString &prefix, const QString &exe)
{
    // 1. wineboot through Proton creates or updates the prefix.
    statusBar()->showMessage(i18n("Preparing the prefix…"));
    runProton(prefix, u"wineboot"_s, {}, [this, prefix, exe](int) {
        // 2. Only C: and A: (= /) left, so the installer doesn't default to another disk's letter.
        Launcher::prepareInstallerDrives(prefix);
        statusBar()->showMessage(i18n("Running %1", QFileInfo(exe).fileName()), 5000);
        // 3. The installer, with wine directly: Proton's launcher would add the other drives back.
        const Launcher::Install *install = findInstall(prefix);
        spawn(Launcher::installerCommand(prefix, exe, install ? install->environment : QStringList()), Output::Terminal, [this, prefix](int) {
            scanShortcuts(prefix); // installers often exit non-zero even when they worked
        });
    });
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event)
{
    const QList<QUrl> urls = event->mimeData()->urls();
    if (std::any_of(urls.cbegin(), urls.cend(), [](const QUrl &url) {
            return dropKind(url) != DropKind::None;
        })) {
        event->acceptProposedAction();
    }
}

void MainWindow::dropEvent(QDropEvent *event)
{
    const QList<QUrl> urls = event->mimeData()->urls();
    event->acceptProposedAction();
    for (const QUrl &url : urls) {
        switch (dropKind(url)) {
        case DropKind::Installer:
            install(url.toLocalFile());
            break;
        case DropKind::Archive:
            adopt(url.toLocalFile());
            break;
        case DropKind::None:
            break;
        }
    }
}

bool MainWindow::queryClose()
{
    if (m_processes.isEmpty()) {
        return true;
    }
    return KMessageBox::questionTwoActions(
               this,
               i18np("A process is still running. Quitting stops it.", "%1 processes are still running. Quitting stops them.", m_processes.size()),
               i18n("Quit"),
               KStandardGuiItem::quit(),
               KStandardGuiItem::cancel())
        == KMessageBox::PrimaryAction;
}

void MainWindow::refresh()
{
    m_tree->clear();
    for (int i = 0; i < m_installs.size(); ++i) {
        const Launcher::Install &install = m_installs.at(i);
        auto *top = new QTreeWidgetItem(m_tree, {install.name});
        // An install shows its first program's icon.
        const QString firstIcon = install.apps.isEmpty() ? QString() : Icons::path(install.apps.first().id);
        top->setIcon(0, QFile::exists(firstIcon) ? QIcon(firstIcon) : QIcon::fromTheme(u"folder-games"_s));
        top->setToolTip(0, install.prefix);
        top->setData(0, InstallRole, i);
        top->setData(0, AppRole, -1);
        if (install.apps.size() == 1) { // one program: a single row that is both the program and the prefix
            top->setData(0, AppRole, 0);
            top->setData(0, SingleRole, true);
            top->setToolTip(0, install.apps.first().target + u'\n' + install.prefix);
            if (!QFile::exists(firstIcon)) {
                top->setIcon(0, Dialogs::programIcon());
            }
            continue;
        }
        QFont font = top->font(0);
        font.setBold(true);
        top->setFont(0, font);
        for (int j = 0; j < install.apps.size(); ++j) {
            auto *item = new QTreeWidgetItem(top, {install.apps.at(j).name});
            const QString icon = Icons::path(install.apps.at(j).id);
            item->setIcon(0, QFile::exists(icon) ? QIcon(icon) : Dialogs::programIcon());
            item->setToolTip(0, install.apps.at(j).target);
            item->setData(0, InstallRole, i);
            item->setData(0, AppRole, j);
        }
    }
    m_tree->expandAll();
    updateActions();
}

void MainWindow::store()
{
    if (!Launcher::save(m_installs)) {
        KMessageBox::error(this, i18n("Could not write %1.", Launcher::dataDir() + u"/installs.json"_s));
    }
    Launcher::syncGameLinks(m_installs);
    Amethyst::writeLibrary(m_installs);
    refresh();
}

void MainWindow::updateActions()
{
    const auto sel = selection();
    const bool app = sel && sel->app >= 0;
    const bool install = sel && (sel->app < 0 || sel->single);
    for (const QString &name : {u"run"_s, u"launch_options"_s, u"enhancements"_s, u"add_amethyst"_s, u"open_location"_s, u"remove_app"_s}) {
        actionCollection()->action(name)->setEnabled(app);
    }
    for (const QString &name : {u"install_environment"_s,
                                u"run_in_prefix"_s,
                                u"rescan"_s,
                                u"winetricks"_s,
                                u"winecfg"_s,
                                u"open_drive_c"_s,
                                u"move_prefix"_s,
                                u"kill_wine"_s,
                                u"remove_install"_s}) {
        actionCollection()->action(name)->setEnabled(install);
    }
    actionCollection()->action(u"remove"_s)->setEnabled(sel.has_value());
}

void MainWindow::updateTitle()
{
    const QString version = Launcher::protonVersion();
    setCaption(version.isEmpty() ? i18n("No GE-Proton installed") : version);
}

std::optional<MainWindow::Selection> MainWindow::selection() const
{
    const QTreeWidgetItem *item = m_tree->currentItem();
    if (!item) {
        return std::nullopt;
    }
    return Selection{item->data(0, InstallRole).toInt(), item->data(0, AppRole).toInt(), item->data(0, SingleRole).toBool()};
}

Launcher::Install *MainWindow::findInstall(const QString &prefix)
{
    for (Launcher::Install &install : m_installs) {
        if (install.prefix == prefix) {
            return &install;
        }
    }
    return nullptr;
}

QString MainWindow::newPrefix(const QString &name)
{
    const QString dir = Launcher::prefixesDir().isEmpty() ? Launcher::defaultPrefixesDir() : Launcher::prefixesDir();
    return Launcher::uniqueName(dir + u'/' + Launcher::slug(name), [this](const QString &prefix) {
        return QFileInfo::exists(prefix) || findInstall(prefix);
    });
}

QString MainWindow::newId(const QString &prefix, const QString &name) const
{
    return Launcher::uniqueName(QFileInfo(prefix).fileName() + u"--"_s + Launcher::slug(name), [this](const QString &id) {
        for (const Launcher::Install &install : m_installs) {
            for (const Launcher::App &app : install.apps) {
                if (app.id == id) {
                    return true;
                }
            }
        }
        return false;
    });
}

QString MainWindow::pickProgram(const QString &title, const QString &startDir)
{
    return QFileDialog::getOpenFileName(this, title, startDir, i18n("Windows programs (*.exe *.msi *.bat *.lnk);;All files (*)"));
}

void MainWindow::spawn(const Launcher::Command &command, Output output, std::function<void(int)> done, const QString &failureMessage)
{
    auto *process = new QProcess(this);
    process->setProcessChannelMode(output == Output::Terminal ? QProcess::ForwardedChannels : QProcess::MergedChannels);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    for (auto it = command.env.cbegin(); it != command.env.cend(); ++it) {
        env.insert(it.key(), it.value());
    }
    process->setProcessEnvironment(env);
    if (!command.workingDirectory.isEmpty()) {
        process->setWorkingDirectory(command.workingDirectory);
    }

    auto captured = std::make_shared<QString>();
    connect(process, &QProcess::readyReadStandardOutput, this, [process, captured] {
        *captured += QString::fromLocal8Bit(process->readAllStandardOutput());
    });
    connect(process, &QProcess::finished, this, [this, process, captured, output, done, failureMessage](int exitCode) {
        m_processes.removeOne(process);
        process->deleteLater();
        if (output == Output::Background) {
            statusBar()->clearMessage();
            if (exitCode != 0) {
                *captured += QString::fromLocal8Bit(process->readAllStandardOutput());
                KMessageBox::detailedError(this, failureMessage, captured->right(4000));
            }
        }
        if (done) {
            done(exitCode);
        }
    });
    connect(process, &QProcess::errorOccurred, this, [this, process, command](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            KMessageBox::error(this, i18n("Could not start %1: %2", command.program, process->errorString()));
            m_processes.removeOne(process);
            process->deleteLater();
        }
    });

    m_processes << process;
    process->start(command.program, command.args);
}

void MainWindow::fetch(const QUrl &url, std::function<void(const QByteArray &)> done, const QString &failureMessage)
{
    KIO::StoredTransferJob *job = KIO::storedGet(url, KIO::Reload, failureMessage.isEmpty() ? KIO::HideProgressInfo : KIO::DefaultFlags);
    KJobWidgets::setWindow(job, this);
    connect(job, &KJob::result, this, [this, job, done, failureMessage] {
        if (job->error()) {
            if (!failureMessage.isEmpty()) {
                KMessageBox::detailedError(this, failureMessage, job->errorString());
            }
            return;
        }
        done(job->data());
    });
}

void MainWindow::download(QList<std::pair<QUrl, QString>> files, std::function<void()> done, const QString &failureMessage)
{
    if (files.isEmpty()) {
        statusBar()->clearMessage();
        done();
        return;
    }
    const auto [url, file] = files.takeFirst();
    QDir().mkpath(QFileInfo(file).path());
    KIO::FileCopyJob *job = KIO::file_copy(url, QUrl::fromLocalFile(file), -1, KIO::Overwrite);
    KJobWidgets::setWindow(job, this);
    connect(job, &KJob::percentChanged, this, [this, name = url.fileName()](KJob *, unsigned long percent) {
        statusBar()->showMessage(i18n("Downloading %1: %2%", name, percent));
    });
    connect(job, &KJob::result, this, [this, job, files, done, failureMessage] {
        if (job->error()) {
            statusBar()->clearMessage();
            KMessageBox::detailedError(this, failureMessage, job->errorString());
            return;
        }
        download(files, done, failureMessage);
    });
}

void MainWindow::runProton(const QString &prefix,
                           const QString &target,
                           const QString &options,
                           std::function<void(int)> done,
                           const QMap<QString, QString> &enhancements)
{
    if (!Launcher::missingTools({u"python3"_s}).isEmpty()) { // proton is a Python script
        KMessageBox::error(this, i18n("GE-Proton needs Python 3. Install python3 and try again."));
        return;
    }
    if (!QFileInfo::exists(Launcher::protonDir() + u"/proton"_s)) {
        if (KMessageBox::questionTwoActions(this,
                                            i18n("GE-Proton is not installed yet. Download the latest release now?"),
                                            i18n("GE-Proton"),
                                            KGuiItem(i18n("Download"), u"download"_s),
                                            KStandardGuiItem::cancel())
            == KMessageBox::PrimaryAction) {
            updateProton([=, this] {
                runProton(prefix, target, options, done, enhancements);
            });
        }
        return;
    }
    QDir().mkpath(prefix);
    const Launcher::Install *install = findInstall(prefix);
    spawn(Launcher::protonCommand(prefix, target, options, install ? install->environment : QStringList(), enhancements), Output::Terminal, done);
}

void MainWindow::updateProton(std::function<void()> then)
{
    if (!m_processes.isEmpty()) {
        KMessageBox::information(this, i18n("Close running games and installers first: updating removes the old GE-Proton."));
        return;
    }
    const QString failed = i18n("GE-Proton update failed.");
    statusBar()->showMessage(i18n("Updating GE-Proton…"));
    fetch(
        Launcher::protonReleaseApi(),
        [this, then, failed](const QByteArray &json) {
            const std::optional<Launcher::ProtonRelease> release = Launcher::protonRelease(json);
            if (!release) {
                statusBar()->clearMessage();
                KMessageBox::error(this, failed + u' ' + i18n("GitHub's release has no x86_64 build."));
                return;
            }
            if (release->folder == Launcher::protonVersion()) {
                statusBar()->showMessage(i18n("Already on latest: %1", release->folder), 5000);
                return;
            }
            const QString base = Launcher::dataDir() + u"/proton/"_s + release->folder;
            download(
                {{release->tarball, base + u".tar.gz"_s}, {release->checksum, base + u".sha512sum"_s}},
                [this, then, failed, folder = release->folder] {
                    statusBar()->showMessage(i18n("Installing %1…", folder));
                    spawn(
                        Launcher::protonInstallCommand(folder),
                        Output::Background,
                        [this, then](int exitCode) {
                            updateTitle();
                            if (exitCode == 0 && then) {
                                then();
                            }
                        },
                        failed);
                },
                failed);
        },
        failed);
}

void MainWindow::checkForUpdate()
{
    fetch(Launcher::protonReleaseApi(),
          [this](const QByteArray &json) {
              const std::optional<Launcher::ProtonRelease> release = Launcher::protonRelease(json);
              const QString installed = Launcher::protonVersion();
              if (!release || installed.isEmpty() || release->folder == installed) {
                  return;
              }
              if (KMessageBox::questionTwoActions(this,
                                                  i18n("%1 is available (you have %2).", release->folder, installed),
                                                  i18n("GE-Proton Update"),
                                                  KGuiItem(i18n("Update"), u"download"_s),
                                                  KGuiItem(i18n("Later")))
                  == KMessageBox::PrimaryAction) {
                  updateProton();
              }
          },
          {});
}

void MainWindow::scanShortcuts(const QString &prefix, const QString &programsFolder)
{
    // A GOG game: its umu id lets protonfixes apply the game's own fixes. Kept in the install's environment (visible, editable).
    if (Launcher::Install *install = findInstall(prefix)) {
        const bool hasId = std::any_of(install->environment.cbegin(), install->environment.cend(), [](const QString &line) {
            return line.startsWith(u"UMU_ID="_s);
        });
        if (const QString id = hasId ? QString() : Launcher::gogUmuId(prefix); !id.isEmpty()) {
            install->environment << u"UMU_ID="_s + id;
            store();
            statusBar()->showMessage(i18n("Recognised as GOG game %1: GE-Proton will apply its fixes.", id), 8000);
        }
    }

    const Launcher::Install *install = findInstall(prefix);
    if (!install) {
        return;
    }
    // Copies: the dialogs below run the event loop, which may change m_installs.
    const QString name = install->name;
    const bool hasApps = !install->apps.isEmpty();
    QSet<QString> known;
    for (const Launcher::App &app : install->apps) {
        known << app.target << app.name.toLower();
    }

    QMap<QString, QString> found; // lower-case name -> .lnk, so Desktop and Start Menu copies show once
    QDirIterator it(prefix + u"/pfx/drive_c"_s, {u"*.lnk"_s}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString file = it.next();
        const QString key = QFileInfo(file).completeBaseName().toLower();
        if (!known.contains(file) && !known.contains(key) && !found.contains(key)) {
            found.insert(key, file);
        }
    }

    QStringList candidates = found.values();
    if (!programsFolder.isEmpty()) { // an adopted archive: its programs, shallowest first
        static const QRegularExpression notGame(u"unins|redist|dxsetup|dxwebsetup|oalinst|physx|dotnet|crash|setup|install"_s,
                                                QRegularExpression::CaseInsensitiveOption);
        QStringList exes;
        QDirIterator exe(programsFolder, {u"*.exe"_s}, QDir::Files, QDirIterator::Subdirectories);
        while (exe.hasNext() && exes.size() < 200) {
            const QString file = exe.next();
            if (!known.contains(file) && !notGame.match(QFileInfo(file).fileName()).hasMatch()) {
                exes << file;
            }
        }
        std::sort(exes.begin(), exes.end(), [](const QString &a, const QString &b) {
            return a.count(u'/') != b.count(u'/') ? a.count(u'/') < b.count(u'/') : a < b;
        });
        candidates << exes;
    }
    if (candidates.isEmpty()) {
        if (hasApps) {
            statusBar()->showMessage(i18n("No new shortcuts in %1.", name), 5000);
            return;
        }
        const QString exe =
            pickProgram(i18n("No Shortcuts Found: Choose the Program for %1", name), programsFolder.isEmpty() ? gameDir(prefix) : programsFolder);
        if (exe.isEmpty()) {
            return;
        }
        candidates << exe;
    }
    if (const auto choice = Dialogs::chooseApps(this, name, candidates)) {
        addApps(prefix, *choice);
    }
}

void MainWindow::addApps(const QString &prefix, const Dialogs::AppChoice &choice)
{
    Launcher::Install *install = findInstall(prefix);
    if (!install) {
        return;
    }
    for (const QString &target : choice.targets) {
        const QString name = QFileInfo(target).completeBaseName();
        const Launcher::App app{name, target, newId(prefix, name), {}, {}, {}};
        const bool hasIcon = Icons::extract(prefix, target, app.id);
        if (choice.addToMenu) {
            const bool ok = Launcher::writeDesktopFile(app, install->name, Launcher::executable());
            if (!ok) {
                KMessageBox::error(this, i18n("Could not write %1.", Launcher::desktopFilePath(app.id)));
            }
        }
        if (choice.addToSteam) {
            QString error;
            if (!Steam::addShortcut(app.name,
                                    Launcher::executable(),
                                    u"--run "_s + app.id,
                                    hasIcon ? Icons::path(app.id) : QString(),
                                    &error)) {
                KMessageBox::error(this, i18n("Could not add %1 to Steam: %2", app.name, error));
            }
        }
        install->apps << app;
    }
    store();
    if (choice.addToSteam && !choice.targets.isEmpty() && Steam::running()) {
        KMessageBox::information(this, i18n("Restart Steam to see the new shortcuts."), i18n("Steam"));
    }
}

void MainWindow::removeShortcuts(const Launcher::App &app)
{
    QFile::remove(Launcher::desktopFilePath(app.id));
    QFile::remove(Icons::path(app.id));
    QString error;
    if (!Steam::shortcutFiles().isEmpty() && !Steam::removeShortcut(Launcher::executable(), u"--run "_s + app.id, &error)) {
        KMessageBox::error(this, i18n("Could not remove %1 from Steam: %2", app.name, error));
    }
}

void MainWindow::run()
{
    auto sel = selection();
    if (!sel) {
        return;
    }
    const Launcher::Install &install = m_installs.at(sel->install);
    if (sel->app < 0) {
        if (install.apps.isEmpty()) {
            scanShortcuts(install.prefix);
            return;
        }
        if (install.apps.size() > 1) {
            m_tree->currentItem()->setExpanded(true);
            statusBar()->showMessage(i18n("Choose one of %1's programs.", install.name));
            return;
        }
        sel->app = 0;
    }
    const Launcher::App &app = install.apps.at(sel->app);
    if (!QFileInfo::exists(app.target)) {
        KMessageBox::information(this, i18n("%1\nno longer exists. Remove it, or rescan the shortcuts.", app.target));
        return;
    }
    warnMissing32BitMangoHud(install, app);
    runProton(install.prefix, app.target, app.options, {}, app.enhancements);
    statusBar()->showMessage(i18n("Started %1", app.name), 5000);
}

void MainWindow::warnMissing32BitMangoHud(const Launcher::Install &install, const Launcher::App &app)
{
    if (QFileInfo::exists(u"/usr/lib32/mangohud/libMangoHud.so"_s)) {
        return;
    }
    const auto &options = Launcher::options();
    const auto mangohud = std::find_if(options.cbegin(), options.cend(), [](const Launcher::Option &option) {
        return option.key == u"mangohud"_s;
    });
    if (mangohud == options.cend()) {
        return;
    }
    const QString value = app.enhancements.value(mangohud->key, Launcher::effectiveDefault(*mangohud, install.environment));
    if (value != u"1"_s) {
        return;
    }
    const QString exe = Launcher::programExe(install.prefix, app.target);
    const auto info = Icons::peInfo(exe);
    if (!info || info->is64bit) {
        return;
    }
    KMessageBox::information(this,
                             i18n("%1 is a 32-bit game, so MangoHud needs its 32-bit version, which is not installed.\n\n"
                                  "Install the lib32-mangohud package (Arch: multilib) to see MangoHud in 32-bit games.",
                                  app.name),
                             i18n("MangoHud"),
                             u"lib32MangoHudMissing"_s); // shown once ("don't show again")
}

void MainWindow::editLaunchOptions()
{
    const auto sel = selection();
    if (!sel || sel->app < 0) {
        return;
    }
    Launcher::App &app = m_installs[sel->install].apps[sel->app];
    bool ok = false;
    const QString options = QInputDialog::getText(this, i18n("Launch Options"), i18n("e.g. VAR=1 %command% -windowed"), QLineEdit::Normal, app.options, &ok);
    if (ok) {
        m_installs[sel->install].apps[sel->app].options = options.trimmed();
        store();
    }
}

void MainWindow::editEnhancements()
{
    const auto sel = selection();
    if (!sel || sel->app < 0) {
        return;
    }
    const QString prefix = m_installs.at(sel->install).prefix;
    const Launcher::App app = m_installs.at(sel->install).apps.at(sel->app);
    const QStringList environment = m_installs.at(sel->install).environment;

    const auto edited = Dialogs::editEnhancements(this, prefix, app, environment);
    if (!edited) {
        return;
    }
    const QMap<QString, QString> chosen = *edited;
    if (Launcher::Install *install = findInstall(prefix)) { // re-found: the dialog ran the event loop
        for (Launcher::App &a : install->apps) {
            if (a.id == app.id) {
                a.enhancements = chosen;
            }
        }
        store();
    }

    // ReShade just turned on: fetch it if needed, then open its folder for extra shaders and textures.
    if (!chosen.value(u"reshade"_s).isEmpty() && app.enhancements.value(u"reshade"_s).isEmpty()) {
        auto openFolder = [] {
            QDesktopServices::openUrl(QUrl::fromLocalFile(ReShade::dir()));
        };
        if (ReShade::downloaded()) {
            openFolder();
        } else {
            const QString failed = i18n("Downloading ReShade failed.");
            statusBar()->showMessage(i18n("Downloading ReShade…"));
            fetch(
                ReShade::homePage,
                [this, openFolder, failed](const QByteArray &page) {
                    const QUrl setup = ReShade::setupUrl(page);
                    if (!setup.isValid()) {
                        statusBar()->clearMessage();
                        KMessageBox::error(this, failed + u' ' + i18n("No setup link on %1.", ReShade::homePage.toString()));
                        return;
                    }
                    const QString dir = ReShade::dir() + u'/';
                    download(
                        {{setup, dir + u"setup.exe"_s}, {ReShade::shaders, dir + u"shaders.tar.gz"_s}},
                        [this, openFolder, failed, setup] {
                            spawn(
                                ReShade::unpackCommand(setup),
                                Output::Background,
                                [openFolder](int exitCode) {
                                    if (exitCode == 0) {
                                        openFolder();
                                    }
                                },
                                failed);
                        },
                        failed);
                },
                failed);
        }
    }
}

void MainWindow::addToAmethyst()
{
    const auto sel = selection();
    if (!sel || sel->app < 0) {
        return;
    }
    // Amethyst's game list comes from its git repository (it may be an AppImage); refreshed at most daily.
    if (!Amethyst::gamesFresh() && !m_amethystFetchTried) {
        m_amethystFetchTried = true;
        Amethyst::log(
            u"games: fetching src/Games of https://github.com/ChrisDKN/Amethyst-Mod-Manager into %1"_s.arg(Amethyst::fetchGamesCommand().args.constLast()));
        statusBar()->showMessage(i18n("Fetching Amethyst's game list…"));
        spawn(
            Amethyst::fetchGamesCommand(),
            Output::Background,
            [this](int exitCode) {
                Amethyst::log(u"games: fetch exited with %1"_s.arg(exitCode));
                addToAmethyst(); // with the fresh list, or the cached one if offline
            },
            i18n("Could not fetch Amethyst's game list."));
        return;
    }
    const QList<Amethyst::Game> games = Amethyst::knownGames();
    if (games.isEmpty()) {
        KMessageBox::error(this, i18n("Amethyst's game list is not available. Check the network connection and try again."));
        m_amethystFetchTried = false;
        return;
    }

    const Launcher::Install install = m_installs.at(sel->install);
    const Launcher::App app = install.apps.at(sel->app);
    const QString exe = Launcher::programExe(install.prefix, app.target);
    const auto detected = exe.isEmpty() ? std::nullopt : Amethyst::detect(games, exe, Launcher::gameFolder(install.prefix, exe));
    Amethyst::log(u"detect: %1: target=%2 exe=%3 game folder=%4 -> %5"_s.arg(app.name,
                                                                             app.target,
                                                                             exe.isEmpty() ? u"(not resolved)"_s : exe,
                                                                             exe.isEmpty() ? QString() : Launcher::gameFolder(install.prefix, exe),
                                                                             detected ? detected->id : u"(none)"_s));

    const auto picked = Dialogs::chooseAmethystGame(this, app, games, detected);
    if (!picked) {
        return;
    }
    const QString chosen = picked->game;
    Amethyst::log(chosen.isEmpty() ? u"dialog: removing %1 from Amethyst"_s.arg(app.id) : u"dialog: %1 -> game %2"_s.arg(app.id, chosen));

    if (Launcher::Install *current = findInstall(install.prefix)) { // re-found: the dialog ran the event loop
        for (Launcher::App &a : current->apps) {
            if (a.id == app.id) {
                a.amethystGame = chosen;
            }
        }
    }
    Amethyst::installPlugin(true); // also before an Amethyst AppImage has run once
    store(); // rewrites the library the plugin reads
    if (chosen.isEmpty()) {
        statusBar()->showMessage(i18n("Removed %1 from Amethyst.", app.name), 5000);
        return;
    }

    // Configure the game in Amethyst itself, through its headless API.
    QString amethyst = Amethyst::command();
    if (amethyst.isEmpty()) {
        amethyst = QFileDialog::getOpenFileName(this, i18n("Where is Amethyst Mod Manager?"), QDir::homePath(), i18n("AppImages (*.AppImage);;All files (*)"));
        if (amethyst.isEmpty()) {
            return;
        }
        Amethyst::setCommand(amethyst);
    }
    // Its desktop entry tells the version; headless mode and plugins need 2.6.0.
    if (const Amethyst::DesktopEntry entry = Amethyst::desktopEntry(); entry.command == amethyst && !entry.version.isEmpty()) {
        const QVersionNumber version = QVersionNumber::fromString(entry.version);
        if (!version.isNull() && version < QVersionNumber::fromString(QLatin1StringView(Amethyst::minimumVersion))) {
            Amethyst::log(u"configure: Amethyst %1 is older than %2, not configuring"_s.arg(entry.version, QLatin1StringView(Amethyst::minimumVersion)));
            KMessageBox::error(this,
                               i18n("Amethyst %1 is too old: configuring games from gelaunch needs Amethyst %2 or newer. "
                                    "%3 was added to its library and can be picked in Amethyst after updating it.",
                                    entry.version,
                                    QLatin1StringView(Amethyst::minimumVersion),
                                    app.name));
            return;
        }
    }
    const QString root = Amethyst::gameRoot(install, app, exe, games);
    Amethyst::log(
        u"configure: %1 game=%2 game_path=%3 prefix_path=%4/pfx staging_path=%4/amethyst entry=%5"_s.arg(amethyst, chosen, root, install.prefix, app.id));
    statusBar()->showMessage(i18n("Configuring %1 in Amethyst…", app.name));
    spawn(Amethyst::configureCommand(amethyst, chosen, root, install.prefix, app.id), Output::Terminal, [this, name = app.name](int exitCode) {
        Amethyst::log(u"configure: finished with %1"_s.arg(exitCode));
        if (exitCode == 0) {
            statusBar()->showMessage(i18n("%1 is configured in Amethyst.", name), 8000);
        } else {
            statusBar()->clearMessage();
            KMessageBox::error(this, i18n("Configuring %1 in Amethyst failed. The terminal log has Amethyst's answers.", name));
        }
    });
}

void MainWindow::chooseAmethyst()
{
    const QString current = Amethyst::command();
    const QString path = QFileDialog::getOpenFileName(this,
                                                      i18n("Amethyst Mod Manager"),
                                                      current.isEmpty() ? QDir::homePath() : QFileInfo(current).absolutePath(),
                                                      i18n("AppImages (*.AppImage);;All files (*)"));
    if (!path.isEmpty()) {
        Amethyst::setCommand(path);
    }
}

void MainWindow::editGlobalEnvironment()
{
    if (const auto lines = Dialogs::editEnvironment(this,
                                                    i18n("Global Environment"),
                                                    i18n("Applies to every game and installer. Per-install environments and launch options override it."),
                                                    Launcher::globalEnvironment())) {
        Launcher::setGlobalEnvironment(*lines);
        Amethyst::writeLibrary(m_installs); // the entries carry the environment
    }
}

void MainWindow::editInstallEnvironment()
{
    const auto sel = selection();
    if (!sel) {
        return;
    }
    const QString prefix = m_installs.at(sel->install).prefix;
    const auto lines = Dialogs::editEnvironment(this,
                                                i18n("Environment: %1", m_installs.at(sel->install).name),
                                                i18n("Applies to everything run in this prefix, after the global environment. Launch options override it."),
                                                m_installs.at(sel->install).environment);
    if (Launcher::Install *install = findInstall(prefix); lines && install) { // re-found: the dialog ran the event loop
        install->environment = *lines;
        store();
    }
}

void MainWindow::runInPrefix()
{
    const auto sel = selection();
    if (!sel) {
        return;
    }
    const QString name = m_installs.at(sel->install).name;
    const QString prefix = m_installs.at(sel->install).prefix;
    const QString exe = pickProgram(i18n("Run Program in %1's Prefix", name), downloadsDir());
    if (!exe.isEmpty()) {
        runInstaller(prefix, exe);
    }
}

void MainWindow::rescan()
{
    if (const auto sel = selection()) {
        scanShortcuts(m_installs.at(sel->install).prefix);
    }
}

void MainWindow::winetricks()
{
    const auto sel = selection();
    if (!sel) {
        return;
    }
    const QString prefix = m_installs.at(sel->install).prefix;
    if (const QStringList missing = Launcher::missingTools({u"curl|wget"_s, u"cabextract"_s, u"unzip"_s}); !missing.isEmpty()) {
        KMessageBox::information(this, i18n("Most Winetricks components need %1, which is not installed.", missing.join(u", "_s)));
    }
    auto open = [this, prefix](int) {
        spawn(Launcher::winetricksCommand(prefix), Output::Terminal);
    };
    if (QFileInfo::exists(prefix + u"/pfx/system.reg"_s)) {
        open(0);
    } else {
        runProton(prefix, u"wineboot"_s, {}, open); // create the prefix first
    }
}

void MainWindow::winecfg()
{
    if (const auto sel = selection()) {
        runProton(m_installs.at(sel->install).prefix, u"winecfg"_s);
    }
}

void MainWindow::openDriveC()
{
    const auto sel = selection();
    if (!sel) {
        return;
    }
    QDesktopServices::openUrl(QUrl::fromLocalFile(m_installs.at(sel->install).prefix + u"/pfx/drive_c"_s));
}

void MainWindow::openFileLocation()
{
    const auto sel = selection();
    if (!sel || sel->app < 0) {
        return;
    }
    // The program's own folder; for a shortcut, the folder of what it points to.
    const Launcher::Install &install = m_installs.at(sel->install);
    const QString target = install.apps.at(sel->app).target;
    const QString resolved = Launcher::programExe(install.prefix, target);
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(resolved.isEmpty() ? target : resolved).absolutePath()));
}

void MainWindow::killWine()
{
    if (const auto sel = selection()) {
        const Launcher::Install &install = m_installs.at(sel->install);
        spawn(Launcher::Command{Launcher::protonDir() + u"/files/bin/wineserver"_s, {u"-k"_s}, {{u"WINEPREFIX"_s, install.prefix + u"/pfx"_s}}, {}},
              Output::Terminal);
    }
}

void MainWindow::movePrefix()
{
    const auto sel = selection();
    if (!sel) {
        return;
    }
    if (!m_processes.isEmpty()) {
        KMessageBox::information(this, i18n("Close running games and installers before moving a prefix."));
        return;
    }
    const QString name = m_installs.at(sel->install).name;
    const QString from = m_installs.at(sel->install).prefix;
    const auto chosen = Dialogs::chooseLocation(this, i18n("Move Prefix"), i18n("Move %1's prefix to:", name), QFileInfo(from).absolutePath());
    if (!chosen) {
        return;
    }
    const QString parent = *chosen;
    QDir().mkpath(parent);
    if (QFileInfo(parent).canonicalFilePath() == QFileInfo(QFileInfo(from).absolutePath()).canonicalFilePath()) {
        return;
    }
    if (QString(QFileInfo(parent).canonicalFilePath() + u'/').startsWith(QString(QFileInfo(from).canonicalFilePath() + u'/'))) {
        KMessageBox::error(this, i18n("A prefix cannot be moved into itself."));
        return;
    }
    const QString to = Launcher::uniqueName(parent + u'/' + QFileInfo(from).fileName(), [](const QString &path) {
        return QFileInfo::exists(path);
    });

    statusBar()->showMessage(i18n("Moving %1 to %2…", name, to));
    spawn(
        Launcher::Command{u"mv"_s, {u"--no-target-directory"_s, u"--"_s, from, to}, {}, {}},
        Output::Background,
        [this, from, to](int exitCode) {
            Launcher::Install *install = findInstall(from);
            if (exitCode != 0 || !install) {
                return;
            }
            install->prefix = to;
            for (Launcher::App &app : install->apps) {
                if (app.target.startsWith(from + u'/')) {
                    app.target = to + app.target.mid(from.size());
                }
            }
            store();
            statusBar()->showMessage(i18n("Moved %1 to %2", install->name, to), 5000);
        },
        i18n("Moving %1's prefix failed.", name));
}

void MainWindow::adopt(const QString &picked)
{
    const QString archive = !picked.isEmpty()
        ? picked
        : QFileDialog::getOpenFileName(this,
                                       i18n("Adopt Archive"),
                                       downloadsDir(),
                                       i18n("Archives (*.zip *.rar *.7z *.tar *.tar.gz *.tgz *.tar.xz *.tar.zst *.exe);;All files (*)"));
    if (archive.isEmpty()) {
        return;
    }
    bool ok = false;
    const QString name = QInputDialog::getText(this, i18n("Adopt"), i18n("Name:"), QLineEdit::Normal, Launcher::guessName(archive), &ok).trimmed();
    if (!ok || name.isEmpty()) {
        return;
    }
    const QString prefix = newPrefix(name);
    // C:\Games\<name>; Proton builds the rest of the prefix around drive_c on the first launch.
    const QString folder = prefix + u"/pfx/drive_c/Games/"_s + Launcher::slug(name);
    QDir().mkpath(folder);
    m_installs << Launcher::Install{name, prefix, {}, {}}; // listed right away, so the prefix is never orphaned
    store();
    statusBar()->showMessage(i18n("Extracting %1…", QFileInfo(archive).fileName()));
    spawn(
        Launcher::extractCommand(archive, folder),
        Output::Background,
        [this, prefix, folder](int exitCode) {
            if (exitCode == 0) {
                scanShortcuts(prefix, folder);
            }
        },
        i18n("Extracting %1 failed.", QFileInfo(archive).fileName()));
}

void MainWindow::addExisting()
{
    const QString exe = pickProgram(i18n("Choose a Program"), QDir::homePath());
    if (exe.isEmpty()) {
        return;
    }
    bool ok = false;
    const QString name = QInputDialog::getText(this, i18n("Add Program"), i18n("Name:"), QLineEdit::Normal, Launcher::guessName(exe), &ok).trimmed();
    if (!ok || name.isEmpty()) {
        return;
    }
    const QString prefix = newPrefix(name);
    m_installs << Launcher::Install{name, prefix, {}, {}};
    store();
    if (const auto choice = Dialogs::chooseApps(this, name, {exe})) {
        addApps(prefix, *choice);
    }
}

void MainWindow::remove()
{
    if (const auto sel = selection(); sel && sel->app >= 0 && !sel->single) {
        removeApp(); // a one-program row removes the whole install instead of leaving it empty
    } else {
        removeInstall();
    }
}

void MainWindow::removeApp()
{
    const auto sel = selection();
    if (!sel || sel->app < 0) {
        return;
    }
    // Only the entry: the .lnk stays, so a rescan brings it back.
    removeShortcuts(m_installs.at(sel->install).apps.at(sel->app));
    m_installs[sel->install].apps.removeAt(sel->app);
    store();
}

void MainWindow::removeInstall()
{
    const auto sel = selection();
    if (!sel) {
        return;
    }
    const Launcher::Install install = m_installs.at(sel->install);
    const auto answer = KMessageBox::questionTwoActionsCancel(
        this,
        i18n("Remove “%1” from gelaunch?\n\nIts prefix holds the installed game and its saves:\n%2", install.name, install.prefix),
        i18n("Remove"),
        KGuiItem(i18n("Remove and Delete Prefix"), u"edit-delete"_s),
        KGuiItem(i18n("Remove, Keep Prefix"), u"list-remove"_s));
    if (answer == KMessageBox::Cancel) {
        return;
    }
    for (const Launcher::App &app : install.apps) {
        removeShortcuts(app);
    }
    m_installs.removeAt(sel->install);
    store();
    if (answer != KMessageBox::PrimaryAction) {
        return;
    }
    const QString canonical = QFileInfo(install.prefix).canonicalFilePath();
    if (canonical.isEmpty() || canonical == u"/"_s || canonical == QFileInfo(QDir::homePath()).canonicalFilePath()) {
        KMessageBox::error(this, i18n("Not deleting %1.", install.prefix)); // a hand-edited installs.json must not wipe these
        return;
    }
    if (!QFileInfo(install.prefix + u"/pfx/drive_c"_s).isDir()
        && KMessageBox::warningContinueCancel(
               this,
               i18n("%1 does not look like a Proton prefix (it has no pfx/drive_c).\n\nDelete it and everything in it anyway?", install.prefix),
               i18n("Delete Folder"),
               KStandardGuiItem::del())
            != KMessageBox::Continue) {
        return;
    }
    QDir(install.prefix).removeRecursively();
    statusBar()->showMessage(i18n("Deleted %1", install.prefix), 5000);
}
