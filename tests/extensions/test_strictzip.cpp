/**
 * @file test_strictzip.cpp
 * @brief The strict ZIP reader: what it unpacks and everything it refuses.
 * @details Every archive a case builds and every folder it unpacks into stays under
 * STRICTZIP_OUTPUT_DIRECTORY for review. `refused/refusals.txt` lists the sentence each
 * refused archive was answered with. Nothing is written anywhere else and nothing is fetched.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "plugins/strictzip.h"
#include "ziptestsupport.h"
#include <QDirIterator>
#include <QMap>
#include <QProcess>
#include <QStandardPaths>
#include <QTest>
#include <functional>
#ifdef Q_OS_UNIX
#include <sys/stat.h>
#endif

using namespace openswmmvis;
using ziptest::Entry;
using ziptest::Layout;
using ziptest::makeZip;
using ziptest::Record;

Q_DECLARE_METATYPE(openswmmvis::StrictZipLimits)

namespace
{
constexpr qint64 kMiB = qint64(1) << 20;
const QDir::Filters kEverything =
    QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System;

QString output(const QString &relative)
{
    return QDir(QStringLiteral(STRICTZIP_OUTPUT_DIRECTORY)).filePath(relative);
}

/** @brief A folder under the output folder, emptied of what an earlier run left in it. */
QString emptyFolder(const QString &relative)
{
    const QString path = output(relative);
    QDir(path).removeRecursively();
    QDir().mkpath(path);
    return path;
}

bool isEmptyFolder(const QString &path)
{
    return QFileInfo(path).isDir() && QDir(path).isEmpty(kEverything);
}

QByteArray contents(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("(cannot be read)");
}

/** @brief Bytes that are neither random nor regular: they deflate to about half their size. */
QByteArray sample(qsizetype size)
{
    QByteArray bytes(size, Qt::Uninitialized);
    quint32 state = 12345;
    for (char &byte : bytes) {
        state = state * 1664525u + 1013904223u;
        byte = "abcdefghijklmnop"[state >> 28];
    }
    return bytes;
}

/** @brief Every file and folder under a folder: its path, then what it is and holds. */
QMap<QString, QByteArray> tree(const QString &folder)
{
    QMap<QString, QByteArray> found;
    QDirIterator walk(folder, kEverything, QDirIterator::Subdirectories);
    while (walk.hasNext()) {
        const QFileInfo info = walk.nextFileInfo();
        const QString path = QDir(folder).relativeFilePath(info.filePath());
        if (info.isSymLink())
            found.insert(path, "link");
        else if (info.isDir())
            found.insert(path, "folder");
        else
            found.insert(path, QByteArray(info.isExecutable() ? "program:" : "file:") +
                                   contents(info.filePath()));
    }
    return found;
}

/** @brief The permission bits of a file, setuid and its kin included; -1 where there are none. */
int modeOf(const QString &path)
{
#ifdef Q_OS_UNIX
    struct stat status;
    if (::stat(QFile::encodeName(path).constData(), &status) == 0)
        return int(status.st_mode & 07777);
#else
    Q_UNUSED(path)
#endif
    return -1;
}

Record file(const QByteArray &name, const QByteArray &data = "Some content.\n", bool deflate = true,
            quint32 unixMode = 0100644)
{
    Record record;
    record.entry = Entry{name, data, deflate, unixMode, true};
    return record;
}

/** @brief An archive of one good file in a folder and then these records. */
QByteArray after(QList<Record> records, const Layout &layout = Layout())
{
    records.prepend(file("ok/first.txt"));
    return makeZip(records, layout);
}
}

class TestStrictZip : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void unpacksAGoodArchive();
    void acceptsWhatIsOddButHarmless();
    void acceptsUpToEachLimit();
    void refuses_data();
    void refuses();
    void unpacksOnlyIntoAnEmptyFolder();
    void refusesABombByItsRatio();
    void stopsABombThatLiesAboutItsSize();
    void unpacksWhatTheSystemZipProgramMakes();
};

void TestStrictZip::initTestCase()
{
    QVERIFY(QDir().mkpath(output(QStringLiteral("refused"))));
    QFile::remove(output(QStringLiteral("refused/refusals.txt")));
}

