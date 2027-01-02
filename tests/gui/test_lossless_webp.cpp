/**
 * @file      test_lossless_webp.cpp
 * @brief     Online terrain: the lossless WebP reader (scene::decodeLosslessWebp).
 * @details   - Pictures written by libwebp (data/lossless_webp/make_fixtures.py) read back with the
 *              pixels of the same picture saved as PNG: each kind of transform, packed color
 *              tables, copies, transparency and a single pixel.
 *            - Anything else gives no image: a lossy WebP, one wider than a tile can be, a PNG.
 *            - A file cut short anywhere gives no image; one with changed bytes gives no image or
 *              one of the right size, and never reads outside its data.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/losslesswebp.h"

#include <QDir>
#include <QFile>
#include <QTest>

#include <random>

using openswmmvis::scene::decodeLosslessWebp;

namespace
{

QString fixturePath(const QString &name)
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")))
        .filePath(QStringLiteral("lossless_webp/") + name);
}

QByteArray fixture(const QString &name)
{
    QFile file(fixturePath(name));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

} // namespace

class TestLosslessWebp : public QObject
{
    Q_OBJECT

private slots:
    void readsWhatLibwebpWrote_data();
    void readsWhatLibwebpWrote();
    void refusesOtherFiles();
    void cutShort();
    void damaged();
};

void TestLosslessWebp::readsWhatLibwebpWrote_data()
{
    QTest::addColumn<QString>("name");
    for (const char *name : {"terrarium", "palette2", "palette4", "palette13", "palette200",
                             "noise", "transparent", "flat", "pixel"})
        QTest::newRow(name) << QString::fromLatin1(name);
}

void TestLosslessWebp::readsWhatLibwebpWrote()
{
    QFETCH(QString, name);
    const QImage expected(fixturePath(name + QStringLiteral(".png")));
    QVERIFY(!expected.isNull());
    const QImage image = decodeLosslessWebp(fixture(name + QStringLiteral(".webp")));
    QCOMPARE(image.size(), expected.size());
    QCOMPARE(image.hasAlphaChannel(), name == QLatin1String("transparent"));
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            QVERIFY2(image.pixel(x, y) == expected.pixel(x, y),
                     qPrintable(QStringLiteral("pixel %1, %2: %3, expected %4")
                                    .arg(x)
                                    .arg(y)
                                    .arg(image.pixel(x, y), 8, 16)
                                    .arg(expected.pixel(x, y), 8, 16)));
}

void TestLosslessWebp::refusesOtherFiles()
{
    for (const char *name : {"lossy.webp", "too_wide.webp", "flat.png"}) {
        const QByteArray file = fixture(QString::fromLatin1(name));
        QVERIFY2(!file.isEmpty(), name);
        QVERIFY2(decodeLosslessWebp(file).isNull(), name);
    }
    QVERIFY(decodeLosslessWebp(QByteArray()).isNull());
    QVERIFY(decodeLosslessWebp(QByteArray("<html>Not found</html>")).isNull());
}

void TestLosslessWebp::cutShort()
{
    const QByteArray file = fixture(QStringLiteral("terrarium.webp"));
    QVERIFY(!decodeLosslessWebp(file).isNull());
    // The file's last byte may be padding.
    for (qsizetype size = 0; size < file.size() - 1; size += 7) {
        QVERIFY(decodeLosslessWebp(file.left(size)).isNull());
        // The same with the chunk's size made to fit, so the bits themselves run out.
        if (size < 22)
            continue;
        QByteArray cut = file.left(size);
        const auto chunk = quint32(size - 20);
        for (int k = 0; k < 4; ++k)
            cut[16 + k] = char((chunk >> (8 * k)) & 0xff);
        QVERIFY2(decodeLosslessWebp(cut).isNull(), qPrintable(QString::number(size)));
    }
}

void TestLosslessWebp::damaged()
{
    std::mt19937 random(7);
    for (const char *name : {"terrarium.webp", "palette13.webp", "transparent.webp"}) {
        const QByteArray file = fixture(QString::fromLatin1(name));
        const QSize size = decodeLosslessWebp(file).size();
        for (int round = 0; round < 400; ++round) {
            QByteArray bytes = file;
            // After the size: the header of the codes and transforms half of the time.
            const quint32 span = round % 2 ? quint32(qMin<qsizetype>(bytes.size() - 25, 80))
                                           : quint32(bytes.size() - 25);
            for (int change = 0; change <= round % 4; ++change)
                bytes[25 + qsizetype(random() % span)] = char(random() & 0xff);
            const QImage image = decodeLosslessWebp(bytes);
            QVERIFY(image.isNull() || image.size() == size);
        }
    }
}

QTEST_MAIN(TestLosslessWebp)
#include "test_lossless_webp.moc"
