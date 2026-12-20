/**
 * @file      viewreadout.cpp
 * @brief     The 3D view's readout at the map's bottom left (design spec sections 1 and 5).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/widgets/viewreadout.h"

#include "map/mapcanvas.h"
#include "map/scalebarsettings.h"
#include "map/spatialreferencesystem.h"
#include "scene/geoframe.h"
#include "scene/globeview.h"
#include "scene/scenecameramodel.h"
#include "ui/theme/thememanager.h"
#include "ui/widgets/overlaychrome.h"

#include <QEvent>
#include <QFontMetricsF>
#include <QLocale>
#include <QPainter>

#include <cmath>

namespace openswmmvis::ui
{

namespace
{

using Mode = scene::SceneCameraModel::Mode;

constexpr double kChipPadX = 9.0; ///< Chip side padding.
constexpr double kChipPadY = 4.0; ///< Chip top and bottom padding.
constexpr double kMetersPerFoot = 0.3048;
constexpr double kMetersPerMile = 1609.344;
const QColor kAttributionColor(0xC9, 0xDC, 0xEE); ///< Scene text, as on the imagery (spec 0 C6).

/*! \brief \p value to three significant figures, grouped. */
QString threeFigures(double value)
{
    if (!(value > 0.0))
        return QLocale().toString(0);
    const int magnitude = int(std::floor(std::log10(value)));
    const int decimals = std::max(0, 2 - magnitude);
    const double step = std::pow(10.0, magnitude - 2);
    const double rounded = std::round(value / step) * step;
    return QLocale().toString(rounded, 'f', decimals);
}

int wholeDegrees(double degrees)
{
    int d = int(std::lround(std::fmod(std::fmod(degrees, 360.0) + 360.0, 360.0)));
    return d % 360;
}

constexpr int kRefreshMs = 80; ///< Shortest time between two repaints while the camera moves.

} // namespace

ViewReadout::ViewReadout(scene::GlobeView *view) : QWidget(view), m_view(view)
{
    m_refreshTimer.setSingleShot(true);
    connect(&m_refreshTimer, &QTimer::timeout, this, &ViewReadout::refresh);
    // Part of exported pictures (MapCanvas::captureMap()), unlike the controls: the sources shown
    // must be credited there too.
    setObjectName(QStringLiteral("viewReadout"));
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_NoSystemBackground);
    setFocusPolicy(Qt::NoFocus);
    if (view) {
        view->installEventFilter(this);
        setGeometry(view->rect());
        connect(view->camera(), &scene::SceneCameraModel::changed, this, &ViewReadout::refresh);
        connect(view, &scene::GlobeView::viewChanged, this, &ViewReadout::refresh);
        if (ScaleBarSettings *settings = view->canvas()->scaleBarSettings())
            connect(settings, &ScaleBarSettings::changed, this, qOverload<>(&QWidget::update));
    }
    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this,
            qOverload<>(&QWidget::update));
}

QString ViewReadout::formatAltitude(double meters, bool metric)
{
    if (metric)
        return meters < 1000.0 ? QStringLiteral("%1 m").arg(QLocale().toString(qRound(meters)))
                               : QStringLiteral("%1 km").arg(threeFigures(meters / 1000.0));
    return meters < kMetersPerMile
               ? QStringLiteral("%1 ft").arg(QLocale().toString(qRound(meters / kMetersPerFoot)))
               : QStringLiteral("%1 mi").arg(threeFigures(meters / kMetersPerMile));
}

bool ViewReadout::atGlobeScale() const
{
    QString name;
    QPointF lonLat;
    QPointF pixel;
    return m_view && m_view->modelMarker(name, lonLat, pixel);
}

bool ViewReadout::showsScaleBar() const
{
    if (!m_view || atGlobeScale())
        return false;
    const Mode mode = m_view->camera()->mode();
    return mode == Mode::Ortho || mode == Mode::Plan;
}

QString ViewReadout::chipText() const
{
    if (!m_view)
        return {};
    const scene::SceneCameraModel *camera = m_view->camera();
    const int heading = wholeDegrees(camera->heading());
    const int tilt = int(std::lround(camera->tilt()));
    const Mode mode = camera->mode();
    if (atGlobeScale() || mode == Mode::Perspective)
        return tr("Eye %1 · heading %2° · tilt %3°")
            .arg(formatAltitude(camera->eyeAltitude(), m_view->usesMetricUnits()))
            .arg(heading)
            .arg(tilt);
    if (mode == Mode::Ortho)
        return tr("Heading %1° · tilt %2°").arg(heading).arg(tilt);
    return {};
}

QString ViewReadout::attribution() const
{
    if (!m_view)
        return {};
    QStringList credits;
    if (!m_view->imageryNames().isEmpty())
        credits.append(tr("Imagery © %1").arg(m_view->imageryNames().join(QStringLiteral(", "))));
    if (m_view->showsOnlineTerrain())
        credits.append(tr("Terrain © Mapterhorn, Copernicus"));
    else if (m_view->onlineTerrainUnavailable())
        credits.append(tr("Online terrain unavailable"));
    return credits.join(QStringLiteral(" · "));
}

double ViewReadout::metersPerPixel() const
{
    if (!m_view || !m_view->frame())
        return 0.0;
    const double perUnit = m_view->pixelsPerCanvasUnit();
    return perUnit > 0.0 ? m_view->frame()->metersPerUnit() / perUnit : 0.0;
}