void TestStrictZip::unpacksAGoodArchive()
{
    const QString unicodeName = QStringLiteral("docs/guide/\u00fcbersicht \u65e5\u672c\u8a9e.txt");
    const QByteArray large = sample(3 * kMiB + 17);
    const QList<Entry> entries{
        {"bin/", {}, false, 0040755},
        {"bin/tool", "#!/bin/sh\necho tool\n", true, 0100755},
        {"docs/guide/readme.txt", "Stored as it is.\n", false},
        {unicodeName.toUtf8(), "Gr\xc3\xbc\xc3\x9f"
                               "e\n"},
        {"empty.dat", {}},
        {"empty-stored.dat", {}, false},
        {"data/large.bin", large},
    };
    const QString folder = emptyFolder(QStringLiteral("good"));
    const QString path = ziptest::writeFile(folder, QStringLiteral("good.zip"), makeZip(entries));
    QVERIFY(!path.isEmpty());

    QString why;
    const auto listed = StrictZip::list(path, {}, &why);
    QVERIFY2(listed.has_value(), qPrintable(why));
    QCOMPARE(tree(folder).keys(),
             QStringList{QStringLiteral("good.zip")}); // Listing wrote nothing.
    const QString target = emptyFolder(QStringLiteral("good/unpacked"));
    QList<StrictZipEntry> unpacked;
    QVERIFY2(StrictZip::extract(path, target, {}, &unpacked, &why), qPrintable(why));

    QCOMPARE(listed->size(), entries.size());
    QCOMPARE(unpacked.size(), entries.size());
    QMap<QString, QByteArray> expected{{QStringLiteral("docs"), "folder"},
                                       {QStringLiteral("docs/guide"), "folder"},
                                       {QStringLiteral("data"), "folder"}};
    for (qsizetype index = 0; index < entries.size(); ++index) {
        const Entry &entry = entries.at(index);
        const bool folderEntry = entry.name.endsWith('/');
        const bool program = entry.unixMode == 0100755;
        const QString name = QString::fromUtf8(entry.name);
        const QString entryPath = folderEntry ? name.chopped(1) : name;
        for (const StrictZipEntry &got : {listed->at(index), unpacked.at(index)}) {
            QCOMPARE(got.path, entryPath);
            QCOMPARE(got.size, qint64(entry.data.size()));
            QCOMPARE(got.directory, folderEntry);
            QCOMPARE(got.executable, program);
        }
        expected.insert(entryPath, folderEntry
                                       ? QByteArray("folder")
                                       : QByteArray(program ? "program:" : "file:") + entry.data);
        if (!folderEntry && modeOf(target) >= 0)
            QCOMPARE(modeOf(QDir(target).filePath(entryPath)), program ? 0755 : 0644);
    }
    // The same files with the same contents, and nothing besides.
    const auto found = tree(target);
    QCOMPARE(found.keys(), expected.keys());
    for (auto entry = expected.cbegin(); entry != expected.cend(); ++entry)
        QVERIFY2(found.value(entry.key()) == entry.value(), qPrintable(entry.key()));
    QCOMPARE(QFileInfo(QDir(target).filePath(QStringLiteral("data/large.bin"))).size(),
             3 * kMiB + 17);
}

void TestStrictZip::acceptsWhatIsOddButHarmless()
{
    // A data descriptor: sizes and checksum follow the data and the local header holds zeros.
    Record described = file("described.txt", sample(5000));
    described.dataDescriptor = true;
    Record describedStored = file("described-stored.txt", "Stored, described.\n", false);
    describedStored.dataDescriptor = true;
    // The archive asks for setuid; the file must not get it.
    Record setuid = file("bin/setuid-tool", "#!/bin/sh\n", true, 0104755);
    // Made on Windows: the upper half of the attributes means nothing, link bits included.
    Record windows = file("windows.txt");
    windows.madeBy = 0x0014;
    windows.attributes = quint32(0120777) << 16 | 0x20;
    // Made on Unix with no file type given, which means a plain file.
    Record untyped = file("bin/untyped-tool");
    untyped.attributes = quint32(0755) << 16;
    // A time stamp field, then padding that is no field at all.
    Record extras = file("extras.txt");
    extras.extra = QByteArray::fromHex("555405000100000000") + QByteArray(3, '\0');
    // Some tools deflate a folder's nothing into two bytes.
    Record deflatedFolder = file("old-style/", {}, false, 0040755);
    deflatedFolder.method = 8;
    deflatedFolder.packed = QByteArray::fromHex("0300");
    const QList<Record> records{described,
                                describedStored,
                                setuid,
                                windows,
                                untyped,
                                extras,
                                deflatedFolder,
                                file("CONSOLE.txt"),
                                file("com10"),
                                file(".hidden"),
                                file("a b/c d.txt"),
                                file("x..y"),
                                file("late/file.txt"),
                                file("late/", {}, false, 0040755)};
    Layout layout;
    layout.comment = "Made for a test.";
    const QString folder = emptyFolder(QStringLiteral("odd"));
    const QString path =
        ziptest::writeFile(folder, QStringLiteral("odd.zip"), makeZip(records, layout));
    const QString target = emptyFolder(QStringLiteral("odd/unpacked"));
    QString why;
    QList<StrictZipEntry> unpacked;
    QVERIFY2(StrictZip::list(path, {}, &why).has_value(), qPrintable(why));
    QVERIFY2(StrictZip::extract(path, target, {}, &unpacked, &why), qPrintable(why));
    QCOMPARE(unpacked.size(), records.size());
    for (const Record &record : records) {
        if (!record.entry.name.endsWith('/'))
            QCOMPARE(contents(QDir(target).filePath(QString::fromUtf8(record.entry.name))),
                     record.entry.data);
    }
    QVERIFY(unpacked.at(2).executable);
    QVERIFY(!unpacked.at(3).executable);
    QVERIFY(unpacked.at(4).executable);
    QVERIFY(QFileInfo(QDir(target).filePath(QStringLiteral("old-style"))).isDir());
    QVERIFY(!QFileInfo(QDir(target).filePath(QStringLiteral("windows.txt"))).isSymLink());
    if (modeOf(target) >= 0) {
        QCOMPARE(modeOf(QDir(target).filePath(QStringLiteral("bin/setuid-tool"))), 0755);
        QCOMPARE(modeOf(QDir(target).filePath(QStringLiteral("bin/untyped-tool"))), 0755);
        QCOMPARE(modeOf(QDir(target).filePath(QStringLiteral("windows.txt"))), 0644);
    }

    // An archive of nothing is still an archive.
    const QString nothing =
        ziptest::writeFile(folder, QStringLiteral("nothing.zip"), makeZip(QList<Entry>()));
    const auto listed = StrictZip::list(nothing, {}, &why);
    QVERIFY2(listed.has_value(), qPrintable(why));
    QVERIFY(listed->isEmpty());
}

