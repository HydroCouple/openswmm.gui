/**
 * @file      sectiondepthscrubber.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Issue #15 — depth slider, spin box and readout for the section geometry editor.
 *
 * Chooses a depth in [0, full depth] of one SectionGeometryProvider's section and reads the
 * engine's area, top width and hydraulic radius at that depth, with the wetted perimeter they
 * imply (A / R) and, for a flow typed in the length unit cubed per second, the mean velocity
 * Q / A. It emits the depth; the host
 * passes it to the canvas (water fill) and the properties chart (marker). Disabled while the
 * provider has no section.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_SECTIONVIEW_SECTIONDEPTHSCRUBBER_H
#define OPENSWMMVIS_SECTIONVIEW_SECTIONDEPTHSCRUBBER_H

#include <QPointer>
#include <QWidget>

class QDoubleSpinBox;
class QLabel;
class QSlider;

namespace openswmmvis::sectiongeometry
{
class SectionGeometryProvider;
}

namespace openswmmvis::sectionview
{

class SectionDepthScrubber : public QWidget
{
    Q_OBJECT

public:
    explicit SectionDepthScrubber(QWidget *parent = nullptr);
    ~SectionDepthScrubber() override;

    /** @brief Read \p provider's section (borrowed; null disables). The depth starts at half
     *  the full depth the first time a section is shown. */
    void setProvider(sectiongeometry::SectionGeometryProvider *provider);
    sectiongeometry::SectionGeometryProvider *provider() const noexcept;
    /** @brief Length unit for the spin box and readout, e.g. "m"; empty for none. */
    void setUnitsSuffix(const QString &suffix);

    double depth() const noexcept { return m_depth; }
    /** @return The readout line (area, top width, hydraulic radius, or why there is none). */
    QString readoutText() const;

public slots:
    /** @brief Set the depth, clamped to [0, full depth]; emits depthChanged() when it changes. */
    void setDepth(double depth);

signals:
    void depthChanged(double depth);

private:
    void refresh_();
    void syncControls_();
    void updateReadout_();

    QPointer<sectiongeometry::SectionGeometryProvider> m_provider;
    QSlider *m_slider = nullptr;
    QDoubleSpinBox *m_spin = nullptr;
    QDoubleSpinBox *m_flow = nullptr; ///< Flow for the velocity, in units³/s.
    QLabel *m_readout = nullptr;
    QString m_units;
    double m_depth = 0.0;
    double m_fullDepth = 0.0;
    bool m_seeded = false;
};

} // namespace openswmmvis::sectionview

#endif // OPENSWMMVIS_SECTIONVIEW_SECTIONDEPTHSCRUBBER_H
