/**
 * @file ziptestsupport.h
 * @brief Writes ZIP archives for tests, byte by byte, including ones that are wrong on purpose.
 * @details `makeZip(entries)` gives a well-formed archive. The second form takes, for each
 * entry and for the archive around them, the values a test wants a record to claim falsely;
 * whatever is left unset is written honestly.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QList>
#include <QString>
#include <QtEndian>
#include <optional>

#include <zlib.h>

namespace ziptest
{
struct Entry {
    QByteArray name; ///< Raw bytes written as the entry name.
    QByteArray data;
    bool deflate = true;        ///< false: stored.
    quint32 unixMode = 0100644; ///< 0040755 for a folder (name ends with '/'), 0120777 for a link.
    bool utf8Flag = true;
};

/** @brief An entry and what its two records should claim instead of the truth. */
struct Record {
    Entry entry;
    std::optional<quint16> method;      ///< In both records; the data is packed as `entry` says.
    std::optional<quint16> flags;       ///< In both records.
    std::optional<quint16> localMethod; ///< In the local header only.
    std::optional<quint16> localFlags;
    std::optional<QByteArray> localName;
    std::optional<QByteArray> localExtra; ///< Otherwise `extra`.
    std::optional<quint32> localPackedSize;
    std::optional<quint32> localSize;
    QByteArray extra;                  ///< The extra field of both records.
    std::optional<QByteArray> packed;  ///< The bytes written as the entry's data.
    std::optional<quint32> packedSize; ///< Declared packed size.
    std::optional<quint32> size;       ///< Declared unpacked size.
    std::optional<quint32> crc;
    std::optional<quint32> offset;     ///< Where the directory says the local header is.
    std::optional<quint16> madeBy;     ///< Otherwise Unix (0x031E).
    std::optional<quint32> attributes; ///< External attributes; otherwise `unixMode << 16`.
    quint16 disk = 0;                  ///< The disk the directory says the entry starts on.
    bool dataDescriptor = false;       ///< Sizes and CRC after the data, zero in the local header.
};

/** @brief What the archive around the entries should claim instead of the truth. */
struct Layout {
    QByteArray lead;    ///< Bytes before the first entry; no offset is corrected for them.
    QByteArray comment; ///< The archive comment, declared honestly.
    QByteArray tail;    ///< Bytes after the end of the archive.
    std::optional<quint16> disk;
    std::optional<quint16> directoryDisk;
    std::optional<quint16> entriesHere;
    std::optional<quint16> entries;
    std::optional<quint32> directorySize;
    std::optional<quint32> directoryOffset;
    bool zip64Locator = false; ///< A ZIP64 locator before the end record.
};

inline void put16(QByteArray &out, quint16 value)
{
    char bytes[2];
    qToLittleEndian(value, bytes);
    out.append(bytes, 2);
}

inline void put32(QByteArray &out, quint32 value)
{
    char bytes[4];
    qToLittleEndian(value, bytes);
    out.append(bytes, 4);
}

inline quint32 crcOf(const QByteArray &data)
{
    return quint32(crc32(crc32(0, nullptr, 0), reinterpret_cast<const Bytef *>(data.constData()),
                         uInt(data.size())));
}

/**
 * @brief Raw deflate of a block written `times` times over, without holding the whole input.
 * @param[out] crc The CRC-32 of that input, if wanted.
 */
inline QByteArray deflateRepeated(const QByteArray &block, int times, quint32 *crc = nullptr)
{
    z_stream stream{};
    deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
    QByteArray out, buffer(64 * 1024, Qt::Uninitialized);
    uLong sum = crc32(0, nullptr, 0);
    for (int pass = 0; pass <= times; ++pass) {
        const bool last = pass == times; // One more pass, with no input, ends the stream.
        stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(block.constData()));
        stream.avail_in = last ? 0 : uInt(block.size());
        if (!last)
            sum = crc32(sum, stream.next_in, stream.avail_in);
        do {
            stream.next_out = reinterpret_cast<Bytef *>(buffer.data());
            stream.avail_out = uInt(buffer.size());
            deflate(&stream, last ? Z_FINISH : Z_NO_FLUSH);
            out.append(buffer.constData(), buffer.size() - stream.avail_out);
        } while (stream.avail_out == 0);
    }
    deflateEnd(&stream);
    if (crc)
        *crc = quint32(sum);
    return out;
}

inline QByteArray deflateRaw(const QByteArray &data)
{
    return deflateRepeated(data, 1);
}

/** @brief What an entry's records carry once every value left unset is filled in honestly. */
struct Fields {
    quint16 method = 0;
    quint16 flags = 0;
    QByteArray packed;
    quint32 crc = 0;
    quint32 packedSize = 0;
    quint32 size = 0;
};

