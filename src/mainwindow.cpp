// SPDX-FileCopyrightText: 2026 gelaunch contributors

#include "mainwindow.h"
#include "amethyst.h"
#include "icons.h"
#include "reshade.h"
#include "steam.h"

#include <KActionCollection>
#include <KFormat>
#include <KLocalizedString>
#include <KMessageBox>
#include <KStandardAction>
#include <KXMLGUIFactory>

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSet>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStorageInfo>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QVersionNumber>

#include <memory>

using namespace Qt::StringLiterals;

namespace
{
constexpr int InstallRole = Qt::UserRole;
constexpr int AppRole = Qt::UserRole + 1;
constexpr int SingleRole = Qt::UserRole + 2; // one-program install: the row is program and prefix

QIcon programIcon()
{
    return QIcon::fromTheme(u"application-x-ms-dos-executable"_s);
}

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
    if (const auto chosen = chooseLocation(i18n("Prefixes Folder"), i18n("Where should new installs go?"))) {
        QDir().mkpath(*chosen);
        Launcher::setPrefixesDir(*chosen);
        statusBar()->showMessage(i18n("New installs go to %1. Existing ones can be moved with Move Prefix….", *chosen), 8000);
    }
}

std::optional<QString> MainWindow::chooseLocation(const QString &title, const QString &text, const QString &exclude)
{
    QDialog dialog(this);
    dialog.setWindowTitle(title);
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(text, &dialog));
    auto *row = new QHBoxLayout;
    auto *combo = new QComboBox(&dialog);
    combo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto *browse = new QPushButton(QIcon::fromTheme(u"document-open-folder"_s), i18n("Browse…"), &dialog);
    row->addWidget(combo);
    row->addWidget(browse);
    layout->addLayout(row);

    auto addPlace = [combo, exclude](const QString &label, const QString &path) {
        const QString clean = QDir::cleanPath(path);
        if (clean == QDir::cleanPath(exclude) || combo->findData(clean) >= 0) {
            return;
        }
        QString existing = clean; // free space of the folder, or of its nearest existing parent
        while (!QFileInfo::exists(existing) && existing != QFileInfo(existing).absolutePath()) {
            existing = QFileInfo(existing).absolutePath();
        }
        const QStorageInfo storage(existing);
        const QString free = storage.isValid() ? KFormat().formatByteSize(double(storage.bytesAvailable())) : i18n("unknown");
        combo->addItem(i18n("%1: %2 (%3 free)", label, clean, free), clean);
    };
    if (!Launcher::prefixesDir().isEmpty()) {
        addPlace(i18n("Prefixes folder"), Launcher::prefixesDir());
    }
    addPlace(i18n("Default"), Launcher::defaultPrefixesDir());
    const QStringList libraries = Steam::libraryFolders();
    for (const QString &library : libraries) {
        addPlace(i18n("Steam library"), library + u"/gelaunch"_s);
    }
    connect(browse, &QPushButton::clicked, &dialog, [&dialog, combo, addPlace] {
        const QString chosen = QFileDialog::getExistingDirectory(&dialog, i18n("Choose a Folder"), combo->currentData().toString());
        if (!chosen.isEmpty()) {
            addPlace(i18n("Other"), chosen);
            combo->setCurrentIndex(combo->findData(QDir::cleanPath(chosen)));
        }
    });

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(600, dialog.sizeHint().height());
    if (dialog.exec() != QDialog::Accepted || combo->currentIndex() < 0) {
        return std::nullopt;
    }
    return combo->currentData().toString();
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
                top->setIcon(0, programIcon());
            }
            continue;
        }
        QFont font = top->font(0);
        font.setBold(true);
        top->setFont(0, font);
        for (int j = 0; j < install.apps.size(); ++j) {
            auto *item = new QTreeWidgetItem(top, {install.apps.at(j).name});
            const QString icon = Icons::path(install.apps.at(j).id);
            item->setIcon(0, QFile::exists(icon) ? QIcon(icon) : programIcon());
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
    const QString base = dir + u'/' + Launcher::slug(name);
    QString prefix = base;
    for (int n = 2; QFileInfo::exists(prefix) || findInstall(prefix); ++n) {
        prefix = base + u'-' + QString::number(n);
    }
    return prefix;
}

