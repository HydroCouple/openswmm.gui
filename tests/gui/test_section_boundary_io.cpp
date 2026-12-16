/**
 * @file      test_section_boundary_io.cpp
 * @brief     Issue #15 Phase 6c — a POLYGON boundary read from and written to CSV and DXF.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The DXF fixture is section_geometry/boundary_polylines.dxf; the files the writers produce go to
 * SECTION_BOUNDARY_IO_OUT (tests/output/section_boundary_io) for review.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "sectiongeometry/sectionboundaryio.h"

#include <QDir>
#include <QFile>
#include <QTest>

#include <cmath>

using namespace openswmmvis::sectiongeometry;

namespace
{

QString outputDir()
{
    const QString dir = QStringLiteral(SECTION_BOUNDARY_IO_OUT);
    QDir().mkpath(dir);
    return dir;
}

void writeFile(const QString &name, const QByteArray &bytes)
{
    QFile file(QDir(outputDir()).filePath(name));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(bytes);
}

QString describe(const QVector<SectionVertex> &v)
{
    QStringList rows;
    for (const SectionVertex &p : v)
        rows << QStringLiteral("(%1, %2, %3)")
                    .arg(p.x, 0, 'g', 17)
                    .arg(p.y, 0, 'g', 17)
                    .arg(p.bulge, 0, 'g', 17);
    return rows.join(QLatin1Char(' '));
}

/*! Values that do not print exactly in a few digits, both signs, and the bulge limits. */
QVector<SectionVertex> awkwardBoundary()
{
    return {{0.1, 1.0 / 3.0, 0.41421356237309503},
            {-2.5e-7, 1e10, -1.0},
            {123456.78901234567, -0.0, 1.0},
            {std::nextafter(2.0, 3.0), 4.0 / 7.0, 0.0}};
}

QVector<DxfPolyline> fixturePolylines(QString *error)
{
    const QString dir = qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral("."));
    QFile file(QDir(dir).filePath(QStringLiteral("section_geometry/boundary_polylines.dxf")));
    if (!file.open(QIODevice::ReadOnly)) {
        *error = file.errorString();
        return {};
    }
    return readBoundaryDxf(file.readAll(), error);
}

} // namespace

class TestSectionBoundaryIo : public QObject
{
    Q_OBJECT

private slots:
    // CSV written and read back gives every value exactly, under an x,y,bulge header.
    void csvRoundTripIsExact()
    {
        const QVector<SectionVertex> v = awkwardBoundary();
        const QString text = writeBoundaryCsv(v);
        writeFile(QStringLiteral("round_trip.csv"), text.toUtf8());
        QCOMPARE(text.section(QLatin1Char('\n'), 0, 0), QStringLiteral("x,y,bulge"));
        QString error = QStringLiteral("stale");
        const QVector<SectionVertex> back = readBoundaryCsv(text, &error);
        QVERIFY2(back == v, qPrintable(error + QLatin1Char(' ') + describe(back)));
        QVERIFY(error.isEmpty());
    }

    void csvReadsHeadersAndDelimiters_data()
    {
        QTest::addColumn<QString>("text");
        const QVector<SectionVertex> square{{0, 0, 0}, {4, 0, 0.5}, {4, 3, 0}};
        QTest::newRow("header, comma") << QStringLiteral("x,y,bulge\n0,0,0\n4,0,0.5\n4,3,0\n");
        QTest::newRow("semicolon, no header") << QStringLiteral("0;0;0\n4;0;0.5\n4;3;0");
        QTest::newRow("tab, header") << QStringLiteral("X\tY\tB\n0\t0\t0\n4\t0\t0.5\n4\t3\t0\n");
        QTest::newRow("CRLF, blanks, spaces")
            << QStringLiteral("\r\n0, 0 ,0\r\n\r\n 4,0,0.5\r\n4,3, 0\r\n\r\n");
        QTest::newRow("byte order mark, no header")
            << QString(QChar(0xFEFF)) + QStringLiteral("0,0,0\n4,0,0.5\n4,3,0\n");
        QTest::newRow("ring repeats its first point")
            << QStringLiteral("0,0,0\n4,0,0.5\n4,3,0\n0,0,0\n");
    }

