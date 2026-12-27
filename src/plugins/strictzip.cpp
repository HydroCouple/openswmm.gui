/**
 * @file strictzip.cpp
 * @brief Reading and unpacking a ZIP archive that is not trusted.
 * @details `readDirectory` applies every rule that needs no file data: it reads the end
 * record, the central directory and each local header. Unpacking runs it first, then
 * inflates each file with zlib in pieces, counting and checksumming as it goes, and takes
 * back everything it wrote if any file fails. Sizes and checksums are the central
 * directory's; the local headers only have to agree on name, method and encryption.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "plugins/strictzip.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QLocale>
#include <QRegularExpression>
#include <QStringDecoder>
#include <QtEndian>
#include <algorithm>

#include <zlib.h>

namespace openswmmvis
{
namespace
{
constexpr quint32 kLocalRecord = 0x04034b50;     // "PK\3\4"
constexpr quint32 kDirectoryRecord = 0x02014b50; // "PK\1\2"
constexpr quint32 kZip64Locator = 0x07064b50;    // "PK\6\7"
constexpr qint64 kLocalBytes = 30;
constexpr qint64 kDirectoryBytes = 46;
constexpr qint64 kEndBytes = 22;
constexpr quint16 kEncrypted = 0x0041; ///< General-purpose bits 0 and 6.
constexpr quint16 kUtf8Names = 0x0800; ///< General-purpose bit 11.
constexpr quint16 kStored = 0;
constexpr quint16 kDeflated = 8;
constexpr quint16 kZip64Extra = 0x0001;
constexpr quint32 kTypeMask = 0170000; ///< The file type in a Unix mode.
constexpr quint32 kRegular = 0100000;
constexpr quint32 kFolder = 0040000;
constexpr quint32 kLink = 0120000;
constexpr qint64 kRatioFloor = qint64(1) << 20; ///< Smaller files are not held to the ratio.
constexpr int kChunk = 64 * 1024;

/// An entry with what unpacking needs of its record.
struct Item {
    StrictZipEntry entry;
    QByteArray name; ///< The name's bytes as the directory has them.
    QString key;     ///< The path as a file system that ignores case and form sees it.
    quint16 method = 0;
    quint32 crc = 0;
    qint64 packed = 0; ///< Bytes the data takes in the archive.
    qint64 header = 0; ///< Where the local header starts.
    qint64 data = 0;   ///< Where the data starts.
};

quint16 u16(const QByteArray &bytes, qsizetype at)
{
    return qFromLittleEndian<quint16>(bytes.constData() + at);
}

quint32 u32(const QByteArray &bytes, qsizetype at)
{
    return qFromLittleEndian<quint32>(bytes.constData() + at);
}

bool refuse(QString *why, const QString &reason)
{
    if (why)
        *why = reason;
    return false;
}

/// Exactly `count` bytes of the file from `at`; false if the file does not hold them.
bool readAt(QFile &file, qint64 at, qint64 count, QByteArray *bytes)
{
    if (at < 0 || at + count > file.size() || !file.seek(at))
        return false;
    *bytes = file.read(count);
    return bytes->size() == count;
}

/// A name fit to put in a message: nothing that cannot be shown, and not too long.
QString shown(const QByteArray &name)
{
    QString text = QString::fromUtf8(name);
    for (QChar &character : text)
        if (!character.isPrint() && !character.isSurrogate())
            character = QChar::ReplacementCharacter;
    return text.size() > 80 ? text.left(79) + QChar(0x2026) : text;
}

/// Whether an extra field carries the ZIP64 record.
bool hasZip64(const QByteArray &extra)
{
    for (qsizetype at = 0; at + 4 <= extra.size(); at += 4 + u16(extra, at + 2))
        if (u16(extra, at) == kZip64Extra)
            return true;
    return false;
}

/// The path a name stands for and whether it is a folder; false for a name that is refused.
bool readName(const QByteArray &name, bool utf8, const StrictZipLimits &limits,
              StrictZipEntry *entry, QString *why)
{
    if (name.isEmpty())
        return refuse(why, QCoreApplication::translate(
                               "StrictZip", "The archive holds an entry that has no name."));
    QStringDecoder decoder(QStringDecoder::Utf8);
    const QString text = decoder(name);
    const bool plain =
        std::all_of(name.cbegin(), name.cend(), [](char byte) { return uchar(byte) < 0x80; });
    const QString quoted = shown(name);
    // Decoding and encoding again must give the same bytes, so nothing was repaired on the way;
    // a byte order mark is refused by name, whether or not the decoder drops it.
    if (decoder.hasError() || text.toUtf8() != name || name.startsWith("\xef\xbb\xbf") ||
        !(utf8 || plain))
        return refuse(why, QCoreApplication::translate(
                               "StrictZip",
                               "The archive holds an entry, \"%1\", whose name is not valid text.")
                               .arg(quoted));
    if (text.startsWith(QLatin1Char('/')) || text.contains(QLatin1Char('\\')) ||
        text.contains(QLatin1Char(':')))
        return refuse(why, QCoreApplication::translate(
                               "StrictZip", "The archive holds an entry, \"%1\", whose path is "
                                            "absolute, names a drive or uses a backslash.")
                               .arg(quoted));
    if (std::any_of(text.cbegin(), text.cend(),
                    [](QChar character) { return character.category() == QChar::Other_Control; }))
        return refuse(why, QCoreApplication::translate(
                               "StrictZip", "The archive holds an entry, \"%1\", whose name "
                                            "contains a control character.")
                               .arg(quoted));

    entry->directory = text.endsWith(QLatin1Char('/'));
    entry->path = entry->directory ? text.chopped(1) : text;
    const QStringList parts = entry->path.split(QLatin1Char('/'));
    if (entry->path.size() > limits.maxPathLength)
        return refuse(why, QCoreApplication::translate(
                               "StrictZip", "The archive holds an entry, \"%1\", whose path is "
                                            "longer than %2 characters.")
                               .arg(quoted)
                               .arg(limits.maxPathLength));
    if (parts.size() - (entry->directory ? 0 : 1) > limits.maxDepth)
        return refuse(
            why, QCoreApplication::translate(
                     "StrictZip", "The archive holds an entry, \"%1\", more than %2 folders deep.")
                     .arg(quoted)
                     .arg(limits.maxDepth));
    // What Windows keeps for devices, whatever follows the first dot.
    static const QRegularExpression reserved(
        QStringLiteral("^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9]) *(\\.|\\z)"),
        QRegularExpression::CaseInsensitiveOption);
    for (const QString &part : parts) {
        if (part.isEmpty())
            return refuse(why, QCoreApplication::translate(
                                   "StrictZip", "The archive holds an entry, \"%1\", whose path "
                                                "has an empty part.")
                                   .arg(quoted));
        if (part == QLatin1String(".") || part == QLatin1String("..") ||
            part.endsWith(QLatin1Char(' ')) || part.endsWith(QLatin1Char('.')))
            return refuse(why, QCoreApplication::translate(
                                   "StrictZip", "The archive holds an entry, \"%1\", whose path "
                                                "has a part that is \".\" or \"..\", or that "
                                                "ends in a space or a dot.")
                                   .arg(quoted));
        if (reserved.match(part).hasMatch())
            return refuse(why, QCoreApplication::translate(
                                   "StrictZip", "The archive holds an entry, \"%1\", whose path "
                                                "uses a name that Windows reserves.")
                                   .arg(quoted));
    }
    return true;
}

/// Every entry of an open archive, after every rule that needs no file data; false if refused.
bool readDirectory(QFile &file, const StrictZipLimits &limits, QList<Item> *items, QString *why)
{
    const QString damaged =
        QCoreApplication::translate("StrictZip", "The archive's list of contents is damaged.");
    // The end record is the last thing in the file but for a comment of at most 65535 bytes.
    const qint64 size = file.size();
    const qint64 tailAt = qMax<qint64>(0, size - kEndBytes - 0xFFFF);
    QByteArray start, tail;
    const bool readable = readAt(file, 0, qMin<qint64>(size, 2), &start) &&
                          readAt(file, tailAt, size - tailAt, &tail);
    const qsizetype found =
        readable && size >= kEndBytes
            ? tail.lastIndexOf(QByteArrayView("PK\x05\x06", 4), tail.size() - kEndBytes)
            : -1;
    if (found < 0)
        return refuse(
            why, start == "PK"
                     ? QCoreApplication::translate("StrictZip",
                                                   "The archive is incomplete: the list of its "
                                                   "contents is missing.")
                     : QCoreApplication::translate("StrictZip", "The file is not a ZIP archive."));
    const qint64 endAt = tailAt + found;
    if (endAt + kEndBytes + u16(tail, found + 20) != size)
        return refuse(why, QCoreApplication::translate(
                               "StrictZip", "The archive does not end where it says it does."));
    const quint16 disk = u16(tail, found + 4), directoryDisk = u16(tail, found + 6);
    const quint16 countHere = u16(tail, found + 8), count = u16(tail, found + 10);
    const quint32 directoryBytes = u32(tail, found + 12), directoryAt = u32(tail, found + 16);
    const QString zip64 = QCoreApplication::translate(
        "StrictZip", "The archive uses the ZIP64 format, which is not accepted.");
    const QString split = QCoreApplication::translate(
        "StrictZip", "The archive is split over several disks, which is not accepted.");
    QByteArray locator;
    if (disk == 0xFFFF || directoryDisk == 0xFFFF || countHere == 0xFFFF || count == 0xFFFF ||
        directoryBytes == 0xFFFFFFFF || directoryAt == 0xFFFFFFFF ||
        (readAt(file, endAt - 20, 4, &locator) && u32(locator, 0) == kZip64Locator))
        return refuse(why, zip64);
    if (disk != 0 || directoryDisk != 0 || countHere != count)
        return refuse(why, split);
    // Bytes put before or after the archive without correcting it show here.
    if (qint64(directoryAt) + directoryBytes != endAt)
        return refuse(why, QCoreApplication::translate(
                               "StrictZip", "The archive's list of contents is not where the "
                                            "archive says it is."));
    if (count > limits.maxEntries)
        return refuse(why,
                      QCoreApplication::translate(
                          "StrictZip", "The archive holds %1 entries, more than the %2 accepted.")
                          .arg(count)
                          .arg(limits.maxEntries));

    qint64 at = directoryAt, total = 0;
    for (int index = 0; index < count; ++index) {
        QByteArray record, extra;
        Item item;
        if (!readAt(file, at, kDirectoryBytes, &record) || u32(record, 0) != kDirectoryRecord)
            return refuse(why, damaged);
        const quint16 madeBy = u16(record, 4), flags = u16(record, 8);
        const quint32 packed = u32(record, 20), unpacked = u32(record, 24);
        const quint16 nameBytes = u16(record, 28), extraBytes = u16(record, 30);
        const quint16 firstDisk = u16(record, 34);
        const quint32 attributes = u32(record, 38), header = u32(record, 42);
        const qint64 next = at + kDirectoryBytes + nameBytes + extraBytes + u16(record, 32);
        if (next > endAt || !readAt(file, at + kDirectoryBytes, nameBytes, &item.name) ||
            !readAt(file, at + kDirectoryBytes + nameBytes, extraBytes, &extra))
            return refuse(why, damaged);
        at = next;
        item.method = u16(record, 10);
        item.crc = u32(record, 16);
        item.packed = packed;
        item.header = header;
        item.entry.size = unpacked;

        if (!readName(item.name, flags & kUtf8Names, limits, &item.entry, why))
            return false;
        const QString quoted = shown(item.name);
        if (packed == 0xFFFFFFFF || unpacked == 0xFFFFFFFF || header == 0xFFFFFFFF ||
            firstDisk == 0xFFFF || hasZip64(extra))
            return refuse(why, zip64);
        if (firstDisk != 0)
            return refuse(why, split);
        if (flags & kEncrypted)
            return refuse(why, QCoreApplication::translate(
                                   "StrictZip", "The archive holds an encrypted file, \"%1\", "
                                                "which is not allowed.")
                                   .arg(quoted));
        if (item.method != kStored && item.method != kDeflated)
            return refuse(why, QCoreApplication::translate(
                                   "StrictZip", "The archive packs \"%1\" with a method that is "
                                                "not accepted.")
                                   .arg(quoted));
        // An archive made on Unix says what kind of thing each entry is; 0 means a plain file.
        const quint32 mode = madeBy >> 8 == 3 ? attributes >> 16 : 0, type = mode & kTypeMask;
        if (type != 0 && type != kRegular && type != kFolder)
            return refuse(why, (type == kLink
                                    ? QCoreApplication::translate(
                                          "StrictZip",
                                          "The archive holds a link, \"%1\", which is not allowed.")
                                    : QCoreApplication::translate(
                                          "StrictZip", "The archive holds a special file, \"%1\", "
                                                       "which is not allowed."))
                                   .arg(quoted));
        if ((type != 0 && (type == kFolder) != item.entry.directory) ||
            (item.entry.directory ? unpacked != 0 : item.method == kStored && packed != unpacked))
            return refuse(why,
                          QCoreApplication::translate(
                              "StrictZip", "The archive's record of \"%1\" contradicts itself.")
                              .arg(quoted));
        item.entry.executable = !item.entry.directory && (mode & 0100);

        total += unpacked;
        if (unpacked > limits.maxEntryBytes)
            return refuse(why, QCoreApplication::translate(
                                   "StrictZip", "The archive holds a file, \"%1\", larger than "
                                                "the %2 accepted for one file.")
                                   .arg(quoted, QLocale().formattedDataSize(limits.maxEntryBytes)));
        if (total > limits.maxTotalBytes)
            return refuse(why,
                          QCoreApplication::translate(
                              "StrictZip", "The archive would unpack to more than the %1 accepted.")
                              .arg(QLocale().formattedDataSize(limits.maxTotalBytes)));
        if (unpacked > kRatioFloor && qint64(unpacked) > qint64(packed) * limits.maxRatio)
            return refuse(why, QCoreApplication::translate(
                                   "StrictZip", "The archive holds a file, \"%1\", that is "
                                                "packed too small for its size to be trusted.")
                                   .arg(quoted));
        items->append(item);
    }
    if (at != endAt)
        return refuse(why, damaged);

    // Paths that a file system ignoring case and Unicode form would merge, and a file that
    // another entry needs as a folder.
    QHash<QString, const Item *> seen;
    for (Item &item : *items) {
        item.key = item.entry.path.normalized(QString::NormalizationForm_C)
                       .toCaseFolded()
                       .normalized(QString::NormalizationForm_C);
        if (const Item *other = seen.value(item.key))
            return refuse(why, QCoreApplication::translate(
                                   "StrictZip", "The archive holds \"%1\" and \"%2\", which a "
                                                "computer may take for the same name.")
                                   .arg(shown(other->name), shown(item.name)));
        seen.insert(item.key, &item);
    }
    for (const Item &item : std::as_const(*items)) {
        for (qsizetype slash = item.key.indexOf(QLatin1Char('/')); slash >= 0;
             slash = item.key.indexOf(QLatin1Char('/'), slash + 1)) {
            const Item *parent = seen.value(item.key.left(slash));
            if (parent && !parent->entry.directory)
                return refuse(why, QCoreApplication::translate(
                                       "StrictZip", "The archive holds \"%1\" both as a file "
                                                    "and as a folder.")
                                       .arg(shown(parent->name)));
        }
    }

    // Each local header must be where the directory says, agree with it, and keep its data
    // clear of the directory and of every other entry.
    QList<const Item *> order;
    for (Item &item : *items) {
        QByteArray record, name, extra;
        const QString quoted = shown(item.name);
        const bool held =
            readAt(file, item.header, kLocalBytes, &record) && u32(record, 0) == kLocalRecord;
        item.data = held ? item.header + kLocalBytes + u16(record, 26) + u16(record, 28) : 0;
        if (!held || item.data + item.packed > directoryAt ||
            !readAt(file, item.header + kLocalBytes, u16(record, 26), &name) ||
            !readAt(file, item.header + kLocalBytes + u16(record, 26), u16(record, 28), &extra))
            return refuse(why, QCoreApplication::translate(
                                   "StrictZip", "The archive's data for \"%1\" is not where its "
                                                "list of contents says it is.")
                                   .arg(quoted));
        if (u32(record, 18) == 0xFFFFFFFF || u32(record, 22) == 0xFFFFFFFF || hasZip64(extra))
            return refuse(why, zip64);
        if (name != item.name || u16(record, 8) != item.method || (u16(record, 6) & kEncrypted))
            return refuse(why, QCoreApplication::translate(
                                   "StrictZip", "The archive describes \"%1\" in two ways that "
                                                "disagree.")
                                   .arg(quoted));
        order.append(&item);
    }
    std::sort(order.begin(), order.end(),
              [](const Item *one, const Item *other) { return one->header < other->header; });
    for (qsizetype index = 1; index < order.size(); ++index) {
        const Item *before = order.at(index - 1);
        if (order.at(index)->header < before->data + before->packed)
            return refuse(why, QCoreApplication::translate(
                                   "StrictZip", "The archive holds \"%1\" and \"%2\" in the "
                                                "same place.")
                                   .arg(shown(before->name), shown(order.at(index)->name)));
    }
    return true;
}

bool openArchive(QFile &file, QString *why)
{
    return file.open(QIODevice::ReadOnly) ||
           refuse(why, QCoreApplication::translate("StrictZip", "The archive cannot be opened."));
}

/// Write one entry under `root`, noting in `written` each file and folder made.
bool unpack(QFile &archive, const Item &item, const QString &root, QStringList *written,
            QString *why)
{
    const QString quoted = shown(item.name);
    const QString unwritten =
        QCoreApplication::translate("StrictZip", "\"%1\" could not be written.").arg(quoted);
    const QString outside = QCoreApplication::translate(
                                "StrictZip", "The archive holds an entry, \"%1\", that would be "
                                             "written outside the folder.")
                                .arg(quoted);
    // Folders are made one at a time, so that none is ever reached through a link.
    const QStringList parts = item.entry.path.split(QLatin1Char('/'));
    QString folder = root;
    for (qsizetype index = 0; index < parts.size() - (item.entry.directory ? 0 : 1); ++index) {
        folder += QLatin1Char('/') + parts.at(index);
        const QFileInfo info(folder);
        if (info.isSymLink() || (info.exists() && !info.isDir()))
            return refuse(why, outside);
        if (!info.exists()) {
            if (!QDir().mkdir(folder))
                return refuse(why, unwritten);
            written->append(folder);
        }
    }
    // The name rules already keep every path inside; this is the second lock on that door.
    const QString resolved = QFileInfo(folder).canonicalFilePath();
    if (resolved != root && !resolved.startsWith(root + QLatin1Char('/')))
        return refuse(why, outside);
    if (item.entry.directory)
        return true;

    QFile file(resolved + QLatin1Char('/') + parts.constLast());
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) // Never through an existing link.
        return refuse(why, unwritten);
    written->append(file.fileName());

    QString problem;
    qint64 made = 0;
    uLong crc = crc32(0, nullptr, 0);
    const auto put = [&](const char *bytes, qint64 count) {
        // Stop before the first byte too many is written, so nothing can fill the disk.
        if (made + count > item.entry.size) {
            problem = QCoreApplication::translate(
                          "StrictZip", "\"%1\" unpacks to more than the archive says it holds.")
                          .arg(quoted);
            return;
        }
        if (file.write(bytes, count) != count)
            problem = unwritten;
        crc = crc32(crc, reinterpret_cast<const Bytef *>(bytes), uInt(count));
        made += count;
    };
    const QString corrupt =
        QCoreApplication::translate("StrictZip", "The archive's data for \"%1\" is damaged.")
            .arg(quoted);
    const bool deflated = item.method == kDeflated;
    z_stream stream{};
    if (deflated && inflateInit2(&stream, -MAX_WBITS) != Z_OK)
        return refuse(why, corrupt);
    QByteArray input(kChunk, Qt::Uninitialized), output(kChunk, Qt::Uninitialized);
    qint64 left = item.packed;
    bool ended = !deflated;
    if (!archive.seek(item.data))
        problem = corrupt;
    while (problem.isEmpty() && left > 0 && !(deflated && ended)) {
        const qint64 got = archive.read(input.data(), qMin<qint64>(left, kChunk));
        if (got <= 0) {
            problem = corrupt;
            break;
        }
        left -= got;
        if (!deflated) {
            put(input.constData(), got);
            continue;
        }
        stream.next_in = reinterpret_cast<Bytef *>(input.data());
        stream.avail_in = uInt(got);
        do {
            stream.next_out = reinterpret_cast<Bytef *>(output.data());
            stream.avail_out = kChunk;
            const int result = inflate(&stream, Z_NO_FLUSH);
            if (result != Z_OK && result != Z_STREAM_END && result != Z_BUF_ERROR) {
                problem = corrupt;
                break;
            }
            put(output.constData(), kChunk - stream.avail_out);
            ended = result == Z_STREAM_END;
        } while (problem.isEmpty() && !ended && stream.avail_out == 0);
    }
    // A deflate stream must end, and end exactly where the entry's data does.
    if (problem.isEmpty() && deflated && (!ended || left > 0 || stream.avail_in > 0))
        problem = corrupt;
    if (deflated)
        inflateEnd(&stream);
    if (problem.isEmpty() && made != item.entry.size)
        problem = QCoreApplication::translate(
                      "StrictZip", "\"%1\" unpacks to less than the archive says it holds.")
                      .arg(quoted);
    if (problem.isEmpty() && quint32(crc) != item.crc)
        problem = QCoreApplication::translate(
                      "StrictZip", "\"%1\" does not match the checksum the archive gives for it.")
                      .arg(quoted);
    // Plain permissions only: never the archive's setuid, setgid or sticky bits.
    auto permissions = QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ReadGroup |
                       QFileDevice::ReadOther;
    if (item.entry.executable)
        permissions |= QFileDevice::ExeOwner | QFileDevice::ExeGroup | QFileDevice::ExeOther;
    if (problem.isEmpty() && !(file.flush() && file.setPermissions(permissions)))
        problem = unwritten;
    return problem.isEmpty() || refuse(why, problem);
}
}

std::optional<QList<StrictZipEntry>> StrictZip::list(const QString &archive,
                                                     const StrictZipLimits &limits, QString *why)
{
    QFile file(archive);
    QList<Item> items;
    if (!openArchive(file, why) || !readDirectory(file, limits, &items, why))
        return std::nullopt;
    QList<StrictZipEntry> entries;
    for (const Item &item : std::as_const(items))
        entries.append(item.entry);
    return entries;
}

bool StrictZip::extract(const QString &archive, const QString &directory,
                        const StrictZipLimits &limits, QList<StrictZipEntry> *entries, QString *why)
{
    const QString root = QFileInfo(directory).canonicalFilePath();
    if (root.isEmpty() || !QFileInfo(root).isDir() ||
        !QDir(root).isEmpty(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System))
        return refuse(why, QCoreApplication::translate(
                               "StrictZip", "The folder to unpack into must exist and be empty."));
    QFile file(archive);
    QList<Item> items;
    if (!openArchive(file, why) || !readDirectory(file, limits, &items, why))
        return false;
    QStringList written; // Every file and folder this call made, in the order made.
    for (const Item &item : std::as_const(items)) {
        if (unpack(file, item, root, &written, why))
            continue;
        for (auto path = written.crbegin(); path != written.crend(); ++path) {
            if (QFileInfo(*path).isDir())
                QDir().rmdir(*path);
            else
                QFile::remove(*path);
        }
        return false;
    }
    if (entries) {
        entries->clear();
        for (const Item &item : std::as_const(items))
            entries->append(item.entry);
    }
    return true;
}
} // namespace openswmmvis