void TestStrictZip::acceptsUpToEachLimit()
{
    StrictZipLimits limits;
    limits.maxEntries = 3;
    limits.maxEntryBytes = 1000;
    limits.maxTotalBytes = 1500;
    limits.maxPathLength = 30;
    limits.maxDepth = 3;
    const QByteArray longest = "a/b/c/" + QByteArray(24, 'n'); // 30 characters, 3 folders deep.
    const QString folder = emptyFolder(QStringLiteral("limits"));
    const QString path =
        ziptest::writeFile(folder, QStringLiteral("at_the_limits.zip"),
                           makeZip({file(longest, sample(1000)), file("x/y/z/", {}, false, 0040755),
                                    file("half.bin", sample(500))},
                                   Layout()));
    QString why;
    QVERIFY2(StrictZip::list(path, limits, &why).has_value(), qPrintable(why));
    QVERIFY2(StrictZip::extract(path, emptyFolder(QStringLiteral("limits/unpacked")), limits,
                                nullptr, &why),
             qPrintable(why));
    // One less of anything and the same archive is refused.
    const QList<std::function<void(StrictZipLimits &)>> tighten{
        [](StrictZipLimits &tighter) { --tighter.maxEntries; },
        [](StrictZipLimits &tighter) { --tighter.maxPathLength; },
        [](StrictZipLimits &tighter) { --tighter.maxDepth; },
        [](StrictZipLimits &tighter) { --tighter.maxEntryBytes; },
        [](StrictZipLimits &tighter) { --tighter.maxTotalBytes; }};
    for (qsizetype which = 0; which < tighten.size(); ++which) {
        StrictZipLimits tighter = limits;
        tighten.at(which)(tighter);
        why.clear();
        QVERIFY2(!StrictZip::list(path, tighter, &why).has_value(),
                 qPrintable(QString::number(which)));
        QVERIFY(!why.isEmpty());
    }

    // The ratio: a megabyte of zeros is small enough to be left alone, and a larger file may be
    // packed exactly as far as the limit says.
    quint32 crc = 0;
    Record zeros = file("zeros.bin", {});
    zeros.packed = ziptest::deflateRepeated(QByteArray(int(kMiB), '\0'), 1, &crc);
    zeros.size = quint32(kMiB);
    zeros.crc = crc;
    QVERIFY(zeros.packed->size() * 200 < kMiB);
    const QString megabyte = ziptest::writeFile(folder, QStringLiteral("one_megabyte_of_zeros.zip"),
                                                makeZip({zeros}, Layout()));
    const QString target = emptyFolder(QStringLiteral("limits/zeros"));
    QVERIFY2(StrictZip::extract(megabyte, target, {}, nullptr, &why), qPrintable(why));
    QCOMPARE(contents(QDir(target).filePath(QStringLiteral("zeros.bin"))),
             QByteArray(int(kMiB), '\0'));

    Record packed = file("packed.bin", {});
    packed.packed = QByteArray(16384, 'x');
    packed.size = quint32(2 * kMiB); // 128 times its packed size.
    const QString exact =
        ziptest::writeFile(folder, QStringLiteral("ratio_128.zip"), makeZip({packed}, Layout()));
    StrictZipLimits ratio;
    ratio.maxRatio = 128;
    QVERIFY2(StrictZip::list(exact, ratio, &why).has_value(), qPrintable(why));
    ratio.maxRatio = 127;
    QVERIFY(!StrictZip::list(exact, ratio, &why).has_value());
    QVERIFY2(why.contains(QLatin1String("packed.bin")), qPrintable(why));
}