inline Fields fieldsOf(const Record &record)
{
    const Entry &entry = record.entry;
    const bool deflated = entry.deflate && !entry.name.endsWith('/');
    Fields fields;
    fields.method = record.method.value_or(deflated ? 8 : 0);
    fields.flags =
        record.flags.value_or((entry.utf8Flag ? 0x0800 : 0) | (record.dataDescriptor ? 0x0008 : 0));
    fields.packed = record.packed.value_or(deflated ? deflateRaw(entry.data) : entry.data);
    fields.crc = record.crc.value_or(crcOf(entry.data));
    fields.packedSize = record.packedSize.value_or(quint32(fields.packed.size()));
    fields.size = record.size.value_or(quint32(entry.data.size()));
    return fields;
}

inline QByteArray localRecord(const Record &record, const Fields &fields)
{
    const QByteArray name = record.localName.value_or(record.entry.name);
    const QByteArray extra = record.localExtra.value_or(record.extra);
    QByteArray out;
    put32(out, 0x04034b50);
    put16(out, 20);
    put16(out, record.localFlags.value_or(fields.flags));
    put16(out, record.localMethod.value_or(fields.method));
    put16(out, 0);      // Midnight,
    put16(out, 0x0021); // 1 January 1980.
    put32(out, record.dataDescriptor ? 0 : fields.crc);
    put32(out, record.localPackedSize.value_or(record.dataDescriptor ? 0 : fields.packedSize));
    put32(out, record.localSize.value_or(record.dataDescriptor ? 0 : fields.size));
    put16(out, quint16(name.size()));
    put16(out, quint16(extra.size()));
    out += name + extra + fields.packed;
    if (record.dataDescriptor) {
        put32(out, 0x08074b50);
        put32(out, fields.crc);
        put32(out, fields.packedSize);
        put32(out, fields.size);
    }
    return out;
}

/** @brief An entry's local header and data alone, to hide inside another entry's data. */
inline QByteArray localRecord(const Record &record)
{
    return localRecord(record, fieldsOf(record));
}

/** @brief An archive of these records, each claiming what it was told to. */
inline QByteArray makeZip(const QList<Record> &records, const Layout &layout)
{
    QByteArray body, directory;
    for (const Record &record : records) {
        const Entry &entry = record.entry;
        const Fields fields = fieldsOf(record);
        put32(directory, 0x02014b50);
        put16(directory, record.madeBy.value_or(0x031E));
        put16(directory, 20);
        put16(directory, fields.flags);
        put16(directory, fields.method);
        put16(directory, 0);
        put16(directory, 0x0021);
        put32(directory, fields.crc);
        put32(directory, fields.packedSize);
        put32(directory, fields.size);
        put16(directory, quint16(entry.name.size()));
        put16(directory, quint16(record.extra.size()));
        put16(directory, 0); // No comment.
        put16(directory, record.disk);
        put16(directory, 0);
        put32(directory, record.attributes.value_or(entry.unixMode << 16 |
                                                    (entry.name.endsWith('/') ? 0x10 : 0)));
        put32(directory, record.offset.value_or(quint32(body.size())));
        directory += entry.name + record.extra;
        body += localRecord(record, fields);
    }
    QByteArray out = layout.lead + body + directory;
    if (layout.zip64Locator) {
        put32(out, 0x07064b50);
        out += QByteArray(12, '\0'); // Disk and offset of a ZIP64 end record that is not there.
        put32(out, 1);
    }
    put32(out, 0x06054b50);
    put16(out, layout.disk.value_or(0));
    put16(out, layout.directoryDisk.value_or(0));
    put16(out, layout.entriesHere.value_or(quint16(records.size())));
    put16(out, layout.entries.value_or(quint16(records.size())));
    put32(out, layout.directorySize.value_or(quint32(directory.size())));
    put32(out, layout.directoryOffset.value_or(quint32(body.size())));
    put16(out, quint16(layout.comment.size()));
    return out + layout.comment + layout.tail;
}

/// A well-formed archive of these entries (made-by Unix), built in memory.
inline QByteArray makeZip(const QList<Entry> &entries)
{
    QList<Record> records;
    for (const Entry &entry : entries) {
        Record record;
        record.entry = entry;
        records.append(record);
    }
    return makeZip(records, Layout());
}

/// Write bytes to a file under a folder, creating the folder; returns the path.
inline QString writeFile(const QString &folder, const QString &name, const QByteArray &bytes)
{
    QDir().mkpath(folder);
    const QString path = QDir(folder).filePath(name);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(bytes) != bytes.size())
        return QString();
    return path;
}
}
