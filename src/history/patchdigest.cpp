/**
 * @file      patchdigest.cpp
 * @brief     Reads the parts of a patch's text the change views use.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "history/patchdigest.h"

#include <QRegularExpression>

namespace openswmmvis::history
{

namespace
{

QString key(const QString &kind, const QString &id)
{
    return kind + QLatin1Char('\n') + id;
}

/// The next value of a row line from @p at: a bare word, or text in double quotes with
/// backslash escapes. @p at moves past it.
QString nextValue(const QString &line, qsizetype &at)
{
    QString out;
    if (at < line.size() && line.at(at) == QLatin1Char('"')) {
        for (++at; at < line.size() && line.at(at) != QLatin1Char('"'); ++at) {
            if (line.at(at) == QLatin1Char('\\') && at + 1 < line.size()) {
                ++at;
                const QChar c = line.at(at);
                out += c == QLatin1Char('n')   ? QChar(QLatin1Char('\n'))
                       : c == QLatin1Char('t') ? QChar(QLatin1Char('\t'))
                                               : c;
            } else {
                out += line.at(at);
            }
        }
        ++at; // the closing quote
        return out;
    }
    while (at < line.size() && !line.at(at).isSpace())
        out += line.at(at++);
    return out;
}

/// "column=value column=value ..." into @p row.
void readRow(const QString &line, QHash<QString, QString> &row)
{
    qsizetype at = 0;
    while (at < line.size()) {
        while (at < line.size() && line.at(at).isSpace())
            ++at;
        const qsizetype eq = line.indexOf(QLatin1Char('='), at);
        if (eq < 0)
            return;
        const QString column = line.mid(at, eq - at);
        at = eq + 1;
        row.insert(column, nextValue(line, at));
    }
}

} // namespace

PatchDigest PatchDigest::read(const QString &patchText)
{
    PatchDigest digest;
    PatchObject *current = nullptr;
    QString lastRowTable;
    bool inHeader = true;
    const QStringList lines = patchText.split(QLatin1Char('\n'));
    for (const QString &raw : lines) {
        const QString line = raw.endsWith(QLatin1Char('\r')) ? raw.chopped(1) : raw;
        if (inHeader) {
            if (line.trimmed().isEmpty())
                inHeader = false;
            continue;
        }
        if (line.startsWith(QLatin1String("@ "))) {
            // "@ kind id change", a rename adds the new ID; IDs never hold white space.
            const QStringList parts = line.mid(2).split(QLatin1Char(' '), Qt::SkipEmptyParts);
            current = nullptr;
            lastRowTable.clear();
            if (parts.size() < 3)
                continue;
            const QString id =
                parts.size() >= 4 && parts[2] == QLatin1String("rename") ? parts[3] : parts[1];
            current = &digest.mObjects[key(parts[0], id)];
            current->change = parts[2];
            continue;
        }
        if (!current || line.trimmed().isEmpty())
            continue;
        if (line.startsWith(QLatin1Char('#'))) {
            // "# at <WKT>" is a location for matching, not a journal entry.
            const QString note = line.mid(1).trimmed();
            if (note.startsWith(QLatin1String("at ")))
                current->at = note.mid(3).trimmed();
            else
                current->notes << note;
            continue;
        }
        if (!line.at(0).isSpace())
            continue;
        const QString body = line.trimmed();
        const qsizetype gap = body.indexOf(QLatin1Char(' '));
        if (gap < 0)
            continue;
        const QString head = body.left(gap);
        const QString rest = body.mid(gap).trimmed();
        if (head.endsWith(QLatin1String(".geom"))) {
            const qsizetype arrow = rest.indexOf(QLatin1String(" -> "));
            if (arrow > 0) {
                current->oldGeometry = rest.left(arrow).trimmed();
                current->newGeometry = rest.mid(arrow + 4).trimmed();
            }
            continue;
        }
        if (head == QLatin1String("geom")) {
            if (current->geometry.isEmpty() && !lastRowTable.isEmpty())
                current->geometry = rest;
            continue;
        }
        // A whole row: "table  column=value ..."; skip changed values ("table.column  a -> b"),
        // added or removed rows of a modified object and lists.
        if (current->change != QLatin1String("add") && current->change != QLatin1String("remove"))
            continue;
        if (head.contains(QLatin1Char('.')) || head.contains(QLatin1Char('[')) ||
            head == QLatin1String("+") || head == QLatin1String("-") ||
            !rest.contains(QLatin1Char('=')) || current->rows.contains(head))
            continue;
        readRow(rest, current->rows[head]);
        lastRowTable = head;
    }
    return digest;
}

const PatchObject *PatchDigest::find(const QString &kind, const QString &id) const
{
    const auto it = mObjects.constFind(key(kind, id));
    return it == mObjects.constEnd() ? nullptr : &*it;
}

QPolygonF wktVertices(const QString &wkt)
{
    static const QRegularExpression kPair(
        QStringLiteral("(-?[0-9.eE+-]+|nan|inf)\\s+(-?[0-9.eE+-]+|nan|inf)"));
    const qsizetype open = wkt.indexOf(QLatin1Char('('));
    if (open < 0)
        return {};
    // The first part: from the innermost opening parenthesis to the first closing one.
    qsizetype start = open;
    while (start + 1 < wkt.size() && wkt.at(start + 1) == QLatin1Char('('))
        ++start;
    const qsizetype close = wkt.indexOf(QLatin1Char(')'), start);
    if (close < 0)
        return {};
    QPolygonF out;
    const QString body = wkt.mid(start + 1, close - start - 1);
    for (const QString &pair : body.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const QRegularExpressionMatch m = kPair.match(pair.trimmed());
        if (!m.hasMatch())
            return {};
        bool okX = false, okY = false;
        const double x = m.captured(1).toDouble(&okX);
        const double y = m.captured(2).toDouble(&okY);
        if (!okX || !okY)
            return {};
        out << QPointF(x, y);
    }
    return out;
}

} // namespace openswmmvis::history