int ViewReadout::scaleBarPixels(QString *label) const
{
    const ScaleBarSettings *settings = m_view ? m_view->canvas()->scaleBarSettings() : nullptr;
    const double mpp = metersPerPixel();
    if (!settings || !(mpp > 0.0))
        return 0;
    // As MapCanvas::renderScaleBar: raw units only for the generic local fallback.
    const SpatialReferenceSystem *srs = m_view->canvasSRS();
    const bool raw =
        !srs || (srs->isLocal() && srs->description() == QStringLiteral("Untitled (Local)"));
    const double barMeters = settings->niceMetres(settings->maxBarLength() * mpp, raw);
    if (!(barMeters > 0.0))
        return 0;
    if (label)
        *label = settings->formatLabel(barMeters, raw);
    return std::max(2, int(std::lround(barMeters / mpp)));
}

QRect ViewReadout::chipRect() const
{
    const QString text = chipText();
    if (text.isEmpty())
        return {};
    const QFontMetricsF metrics(overlayFixedFont(11.5));
    int x = kLeft;
    if (showsScaleBar()) {
        QString label;
        const int bar = scaleBarPixels(&label);
        if (bar > 0) {
            const ScaleBarSettings *settings = m_view->canvas()->scaleBarSettings();
            const QFontMetricsF labelMetrics(settings->font());
            x += std::max(bar, int(std::ceil(labelMetrics.horizontalAdvance(label)))) + kGap;
        }
    }
    const int w = int(std::ceil(metrics.horizontalAdvance(text) + 2.0 * kChipPadX + 2.0));
    const int h = int(std::ceil(metrics.height() + 2.0 * kChipPadY + 2.0));
    return {x, height() - kBottom - h, w, h};
}

bool ViewReadout::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_view && event->type() == QEvent::Resize)
        setGeometry(m_view->rect());
    return QWidget::eventFilter(watched, event);
}

void ViewReadout::refresh()
{
    if (!m_view)
        return;
    QString label;
    const int bar = showsScaleBar() ? scaleBarPixels(&label) : 0;
    const QString shown = chipText() + QLatin1Char('\n') + attribution() + QLatin1Char('\n') +
                          label + QLatin1Char('\n') + QString::number(bar);
    if (shown == m_shown)
        return;
    if (m_sinceRepaint.isValid() && m_sinceRepaint.elapsed() < kRefreshMs) {
        if (!m_refreshTimer.isActive())
            m_refreshTimer.start(int(kRefreshMs - m_sinceRepaint.elapsed()));
        return;
    }
    m_shown = shown;
    m_sinceRepaint.start();
    update(paintedStrip());
}

QRect ViewReadout::paintedStrip() const
{
    // The scale bar with its label above, the chip and the attribution all sit on the bottom edge;
    // three text lines cover the tallest of them.
    const int lines = int(std::ceil(QFontMetricsF(overlayFixedFont(11.5)).height())) * 3;
    return {0, height() - kBottom - lines, width(), kBottom + lines};
}

void ViewReadout::paintEvent(QPaintEvent *)
{
    if (!m_view)
        return;
    const OverlayColors colors = OverlayColors::current();
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    const int bottom = height() - kBottom;
    int x = kLeft;

    // The 2D canvas's scale bar, as it draws it: a line with end ticks, its label above.
    if (showsScaleBar()) {
        QString label;
        const int bar = scaleBarPixels(&label);
        if (bar > 0) {
            const ScaleBarSettings *settings = m_view->canvas()->scaleBarSettings();
            const int barY = bottom - 4;
            p.setPen(settings->pen());
            p.drawLine(x, barY, x + bar, barY);
            p.drawLine(x, barY - 4, x, barY + 4);
            p.drawLine(x + bar, barY - 4, x + bar, barY + 4);
            p.setFont(settings->font());
            p.drawText(x, barY - 6, label);
            const QFontMetricsF metrics(settings->font());
            x += std::max(bar, int(std::ceil(metrics.horizontalAdvance(label)))) + kGap;
        }
    }

    const QRect chip = chipRect();
    if (!chip.isEmpty()) {
        const QRectF r(chip);
        paintOverlayShadow(p, r, 6.0, colors.shadow);
        p.setPen(QPen(colors.border, 1.0));
        p.setBrush(colors.raised);
        p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 5.5, 5.5);
        p.setFont(overlayFixedFont(11.5));
        p.setPen(colors.text);
        p.drawText(r, Qt::AlignCenter, chipText());
        x = chip.right() + 1 + kGap;
    }

    const QString credit = attribution();
    if (!credit.isEmpty()) {
        const QFont font = overlayFont(10.5);
        const QFontMetricsF metrics(font);
        p.setFont(font);
        const QPointF at(x, bottom - metrics.descent());
        // The image's text shadow, 0 1px 2px black: two soft offsets under the text.
        p.setPen(QColor(0, 0, 0, 150));
        p.drawText(at + QPointF(0.0, 1.0), credit);
        p.setPen(QColor(0, 0, 0, 70));
        p.drawText(at + QPointF(0.0, 2.0), credit);
        p.setPen(kAttributionColor);
        p.drawText(at, credit);
    }
}

} // namespace openswmmvis::ui
