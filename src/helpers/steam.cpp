// SPDX-FileCopyrightText: 2026 gelaunch contributors

#include "steam.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QtEndian>

#include <array>
#include <functional>

using namespace Qt::StringLiterals;

namespace
{
// Binary VDF: <type byte><key>\0<value>, maps end with 0x08.
enum Type : quint8 {
    Map = 0x00,
    String = 0x01,
    Int32 = 0x02,
    Float = 0x03,
    Pointer = 0x04,
    Color = 0x06,
    UInt64 = 0x07,
    End = 0x08,
};

struct Node {
    quint8 type = Map;
    QByteArray key;
    QByteArray value; ///< scalar payload, strings without their \0
    QList<Node> children;
};

bool parseMap(const QByteArray &data, qsizetype &pos, QList<Node> &out)
{
    while (pos < data.size()) {
        Node node;
        node.type = quint8(data.at(pos++));
        if (node.type == End) {
            return true;
        }
        const qsizetype keyEnd = data.indexOf('\0', pos);
        if (keyEnd < 0) {
            return false;
        }
        node.key = data.mid(pos, keyEnd - pos);
        pos = keyEnd + 1;
        qsizetype size = 0;
        switch (node.type) {
        case Map:
            if (!parseMap(data, pos, node.children)) {
                return false;
            }
            break;
        case String: {
            const qsizetype end = data.indexOf('\0', pos);
            if (end < 0) {
                return false;
            }
            node.value = data.mid(pos, end - pos);
            pos = end + 1;
            break;
        }
        case Int32:
        case Float:
        case Pointer:
        case Color:
            size = 4;
            break;
        case UInt64:
            size = 8;
            break;
        default:
            return false; // unknown type: refuse rather than corrupt the user's shortcuts
        }
        if (size > 0) {
            if (pos + size > data.size()) {
                return false;
            }
            node.value = data.mid(pos, size);
            pos += size;
        }
        out << node;
    }
    return false; // missing end marker
}

void writeMap(QByteArray &out, const QList<Node> &nodes)
{
    for (const Node &node : nodes) {
        out += char(node.type);
        out += node.key;
        out += '\0';
        if (node.type == Map) {
            writeMap(out, node.children);
        } else {
            out += node.value;
            if (node.type == String) {
                out += '\0';
            }
        }
    }
    out += char(End);
}

Node string(const char *key, const QString &value)
{
    return Node{String, key, value.toUtf8(), {}};
}

Node int32(const char *key, quint32 value)
{
    QByteArray bytes(4, '\0');
    qToLittleEndian(value, bytes.data());
    return Node{Int32, key, bytes, {}};
}

QByteArray field(const Node &entry, const char *key)
{
    for (const Node &child : entry.children) {
        if (child.key.compare(key, Qt::CaseInsensitive) == 0) {
            return child.value;
        }
    }
    return {};
}

quint32 crc32(const QByteArray &data)
{
    static const std::array<quint32, 256> table = [] {
        std::array<quint32, 256> t{};
        for (quint32 i = 0; i < 256; ++i) {
            quint32 c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            }
            t[i] = c;
        }
        return t;
    }();
    quint32 crc = 0xFFFFFFFFu;
    for (const char byte : data) {
        crc = table[(crc ^ quint8(byte)) & 0xFFu] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

QString quoted(const QString &path)
{
    return u'"' + path + u'"';
}

// Applies edit to the "shortcuts" map of every user's shortcuts.vdf; files are only written when edit returns true.
bool editShortcuts(const std::function<bool(QList<Node> &)> &edit, QString *error)
{
    const QStringList files = Steam::shortcutFiles();
    if (files.isEmpty()) {
        *error = u"no Steam user found"_s;
        return false;
    }
    bool ok = true;
    for (const QString &path : files) {
        QList<Node> root;
        QFile file(path);
        if (file.exists()) {
            if (!file.open(QIODevice::ReadOnly)) {
                *error = path + u": "_s + file.errorString();
                ok = false;
                continue;
            }
            const QByteArray data = file.readAll();
            file.close();
            qsizetype pos = 0;
            if (!data.isEmpty() && !parseMap(data, pos, root)) {
                *error = path + u": unrecognised format, left untouched"_s;
                ok = false;
                continue;
            }
        }

        Node *shortcuts = nullptr;
        for (Node &node : root) {
            if (node.type == Map && node.key.compare("shortcuts", Qt::CaseInsensitive) == 0) {
                shortcuts = &node;
            }
        }
        if (!shortcuts) {
            root << Node{Map, "shortcuts", {}, {}};
            shortcuts = &root.last();
        }
        if (!edit(shortcuts->children)) {
            continue;
        }
        for (qsizetype i = 0; i < shortcuts->children.size(); ++i) { // entries are keyed 0, 1, 2…
            shortcuts->children[i].key = QByteArray::number(i);
        }

        QByteArray out;
        writeMap(out, root);
        if (file.exists()) {
            QFile::remove(path + u".gelaunch-backup"_s);
            QFile::copy(path, path + u".gelaunch-backup"_s);
        }
        QSaveFile save(path);
        if (!save.open(QIODevice::WriteOnly) || save.write(out) != out.size() || !save.commit()) {
            *error = path + u": "_s + save.errorString();
            ok = false;
        }
    }
    return ok;
}

// Steam's own locations (~/.steam/steam is normally a symlink to the XDG one), canonical and de-duplicated.
QStringList roots()
{
    QStringList out;
    const QStringList candidates{QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + u"/Steam"_s, QDir::homePath() + u"/.steam/steam"_s};
    for (const QString &root : candidates) {
        const QString canonical = QFileInfo(root).canonicalFilePath();
        if (!canonical.isEmpty() && !out.contains(canonical)) {
            out << canonical;
        }
    }
    return out;
}

auto matches(const QString &exe, const QString &launchOptions)
{
    return [exe = quoted(exe).toUtf8(), options = launchOptions.toUtf8()](const Node &entry) {
        return field(entry, "Exe") == exe && field(entry, "LaunchOptions") == options;
    };
}
}

namespace Steam
{

bool steamDeck()
{
    QFile product(u"/sys/devices/virtual/dmi/id/product_name"_s);
    const QByteArray name = product.open(QIODevice::ReadOnly) ? product.readAll().trimmed() : QByteArray();
    return qEnvironmentVariable("SteamDeck") == u"1"_s || name == "Jupiter" || name == "Galileo";
}

bool detected()
{
    if (steamDeck() || qEnvironmentVariable("SteamOS") == u"1"_s || qEnvironmentVariableIsSet("SteamGameId")) {
        return true;
    }
    QFile osRelease(u"/etc/os-release"_s);
    return osRelease.open(QIODevice::ReadOnly) && osRelease.readAll().contains("\nID=steamos");
}

QStringList libraryFolders()
{
    static const QRegularExpression pathEntry(u"\"path\"\\s+\"((?:[^\"\\\\]|\\\\.)*)\""_s);
    QStringList libraries;
    for (const QString &root : roots()) {
        QFile vdf(root + u"/steamapps/libraryfolders.vdf"_s);
        if (!vdf.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QString text = QString::fromUtf8(vdf.readAll());
        for (auto it = pathEntry.globalMatch(text); it.hasNext();) {
            const QString path = it.next().captured(1).replace(u"\\\\"_s, u"\\"_s);
            if (QFileInfo(path).isDir() && !libraries.contains(path)) {
                libraries << path;
            }
        }
    }
    return libraries;
}

QStringList shortcutFiles()
{
    QStringList files;
    for (const QString &canonical : roots()) {
        const QDir userdata(canonical + u"/userdata"_s);
        const QStringList users = userdata.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QString &user : users) {
            bool numeric = false;
            if (user.toULongLong(&numeric) > 0 && numeric && QFileInfo(userdata.filePath(user) + u"/config"_s).isDir()) {
                files << userdata.filePath(user) + u"/config/shortcuts.vdf"_s;
            }
        }
    }
    return files;
}

bool running()
{
    QFile pidFile(QDir::homePath() + u"/.steam/steam.pid"_s);
    if (!pidFile.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QByteArray pid = pidFile.readAll().trimmed();
    return !pid.isEmpty() && QFileInfo::exists(u"/proc/"_s + QString::fromLatin1(pid));
}

bool addShortcut(const QString &name, const QString &exe, const QString &launchOptions, const QString &icon, QString *error)
{
    return editShortcuts(
        [&](QList<Node> &entries) {
            entries.removeIf(matches(exe, launchOptions));
            Node entry{Map, {}, {}, {}};
            entry.children = {
                int32("appid", crc32((quoted(exe) + name).toUtf8()) | 0x80000000u), // how Steam derives non-Steam ids
                string("AppName", name),
                string("Exe", quoted(exe)),
                string("StartDir", quoted(QFileInfo(exe).absolutePath())),
                string("icon", icon),
                string("ShortcutPath", {}),
                string("LaunchOptions", launchOptions),
                int32("IsHidden", 0),
                int32("AllowDesktopConfig", 1),
                int32("AllowOverlay", 1),
                int32("OpenVR", 0),
                int32("Devkit", 0),
                string("DevkitGameID", {}),
                int32("DevkitOverrideAppID", 0),
                int32("LastPlayTime", 0),
                string("FlatpakAppID", {}),
                Node{Map, "tags", {}, {}},
            };
            entries << entry;
            return true;
        },
        error);
}

bool removeShortcut(const QString &exe, const QString &launchOptions, QString *error)
{
    return editShortcuts(
        [&](QList<Node> &entries) {
            return entries.removeIf(matches(exe, launchOptions)) > 0;
        },
        error);
}

}
