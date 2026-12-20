/**
 * @file      groundwaterreactionlaws.h
 * @brief     The [REACTION_SUBSURFACE] laws of a reaction system, read and replaced as text.
 *
 * The engine has no calls for single groundwater laws, but it serializes, checks and applies the
 * whole reaction system as text. Only the lines of this section change; every other line is kept.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_GROUNDWATERREACTIONLAWS_H
#define OPENSWMMVIS_GROUNDWATERREACTIONLAWS_H
#include <QString>
#include <QVector>

namespace openswmmvis::assignment
{
struct SubsurfaceLaw {
    enum Zone { Saturated, Unsaturated, Layer };
    int scope = 0;   ///< 0 all cells, 1 tag, 2 cell, as the aquifer rows
    QString tag;
    int cell = -1;   ///< 0-based; the file counts from 1
    int zone = Saturated;
    int layer = -1;  ///< 1-based from the surface down, for Layer
    QString species;
    QString form = QStringLiteral("RATE"); ///< RATE, EQUIL or FORMULA
    QString expression;
    /*! Same cells, part of the soil and species: the two laws cannot both stand. */
    [[nodiscard]] bool sameTarget(const SubsurfaceLaw &o) const
    {
        return scope == o.scope && tag == o.tag && cell == o.cell && zone == o.zone &&
               layer == o.layer && species == o.species;
    }
    bool operator==(const SubsurfaceLaw &) const = default;
};
/** @brief The laws in @p text in file order. Sets @p error and returns none when a line of the
 *  section cannot be read, so that it is never dropped by a later replace. */
[[nodiscard]] QVector<SubsurfaceLaw> subsurfaceLaws(const QString &text, QString *error = nullptr);
/** @brief @p text with its groundwater laws replaced by @p laws; the section is added when missing
 *  and removed when @p laws is empty. */
[[nodiscard]] QString withSubsurfaceLaws(const QString &text, const QVector<SubsurfaceLaw> &laws);
} // namespace openswmmvis::assignment
#endif