void TestStrictZip::refuses_data()
{
    QTest::addColumn<QByteArray>("archive");
    QTest::addColumn<bool>("atList"); // false: only unpacking can tell.
    QTest::addColumn<QStringList>("says");
    QTest::addColumn<StrictZipLimits>("limits");
    const auto add = [](const char *tag, const QByteArray &archive, const QStringList &says,
                        bool atList = true, const StrictZipLimits &limits = StrictZipLimits()) {
        QTest::newRow(tag) << archive << atList << says << limits;
    };
    const auto one = [](Record record, const std::function<void(Record &)> &change) {
        change(record);
        return after({record});
    };
    const auto framed = [](const std::function<void(Layout &)> &change) {
        Layout layout;
        change(layout);
        return makeZip({file("a.txt"), file("b.txt")}, layout);
    };
    const QByteArray good = makeZip({file("a.txt"), file("b.txt")}, Layout());

    // 1. Not an archive, or one whose frame is wrong.
    const QStringList notZip{QStringLiteral("not a ZIP archive")};
    const QStringList incomplete{QStringLiteral("incomplete")};
    const QStringList misplaced{QStringLiteral("not where the archive says")};
    const QStringList damaged{QStringLiteral("list of contents is damaged")};
    add("r01_not_a_zip", "This is a letter, not an archive.\n", notZip);
    add("r01_empty_file", QByteArray(), notZip);
    add("r01_cut_in_half", good.left(good.size() / 2), incomplete);
    add("r01_cut_by_one_byte", good.chopped(1), incomplete);
    add("r01_no_end_record", good.chopped(22), incomplete);
    add("r01_directory_outside_the_file",
        framed([&](Layout &layout) { layout.directoryOffset = quint32(good.size() + 1000); }),
        misplaced);
    add("r01_directory_size_lies", framed([](Layout &layout) { layout.directorySize = 46; }),
        misplaced);
    add("r01_leading_junk", framed([](Layout &layout) { layout.lead = "#!/bin/sh\nexit 0\n"; }),
        misplaced);
    add("r01_trailing_junk", framed([](Layout &layout) { layout.tail = "more"; }),
        {QStringLiteral("does not end where")});
    add("r01_comment_cut_short",
        framed([](Layout &layout) { layout.comment = "A comment."; }).chopped(3),
        {QStringLiteral("does not end where")});
    add("r01_more_entries_than_listed",
        framed([](Layout &layout) { layout.entries = layout.entriesHere = 1; }), damaged);
    add("r01_fewer_entries_than_listed",
        framed([](Layout &layout) { layout.entries = layout.entriesHere = 3; }), damaged);

    // 2. Several disks, and ZIP64.
    const QStringList split{QStringLiteral("several disks")};
    const QStringList zip64{QStringLiteral("ZIP64")};
    const QByteArray zip64Extra = QByteArray::fromHex("01001000") + QByteArray(16, '\0');
    add("r02_disk_number", framed([](Layout &layout) { layout.disk = 1; }), split);
    add("r02_directory_on_another_disk", framed([](Layout &layout) { layout.directoryDisk = 1; }),
        split);
    add("r02_entries_on_this_disk", framed([](Layout &layout) { layout.entriesHere = 1; }), split);
    add("r02_entry_on_another_disk", one(file("far.txt"), [](Record &r) { r.disk = 1; }), split);
    add("r02_zip64_entry_count",
        framed([](Layout &layout) { layout.entries = layout.entriesHere = 0xFFFF; }), zip64);
    add("r02_zip64_directory_offset",
        framed([](Layout &layout) { layout.directoryOffset = 0xFFFFFFFF; }), zip64);
    add("r02_zip64_directory_size",
        framed([](Layout &layout) { layout.directorySize = 0xFFFFFFFF; }), zip64);
    add("r02_zip64_disk_number", framed([](Layout &layout) { layout.disk = 0xFFFF; }), zip64);
    add("r02_zip64_locator", framed([](Layout &layout) { layout.zip64Locator = true; }), zip64);
    add("r02_zip64_entry_size", one(file("big.bin"), [](Record &r) { r.size = 0xFFFFFFFF; }),
        zip64);
    add("r02_zip64_entry_packed_size",
        one(file("big.bin"), [](Record &r) { r.packedSize = 0xFFFFFFFF; }), zip64);
    add("r02_zip64_entry_offset", one(file("big.bin"), [](Record &r) { r.offset = 0xFFFFFFFF; }),
        zip64);
    add("r02_zip64_entry_disk", one(file("big.bin"), [](Record &r) { r.disk = 0xFFFF; }), zip64);
    add("r02_zip64_extra_field", one(file("big.bin"), [&](Record &r) { r.extra = zip64Extra; }),
        zip64);
    add("r02_zip64_local_extra_field",
        one(file("big.bin"), [&](Record &r) { r.localExtra = zip64Extra; }), zip64);
    add("r02_zip64_local_size", one(file("big.bin"), [](Record &r) { r.localSize = 0xFFFFFFFF; }),
        zip64);
    add("r02_zip64_local_packed_size",
        one(file("big.bin"), [](Record &r) { r.localPackedSize = 0xFFFFFFFF; }), zip64);

    // 3. Encryption.
    add("r03_encrypted", one(file("secret.txt"), [](Record &r) { r.flags = 0x0801; }),
        {QStringLiteral("secret.txt"), QStringLiteral("encrypted")});
    add("r03_strongly_encrypted", one(file("secret.txt"), [](Record &r) { r.flags = 0x0840; }),
        {QStringLiteral("secret.txt"), QStringLiteral("encrypted")});

    // 4. Any way of packing but stored and deflated.
    for (const quint16 method : {1, 6, 9, 12, 14, 93, 95, 98, 99}) {
        const QByteArray tag = "r04_method_" + QByteArray::number(method);
        add(tag.constData(), one(file("packed.bin"), [=](Record &r) { r.method = method; }),
            {QStringLiteral("packed.bin"), QStringLiteral("method")});
    }

    // 5. Names.
    const auto named = [](const QByteArray &name, bool utf8Flag = true) {
        Record record = file(name);
        record.entry.utf8Flag = utf8Flag;
        return after({record});
    };
    const QStringList rooted{QStringLiteral("absolute")};
    const QStringList control{QStringLiteral("control character")};
    const QStringList dots{QStringLiteral("space or a dot")};
    const QStringList reserved{QStringLiteral("reserves")};
    const QStringList notText{QStringLiteral("not valid text")};
    add("r05_no_name", named(""), {QStringLiteral("no name")});
    add("r05_absolute", named("/etc/passwd"), rooted + QStringList{QStringLiteral("/etc/passwd")});
    add("r05_absolute_backslash", named("\\x.txt"), rooted);
    add("r05_drive", named("C:/Windows/x.dll"), rooted);
    add("r05_drive_relative", named("C:x.dll"), rooted);
    add("r05_scheme", named("file://x.txt"), rooted);
    add("r05_colon_inside", named("x.txt:hidden"), rooted);
    add("r05_backslash", named("lib\\x.dll"), rooted + QStringList{QStringLiteral("lib\\x.dll")});
    add("r05_dotdot_first", named("../evil.txt"),
        dots + QStringList{QStringLiteral("../evil.txt")});
    add("r05_dotdot_inside", named("lib/../../evil.txt"), dots);
    add("r05_dotdot_last", named("lib/.."), dots);
    add("r05_dotdot_folder", named("lib/../"), dots);
    add("r05_dot_first", named("./x.txt"), dots);
    add("r05_dot_inside", named("lib/./x.txt"), dots);
    add("r05_empty_part", named("lib//x.txt"), {QStringLiteral("empty part")});
    add("r05_empty_part_last", named("lib//"), {QStringLiteral("empty part")});
    add("r05_nul", named(QByteArray("x\0.txt", 6)), control);
    add("r05_newline", named("x\n.txt"), control);
    add("r05_escape", named("x\x1b[2J.txt"), control);
    add("r05_delete", named("x\x7f.txt"), control);
    add("r05_c1_control", named("x\xc2\x85.txt"), control);
    add("r05_folder_ends_in_space", named("lib /x.txt"), dots);
    add("r05_file_ends_in_space", named("x.txt "), dots);
    add("r05_folder_ends_in_dot", named("lib./x.txt"), dots);
    add("r05_file_ends_in_dot", named("x.txt."), dots);
    add("r05_reserved_con", named("CON"), reserved);
    add("r05_reserved_prn", named("PRN.tar.gz"), reserved);
    add("r05_reserved_aux_folder", named("aux/x.txt"), reserved);
    add("r05_reserved_nul", named("lib/nul.txt"), reserved);
    add("r05_reserved_com1", named("Com1.log"), reserved);
    add("r05_reserved_com9", named("lib/COM9"), reserved);
    add("r05_reserved_lpt1", named("lpt1"), reserved);
    add("r05_reserved_lpt9", named("LPT9.txt"), reserved);
    add("r05_latin1_bytes", named("caf\xe9.txt"), notText);
    add("r05_overlong_utf8", named("lib\xc0\xafx.txt"), notText);
    add("r05_surrogate_utf8", named("x\xed\xa0\x80.txt"), notText);
    add("r05_cut_utf8", named("x\xe6\x97"), notText);
    add("r05_byte_order_mark", named("\xef\xbb\xbfx.txt"), notText);
    add("r05_utf8_without_its_flag", named("caf\xc3\xa9.txt", false), notText);
    add("r05_too_long", named(QByteArray(241, 'n')), {QStringLiteral("longer than 240")});
    add("r05_too_deep", named(QByteArray("d/").repeated(17) + "x.txt"),
        {QStringLiteral("more than 16 folders deep")});
    add("r05_folder_too_deep", named(QByteArray("d/").repeated(17)),
        {QStringLiteral("more than 16 folders deep")});

    // 6. Paths that some file systems would merge, and a file where a folder is needed.
    const QStringList same{QStringLiteral("same name")};
    const QStringList both{QStringLiteral("both as a file and as a folder")};
    add("r06_twice", after({file("a.txt"), file("a.txt")}), same);
    add("r06_case", after({file("Readme.txt"), file("README.TXT")}),
        same + QStringList{QStringLiteral("Readme.txt"), QStringLiteral("README.TXT")});
    add("r06_case_of_a_folder", after({file("Lib/x.txt"), file("lib/X.txt")}), same);
    add("r06_unicode_form", after({file("caf\xc3\xa9.txt"), file("cafe\xcc\x81.txt")}), same);
    add("r06_folder_twice", after({file("a/", {}, false, 0040755), file("A/", {}, false, 0040755)}),
        same);
    add("r06_file_and_folder", after({file("a"), file("a/", {}, false, 0040755)}), same);
    add("r06_file_used_as_folder", after({file("a"), file("a/b.txt")}), both);
    add("r06_file_used_as_folder_later", after({file("a/b/c.txt"), file("a/b")}), both);
    add("r06_file_used_as_folder_case", after({file("Data"), file("data/b.txt")}), both);

    // 7. Anything but a plain file or a folder.
    const auto typed = [](const QByteArray &name, quint32 mode) {
        return after({file(name, "libreal.so", true, mode)});
    };
    const QStringList special{QStringLiteral("special file")};
    const QStringList unclear{QStringLiteral("contradicts itself")};
    add("r07_link", typed("lib/x.so", 0120777),
        {QStringLiteral("a link"), QStringLiteral("lib/x.so")});
    add("r07_character_device", typed("dev/tty", 0020644), special);
    add("r07_block_device", typed("dev/disk", 0060644), special);
    add("r07_fifo", typed("pipe", 0010644), special);
    add("r07_socket", typed("socket", 0140755), special);
    add("r07_folder_named_as_a_file", typed("thing", 0040755), unclear);
    add("r07_file_named_as_a_folder", typed("thing/", 0100644), unclear);

    // 8. Too much.
    StrictZipLimits few, small, smallTotal;
    few.maxEntries = 3;
    small.maxEntryBytes = 1000;
    smallTotal.maxTotalBytes = 1500;
    add("r08_too_many_entries", after({file("a"), file("b"), file("c")}),
        {QStringLiteral("holds 4 entries")}, true, few);
    add("r08_file_too_large", after({file("large.bin", sample(1001))}),
        {QStringLiteral("large.bin"), QStringLiteral("larger than")}, true, small);
    add("r08_total_too_large", after({file("a.bin", sample(800)), file("b.bin", sample(800))}),
        {QStringLiteral("would unpack to more")}, true, smallTotal);
    add("r08_ratio", after({file("zeros.bin", QByteArray(int(kMiB) + 1, '\0'))}),
        {QStringLiteral("zeros.bin"), QStringLiteral("packed too small")});
    add("r08_ratio_of_nothing",
        one(file("zeros.bin", {}),
            [](Record &r) {
                r.packed = QByteArray();
                r.size = quint32(2 * kMiB);
            }),
        {QStringLiteral("zeros.bin"), QStringLiteral("packed too small")});

    // 9. Local headers that disagree with the directory, and data that is not an entry's own.
    const QStringList disagree{QStringLiteral("disagree")};
    const QStringList elsewhere{QStringLiteral("is not where its list")};
    add("r09_local_name", one(file("a.txt"), [](Record &r) { r.localName = "b.exe"; }),
        disagree + QStringList{QStringLiteral("a.txt")});
    add("r09_local_name_case", one(file("a.txt"), [](Record &r) { r.localName = "A.TXT"; }),
        disagree);
    add("r09_local_method", one(file("a.txt"), [](Record &r) { r.localMethod = 0; }), disagree);
    add("r09_local_encrypted", one(file("a.txt"), [](Record &r) { r.localFlags = 0x0801; }),
        disagree);
    add("r09_local_strongly_encrypted",
        one(file("a.txt"), [](Record &r) { r.localFlags = 0x0840; }), disagree);
    add("r09_shared_local_header", one(file("b.txt"), [](Record &r) { r.offset = 0; }), disagree);
    {
        // "inner.txt" is listed as lying inside the stored data of "outer.bin".
        Record inner = file("inner.txt", "Hidden in another file.\n", false);
        const Record outer = file("outer.bin", ziptest::localRecord(inner), false);
        inner.offset = 30 + 9;
        add("r09_data_inside_another_entry", makeZip({outer, inner}, Layout()),
            {QStringLiteral("in the same place"), QStringLiteral("outer.bin"),
             QStringLiteral("inner.txt")});
    }
    add("r09_data_runs_into_the_directory",
        one(file("long.bin", sample(4000)), [](Record &r) { r.packedSize = 60000; }),
        elsewhere + QStringList{QStringLiteral("long.bin")});
    add("r09_no_header_there", one(file("a.txt"), [](Record &r) { r.offset = 7; }), elsewhere);
    add("r09_header_past_the_file", one(file("a.txt"), [](Record &r) { r.offset = 0x7FFFFFFF; }),
        elsewhere);
    add("r09_stored_sizes_differ",
        one(file("a.txt", "Twelve bytes", false), [](Record &r) { r.size = 13; }), unclear);
    add("r09_folder_with_a_size",
        one(file("a/", {}, false, 0040755), [](Record &r) { r.size = 5; }), unclear);

    // 10. What only unpacking can tell.
    const QByteArray text = sample(20000);
    const QStringList corrupt{QStringLiteral("bad.bin"), QStringLiteral("is damaged")};
    add("r10_not_deflate",
        one(file("bad.bin", text), [](Record &r) { r.packed = QByteArray(64, '\xff'); }), corrupt,
        false);
    add("r10_deflate_cut_short",
        one(file("bad.bin", text),
            [&](Record &r) { r.packed = ziptest::deflateRaw(text).chopped(40); }),
        corrupt, false);
    add("r10_bytes_after_deflate",
        one(file("bad.bin", text),
            [&](Record &r) { r.packed = ziptest::deflateRaw(text) + "more"; }),
        corrupt, false);
    add("r10_deflate_of_nothing",
        one(file("bad.bin", {}),
            [](Record &r) {
                r.packed = QByteArray();
                r.method = 8;
            }),
        corrupt, false);
    add("r10_more_than_declared", one(file("bad.bin", text), [](Record &r) { r.size = 19999; }),
        {QStringLiteral("bad.bin"), QStringLiteral("more than the archive says")}, false);
    add("r10_less_than_declared", one(file("bad.bin", text), [](Record &r) { r.size = 20001; }),
        {QStringLiteral("bad.bin"), QStringLiteral("less than the archive says")}, false);
    add("r10_wrong_checksum",
        one(file("bad.bin", text), [&](Record &r) { r.crc = ziptest::crcOf(text) ^ 1; }),
        {QStringLiteral("bad.bin"), QStringLiteral("checksum")}, false);
    add("r10_wrong_checksum_stored",
        one(file("bad.bin", text, false),
            [&](Record &r) { r.crc = ziptest::crcOf(text) ^ 0x80000000; }),
        {QStringLiteral("bad.bin"), QStringLiteral("checksum")}, false);
    add("r10_changed_byte_stored",
        one(file("bad.bin", text, false),
            [&](Record &r) {
                r.packed = text;
                (*r.packed)[100] ^= 1;
            }),
        {QStringLiteral("bad.bin"), QStringLiteral("checksum")}, false);
}