    void csvReadsHeadersAndDelimiters()
    {
        QFETCH(QString, text);
        const QVector<SectionVertex> expected{{0, 0, 0}, {4, 0, 0.5}, {4, 3, 0}};
        QString error;
        const QVector<SectionVertex> v = readBoundaryCsv(text, &error);
        QVERIFY2(v == expected, qPrintable(error + QLatin1Char(' ') + describe(v)));
    }

    // Two columns are x and y; every element is then straight. A last vertex level with the first,
    // or above it, is not a repeat of it.
    void csvWithoutBulgesIsStraight()
    {
        QString error;
        QVector<SectionVertex> v =
            readBoundaryCsv(QStringLiteral("x,y\n0,0\n4,0\n4,3\n0,3\n"), &error);
        QVERIFY2(v == (QVector<SectionVertex>{{0, 0, 0}, {4, 0, 0}, {4, 3, 0}, {0, 3, 0}}),
                 qPrintable(error + QLatin1Char(' ') + describe(v)));
        v = readBoundaryCsv(QStringLiteral("x,y\n0,0\n0,3\n4,3\n4,0\n"), &error);
        QVERIFY2(v == (QVector<SectionVertex>{{0, 0, 0}, {0, 3, 0}, {4, 3, 0}, {4, 0, 0}}),
                 qPrintable(error + QLatin1Char(' ') + describe(v)));
    }