QString MainWindow::newId(const QString &prefix, const QString &name) const
{
    const QString base = QFileInfo(prefix).fileName() + u"--"_s + Launcher::slug(name);
    auto taken = [this](const QString &id) {
        for (const Launcher::Install &install : m_installs) {
            for (const Launcher::App &app : install.apps) {
                if (app.id == id) {
                    return true;
                }
            }
        }
        return false;
    };
    QString id = base;
    for (int n = 2; taken(id); ++n) {
        id = base + u'-' + QString::number(n);
    }
    return id;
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
    connect(process, &QProcess::readyReadStandardOutput, this, [this, process, captured] {
        const QString text = QString::fromLocal8Bit(process->readAllStandardOutput());
        *captured += text;
        // curl's progress bar redraws with \r: show its latest state
        const QStringList parts = text.split(u'\r', Qt::SkipEmptyParts);
        if (text.contains(u'\r') && !parts.isEmpty() && !parts.last().trimmed().isEmpty()) {
            statusBar()->showMessage(i18n("Downloading: %1", parts.last().section(u' ', -1).trimmed()));
        }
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

void MainWindow::runProton(const QString &prefix,
                           const QString &target,
                           const QString &options,
                           std::function<void(int)> done,
                           const QMap<QString, QString> &enhancements)
{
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
    statusBar()->showMessage(i18n("Updating GE-Proton…"));
    spawn(
        Launcher::updateCommand(false),
        Output::Background,
        [this, then](int exitCode) {
            updateTitle();
            if (exitCode == 0 && then) {
                then();
            }
        },
        i18n("GE-Proton update failed."));
}

void MainWindow::checkForUpdate()
{
    const Launcher::Command command = Launcher::updateCommand(true);
    auto *process = new QProcess(this);
    connect(process, &QProcess::finished, this, [this, process](int exitCode) {
        const QString latest = QString::fromUtf8(process->readAllStandardOutput()).trimmed();
        const QString installed = Launcher::protonVersion();
        process->deleteLater();
        if (exitCode != 0 || latest.isEmpty() || installed.isEmpty() || latest == installed) {
            return;
        }
        if (KMessageBox::questionTwoActions(this,
                                            i18n("%1 is available (you have %2).", latest, installed),
                                            i18n("GE-Proton Update"),
                                            KGuiItem(i18n("Update"), u"download"_s),
                                            KGuiItem(i18n("Later")))
            == KMessageBox::PrimaryAction) {
            updateProton();
        }
    });
    process->start(command.program, command.args);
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
    if (const auto choice = chooseApps(name, candidates)) {
        addApps(prefix, *choice);
    }
}

std::optional<MainWindow::Choice> MainWindow::chooseApps(const QString &installName, const QStringList &candidates)
{
    static const QRegularExpression junk(u"uninstall|readme|manual|website|support|help|eula|licen[cs]e|forum|home ?page|register|documentation"_s,
                                         QRegularExpression::CaseInsensitiveOption);
    QDialog dialog(this);
    dialog.setWindowTitle(i18n("Add Programs: %1", installName));
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(i18n("Add these programs to gelaunch:"), &dialog));
    auto *list = new QListWidget(&dialog);
    list->setIconSize({32, 32});
    for (const QString &candidate : candidates) {
        auto *item = new QListWidgetItem(programIcon(), QFileInfo(candidate).completeBaseName(), list);
        item->setToolTip(candidate);
        item->setData(Qt::UserRole, candidate);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(junk.match(candidate).hasMatch() ? Qt::Unchecked : Qt::Checked);
    }
    layout->addWidget(list);
    auto *menu = new QCheckBox(i18n("Also add them to the application menu"), &dialog);
    menu->setChecked(true);
    layout->addWidget(menu);
    auto *steam = new QCheckBox(i18n("Also add them to Steam"), &dialog);
    steam->setChecked(Steam::detected());
    steam->setVisible(!Steam::shortcutFiles().isEmpty());
    layout->addWidget(steam);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted) {
        return std::nullopt;
    }

    Choice choice{{}, menu->isChecked(), steam->isVisible() && steam->isChecked()};
    for (int i = 0; i < list->count(); ++i) {
        if (list->item(i)->checkState() == Qt::Checked) {
            choice.targets << list->item(i)->data(Qt::UserRole).toString();
        }
    }
    return choice;
}

void MainWindow::addApps(const QString &prefix, const Choice &choice)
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
            const bool ok = Launcher::writeDesktopFile(app, install->name, QCoreApplication::applicationFilePath());
            if (!ok) {
                KMessageBox::error(this, i18n("Could not write %1.", Launcher::desktopFilePath(app.id)));
            }
        }
        if (choice.addToSteam) {
            QString error;
            if (!Steam::addShortcut(app.name,
                                    QCoreApplication::applicationFilePath(),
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
    if (!Steam::shortcutFiles().isEmpty() && !Steam::removeShortcut(QCoreApplication::applicationFilePath(), u"--run "_s + app.id, &error)) {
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
    const QString exe = app.target.endsWith(u".lnk"_s, Qt::CaseInsensitive) ? Icons::shortcutTarget(install.prefix, app.target) : app.target;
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

std::optional<QStringList> MainWindow::editEnvironment(const QString &title, const QString &description, const QStringList &lines)
{
    QDialog dialog(this);
    dialog.setWindowTitle(title);
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(description + u'\n' + i18n("One KEY=value per line; lines starting with # are ignored."), &dialog));
    auto *edit = new QPlainTextEdit(lines.join(u'\n'), &dialog);
    edit->setPlaceholderText(u"PROTON_ENABLE_WAYLAND=1\nDXVK_HUD=fps"_s);
    layout->addWidget(edit);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(500, 300);
    if (dialog.exec() != QDialog::Accepted) {
        return std::nullopt;
    }
    QStringList result;
    const QStringList entered = edit->toPlainText().split(u'\n');
    for (const QString &line : entered) {
        if (!line.trimmed().isEmpty()) {
            result << line.trimmed();
        }
    }
    return result;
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

    QDialog dialog(this);
    dialog.setWindowTitle(i18n("Enhancements: %1", app.name));
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(i18n("Options left at their default keep the global and install environment. Launch options still override these."), &dialog));
    auto *scroll = new QScrollArea(&dialog);
    scroll->setWidgetResizable(true);
    auto *page = new QWidget(scroll);
    auto *pageLayout = new QVBoxLayout(page);
    scroll->setWidget(page);
    layout->addWidget(scroll);

    // Each option reports its value: empty = default.
    QList<std::pair<QString, std::function<QString()>>> readers;
    QFormLayout *form = nullptr;
    QString section;
    for (const Launcher::Option &option : Launcher::options()) {
        if (option.section != section) {
            section = option.section;
            auto *group = new QGroupBox(section, page);
            form = new QFormLayout(group);
            pageLayout->addWidget(group);
        }
        const QString current = app.enhancements.value(option.key);
        const QString unmet = Launcher::unmetRequirement(option);
        // Each row shows what applies; only a change from the default is stored. The button goes back to the default.
        const QString fallback = Launcher::effectiveDefault(option, environment);
        const QString shown = current.isEmpty() ? fallback : current;
        auto *editor = new QWidget(page);
        auto *row = new QHBoxLayout(editor);
        row->setContentsMargins({});
        auto *reset = new QToolButton(editor);
        reset->setIcon(QIcon::fromTheme(u"edit-undo"_s));
        reset->setToolTip(i18n("Reset to default"));
        reset->setAutoRaise(true);
        reset->setEnabled(shown != fallback);
        if (option.kind == Launcher::Option::Kind::Toggle) {
            auto *buttons = new QButtonGroup(editor);
            const std::pair<QString, QString> states[] = {{i18n("On"), u"1"_s}, {i18n("Off"), u"0"_s}};
            for (const auto &[label, value] : states) {
                auto *radio = new QRadioButton(label, editor);
                radio->setProperty("value", value);
                radio->setChecked(value == shown);
                buttons->addButton(radio);
                row->addWidget(radio);
            }
            row->addStretch();
            auto value = [buttons] {
                return buttons->checkedButton() ? buttons->checkedButton()->property("value").toString() : QString();
            };
            connect(buttons, &QButtonGroup::buttonToggled, reset, [reset, value, fallback] {
                reset->setEnabled(value() != fallback);
            });
            connect(reset, &QToolButton::clicked, editor, [buttons, fallback] {
                for (QAbstractButton *button : buttons->buttons()) {
                    button->setChecked(button->property("value").toString() == fallback);
                }
            });
            readers.append({option.key, [value, fallback] {
                                return value() == fallback ? QString() : value();
                            }});
        } else {
            auto *combo = new QComboBox(editor);
            for (const Launcher::Option::Value &choice : option.choices) {
                QString label = choice.label;
                if (option.key == u"reshade"_s && choice.value == u"auto"_s) {
                    label = i18n("Detected: %1", ReShade::label(ReShade::detect(prefix, app.target)));
                }
                combo->addItem(label, choice.value);
            }
            combo->setCurrentIndex(std::max(0, combo->findData(shown)));
            row->addWidget(combo, 1);
            connect(combo, &QComboBox::currentIndexChanged, reset, [reset, combo, fallback] {
                reset->setEnabled(combo->currentData().toString() != fallback);
            });
            connect(reset, &QToolButton::clicked, combo, [combo, fallback] {
                combo->setCurrentIndex(std::max(0, combo->findData(fallback)));
            });
            readers.append({option.key, [combo, fallback] {
                                const QString value = combo->currentData().toString();
                                return value == fallback ? QString() : value;
                            }});
        }
        row->addWidget(reset);
        QStringList effect = option.variables;
        if (!option.wrapper.isEmpty()) {
            effect.prepend(option.wrapper);
        }
        editor->setToolTip(effect.join(u", "_s));
        editor->setEnabled(unmet.isEmpty());
        form->addRow(unmet.isEmpty() ? option.label : i18n("%1 (%2)", option.label, unmet), editor);
    }
    pageLayout->addStretch();

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(560, 640);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    QMap<QString, QString> chosen;
    for (const auto &[key, read] : std::as_const(readers)) {
        if (const QString value = read(); !value.isEmpty()) {
            chosen.insert(key, value);
        }
    }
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
            statusBar()->showMessage(i18n("Downloading ReShade…"));
            spawn(
                ReShade::downloadCommand(),
                Output::Background,
                [openFolder](int exitCode) {
                    if (exitCode == 0) {
                        openFolder();
                    }
                },
                i18n("Downloading ReShade failed."));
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
    const QString exe = Amethyst::programExe(install, app);
    const auto detected = exe.isEmpty() ? std::nullopt : Amethyst::detect(games, exe, Launcher::gameFolder(install.prefix, exe));
    Amethyst::log(u"detect: %1: target=%2 exe=%3 game folder=%4 -> %5"_s.arg(app.name,
                                                                             app.target,
                                                                             exe.isEmpty() ? u"(not resolved)"_s : exe,
                                                                             exe.isEmpty() ? QString() : Launcher::gameFolder(install.prefix, exe),
                                                                             detected ? detected->id : u"(none)"_s));

    QDialog dialog(this);
    dialog.setWindowTitle(i18n("Add to Amethyst"));
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(
        new QLabel(detected ? i18n("%1 is %2 for Amethyst Mod Manager:", app.name, detected->name) : i18n("Amethyst game for %1 (not detected):", app.name),
                   &dialog));
    auto *combo = new QComboBox(&dialog);
    combo->setPlaceholderText(i18n("Choose a game"));
    for (const Amethyst::Game &game : games) {
        combo->addItem(detected && detected->id == game.id ? i18n("%1 (detected)", game.name) : game.name, game.id);
    }
    const QString preset = !app.amethystGame.isEmpty() ? app.amethystGame : detected ? detected->id : QString();
    combo->setCurrentIndex(combo->findData(preset)); // -1 shows the placeholder
    layout->addWidget(combo);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(app.amethystGame.isEmpty() ? i18n("Add") : i18n("Save"));
    QPushButton *remove = nullptr;
    if (!app.amethystGame.isEmpty()) {
        remove = buttons->addButton(i18n("Remove from Amethyst"), QDialogButtonBox::DestructiveRole);
        connect(remove, &QPushButton::clicked, &dialog, [&dialog] {
            dialog.done(2);
        });
    }
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(480, dialog.sizeHint().height());
    const int result = dialog.exec();
    if (result == QDialog::Rejected || (result == QDialog::Accepted && combo->currentIndex() < 0)) {
        return;
    }
    const QString chosen = result == 2 ? QString() : combo->currentData().toString();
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
    if (const auto lines = editEnvironment(i18n("Global Environment"),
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
    const auto lines = editEnvironment(i18n("Environment: %1", m_installs.at(sel->install).name),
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
    const QString resolved = target.endsWith(u".lnk"_s, Qt::CaseInsensitive) ? Icons::shortcutTarget(install.prefix, target) : target;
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
    const auto chosen = chooseLocation(i18n("Move Prefix"), i18n("Move %1's prefix to:", name), QFileInfo(from).absolutePath());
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
    QString to = parent + u'/' + QFileInfo(from).fileName();
    for (int n = 2; QFileInfo::exists(to); ++n) {
        to = parent + u'/' + QFileInfo(from).fileName() + u'-' + QString::number(n);
    }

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
    if (const auto choice = chooseApps(name, {exe})) {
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