void TestStrictZip::refuses()
{
    QFETCH(QByteArray, archive);
    QFETCH(bool, atList);
    QFETCH(QStringList, says);
    QFETCH(StrictZipLimits, limits);
    const QString tag = QString::fromLatin1(QTest::currentDataTag());
    const QString path = ziptest::writeFile(output(QStringLiteral("refused")),
                                            tag + QStringLiteral(".zip"), archive);
    QVERIFY(!path.isEmpty());

    QString listWhy;
    const auto listed = StrictZip::list(path, limits, &listWhy);
    QVERIFY2(listed.has_value() != atList, qPrintable(listWhy));

    const QString target = emptyFolder(QStringLiteral("refused/") + tag);
    QString why;
    QList<StrictZipEntry> entries;
    QVERIFY(!StrictZip::extract(path, target, limits, &entries, &why));
    QVERIFY(!why.isEmpty());
    for (const QString &words : says)
        QVERIFY2(why.contains(words), qPrintable(why));
    if (atList)
        QCOMPARE(listWhy, why);
    QVERIFY(entries.isEmpty());
    QVERIFY2(isEmptyFolder(target), qPrintable(tree(target).keys().join(QLatin1Char(' '))));

    QFile record(output(QStringLiteral("refused/refusals.txt")));
    QVERIFY(record.open(QIODevice::Append));
    record.write((tag.leftJustified(36) +
                  (atList ? QStringLiteral("list     ") : QStringLiteral("extract  ")) + why +
                  QLatin1Char('\n'))
                     .toUtf8());
}

