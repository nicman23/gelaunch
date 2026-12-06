// SPDX-FileCopyrightText: 2026 gelaunch contributors

#include "dialogs.h"
#include "reshade.h"
#include "steam.h"

#include <KFormat>
#include <KLocalizedString>

#include <QAbstractButton>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QStorageInfo>
#include <QToolButton>
#include <QVBoxLayout>

#include <functional>

using namespace Qt::StringLiterals;

namespace Dialogs
{

QIcon programIcon()
{
    return QIcon::fromTheme(u"application-x-ms-dos-executable"_s);
}

std::optional<AppChoice> chooseApps(QWidget *parent, const QString &installName, const QStringList &candidates)
{
    static const QRegularExpression junk(u"uninstall|readme|manual|website|support|help|eula|licen[cs]e|forum|home ?page|register|documentation"_s,
                                         QRegularExpression::CaseInsensitiveOption);
    QDialog dialog(parent);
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
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted) {
        return std::nullopt;
    }

    AppChoice choice{{}, menu->isChecked(), steam->isVisible() && steam->isChecked()};
    for (int i = 0; i < list->count(); ++i) {
        if (list->item(i)->checkState() == Qt::Checked) {
            choice.targets << list->item(i)->data(Qt::UserRole).toString();
        }
    }
    return choice;
}

std::optional<QString> chooseLocation(QWidget *parent, const QString &title, const QString &text, const QString &exclude)
{
    QDialog dialog(parent);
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
    QObject::connect(browse, &QPushButton::clicked, &dialog, [&dialog, combo, addPlace] {
        const QString chosen = QFileDialog::getExistingDirectory(&dialog, i18n("Choose a Folder"), combo->currentData().toString());
        if (!chosen.isEmpty()) {
            addPlace(i18n("Other"), chosen);
            combo->setCurrentIndex(combo->findData(QDir::cleanPath(chosen)));
        }
    });

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(600, dialog.sizeHint().height());
    if (dialog.exec() != QDialog::Accepted || combo->currentIndex() < 0) {
        return std::nullopt;
    }
    return combo->currentData().toString();
}

std::optional<QStringList> editEnvironment(QWidget *parent, const QString &title, const QString &description, const QStringList &lines)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(title);
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(description + u'\n' + i18n("One KEY=value per line; lines starting with # are ignored."), &dialog));
    auto *edit = new QPlainTextEdit(lines.join(u'\n'), &dialog);
    edit->setPlaceholderText(u"PROTON_ENABLE_WAYLAND=1\nDXVK_HUD=fps"_s);
    layout->addWidget(edit);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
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

std::optional<QMap<QString, QString>> editEnhancements(QWidget *parent, const QString &prefix, const Launcher::App &app, const QStringList &installEnvironment)
{
    QDialog dialog(parent);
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
        const QString fallback = Launcher::effectiveDefault(option, installEnvironment);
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
            QObject::connect(buttons, &QButtonGroup::buttonToggled, reset, [reset, value, fallback] {
                reset->setEnabled(value() != fallback);
            });
            QObject::connect(reset, &QToolButton::clicked, editor, [buttons, fallback] {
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
            QObject::connect(combo, &QComboBox::currentIndexChanged, reset, [reset, combo, fallback] {
                reset->setEnabled(combo->currentData().toString() != fallback);
            });
            QObject::connect(reset, &QToolButton::clicked, combo, [combo, fallback] {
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
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(560, 640);
    if (dialog.exec() != QDialog::Accepted) {
        return std::nullopt;
    }

    QMap<QString, QString> chosen;
    for (const auto &[key, read] : std::as_const(readers)) {
        if (const QString value = read(); !value.isEmpty()) {
            chosen.insert(key, value);
        }
    }
    return chosen;
}

std::optional<AmethystChoice>
chooseAmethystGame(QWidget *parent, const Launcher::App &app, const QList<Amethyst::Game> &games, const std::optional<Amethyst::Game> &detected)
{
    QDialog dialog(parent);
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
        QObject::connect(remove, &QPushButton::clicked, &dialog, [&dialog] {
            dialog.done(2);
        });
    }
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(480, dialog.sizeHint().height());
    const int result = dialog.exec();
    if (result == QDialog::Rejected || (result == QDialog::Accepted && combo->currentIndex() < 0)) {
        return std::nullopt;
    }
    return AmethystChoice{result == 2 ? QString() : combo->currentData().toString()};
}

}
