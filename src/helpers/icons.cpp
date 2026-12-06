// SPDX-FileCopyrightText: 2026 gelaunch contributors

#include "icons.h"
#include "launcher.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QtEndian>

#include <optional>

using namespace Qt::StringLiterals;

namespace
{
// Bounds-checked little-endian reads; any out-of-range read marks the reader as failed.
class Reader
{
public:
    explicit Reader(QByteArrayView data)
        : m_data(data)
    {
    }

    template<typename T>
    T get(qint64 offset)
    {
        if (offset < 0 || offset + qint64(sizeof(T)) > m_data.size()) {
            m_ok = false;
            return 0;
        }
        return qFromLittleEndian<T>(m_data.data() + offset);
    }
    quint8 u8(qint64 offset)
    {
        return get<quint8>(offset);
    }
    quint16 u16(qint64 offset)
    {
        return get<quint16>(offset);
    }
    quint32 u32(qint64 offset)
    {
        return get<quint32>(offset);
    }

    QByteArrayView bytes(qint64 offset, qint64 size)
    {
        if (offset < 0 || size < 0 || offset + size > m_data.size()) {
            m_ok = false;
            return {};
        }
        return m_data.sliced(offset, size);
    }

    QString utf16(qint64 offset, qint64 chars)
    {
        // Windows stores UTF-16LE, which is the host's own char16_t layout here: GE-Proton (and so gelaunch) is
        // x86-64 only, and every current desktop CPU is little-endian. The assert stops a big-endian build.
        static_assert(Q_BYTE_ORDER == Q_LITTLE_ENDIAN, "UTF-16LE strings are read in place");
        const QByteArrayView raw = bytes(offset, chars * 2);
        return QStringView(reinterpret_cast<const char16_t *>(raw.data()), raw.size() / 2).toString();
    }
    QString utf16z(qint64 offset)
    {
        QString out;
        for (qint64 i = offset; ok(); i += 2) {
            const quint16 c = u16(i);
            if (c == 0) {
                break;
            }
            out += QChar(c);
        }
        return out;
    }
    QString latin1z(qint64 offset)
    {
        QString out;
        for (qint64 i = offset; ok(); ++i) {
            const quint8 c = u8(i);
            if (c == 0) {
                break;
            }
            out += QLatin1Char(char(c));
        }
        return out;
    }

    bool ok() const
    {
        return m_ok;
    }

private:
    QByteArrayView m_data;
    bool m_ok = true;
};

// The best icon of a PE file (.exe/.dll): group iconIndex (>= 0: position, < 0: resource id), largest image.
// The headers of a PE file (.exe/.dll) and RVA -> file offset mapping.
class Pe
{
public:
    explicit Pe(QByteArrayView data)
        : r(data)
    {
        if (r.u16(0) != 0x5A4D || r.u32(r.u32(0x3C)) != 0x00004550) { // "MZ", "PE\0\0"
            m_valid = false;
            return;
        }
        const qint64 nt = r.u32(0x3C);
        machine = r.u16(nt + 4);
        const qint64 optional = nt + 24;
        m_directories = optional + (r.u16(optional) == 0x20B ? 112 : 96); // PE32+ : PE32
        for (qint64 s = optional + r.u16(nt + 20), i = 0, count = r.u16(nt + 6); i < count && r.ok(); ++i, s += 40) {
            m_sections << Section{r.u32(s + 12), std::max(r.u32(s + 8), r.u32(s + 16)), r.u32(s + 20)};
        }
        m_valid = r.ok();
    }

    bool valid() const
    {
        return m_valid;
    }
    quint32 directory(int index) ///< RVA of a data directory (1 imports, 2 resources, 13 delay imports)
    {
        return r.u32(m_directories + index * 8);
    }
    qint64 offsetOf(quint32 rva) const
    {
        for (const Section &s : m_sections) {
            if (rva >= s.address && rva - s.address < s.size) {
                return qint64(rva) - s.address + s.raw;
            }
        }
        return -1;
    }