void TestStrictZip::unpacksOnlyIntoAnEmptyFolder()
{
    const QString folder = emptyFolder(QStringLiteral("destination"));
    const QString path =
        ziptest::writeFile(folder, QStringLiteral("good.zip"), makeZip({{"a/b.txt", "Good.\n"}}));
    QString why;
    const QString missing = QDir(folder).filePath(QStringLiteral("missing"));
    QVERIFY(!StrictZip::extract(path, missing, {}, nullptr, &why));
    QVERIFY(why.contains(QLatin1String("must exist and be empty")));
    QVERIFY(!QFileInfo::exists(missing));

    // What is already there is neither joined nor removed, a hidden file included.
    for (const QString &name : {QStringLiteral("mine.txt"), QStringLiteral(".mine")}) {
        const QString occupied = emptyFolder(QStringLiteral("destination/occupied"));
        const QString kept = ziptest::writeFile(occupied, name, "Mine.\n");
        why.clear();
        QVERIFY(!StrictZip::extract(path, occupied, {}, nullptr, &why));
        QVERIFY(why.contains(QLatin1String("must exist and be empty")));
        QCOMPARE(tree(occupied).keys(), QStringList{name});
        QCOMPARE(contents(kept), QByteArray("Mine.\n"));
    }
    const QString target = emptyFolder(QStringLiteral("destination/empty"));
    QVERIFY2(StrictZip::extract(path, target, {}, nullptr, &why), qPrintable(why));
    QCOMPARE(contents(QDir(target).filePath(QStringLiteral("a/b.txt"))), QByteArray("Good.\n"));
}

