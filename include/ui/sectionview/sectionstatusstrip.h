/**
 * @file      sectionstatusstrip.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Issue #15 — the section geometry editor's status strip.
 *
 * One line under the canvas for one SectionSource: a meter of the pieces the engine's
 * compiled section uses against its budget (none for a section without a budget, such as a
 * parametric shape the engine tabulates), the engine's full depth, full area and maximum
 * width, and, when the engine refuses the boundary, its message in the theme's error color.
 * Refreshed on every sectionChanged().
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_SECTIONVIEW_SECTIONSTATUSSTRIP_H
#define OPENSWMMVIS_SECTIONVIEW_SECTIONSTATUSSTRIP_H

#include <QPointer>
#include <QWidget>

class QLabel;
class QProgressBar;

namespace openswmmvis::sectiongeometry
{
class SectionSource;
}

namespace openswmmvis::sectionview
{

class SectionStatusStrip : public QWidget
{
    Q_OBJECT

public:
    explicit SectionStatusStrip(QWidget *parent = nullptr);
    ~SectionStatusStrip() override;

    /** @brief Show \p provider's state (borrowed; null shows "No section."). */
    void setProvider(sectiongeometry::SectionSource *provider);
    sectiongeometry::SectionSource *provider() const noexcept;
    /** @brief Length unit for the full values, e.g. "m"; empty for none. */
    void setUnitsSuffix(const QString &suffix);

private:
    void refresh_();

    QPointer<sectiongeometry::SectionSource> m_provider;
    QProgressBar *m_pieces = nullptr;
    QLabel *m_piecesText = nullptr; ///< The meter's text, beside it (a slim bar clips its own).
    QLabel *m_full = nullptr;
    QLabel *m_message = nullptr;
    QString m_units;
};

} // namespace openswmmvis::sectionview

#endif // OPENSWMMVIS_SECTIONVIEW_SECTIONSTATUSSTRIP_H