    Reader r;
    quint16 machine = 0;

private:
    struct Section {
        quint32 address, size, raw;
    };
    QList<Section> m_sections;
    qint64 m_directories = 0;
    bool m_valid = true;
};

QImage peIcon(QByteArrayView data, int iconIndex)
{
    Pe pe(data);
    if (!pe.valid()) {
        return {};
    }
    Reader &r = pe.r;
    const quint32 resourceRva = pe.directory(2);
    auto offsetOf = [&pe](quint32 rva) {
        return pe.offsetOf(rva);
    };
    const qint64 resources = offsetOf(resourceRva);
    if (!r.ok() || resourceRva == 0 || resources < 0) {
        return {};
    }

    using Entry = std::pair<quint32, quint32>; // (name or id, target)
    auto entries = [&](quint32 dir) {
        QList<Entry> out;
        const int count = std::min(r.u16(resources + dir + 12) + r.u16(resources + dir + 14), 4096);
        for (int i = 0; i < count && r.ok(); ++i) {
            out << Entry{r.u32(resources + dir + 16 + i * 8), r.u32(resources + dir + 20 + i * 8)};
        }
        return out;
    };
    auto ofType = [&](quint32 type) {
        for (const auto &[id, target] : entries(0)) {
            if (id == type && (target & 0x80000000u)) {
                return entries(target & 0x7FFFFFFFu);
            }
        }
        return QList<Entry>();
    };
    auto dataOf = [&](quint32 target) -> QByteArrayView { // first language
        if (!(target & 0x80000000u)) {
            return {};
        }
        const QList<Entry> languages = entries(target & 0x7FFFFFFFu);
        if (languages.isEmpty() || (languages.first().second & 0x80000000u)) {
            return {};
        }
        const qint64 entry = resources + languages.first().second;
        return r.bytes(offsetOf(r.u32(entry)), r.u32(entry + 4));
    };

    const QList<Entry> groups = ofType(14); // RT_GROUP_ICON
    if (groups.isEmpty()) {
        return {};
    }
    QByteArrayView group;
    if (iconIndex < 0) {
        for (const auto &[id, target] : groups) {
            if (id == quint32(-qint64(iconIndex))) {
                group = dataOf(target);
            }
        }
    } else if (iconIndex < groups.size()) {
        group = dataOf(groups.at(iconIndex).second);
    }
    if (group.isEmpty()) {
        group = dataOf(groups.first().second);
    }

    Reader g(group);
    qint64 best = -1;
    int bestSize = -1;
    int bestBits = -1;
    for (qint64 i = 0, count = g.u16(4); i < count && g.ok(); ++i) {
        const qint64 e = 6 + i * 14;
        const int size = g.u8(e) ? g.u8(e) : 256;
        const int bits = g.u16(e + 6);
        if (size > bestSize || (size == bestSize && bits > bestBits)) {
            best = e;
            bestSize = size;
            bestBits = bits;
        }
    }
    if (best < 0 || !g.ok()) {
        return {};
    }
    const quint16 iconId = g.u16(best + 12);
    QByteArrayView image;
    for (const auto &[id, target] : ofType(3)) { // RT_ICON
        if (id == iconId) {
            image = dataOf(target);
        }
    }
    if (image.isEmpty()) {
        return {};
    }
    if (image.startsWith("\x89PNG")) {
        return QImage::fromData(image, "PNG");
    }
    // Wrap the bare icon image into a one-entry .ico file for Qt's ICO reader.
    QByteArray ico("\0\0\1\0\1\0", 6);
    ico += group.sliced(best, 8).toByteArray(); // width, height, colours, reserved, planes, bit count
    char numbers[8];
    qToLittleEndian(quint32(image.size()), numbers);
    qToLittleEndian(quint32(22), numbers + 4);
    ico += QByteArray(numbers, 8);
    ico += image.toByteArray();
    return QImage::fromData(ico, "ICO");
}

QImage loadIcon(const QString &file, int iconIndex)
{
    const QString suffix = QFileInfo(file).suffix().toLower();
    if (suffix == u"ico"_s || suffix == u"png"_s || suffix == u"bmp"_s) {
        QImageReader reader(file);
        QImage best;
        for (int i = 0; i < std::max(reader.imageCount(), 1); ++i) { // .ico holds several sizes: keep the largest
            reader.jumpToImage(i);
            const QImage image = reader.read();
            if (image.width() > best.width()) {
                best = image;
            }
        }
        return best;
    }
    QFile pe(file);
    if (!pe.open(QIODevice::ReadOnly)) {
        return {};
    }
    const uchar *mapped = pe.map(0, pe.size()); // game executables can be huge: don't read them
    return mapped ? peIcon(QByteArrayView(mapped, pe.size()), iconIndex) : QImage();
}

// Resolves path parts below base the way wine does: case-insensitively.
QString resolve(QString base, const QStringList &parts)
{
    for (const QString &part : parts) {
        if (part == u".."_s) {
            base = QFileInfo(base).absolutePath();
            continue;
        }
        QString next = base + u'/' + part;
        if (!QFileInfo::exists(next)) {
            const QStringList names = QDir(base).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::System);
            for (const QString &name : names) {
                if (name.compare(part, Qt::CaseInsensitive) == 0) {
                    next = base + u'/' + name;
                    break;
                }
            }
        }
        base = next;
    }
    return QFileInfo::exists(base) ? base : QString();
}

QString unixPath(const QString &prefix, QString windows)
{
    const std::pair<QString, QString> variables[] = {
        {u"%SystemRoot%"_s, u"C:\\windows"_s},
        {u"%windir%"_s, u"C:\\windows"_s},
        {u"%ProgramFiles(x86)%"_s, u"C:\\Program Files (x86)"_s},
        {u"%ProgramFiles%"_s, u"C:\\Program Files"_s},
    };
    for (const auto &[variable, value] : variables) {
        windows.replace(variable, value, Qt::CaseInsensitive);
    }
    if (windows.size() < 3 || windows.at(1) != u':') {
        return {};
    }
    // dosdevices/c: -> ../drive_c, z: -> /, so every drive letter maps
    return resolve(prefix + u"/pfx/dosdevices/"_s + windows.at(0).toLower() + u':', windows.mid(3).split(u'\\', Qt::SkipEmptyParts));
}

