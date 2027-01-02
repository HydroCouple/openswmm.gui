/**
 * @file      sectionboundaryio.cpp
 * @brief     Issue #15 — a POLYGON boundary read from and written to CSV and DXF files.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "sectiongeometry/sectionboundaryio.h"

#include <QCoreApplication>
#include <QLocale>
#include <QStringList>

#include <cmath>

namespace openswmmvis::sectiongeometry
{

namespace
{

constexpr int kMinVertices = 3; // the engine's TOO_FEW_POINTS limit

QString tr(const char *source)
{
    return QCoreApplication::translate("sectiongeometry", source);
}

/*! The shortest text that reads back to \p v. */
QString number(double v)
{
    return QString::number(v, 'g', QLocale::FloatingPointShortest);
}

/*! Drop a last vertex that repeats the first point. @return True when one was dropped. */
bool dropRepeatedEnd(QVector<SectionVertex> *v)
{
    if (v->size() < 2 || v->last().x != v->first().x || v->last().y != v->first().y)
        return false;
    v->removeLast();
    return true;
}

QString tooFew(qsizetype n)
{
    return tr("A boundary needs at least three vertices; the file has %1.").arg(n);
}

// ── DXF ─────────────────────────────────────────────────────────────────────

/*! One group: its code and value, and the line of the value. */
struct Group {
    int code = 0;
    QString value;
    int line = 0;
};

/*! A polyline as the entity gives it, before it becomes a DxfPolyline. */
struct RawPolyline {
    DxfPolyline line;
    int flags = 0;
    double normal[3] = {0.0, 0.0, 1.0}; // extrusion direction (groups 210, 220, 230)
};

bool groupNumber(const Group &g, double *v, QString *error)
{
    bool ok = false;
    *v = g.value.trimmed().toDouble(&ok);
    if (ok && std::isfinite(*v))
        return true;
    *error = tr("Line %1: \"%2\" is not a number.").arg(g.line).arg(g.value.trimmed());
    return false;
}

bool groupInt(const Group &g, int *v, QString *error)
{
    bool ok = false;
    *v = g.value.trimmed().toInt(&ok);
    if (ok)
        return true;
    *error = tr("Line %1: \"%2\" is not a whole number.").arg(g.line).arg(g.value.trimmed());
    return false;
}

/*! Groups up to the EOF marker. @return False with \p error set when a code is not a number or
 *  the file ends after a code. */
bool readGroups(const QByteArray &data, QVector<Group> *groups, QString *error)
{
    QList<QByteArray> lines = data.split('\n');
    if (!lines.isEmpty() && lines.last().isEmpty())
        lines.removeLast(); // the newline that ends the last line
    for (qsizetype i = 0; i < lines.size(); i += 2) {
        const QString codeText = QString::fromUtf8(lines.at(i)).trimmed();
        Group g;
        bool ok = false;
        g.code = codeText.toInt(&ok);
        if (!ok) {
            *error =
                tr("Line %1: expected a DXF group code, found \"%2\".").arg(i + 1).arg(codeText);
            return false;
        }
        if (i + 1 == lines.size()) {
            *error = tr("Line %1: the file ends after a group code.").arg(i + 1);
            return false;
        }
        g.value = QString::fromUtf8(lines.at(i + 1)); // trimmed where it is read
        g.line = int(i + 2);
        if (g.code == 0 && g.value.trimmed() == QLatin1String("EOF"))
            break;
        groups->append(g);
    }
    return true;
}

/*! Read the groups of the entity starting at \p i (its 0 group) into \p raw: layer, flags and
 *  extrusion, and the vertices for an LWPOLYLINE. @return The index of the next 0 group, or -1
 *  with \p error set. */
qsizetype readPolylineGroups(const QVector<Group> &g, qsizetype i, bool lightweight,
                             RawPolyline *raw, QString *error)
{
    QVector<SectionVertex> &v = raw->line.vertices;
    for (++i; i < g.size() && g.at(i).code != 0; ++i) {
        const Group &group = g.at(i);
        double value = 0.0;
        switch (group.code) {
        case 8:
            raw->line.layer = group.value.trimmed();
            break;
        case 70:
            if (!groupInt(group, &raw->flags, error))
                return -1;
            break;
        case 210:
        case 220:
        case 230:
            if (!groupNumber(group, &raw->normal[(group.code - 210) / 10], error))
                return -1;
            break;
        case 10:
        case 20:
        case 42:
            if (!lightweight) // an R12 POLYLINE's own point is a dummy; its vertices follow
                break;
            if (!groupNumber(group, &value, error))
                return -1;
            if (group.code == 10)
                v.append({value, 0.0, 0.0});
            else if (!v.isEmpty())
                (group.code == 20 ? v.last().y : v.last().bulge) = value;
            break;
        default:
            break;
        }
    }
    return i;
}

