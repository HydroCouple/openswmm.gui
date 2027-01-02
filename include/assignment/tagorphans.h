/**
 * @file      tagorphans.h
 * @brief     Refuse a retag that would leave a tag on no cell while rows the engine refuses still use it.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_TAGORPHANS_H
#define OPENSWMMVIS_TAGORPHANS_H
#include <QMap>
#include <QSet>
#include <QStringList>
#include <QVector>

namespace openswmmvis::assignment
{
/**
 * @brief Sections whose TAG rows the engine refuses once no cell carries their tag.
 * @return [GW_TRANSPORT_PARAMS], [GW_SORPTION], [GW_INITIAL_QUALITY] and [GW_SOURCES] stop the
 * model from opening (resolveGwTransport); [2D_COVERAGES], [2D_INITIAL_QUALITY] and
 * [2D_INITIAL_BED_QUALITY] stop a run at 2D initialization. Loadings, curb length, aquifer and
 * infiltration-default TAG rows apply to no cell instead, so they are not listed.
 */
inline const QStringList &strictTagSections()
{
    static const QStringList sections{
        "[2D_COVERAGES]",        "[2D_INITIAL_QUALITY]", "[2D_INITIAL_BED_QUALITY]",
        "[GW_TRANSPORT_PARAMS]", "[GW_SORPTION]",        "[GW_INITIAL_QUALITY]",
        "[GW_SOURCES]"};
    return sections;
}
/**
 * @brief Explain why moving cells to a new tag would leave a strict-section tag on no cell.
 * @param[in] tagsBefore Every cell's tag before the retag, by engine cell index.
 * @param[in] moved Cells that take @p newTag; indices outside @p tagsBefore are ignored.
 * @param[in] newTag Tag the moved cells take.
 * @param[in] usage Tag → sections whose TAG rows use it, as tagReferences() returns.
 * @return Empty when no tag is orphaned, else one clause per orphaned tag in name order:
 * "moving these cells would leave tag X on no cell, and the engine refuses [S] rows whose tag no
 * cell carries", joined by "; ".
 */
inline QString orphanedTagReason(const QStringList &tagsBefore, const QVector<int> &moved,
                                 const QString &newTag, const QMap<QString, QStringList> &usage)
{
    QSet<int> leaving;
    for (int cell : moved)
        if (cell >= 0 && cell < tagsBefore.size())
            leaving.insert(cell);
    QSet<QString> kept;
    for (int cell = 0; cell < tagsBefore.size(); ++cell)
        if (!leaving.contains(cell))
            kept.insert(tagsBefore[cell]);
    QMap<QString, QStringList> orphaned; // name order, as the desktop's other tag texts
    for (int cell : leaving) {
        const QString &tag = tagsBefore[cell];
        if (tag.isEmpty() || tag == newTag || kept.contains(tag) || orphaned.contains(tag))
            continue;
        QStringList strict;
        for (const QString &section : usage.value(tag))
            if (strictTagSections().contains(section))
                strict << section;
        if (!strict.isEmpty())
            orphaned.insert(tag, strict);
    }
    QStringList parts;
    for (auto it = orphaned.cbegin(); it != orphaned.cend(); ++it)
        parts << QStringLiteral("moving these cells would leave tag %1 on no cell, and the engine "
                                "refuses %2 rows whose tag no cell carries")
                     .arg(it.key(), it.value().join(QStringLiteral(", ")));
    return parts.join(QStringLiteral("; "));
}
} // namespace openswmmvis::assignment

#endif // OPENSWMMVIS_TAGORPHANS_H