struct Shortcut {
    QString target; ///< from LinkInfo (Windows path)
    QString relativePath; ///< relative to the .lnk (Windows separators)
    QString iconLocation;
    int iconIndex = 0;
};

std::optional<Shortcut> parseShortcut(QByteArrayView data)
{
    Reader r(data);
    if (r.u32(0) != 0x4C) {
        return std::nullopt;
    }
    const quint32 flags = r.u32(20);
    Shortcut s;
    s.iconIndex = qint32(r.u32(56));
    qint64 pos = 76;
    if (flags & 0x01) { // HasLinkTargetIDList
        pos += 2 + r.u16(pos);
    }
    if (flags & 0x02) { // HasLinkInfo
        const qint64 info = pos;
        if (r.u32(info + 8) & 0x01) { // VolumeIDAndLocalBasePath
            s.target = r.u32(info + 4) >= 0x24 ? r.utf16z(info + r.u32(info + 28)) + r.utf16z(info + r.u32(info + 32))
                                               : r.latin1z(info + r.u32(info + 16)) + r.latin1z(info + r.u32(info + 24));
        }
        pos += r.u32(info);
    }
    const bool unicode = flags & 0x80;
    for (const quint32 flag : {0x04u, 0x08u, 0x10u, 0x20u, 0x40u}) { // name, relative path, working dir, arguments, icon
        if (!(flags & flag)) {
            continue;
        }
        const quint16 count = r.u16(pos);
        pos += 2;
        QString text;
        if (unicode) {
            text = r.utf16(pos, count);
            pos += 2 * qint64(count);
        } else {
            text = QString::fromLatin1(r.bytes(pos, count));
            pos += count;
        }
        if (flag == 0x08) {
            s.relativePath = text;
        } else if (flag == 0x40) {
            s.iconLocation = text;
        }
    }
    return r.ok() ? std::optional(s) : std::nullopt;
}
}

namespace Icons
{

std::optional<PeInfo> peInfo(const QString &file)
{
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly)) {
        return std::nullopt;
    }
    const uchar *mapped = f.map(0, f.size());
    if (!mapped) {
        return std::nullopt;
    }
    Pe pe(QByteArrayView(mapped, f.size()));
    if (!pe.valid()) {
        return std::nullopt;
    }
    PeInfo info{pe.machine == 0x8664 || pe.machine == 0xAA64, {}};
    // Import descriptors are 20 bytes (name RVA at +12), delay-load ones 32 bytes (name RVA at +4).
    for (const auto &[directory, size, nameField] : {std::tuple{1, 20, 12}, std::tuple{13, 32, 4}}) {
        const qint64 start = pe.offsetOf(pe.directory(directory));
        for (qint64 entry = start, n = 0; start >= 0 && n < 1024 && pe.r.ok(); entry += size, ++n) {
            const quint32 nameRva = pe.r.u32(entry + nameField);
            if (nameRva == 0) {
                break;
            }
            info.imports << pe.r.latin1z(pe.offsetOf(nameRva)).toLower();
        }
    }
    return info;
}

QString path(const QString &id)
{
    return Launcher::dataDir() + u"/icons/"_s + id + u".png"_s;
}

QString shortcutTarget(const QString &prefix, const QString &lnk)
{
    QFile file(lnk);
    const auto shortcut = file.open(QIODevice::ReadOnly) ? parseShortcut(file.read(1 << 20)) : std::nullopt;
    if (!shortcut) {
        return {};
    }
    const QString target = unixPath(prefix, shortcut->target);
    if (!target.isEmpty() || shortcut->relativePath.isEmpty()) {
        return target;
    }
    return resolve(QFileInfo(lnk).absolutePath(), QString(shortcut->relativePath).split(u'\\', Qt::SkipEmptyParts));
}

bool extract(const QString &prefix, const QString &target, const QString &id)
{
    QImage image;
    if (target.endsWith(u".lnk"_s, Qt::CaseInsensitive)) {
        QFile file(target);
        const auto shortcut = file.open(QIODevice::ReadOnly) ? parseShortcut(file.read(1 << 20)) : std::nullopt;
        if (!shortcut) {
            return false;
        }
        const QString relative = shortcut->relativePath.isEmpty()
            ? QString()
            : resolve(QFileInfo(target).absolutePath(), QString(shortcut->relativePath).split(u'\\', Qt::SkipEmptyParts));
        const std::pair<QString, int> candidates[] = {
            {unixPath(prefix, shortcut->iconLocation), shortcut->iconIndex},
            {unixPath(prefix, shortcut->target), 0},
            {relative, 0},
        };
        for (const auto &[file, index] : candidates) {
            if (image.isNull() && !file.isEmpty()) {
                image = loadIcon(file, index);
            }
        }
    } else {
        image = loadIcon(target, 0);
    }
    if (image.isNull()) {
        return false;
    }
    QDir().mkpath(Launcher::dataDir() + u"/icons"_s);
    return image.save(path(id), "PNG");
}

}