/*! Read the VERTEX entities from \p i into \p raw, skipping spline frame points.
 *  @return The index of the entity after them (SEQEND), or -1 with \p error set. */
qsizetype readVertices(const QVector<Group> &g, qsizetype i, RawPolyline *raw, QString *error)
{
    constexpr int kSplineFrame = 16;
    while (i < g.size() && g.at(i).value.trimmed() == QLatin1String("VERTEX")) {
        SectionVertex vertex;
        int flags = 0;
        for (++i; i < g.size() && g.at(i).code != 0; ++i) {
            const Group &group = g.at(i);
            if (group.code == 70 && !groupInt(group, &flags, error))
                return -1;
            if (group.code == 10 && !groupNumber(group, &vertex.x, error))
                return -1;
            if (group.code == 20 && !groupNumber(group, &vertex.y, error))
                return -1;
            if (group.code == 42 && !groupNumber(group, &vertex.bulge, error))
                return -1;
        }
        if (!(flags & kSplineFrame))
            raw->line.vertices.append(vertex);
    }
    return i;
}

/*! Split the arc leaving vertex \p i in two arcs of the same circle meeting at its middle. */
void splitArc(QVector<SectionVertex> *v, qsizetype i)
{
    const SectionVertex &a = v->at(i);
    const QPointF mid = elementMidpoint(a, v->at((i + 1) % v->size()));
    const double half = a.bulge / (1.0 + std::sqrt(1.0 + a.bulge * a.bulge)); // tan(sweep / 8)
    (*v)[i].bulge = half;
    v->insert(i + 1, {mid.x(), mid.y(), half});
}

/*! The polyline \p raw as a boundary in world coordinates, or false when it is not one: a 3D
 *  polyline or mesh, out of the drawing plane, or fewer than three vertices. */
bool finishPolyline(RawPolyline raw, DxfPolyline *out)
{
    constexpr int kClosed = 1, k3dPolyline = 8, k3dMesh = 16, kPolyfaceMesh = 64;
    if (raw.flags & (k3dPolyline | k3dMesh | kPolyfaceMesh))
        return false;
    if (raw.normal[0] != 0.0 || raw.normal[1] != 0.0 || raw.normal[2] == 0.0)
        return false; // drawn in a plane other than the drawing's
    QVector<SectionVertex> &v = raw.line.vertices;
    if (raw.normal[2] < 0.0) // seen from below: the arbitrary axis algorithm mirrors x
        for (SectionVertex &p : v) {
            p.x = -p.x;
            p.bulge = -p.bulge;
        }
    const bool repeated = dropRepeatedEnd(&v);
    raw.line.closed = (raw.flags & kClosed) || repeated;
    if (!raw.line.closed && !v.isEmpty())
        v.last().bulge = 0.0; // the engine closes an open polyline with a straight element
    const bool twoVertices = v.size() == 2;
    for (qsizetype i = 0; i < v.size(); ++i)
        if (std::abs(v.at(i).bulge) > 1.0 || (twoVertices && v.at(i).bulge != 0.0))
            splitArc(&v, i++);
    if (v.size() < kMinVertices)
        return false;
    *out = raw.line;
    return true;
}

void writeGroup(QByteArray *out, int code, const QString &value)
{
    *out += QByteArray::number(code).rightJustified(3, ' ') + '\n' + value.toUtf8() + '\n';
}

} // namespace

// ── CSV ─────────────────────────────────────────────────────────────────────