    void csvErrorsNameTheLine_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QStringList>("parts");
        QTest::newRow("not a number")
            << QStringLiteral("x,y\n0,0\n4,zero\n4,3\n")
            << QStringList{QStringLiteral("Line 3"), QStringLiteral("zero")};
        QTest::newRow("four values")
            << QStringLiteral("0,0\n4,0,0,1\n4,3\n")
            << QStringList{QStringLiteral("Line 2"), QStringLiteral("4 values")};
        QTest::newRow("one value")
            << QStringLiteral("0,0\n4\n4,3\n")
            << QStringList{QStringLiteral("Line 2"), QStringLiteral("1 value")};
        QTest::newRow("bulge out of range")
            << QStringLiteral("0,0,0\n4,0,1.5\n4,3,0\n")
            << QStringList{QStringLiteral("Line 2"), QStringLiteral("bulge"),
                           QStringLiteral("1.5")};
        QTest::newRow("not finite") << QStringLiteral("0,0\nnan,0\n4,3\n")
                                    << QStringList{QStringLiteral("Line 2"), QStringLiteral("nan")};
        QTest::newRow("infinite") << QStringLiteral("0,0\n4,inf\n4,3\n")
                                  << QStringList{QStringLiteral("Line 2"), QStringLiteral("inf")};
        QTest::newRow("two vertices") << QStringLiteral("0,0\n4,0\n")
                                      << QStringList{QStringLiteral("three"), QStringLiteral("2")};
        QTest::newRow("ring of two") << QStringLiteral("0,0\n4,0\n0,0\n")
                                     << QStringList{QStringLiteral("three"), QStringLiteral("2")};
        QTest::newRow("empty") << QString() << QStringList{QStringLiteral("three")};
        QTest::newRow("header only")
            << QStringLiteral("x,y,bulge\n") << QStringList{QStringLiteral("three")};
    }

    void csvErrorsNameTheLine()
    {
        QFETCH(QString, text);
        QFETCH(QStringList, parts);
        QString error;
        QVERIFY(readBoundaryCsv(text, &error).isEmpty());
        for (const QString &part : parts)
            QVERIFY2(error.contains(part), qPrintable(error));
        QVERIFY(readBoundaryCsv(text, nullptr).isEmpty()); // no reason wanted
    }

    // DXF written and read back gives one closed polyline with every value exactly.
    void dxfRoundTripIsExact()
    {
        const QVector<SectionVertex> v = awkwardBoundary();
        const QByteArray dxf = writeBoundaryDxf(v);
        writeFile(QStringLiteral("round_trip.dxf"), dxf);
        // R12: the polyline's dummy point, vertices-follow and closed flags, then each VERTEX.
        QVERIFY2(dxf.startsWith("  0\nSECTION\n  2\nENTITIES\n  0\nPOLYLINE\n  8\n0\n 66\n1\n"
                                " 10\n0.0\n 20\n0.0\n 30\n0.0\n 70\n1\n  0\nVERTEX\n  8\n0\n"
                                " 10\n0.1\n 20\n0.3333333333333333\n 30\n0.0\n"
                                " 42\n0.41421356237309503\n  0\nVERTEX\n"),
                 dxf.left(300).constData());
        QVERIFY(dxf.endsWith("  0\nSEQEND\n  8\n0\n  0\nENDSEC\n  0\nEOF\n"));
        // A straight element writes no bulge group: three of the four vertices have one.
        QCOMPARE(dxf.count("\n 42\n"), 3);
        QString error;
        const QVector<DxfPolyline> back = readBoundaryDxf(dxf, &error);
        QVERIFY2(back.size() == 1, qPrintable(error));
        QCOMPARE(back.first().layer, QStringLiteral("0"));
        QVERIFY(back.first().closed);
        QVERIFY2(back.first().vertices == v, qPrintable(describe(back.first().vertices)));
        // Windows line ends, and anything after the EOF marker, read the same.
        QByteArray crlf = dxf;
        crlf.replace("\n", "\r\n");
        const QVector<DxfPolyline> fromCrlf = readBoundaryDxf(crlf, &error);
        QVERIFY2(fromCrlf.size() == 1 && fromCrlf.first().vertices == v, qPrintable(error));
        QVERIFY(fromCrlf.first().layer == QStringLiteral("0") && fromCrlf.first().closed);
        const QVector<DxfPolyline> withTail = readBoundaryDxf(dxf + "not a group code\n", &error);
        QVERIFY2(withTail.size() == 1 && withTail.first().vertices == v, qPrintable(error));
    }

    // The fixture's polylines: what each kind of entity gives, in file order.
    void dxfReadsTheFixturePolylines()
    {
        QString error = QStringLiteral("stale");
        const QVector<DxfPolyline> lines = fixturePolylines(&error);
        QStringList layers;
        for (const DxfPolyline &p : lines)
            layers << p.layer;
        // Not INBLOCK (a block), 3D (a 3D polyline), SHORT (two points) nor TILTED (off plane).
        QCOMPARE(layers.join(QLatin1Char(' ')),
                 QStringLiteral("CHANNEL PIPE OPENPIPE MIRRORED BIGARC"));
        QVERIFY(error.isEmpty());

        const DxfPolyline &channel = lines.at(0);
        QVERIFY(channel.closed);
        QVERIFY2(channel.vertices ==
                     (QVector<SectionVertex>{{0, 0, 0.25}, {10, 0, 0}, {12, 4, 0}, {-2, 4, 0}}),
                 qPrintable(describe(channel.vertices)));

        // A circle of two half circles: each half split in two, so four quarter arcs.
        const double quarter = 1.0 / (1.0 + std::sqrt(2.0));
        const DxfPolyline &pipe = lines.at(1);
        QVERIFY(pipe.closed);
        QVERIFY2(pipe.vertices ==
                     (QVector<SectionVertex>{
                         {-1, 0, quarter}, {0, -1, quarter}, {1, 0, quarter}, {0, 1, quarter}}),
                 qPrintable(describe(pipe.vertices)));

        // Ends where it starts: the repeat dropped, the frame point skipped, closed by its last
        // drawn element.
        const DxfPolyline &openPipe = lines.at(2);
        QVERIFY(openPipe.closed);
        QVERIFY2(openPipe.vertices == (QVector<SectionVertex>{{0, 0, 0}, {4, 0, 0}, {4, 3, -0.2}}),
                 qPrintable(describe(openPipe.vertices)));

        const DxfPolyline &mirrored = lines.at(3);
        QVERIFY(mirrored.closed);
        QVERIFY2(mirrored.vertices ==
                     (QVector<SectionVertex>{{-1, 0, -0.5}, {-3, 0, 0}, {-3, 2, 0}}),
                 qPrintable(describe(mirrored.vertices)));

        // Bulge 2 (253 degrees) is two arcs of the same circle, bulge 2 / (1 + sqrt 5) each, meeting
        // at the arc's middle; the open end closes straight.
        const double half = 2.0 / (1.0 + std::sqrt(5.0));
        const DxfPolyline &bigArc = lines.at(4);
        QVERIFY(!bigArc.closed);
        QVERIFY2(bigArc.vertices ==
                     (QVector<SectionVertex>{{0, 0, half}, {1, -2, half}, {2, 0, 0}, {1, 3, 0}}),
                 qPrintable(describe(bigArc.vertices)));
    }

    // A closed polyline that repeats its first point is read without the repeat.
    void dxfClosedRingDropsItsRepeat()
    {
        const QByteArray dxf("  0\nSECTION\n  2\nENTITIES\n  0\nLWPOLYLINE\n  8\nRING\n 70\n1\n"
                             " 10\n0\n 20\n0\n 10\n4\n 20\n0\n 42\n0.5\n 10\n4\n 20\n3\n"
                             " 10\n0\n 20\n0\n  0\nENDSEC\n  0\nEOF\n");
        QString error;
        const QVector<DxfPolyline> lines = readBoundaryDxf(dxf, &error);
        QVERIFY2(lines.size() == 1, qPrintable(error));
        QVERIFY(lines.first().closed);
        QVERIFY2(lines.first().vertices ==
                     (QVector<SectionVertex>{{0, 0, 0}, {4, 0, 0.5}, {4, 3, 0}}),
                 qPrintable(describe(lines.first().vertices)));
    }

    void dxfErrors_data()
    {
        QTest::addColumn<QByteArray>("data");
        QTest::addColumn<QStringList>("parts");
        QTest::newRow("binary") << QByteArray("AutoCAD Binary DXF\r\n\x1a\0\x00\x00", 24)
                                << QStringList{QStringLiteral("binary")};
        QTest::newRow("a CSV file")
            << QByteArray("x,y,bulge\n0,0,0\n4,0,0\n4,3,0\n")
            << QStringList{QStringLiteral("Line 1"), QStringLiteral("x,y,bulge")};
        QTest::newRow("bad number in a polyline")
            << QByteArray("  0\nSECTION\n  2\nENTITIES\n  0\nLWPOLYLINE\n  8\nA\n 70\n1\n"
                          " 10\n0\n 20\n0\n 10\n4\n 20\nfour\n 10\n4\n 20\n3\n  0\nENDSEC\n")
            << QStringList{QStringLiteral("Line 18"), QStringLiteral("four")};
        QTest::newRow("ends inside a group") << QByteArray("  0\nSECTION\n  2\nENTITIES\n  0\n")
                                             << QStringList{QStringLiteral("Line 5")};
        QTest::newRow("no polyline")
            << QByteArray("  0\nSECTION\n  2\nENTITIES\n  0\nLINE\n  8\n0\n  0\nENDSEC\n  0\nEOF\n")
            << QStringList{QStringLiteral("polyline")};
        QTest::newRow("empty") << QByteArray() << QStringList{QStringLiteral("polyline")};
    }

    void dxfErrors()
    {
        QFETCH(QByteArray, data);
        QFETCH(QStringList, parts);
        QString error;
        QVERIFY(readBoundaryDxf(data, &error).isEmpty());
        for (const QString &part : parts)
            QVERIFY2(error.contains(part), qPrintable(error));
        QVERIFY(readBoundaryDxf(data, nullptr).isEmpty()); // no reason wanted
    }
};

QTEST_GUILESS_MAIN(TestSectionBoundaryIo)
#include "test_section_boundary_io.moc"
