/**
 * @file      groundwaterreactionlaws.cpp
 * @brief     The [REACTION_SUBSURFACE] laws of a reaction system, read and replaced as text.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "assignment/groundwaterreactionlaws.h"
#include <QCoreApplication>
#include <QStringList>

namespace openswmmvis::assignment
{
namespace
{
const QLatin1String kSection("[REACTION_SUBSURFACE]");

bool isHeader(const QString &line)
{
    return line.trimmed().startsWith(QLatin1Char('['));
}
bool isSection(const QString &line)
{
    return line.trimmed().compare(kSection, Qt::CaseInsensitive) == 0;
}

/*! Take the next word off the front of \p rest; a quoted word may hold spaces. */
QString word(QString &rest)
{
    rest = rest.trimmed();
    if (rest.startsWith(QLatin1Char('"'))) {
        const auto end = rest.indexOf(QLatin1Char('"'), 1);
        const QString out = rest.mid(1, end < 0 ? -1 : end - 1);
        rest = end < 0 ? QString() : rest.mid(end + 1);
        return out;
    }
    qsizetype n = 0;
    while (n < rest.size() && !rest[n].isSpace())
        ++n;
    const QString out = rest.left(n);
    rest = rest.mid(n);
    return out;
}

bool parse(QString rest, SubsurfaceLaw *law)
{
    bool ok = true;
    const QString scope = word(rest).toUpper();
    if (scope == "TAG") {
        law->scope = 1;
        law->tag = word(rest);
        ok = !law->tag.isEmpty();
    } else if (scope == "CELL") {
        law->scope = 2;
        law->cell = word(rest).toInt(&ok) - 1;
        ok = ok && law->cell >= 0;
    } else
        ok = scope == "*";
    const QString zone = word(rest).toUpper();
    if (zone == "LAYER") {
        bool number = false;
        law->zone = SubsurfaceLaw::Layer;
        law->layer = word(rest).toInt(&number);
        ok = ok && number && law->layer >= 1;
    } else {
        law->zone = zone == "UNSAT" ? SubsurfaceLaw::Unsaturated : SubsurfaceLaw::Saturated;
        ok = ok && (zone == "SAT" || zone == "UNSAT");
    }
    law->species = word(rest);
    law->form = word(rest).toUpper();
    law->expression = rest.trimmed();
    return ok && !law->species.isEmpty() && !law->expression.isEmpty() &&
           (law->form == "RATE" || law->form == "EQUIL" || law->form == "FORMULA");
}

QString lineOf(const SubsurfaceLaw &law)
{
    // Quoted as the engine writes it, so that an unchanged law keeps its text.
    const QString where = law.scope == 1   ? "TAG \"" + law.tag + '"'
                          : law.scope == 2 ? "CELL " + QString::number(law.cell + 1)
                                           : QStringLiteral("*");
    const QString zone = law.zone == SubsurfaceLaw::Layer ? "LAYER " + QString::number(law.layer)
                         : law.zone == SubsurfaceLaw::Unsaturated ? QStringLiteral("UNSAT")
                                                                  : QStringLiteral("SAT");
    return QStringList{where, zone, law.species, law.form, law.expression}.join(QLatin1Char(' '));
}
} // namespace

QVector<SubsurfaceLaw> subsurfaceLaws(const QString &text, QString *error)
{
    if (error)
        error->clear();
    QVector<SubsurfaceLaw> laws;
    bool inside = false;
    for (QString line : text.split(QLatin1Char('\n'))) {
        if (isHeader(line)) {
            inside = isSection(line);
            continue;
        }
        if (const auto comment = line.indexOf(QLatin1Char(';')); comment >= 0)
            line.truncate(comment);
        if (!inside || line.trimmed().isEmpty())
            continue;
        SubsurfaceLaw law;
        if (!parse(line, &law)) {
            if (error)
                *error = QCoreApplication::translate(
                             "GroundwaterReactionLaws",
                             "This groundwater reaction law cannot be read: %1")
                             .arg(line.trimmed());
            return {};
        }
        laws.append(law);
    }
    return laws;
}

QString withSubsurfaceLaws(const QString &text, const QVector<SubsurfaceLaw> &laws)
{
    QStringList body;
    for (const SubsurfaceLaw &law : laws)
        body << lineOf(law);
    QStringList out;
    bool inside = false, written = laws.isEmpty();
    for (const QString &line : text.split(QLatin1Char('\n'))) {
        if (isHeader(line)) {
            inside = isSection(line);
            if (inside && !written) {
                out << line << body << QString();
                written = true;
            }
        }
        if (!inside)
            out << line;
    }
    QString result = out.join(QLatin1Char('\n'));
    if (!written) {
        if (!result.isEmpty() && !result.endsWith(QLatin1Char('\n')))
            result += QLatin1Char('\n');
        result += '\n' + kSection + '\n' + body.join(QLatin1Char('\n')) + '\n';
    }
    return result;
}
} // namespace openswmmvis::assignment