QVector<SectionVertex> readBoundaryCsv(QString text, QString *error)
{
    QString reason;
    QString *why = error ? error : &reason;
    if (text.startsWith(QChar(0xFEFF)))
        text.remove(0, 1);                                   // a byte order mark
    const QStringList lines = text.split(QLatin1Char('\n')); // each trimmed, CR and all
    QChar delimiter;
    QVector<SectionVertex> v;
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const QString line = lines.at(i).trimmed();
        if (line.isEmpty())
            continue;
        const bool first = delimiter.isNull();
        if (first)
            delimiter = line.contains(QLatin1Char('\t'))  ? QLatin1Char('\t')
                        : line.contains(QLatin1Char(';')) ? QLatin1Char(';')
                                                          : QLatin1Char(',');
        const QStringList fields = line.split(delimiter);
        bool ok = false;
        fields.first().trimmed().toDouble(&ok);
        if (first && !ok)
            continue; // a header row
        if (fields.size() < 2 || fields.size() > 3) {
            *why = (fields.size() == 1
                        ? tr("Line %1: expected x, y and an optional bulge, found 1 value.")
                        : tr("Line %1: expected x, y and an optional bulge, found %2 values."))
                       .arg(i + 1)
                       .arg(fields.size());
            return {};
        }
        double values[3] = {0.0, 0.0, 0.0};
        for (qsizetype f = 0; f < fields.size(); ++f) {
            const QString field = fields.at(f).trimmed();
            values[f] = field.toDouble(&ok);
            if (!ok || !std::isfinite(values[f])) {
                *why = tr("Line %1: \"%2\" is not a number.").arg(i + 1).arg(field);
                return {};
            }
        }
        if (std::abs(values[2]) > 1.0) {
            *why = tr("Line %1: the bulge %2 is not between -1 and 1; split the arc in two.")
                       .arg(i + 1)
                       .arg(fields.at(2).trimmed());
            return {};
        }
        v.append({values[0], values[1], values[2]});
    }
    dropRepeatedEnd(&v);
    if (v.size() < kMinVertices) {
        *why = tooFew(v.size());
        return {};
    }
    why->clear();
    return v;
}

QString writeBoundaryCsv(const QVector<SectionVertex> &vertices)
{
    QString out = QStringLiteral("x,y,bulge\n");
    for (const SectionVertex &p : vertices)
        out += number(p.x) + QLatin1Char(',') + number(p.y) + QLatin1Char(',') + number(p.bulge) +
               QLatin1Char('\n');
    return out;
}

// ── DXF ─────────────────────────────────────────────────────────────────────

QVector<DxfPolyline> readBoundaryDxf(const QByteArray &data, QString *error)
{
    QString reason;
    QString *why = error ? error : &reason;
    if (data.startsWith("AutoCAD Binary DXF")) {
        *why = tr("This is a binary DXF file; save it as an ASCII DXF file and import that.");
        return {};
    }
    QVector<Group> g;
    if (!readGroups(data, &g, why))
        return {};

    QVector<DxfPolyline> found;
    bool inEntities = false;
    for (qsizetype i = 0; i < g.size();) {
        const Group &group = g.at(i);
        const QString value = group.value.trimmed();
        if (group.code != 0) {
            ++i;
            continue;
        }
        if (value == QLatin1String("SECTION")) {
            inEntities = i + 1 < g.size() && g.at(i + 1).code == 2 &&
                         g.at(i + 1).value.trimmed() == QLatin1String("ENTITIES");
            ++i;
            continue;
        }
        const bool lightweight = value == QLatin1String("LWPOLYLINE");
        if (!inEntities || !(lightweight || value == QLatin1String("POLYLINE"))) {
            ++i;
            continue;
        }
        RawPolyline raw;
        i = readPolylineGroups(g, i, lightweight, &raw, why);
        if (i >= 0 && !lightweight)
            i = readVertices(g, i, &raw, why);
        if (i < 0)
            return {};
        DxfPolyline line;
        if (finishPolyline(raw, &line))
            found.append(line);
    }
    if (found.isEmpty()) {
        *why = tr("The file has no 2D polyline of three or more vertices in its ENTITIES "
                  "section.");
        return {};
    }
    why->clear();
    return found;
}

QByteArray writeBoundaryDxf(const QVector<SectionVertex> &vertices)
{
    const QString layer = QStringLiteral("0");
    const QString zero = QStringLiteral("0.0");
    QByteArray out;
    writeGroup(&out, 0, QStringLiteral("SECTION"));
    writeGroup(&out, 2, QStringLiteral("ENTITIES"));
    writeGroup(&out, 0, QStringLiteral("POLYLINE"));
    writeGroup(&out, 8, layer);
    writeGroup(&out, 66, QStringLiteral("1")); // vertices follow
    writeGroup(&out, 10, zero);
    writeGroup(&out, 20, zero);
    writeGroup(&out, 30, zero);
    writeGroup(&out, 70, QStringLiteral("1")); // closed
    for (const SectionVertex &p : vertices) {
        writeGroup(&out, 0, QStringLiteral("VERTEX"));
        writeGroup(&out, 8, layer);
        writeGroup(&out, 10, number(p.x));
        writeGroup(&out, 20, number(p.y));
        writeGroup(&out, 30, zero);
        if (p.bulge != 0.0)
            writeGroup(&out, 42, number(p.bulge));
    }
    writeGroup(&out, 0, QStringLiteral("SEQEND"));
    writeGroup(&out, 8, layer);
    writeGroup(&out, 0, QStringLiteral("ENDSEC"));
    writeGroup(&out, 0, QStringLiteral("EOF"));
    return out;
}

} // namespace openswmmvis::sectiongeometry
