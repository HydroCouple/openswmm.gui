/**
 * @file      sectionpropertieschartview.cpp
 * @brief     Hydraulic properties of a section against depth (issue #15).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/widgets/sectionpropertieschartview.h"

#include "sectiongeometry/sectiongeometryprovider.h"

#include <QChart>
#include <QEvent>
#include <QLegend>
#include <QLegendMarker>
#include <QLineSeries>
#include <QValueAxis>

#include <algorithm>
#include <cmath>
#include <utility>

namespace openswmmvis::ui
{

namespace sg = sectiongeometry;

namespace
{
// Data colors (not chrome): the dataviz reference categorical order, slots 1-4, stepped for a
// light and a dark surface and validated as a set in both (adjacent CVD and normal-vision
// separation). Light orange, aqua and yellow sit below 3:1 on white, so the chart keeps its
// legend and the depth readout carries the numbers.
constexpr const char *kLightSteps[] = {"#257de0", "#f47230", "#00b894", "#f2a600"};
constexpr const char *kDarkSteps[] = {"#338ced", "#e76624", "#00a888", "#d28e05"};
constexpr double kFractionStep = 0.2; ///< Tick spacing of the fraction axis.
} // namespace

SectionPropertiesChartView::SectionPropertiesChartView(QWidget *parent)
    : InteractiveChartView(new QChart, parent)
{
    setAccessibleName(tr("Hydraulic properties against depth"));
    QChart *c = chart();
    c->setBackgroundRoundness(0.0);
    c->setMargins(QMargins(4, 4, 4, 4));
    c->setPlotAreaBackgroundVisible(false);
    c->legend()->setVisible(true);
    // At the right, one name to a line: along the bottom, four names cut each other short in an
    // editor of the dialog's default width.
    c->legend()->setAlignment(Qt::AlignRight);

    m_depthAxis = new QValueAxis(c);
    m_fractionAxis = new QValueAxis(c);
    m_fractionAxis->setTitleText(tr("Fraction of full value"));
    m_fractionAxis->setTickType(QValueAxis::TicksDynamic);
    m_fractionAxis->setTickAnchor(0.0);
    m_fractionAxis->setTickInterval(kFractionStep);
    m_fractionAxis->setLabelFormat(QStringLiteral("%g"));
    m_depthAxis->setLabelFormat(QStringLiteral("%g"));
    c->addAxis(m_depthAxis, Qt::AlignBottom);
    c->addAxis(m_fractionAxis, Qt::AlignLeft);

    // The overlay first, so the section's own lines draw over it; its one legend entry is the
    // key added after the properties.
    for (int i = 0; i < int(Property::Count); ++i) {
        m_reference[i] = new QLineSeries(c);
        c->addSeries(m_reference[i]);
        m_reference[i]->attachAxis(m_depthAxis);
        m_reference[i]->attachAxis(m_fractionAxis);
        for (QLegendMarker *m : c->legend()->markers(m_reference[i]))
            m->setVisible(false);
    }
    const QString names[] = {tr("Area"), tr("Top width"), tr("Hydraulic radius"),
                             tr("Wetted perimeter")};
    for (int i = 0; i < int(Property::Count); ++i) {
        m_series[i] = new QLineSeries(c);
        m_series[i]->setName(names[i]);
        c->addSeries(m_series[i]);
        m_series[i]->attachAxis(m_depthAxis);
        m_series[i]->attachAxis(m_fractionAxis);
    }
    m_referenceKey = new QLineSeries(c);
    c->addSeries(m_referenceKey);
    m_referenceKey->attachAxis(m_depthAxis);
    m_referenceKey->attachAxis(m_fractionAxis);
    for (QLegendMarker *m : c->legend()->markers(m_referenceKey)) {
        m->setShape(QLegend::MarkerShapeFromSeries); // a short dashed line, not a swatch
        m->setVisible(false);
    }
    m_marker = new QLineSeries(c);
    m_marker->setName(tr("Depth"));
    c->addSeries(m_marker);
    m_marker->attachAxis(m_depthAxis);
    m_marker->attachAxis(m_fractionAxis);
    for (QLegendMarker *m : c->legend()->markers(m_marker))
        m->setVisible(false);

    setUnitsSuffix(QString());
    applyColors_();
    fitLegend_();
    rebuild_();
}

SectionPropertiesChartView::~SectionPropertiesChartView() = default;

void SectionPropertiesChartView::setProvider(sg::SectionSource *provider)
{
    if (m_provider)
        disconnect(m_provider, nullptr, this, nullptr);
    m_provider = provider;
    if (m_provider)
        connect(m_provider, &sg::SectionSource::sectionChanged, this,
                &SectionPropertiesChartView::rebuild_);
    rebuild_();
}

sg::SectionSource *SectionPropertiesChartView::provider() const noexcept
{
    return m_provider;
}

void SectionPropertiesChartView::setUnitsSuffix(const QString &suffix)
{
    m_units = suffix;
    m_depthAxis->setTitleText(m_units.isEmpty() ? tr("Depth") : tr("Depth (%1)").arg(m_units));
}

QLineSeries *SectionPropertiesChartView::series(Property property) const
{
    return m_series[int(property)];
}

void SectionPropertiesChartView::setReference(const QString &label,
                                              QVector<ReferenceSample> samples)
{
    m_referenceSamples = std::move(samples);
    m_referenceKey->setName(label);
    for (QLegendMarker *m : chart()->legend()->markers(m_referenceKey))
        m->setVisible(!m_referenceSamples.isEmpty());
    fitLegend_();
    rebuild_();
}

QLineSeries *SectionPropertiesChartView::referenceSeries(Property property) const
{
    return m_reference[int(property)];
}

void SectionPropertiesChartView::setDepth(double depth)
{
    m_depth = std::isfinite(depth) && depth >= 0.0 ? depth : -1.0;
    placeMarker_();
}

void SectionPropertiesChartView::changeEvent(QEvent *event)
{
    InteractiveChartView::changeEvent(event);
    if (event->type() == QEvent::PaletteChange)
        applyColors_();
}

void SectionPropertiesChartView::rebuild_()
{
    QList<QPointF> points[int(Property::Count)];
    QList<QPointF> reference[int(Property::Count)];
    sg::SectionFullProperties full;
    const bool have = m_provider && m_provider->fullProperties(&full) && full.depth > 0.0 &&
                      full.area > 0.0 && full.maxWidth > 0.0 && full.hydraulicRadius > 0.0;
    double top = 1.0;
    double deepest = have ? full.depth : 1.0;
    if (have) {
        const double perimeterFull = full.area / full.hydraulicRadius;
        for (int k = 0; k <= kIntervals; ++k) {
            const double y = full.depth * k / kIntervals;
            sg::SectionDepthProperties at;
            if (!m_provider->propertiesAtDepth(y, &at))
                continue;
            const double a = at.area / full.area;
            const double w = at.width / full.maxWidth;
            const double r = at.hydraulicRadius / full.hydraulicRadius;
            points[int(Property::Area)].append({y, a});
            points[int(Property::TopWidth)].append({y, w});
            points[int(Property::HydraulicRadius)].append({y, r});
            top = std::max({top, a, w, r});
            if (k > 0 && at.hydraulicRadius > 0.0) { // A / R is 0 / 0 at an empty depth
                const double pp = at.area / at.hydraulicRadius / perimeterFull;
                points[int(Property::WettedPerimeter)].append({y, pp});
                top = std::max(top, pp);
            }
        }
        // The overlay over the same full values, so the two compare in absolute terms.
        for (const ReferenceSample &s : std::as_const(m_referenceSamples)) {
            const double a = s.area / full.area;
            const double w = s.width / full.maxWidth;
            const double r = s.hydraulicRadius / full.hydraulicRadius;
            reference[int(Property::Area)].append({s.depth, a});
            reference[int(Property::TopWidth)].append({s.depth, w});
            reference[int(Property::HydraulicRadius)].append({s.depth, r});
            top = std::max({top, a, w, r});
            if (s.depth > 0.0 && s.hydraulicRadius > 0.0) {
                const double pp = s.area / s.hydraulicRadius / perimeterFull;
                reference[int(Property::WettedPerimeter)].append({s.depth, pp});
                top = std::max(top, pp);
            }
            deepest = std::max(deepest, s.depth);
        }
    }
    for (int i = 0; i < int(Property::Count); ++i) {
        m_series[i]->replace(points[i]);
        m_reference[i]->replace(reference[i]);
    }
    m_depthAxis->setRange(0.0, deepest);
    m_fractionAxis->setRange(0.0, std::ceil(top / kFractionStep - 1e-9) * kFractionStep);
    placeMarker_();
}

void SectionPropertiesChartView::placeMarker_()
{
    if (m_depth < 0.0 || m_series[int(Property::Area)]->count() == 0) {
        m_marker->clear();
        return;
    }
    m_marker->replace({QPointF(m_depth, 0.0), QPointF(m_depth, m_fractionAxis->max())});
}

void SectionPropertiesChartView::fitLegend_()
{
    // The chart gives a legend at its side only part of its width and cuts the names short beyond
    // it: hold the legend at the width its names ask, measured afresh as markers come and go.
    QLegend *legend = chart()->legend();
    legend->setMinimumWidth(0.0);
    legend->setMinimumWidth(legend->effectiveSizeHint(Qt::PreferredSize).width());
}

void SectionPropertiesChartView::applyColors_()
{
    const QPalette &pal = palette();
    const bool dark = pal.color(QPalette::Base).lightnessF() < 0.5;
    for (int i = 0; i < int(Property::Count); ++i) {
        const QColor color(QLatin1String(dark ? kDarkSteps[i] : kLightSteps[i]));
        m_series[i]->setPen(QPen(color, 2.0));
        m_reference[i]->setPen(QPen(color, 1.5, Qt::DashLine));
    }
    m_referenceKey->setPen(QPen(pal.color(QPalette::Text), 1.5, Qt::DashLine));
    m_marker->setPen(QPen(pal.color(QPalette::Text), 1.2, Qt::DashLine));

    QChart *c = chart();
    c->setBackgroundBrush(pal.color(QPalette::Base));
    c->setBackgroundPen(Qt::NoPen);
    c->legend()->setLabelColor(pal.color(QPalette::Text));
    QColor grid = pal.color(QPalette::Mid);
    grid.setAlphaF(0.45);
    for (QValueAxis *axis : {m_depthAxis, m_fractionAxis}) {
        axis->setLabelsColor(pal.color(QPalette::Text));
        axis->setTitleBrush(pal.color(QPalette::Text));
        axis->setLinePenColor(pal.color(QPalette::Mid));
        axis->setGridLineColor(grid);
    }
}

} // namespace openswmmvis::ui
