#ifndef RIBBONLAYOUTSOLVER_H
#define RIBBONLAYOUTSOLVER_H

/**
 * @file      ribbonlayoutsolver.h
 * @brief     UI redesign iteration 2 (R2) — pure width solver for the captioned ribbon groups.
 *
 * UI redesign iteration 2 (R2) — pure width solver for the captioned
 * ribbon groups. Given how wide each group is open and folded, pick
 * per-group modes that fit the available row width. Interface
 * modernization V3: there is no icon-only mode; a group is open with
 * every label, or folded into one labeled group button. Groups fold by
 * fold priority (D3: Import first, then Window; Run and Selection never),
 * and trailing-first among equal priorities.
 *
 * Pure functions over plain data — no widgets — so the fold order and the
 * promotion hysteresis are unit-testable headlessly.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <QVector>
#include <QtGlobal>

#include <algorithm>
#include <utility>

namespace openswmmvis::ui
{

enum class RibbonMode {
    Collapsed = 0, ///< folded: one labeled group button (group icon, caption, chevron)
    Full = 1,      ///< open: every command shown with its label
};

/// Which groups fold first when a row is too narrow (owner decision D3).
enum class RibbonFoldPriority {
    Never = 0,  ///< never folds (Home › Run and Selection)
    Normal = 1, ///< folds after the Early and First groups, trailing-first
    Early = 2,  ///< folds after the First groups (Home › Window)
    First = 3,  ///< folds before every other group (Home › Import)
};

struct RibbonGroupWidths {
    int full = 0;
    int collapsed = 0;
    bool collapsible = true; ///< false = widget host or single command; never folds
    RibbonFoldPriority fold = RibbonFoldPriority::Normal; ///< order among foldable groups

    /**
     * @param[in] m Mode enum; unrecognized falls back Full.
     * @return Stored width for mode, without checking nonnegativity/collapsible flag. Pure value
     *   lookup, units are logical pixels when supplied by group.
     */
    int widthFor(RibbonMode m) const { return m == RibbonMode::Collapsed ? collapsed : full; }
};

/*! Total row width of \a groups under \a modes, with \a spacing between
 *  adjacent groups.
 * @param[in] groups Widths in leading-to-trailing order, integer sums must not overflow.
 * @param[in] modes At least groups.size mode entries required; extra entries ignored.
 * @param[in] spacing Signed gap in same units, expected nonnegative but not clamped.
 * @return Sum group widths plus spacing between adjacent entries, 0 for empty. No validation,
 *   clamping, widget access or mutation.
 */
inline int ribbonRowWidth(const QVector<RibbonGroupWidths> &groups,
                          const QVector<RibbonMode> &modes, int spacing)
{
    int width = 0;
    for (int i = 0; i < groups.size(); ++i) {
        width += groups.at(i).widthFor(modes.at(i));
        if (i > 0)
            width += spacing;
    }
    return width;
}

/*! Fold groups until the row fits \a availableWidth.
 *
 *  Groups fold one at a time, highest fold priority first and, among
 *  equal priorities, from the trailing end. Groups that are not
 *  collapsible or whose priority is Never stay open. A row that cannot fit
 *  with every foldable group folded returns that assignment — the
 *  toolbar's extension chevron is the final backstop.
 * @param[in] availableWidth Signed logical-pixel budget; negative budgets still return the
 *   fully folded assignment.
 * @param[in] groups Widths in row order, expected nonnegative with full >= collapsed, no
 *   enforcement.
 * @param[in] spacing Signed inter-group gap, expected nonnegative; total int sums must fit.
 * @return One mode per group: all Full if the row fits, otherwise the first assignment in fold
 *   order that fits, or the fully folded one. Pure deterministic value operation, no inputs
 *   modified.
 */
inline QVector<RibbonMode> solveRibbonModes(int availableWidth,
                                            const QVector<RibbonGroupWidths> &groups, int spacing)
{
    QVector<RibbonMode> modes(groups.size(), RibbonMode::Full);
    if (ribbonRowWidth(groups, modes, spacing) <= availableWidth)
        return modes;
    QVector<int> order; // foldable groups, trailing first
    for (int i = groups.size() - 1; i >= 0; --i)
        if (groups.at(i).collapsible && groups.at(i).fold != RibbonFoldPriority::Never)
            order.append(i);
    std::stable_sort(order.begin(), order.end(),
                     [&groups](int a, int b) { return groups.at(a).fold > groups.at(b).fold; });
    for (const int i : std::as_const(order)) {
        modes[i] = RibbonMode::Collapsed;
        if (ribbonRowWidth(groups, modes, spacing) <= availableWidth)
            return modes;
    }
    return modes;
}

/*! solveRibbonModes with a promotion dead band.
 *
 *  Demotions (vs \a previous) apply immediately — shrinking must always
 *  fit. A promotion is accepted only if it would also hold with
 *  \a deadBand fewer pixels, so a window dragged across a boundary
 *  doesn't flap between modes. A \a previous of a different size (group
 *  added/removed) falls back to the plain solve.
 * @param[in] previous Prior per-group modes; size mismatch bypasses hysteresis and returns ordinary
 *   solve.
 * @param[in] availableWidth Current signed pixel budget.
 * @param[in] groups Row-order widths, collapsibility and fold priorities.
 * @param[in] spacing Inter-group logical-pixel gap.
 * @param[in] deadBand Promotion margin in pixels, default 32; expected nonnegative and subtraction
 *   representable, not clamped.
 * @return Candidate demotions apply immediately; promotions held at maximum of previous and
 *   solve(availableWidth-deadBand) per group. Pure value result, no mutation. Does not guarantee
 *   fit if supplied widths/modes violate normal monotonic assumptions; impossible layouts still
 *   return maximally demoted.
 */
inline QVector<RibbonMode> applyRibbonHysteresis(const QVector<RibbonMode> &previous,
                                                 int availableWidth,
                                                 const QVector<RibbonGroupWidths> &groups,
                                                 int spacing, int deadBand = 32)
{
    const QVector<RibbonMode> candidate = solveRibbonModes(availableWidth, groups, spacing);
    if (previous.size() != groups.size())
        return candidate;
    const QVector<RibbonMode> held = solveRibbonModes(availableWidth - deadBand, groups, spacing);
    QVector<RibbonMode> result = candidate;
    for (int i = 0; i < groups.size(); ++i) {
        if (candidate.at(i) > previous.at(i)) // promotion requested
            result[i] = qMax(previous.at(i), held.at(i));
    }
    return result;
}

} // namespace openswmmvis::ui

#endif // RIBBONLAYOUTSOLVER_H
