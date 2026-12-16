/**
 * @file      sectionpropertieschartview.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Issue #15 — hydraulic properties of a section against depth.
 *
 * Area, top width, hydraulic radius and wetted perimeter of one SectionSource's section,
 * each as a fraction of its full-section value (A/A_full, W/W_max, R/R_full, P/P_full), against
 * depth from 0 to full, with a vertical marker at the depth scrubber's depth. One axis on
 * purpose: area and the lengths have different units, so the chart compares shapes and the
 * readout gives the numbers. Every value is the engine's (the perimeter is the A / R the engine
 * implies), sampled at kIntervals + 1 depths and rebuilt on every sectionChanged().
 * setReference() overlays another section (the shape a POLYGON replaced), dashed in each
 * property's color and divided by the CHARTED section's full values, so the two compare in
 * absolute terms: a reference that holds more area ends above 1.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_UI_WIDGETS_SECTIONPROPERTIESCHARTVIEW_H
#define OPENSWMMVIS_UI_WIDGETS_SECTIONPROPERTIESCHARTVIEW_H

#include "ui/widgets/interactivechartview.h"

#include <QPointer>
#include <QString>
#include <QVector>

class QLineSeries;
class QValueAxis;

namespace openswmmvis::sectiongeometry
{
class SectionSource;
}

namespace openswmmvis::ui
{

class SectionPropertiesChartView : public InteractiveChartView
{
    Q_OBJECT

public:
    enum class Property { Area = 0, TopWidth, HydraulicRadius, WettedPerimeter, Count };

    /** Depth intervals sampled from 0 to the full depth. */
    static constexpr int kIntervals = 100;

    /*! One depth of a section to compare against, in the charted section's length units. */
    struct ReferenceSample {
        double depth = 0.0;
        double area = 0.0;
        double width = 0.0;
        double hydraulicRadius = 0.0;
    };

    explicit SectionPropertiesChartView(QWidget *parent = nullptr);
    ~SectionPropertiesChartView() override;

    /** @brief Chart \p provider's section (borrowed; null or no section empties the chart). */
    void setProvider(sectiongeometry::SectionSource *provider);
    sectiongeometry::SectionSource *provider() const noexcept;
    /** @brief Length unit for the depth axis title, e.g. "m"; empty for none. */
    void setUnitsSuffix(const QString &suffix);

    /** @return The series of \p property (owned by the chart). */
    QLineSeries *series(Property property) const;
    /** @return The depth marker: two points at the marker depth, or none while hidden. */
    QLineSeries *markerSeries() const noexcept { return m_marker; }

    /** @brief Overlay \p samples, ascending in depth, named \p label in the legend; no samples
     *  remove the overlay. */
    void setReference(const QString &label, QVector<ReferenceSample> samples);
    /** @return The overlay's series of \p property (empty without an overlay). */
    QLineSeries *referenceSeries(Property property) const;
    /** @return The overlay's one legend entry (no points; its name is the label). */
    QLineSeries *referenceKey() const noexcept { return m_referenceKey; }

public slots:
    /** @brief Move the marker to \p depth (section units); negative or non-finite hides it. */
    void setDepth(double depth);

protected:
    /** @brief Re-color the series for a light or dark palette. */
    void changeEvent(QEvent *event) override;

private:
    void rebuild_();
    void placeMarker_();
    void applyColors_();
    /** @brief Hold the legend at the side as wide as its names, so none is cut short. */
    void fitLegend_();

    QPointer<sectiongeometry::SectionSource> m_provider;
    QLineSeries *m_series[int(Property::Count)] = {};
    QLineSeries *m_marker = nullptr;
    QLineSeries *m_reference[int(Property::Count)] = {};
    QLineSeries *m_referenceKey = nullptr;
    QVector<ReferenceSample> m_referenceSamples;
    QValueAxis *m_depthAxis = nullptr;
    QValueAxis *m_fractionAxis = nullptr;
    QString m_units;
    double m_depth = -1.0;
};

} // namespace openswmmvis::ui

#endif // OPENSWMMVIS_UI_WIDGETS_SECTIONPROPERTIESCHARTVIEW_H