void TestStrictZip::refusesABombByItsRatio()
{
    // 200 MiB of zeros, declared honestly; the zeros are never held, only their packed form.
    quint32 crc = 0;
    Record bomb = file("bomb.bin", {});
    bomb.packed = ziptest::deflateRepeated(QByteArray(int(kMiB), '\0'), 200, &crc);
    bomb.size = quint32(200 * kMiB);
    bomb.crc = crc;
    QVERIFY(bomb.packed->size() < kMiB);
    const QString folder = emptyFolder(QStringLiteral("bombs/honest"));
    const QString path =
        ziptest::writeFile(folder, QStringLiteral("200_MiB_of_zeros.zip"), after({bomb}));
    QString listWhy, why;
    QVERIFY(!StrictZip::list(path, {}, &listWhy).has_value());
    QVERIFY2(listWhy.contains(QLatin1String("bomb.bin")) &&
                 listWhy.contains(QLatin1String("packed too small")),
             qPrintable(listWhy));
    // Unpacking gives the directory's answer: it stopped before it wrote or inflated anything.
    const QString target = emptyFolder(QStringLiteral("bombs/honest/unpacked"));
    QVERIFY(!StrictZip::extract(path, target, {}, nullptr, &why));
    QCOMPARE(why, listWhy);
    QVERIFY(isEmptyFolder(target));
    // It is the ratio that refuses it: with that one limit lifted the directory is accepted.
    StrictZipLimits lifted;
    lifted.maxRatio = 2000;
    QVERIFY2(StrictZip::list(path, lifted, &why).has_value(), qPrintable(why));
}

void TestStrictZip::stopsABombThatLiesAboutItsSize()
{
    // 64 MiB of zeros that the archive calls one megabyte, which the ratio rule leaves alone.
    quint32 crc = 0;
    Record bomb = file("bomb.bin", {});
    bomb.packed = ziptest::deflateRepeated(QByteArray(int(kMiB), '\0'), 64, &crc);
    bomb.size = quint32(kMiB);
    bomb.crc = crc;
    const QString folder = emptyFolder(QStringLiteral("bombs/lying"));
    const QString path =
        ziptest::writeFile(folder, QStringLiteral("64_MiB_called_1_MiB.zip"), after({bomb}));
    QString why;
    QVERIFY2(StrictZip::list(path, {}, &why).has_value(), qPrintable(why));
    const QString target = emptyFolder(QStringLiteral("bombs/lying/unpacked"));
    QVERIFY(!StrictZip::extract(path, target, {}, nullptr, &why));
    QVERIFY2(why.contains(QLatin1String("bomb.bin")) &&
                 why.contains(QLatin1String("more than the archive says")),
             qPrintable(why));
    QVERIFY(isEmptyFolder(target));
}

void TestStrictZip::unpacksWhatTheSystemZipProgramMakes()
{
    const QString zip = QStandardPaths::findExecutable(QStringLiteral("zip"));
    if (zip.isEmpty())
        QSKIP("There is no zip program on this computer.");
    const auto run = [&zip](const QString &folder, const QStringList &arguments) {
        QProcess process;
        process.setWorkingDirectory(folder);
        process.start(zip, arguments);
        return process.waitForFinished(60000) && process.exitStatus() == QProcess::NormalExit &&
               process.exitCode() == 0;
    };
    const QString folder = emptyFolder(QStringLiteral("system_zip"));
    const QString source = QDir(folder).filePath(QStringLiteral("source"));
    const QString tool = ziptest::writeFile(source + QStringLiteral("/bin"), QStringLiteral("tool"),
                                            "#!/bin/sh\necho tool\n");
    QVERIFY(QFile::setPermissions(tool, QFile::permissions(tool) | QFileDevice::ExeOwner |
                                            QFileDevice::ExeGroup | QFileDevice::ExeOther));
    ziptest::writeFile(source + QStringLiteral("/docs/guide"), QStringLiteral("readme.txt"),
                       "Read me.\n");
    ziptest::writeFile(source, QStringLiteral("empty.dat"), QByteArray());
    ziptest::writeFile(source + QStringLiteral("/data"), QStringLiteral("large.bin"),
                       sample(2 * kMiB));
    QVERIFY(QDir().mkpath(source + QStringLiteral("/data/nothing")));

    const QString made = QDir(folder).filePath(QStringLiteral("made.zip"));
    QVERIFY(run(source, {QStringLiteral("-r"), QStringLiteral("-q"), made, QStringLiteral(".")}));
    const QString target = emptyFolder(QStringLiteral("system_zip/unpacked"));
    QString why;
    QVERIFY2(StrictZip::extract(made, target, {}, nullptr, &why), qPrintable(why));
    const auto expected = tree(source), found = tree(target);
    QCOMPARE(found.keys(), expected.keys());
    QVERIFY(found.contains(QStringLiteral("data/nothing")));
    for (auto entry = expected.cbegin(); entry != expected.cend(); ++entry)
        QVERIFY2(found.value(entry.key()) == entry.value(), qPrintable(entry.key()));
    if (modeOf(target) >= 0) {
        QCOMPARE(modeOf(QDir(target).filePath(QStringLiteral("bin/tool"))), 0755);
        QCOMPARE(modeOf(QDir(target).filePath(QStringLiteral("data/large.bin"))), 0644);
    }

#ifdef Q_OS_UNIX
    // The same tree with a real link in it, kept as a link by `zip -y`, is refused whole.
    QVERIFY(QFile::link(QStringLiteral("tool"), source + QStringLiteral("/bin/tool-link")));
    const QString linked = QDir(folder).filePath(QStringLiteral("made_with_a_link.zip"));
    QVERIFY(run(source, {QStringLiteral("-r"), QStringLiteral("-q"), QStringLiteral("-y"), linked,
                         QStringLiteral(".")}));
    const QString refused = emptyFolder(QStringLiteral("system_zip/unpacked_with_a_link"));
    QVERIFY(!StrictZip::extract(linked, refused, {}, nullptr, &why));
    QVERIFY2(why.contains(QLatin1String("a link")) && why.contains(QLatin1String("bin/tool-link")),
             qPrintable(why));
    QVERIFY(isEmptyFolder(refused));
#endif
}

QTEST_MAIN(TestStrictZip)
#include "test_strictzip.moc"
