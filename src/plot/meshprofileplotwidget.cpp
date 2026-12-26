/**
 * @file      meshprofileplotwidget.cpp
 * @brief     surface mesh.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "plot/meshprofileplotwidget.h"

#include <QScopeGuard>
#include <functional>
#include "plot/numberformat.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

#include "plot/meshprofileinterp.h"
#include "layers/cellwatergeometry.h"
#include "plot/meshprofileplotoptions.h"
#include "plot/groundwatersectionstyle.h"
#include "plot/profilestationcursor.h"

#include <QFontMetricsF>
#include <QtMath>
#include <QInputDialog>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QRubberBand>
#include <QStringList>
#include <QWheelEvent>
#include <QKeyEvent>
#include <QAccessible>
#include "plot/profilesectionpresentation.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

namespace
{

constexpr int kMarginLeft = 64; // minimum; leftMargin() widens it for wide y tick labels
constexpr int kYTitleBand = 24; // the rotated y title, centered at x = 14, 16 px tall
constexpr int kMarginRight = 16;
constexpr int kMarginTop = 16;
constexpr int kMarginBottom = 40;
constexpr double kPadFracY = 0.06;
constexpr double kPadFracX = 0.02;
constexpr double kDry = 1e-4; // 0.1 mm — matches layer dryDepth default
constexpr qreal kAxisEdgeAlongPx = 28.0;
constexpr qreal kAxisLabelBandPx = 48.0;

// UI redesign P4 — plot chrome colors come from the theme tokens so the
// plot flips with the light/dark scheme (data fills stay hardcoded).
/**
 * @brief Resolve plot chrome from the application theme.
 * @return Borrowed immutable token table, for GUI-thread use.
 */
inline const openswmmvis::ui::ThemeColors &plotTheme()
{
    return openswmmvis::ui::ThemeManager::instance()->colors();
}

/**
 * @brief Test whether a station has drawable terrain elevation.
 * @param[in] s Profile sample.
 * @return std::isfinite(s.ground); does not inspect depths or cell indices.
 */
inline bool finiteGround(const MeshProfileSampler::Sample &s)
{
    return std::isfinite(s.ground);
}

/**
 * @brief Classify endpoint-editor error text.
 * @param[in] edge Axis endpoint enum.
 * @return True only for XMinimum/YMinimum, false otherwise.
 */
bool isMinEdge(MeshProfilePlotWidget::AxisEdge edge) noexcept
{
    return edge == MeshProfilePlotWidget::AxisEdge::XMinimum ||
           edge == MeshProfilePlotWidget::AxisEdge::YMinimum;
}

/**
 * @brief Supply the endpoint-entry dialog caption.
 * @param[in] edge Declared axis edge.
 * @return Translated X/Y minimum/maximum, or empty for None/unknown values.
 */
QString labelForEdge(MeshProfilePlotWidget::AxisEdge edge)
{
    switch (edge) {
    case MeshProfilePlotWidget::AxisEdge::XMinimum:
        return QObject::tr("X minimum");
    case MeshProfilePlotWidget::AxisEdge::XMaximum:
        return QObject::tr("X maximum");
    case MeshProfilePlotWidget::AxisEdge::YMinimum:
        return QObject::tr("Y minimum");
    case MeshProfilePlotWidget::AxisEdge::YMaximum:
        return QObject::tr("Y maximum");
    case MeshProfilePlotWidget::AxisEdge::None:
        break;
    }
    return {};
}

/**
 * @brief Parse finite numeric endpoint text with local then neutral Qt conventions.
 * @param[in] text Input trimmed before each parse attempt.
 * @param[out] value Parsed candidate; assigned even when parsing/nonfinite validation fails, so consume only on true.
 * @return True for a successful finite local-locale parse or fallback QString::toDouble() parse.
 */
bool parseDoubleLocaleAware(const QString &text, double &value)
{
    bool ok = false;
    value = QLocale().toDouble(text.trimmed(), &ok);
    if (!ok)
        value = text.trimmed().toDouble(&ok);
    return ok && std::isfinite(value);
}

} // namespace

MeshProfilePlotWidget::MeshProfilePlotWidget(QWidget *parent) : QWidget(parent)
{
    setAutoFillBackground(true);
    const auto applyPlotBackground = [this] {
        QPalette pal = palette();
        pal.setColor(QPalette::Window, plotTheme().plotBackground);
        setPalette(pal);
        update();
    };
    applyPlotBackground();
    connect(openswmmvis::ui::ThemeManager::instance(), &openswmmvis::ui::ThemeManager::themeChanged,
            this, applyPlotBackground);
    setMinimumSize(360, 240);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setAccessibleName(tr("2D elevation profile"));
    setAccessibleDescription(tr(
        "Left and Right move between section stations. Home and End move to the first and last station."));
}

// ── Configuration ───────────────────────────────────────────────────────

void MeshProfilePlotWidget::setProfile(const MeshProfileSampler::MeshProfile &profile)
{
    m_profile = profile;
    refreshAccessibleDescription();
    recomputeBounds();
    update();
}

void MeshProfilePlotWidget::setGroundwater(const QVector<GroundwaterSection::Station> &stations)
{
    m_groundwater = stations;
    m_gwDrawn = m_gwStyle ? GroundwaterSection::drawnStations(m_groundwater, *m_gwStyle)
                          : m_groundwater;
    recomputeBounds();
    update();
}

void MeshProfilePlotWidget::setGroundwaterStyle(GroundwaterSectionStyle *style)
{
    if (m_gwStyle == style)
        return;
    if (m_gwStyle)
        disconnect(m_gwStyle, nullptr, this, nullptr);
    m_gwStyle = style;
    const auto redraw = [this] {
        m_gwDrawn = m_gwStyle ? GroundwaterSection::drawnStations(m_groundwater, *m_gwStyle)
                              : m_groundwater;
    };
    redraw();
    if (m_gwStyle)
        connect(m_gwStyle, &GroundwaterSectionStyle::changed, this, [this, redraw] {
            redraw();
            recomputeBounds(); // the table may come in or out of the fitted range
            update();
        });
    update();
}

bool MeshProfilePlotWidget::hasGroundwater() const
{
    return GroundwaterSection::anyTable(m_groundwater);
}

void MeshProfilePlotWidget::setCurrentDepths(const QVector<double> &depthNow,
                                             const QVector<bool> &cellHasSurface,
                                             const QVector<double> &signedDepths)
{
    if (depthNow.size() != m_profile.samples.size())
        return;
    const bool withFlags = cellHasSurface.size() == depthNow.size();
    for (int i = 0; i < depthNow.size(); ++i) {
        m_profile.samples[i].depthNow = depthNow[i];
        if (signedDepths.size() == depthNow.size())
            m_profile.samples[i].signedDepthNow = signedDepths[i];
        if (withFlags)
            m_profile.samples[i].cellHasSurface = cellHasSurface[i];
    }
    update();
}

void MeshProfilePlotWidget::setOptions(MeshProfilePlotOptions *options)
{
    if (m_options == options)
        return;
    if (m_options)
        disconnect(m_options.data(), nullptr, this, nullptr);
    m_options = options;
    if (m_options)
        connect(m_options.data(), &MeshProfilePlotOptions::changed, this, [this] { update(); });
    update();
}

void MeshProfilePlotWidget::setCurrentDateTime(const QDateTime &dt)
{
    if (m_currentDateTime == dt)
        return;
    m_currentDateTime = dt;
    update();
}

void MeshProfilePlotWidget::setAxisLabels(const QString &xLabel, const QString &yLabel)
{
    m_xLabel = xLabel;
    m_yLabel = yLabel;
    update();
}

void MeshProfilePlotWidget::setCursorChainage(double chainage)
{
    if (chainage < 0.0 || m_profile.samples.isEmpty()) {
        if (!m_hasCursor)
            return;
        m_hasCursor = false;
        refreshAccessibleDescription();
        update();
        return;
    }
    const double total = m_profile.samples.last().chainage;
    const double c = std::clamp(chainage, 0.0, total);
    if (m_hasCursor && std::abs(c - m_cursorChainage) < 1e-9)
        return;
    m_hasCursor = true;
    m_cursorChainage = c;
    refreshAccessibleDescription();
    QAccessibleValueChangeEvent accessibleEvent(this, c);
    QAccessible::updateAccessibility(&accessibleEvent);
    update();
}

// ── Bounds / zoom / pan ───────────────────────────────────────────────────

void MeshProfilePlotWidget::refreshAccessibleDescription()
{
    QStringList descriptions;
    if (m_hasCursor)
        descriptions.append(tr("Station %1.").arg(m_cursorChainage, 0, 'g', 12));
    descriptions.append(tr(
        "Left and Right move between section stations. Home and End move to the first and last station."));
    for (const auto &series : m_profile.series)
        if (series.definition.visible &&
            series.definition.role == ProfileSection::SeriesRole::Elevation)
            descriptions.append(ProfileSection::accessibleSeriesSummary(series));
    setAccessibleDescription(descriptions.join(QStringLiteral("; ")));
}

void MeshProfilePlotWidget::recomputeBounds()
{
    const auto &samples = m_profile.samples;
    if (samples.isEmpty()) {
        m_autoXMin = 0.0;
        m_autoXMax = 1.0;
        m_autoYMin = 0.0;
        m_autoYMax = 1.0;
        if (m_fitMode) {
            m_dataXMin = 0.0;
            m_dataXMax = 1.0;
            m_dataYMin = 0.0;
            m_dataYMax = 1.0;
        }
        return;
    }

    double xMin = 0.0;
    double xMax = samples.last().chainage;
    if (xMax <= xMin)
        xMax = xMin + 1.0;

    double yMin = std::numeric_limits<double>::infinity();
    double yMax = -std::numeric_limits<double>::infinity();
    for (const auto &s : samples) {
        if (!finiteGround(s))
            continue;
        yMin = std::min(yMin, s.ground);
        yMax = std::max(yMax, s.ground + std::max(0.0, s.maxDepth));
    }
    for (const auto &series : m_profile.series) {
        if (!series.definition.visible ||
            series.definition.role != ProfileSection::SeriesRole::Elevation ||
            !series.error.isEmpty())
            continue;
        for (const auto &point : series.points) {
            if (point.status != openswmmvis::io::Mesh2DValueStatus::Valid ||
                !std::isfinite(point.value))
                continue;
            yMin = std::min(yMin, point.value);
            yMax = std::max(yMax, point.value);
        }
    }
    if (m_gwStyle && m_gwStyle->showTable())
        for (const auto &station : m_gwDrawn)
            if (station.column.hasTable())
                yMin = std::min(yMin, std::min(station.column.table, station.column.ground));
    if (!std::isfinite(yMin) || !std::isfinite(yMax) || yMax <= yMin) {
        yMin = 0.0;
        yMax = 1.0;
    }

    const double rangeY = yMax - yMin;
    yMin -= rangeY * kPadFracY;
    yMax += rangeY * kPadFracY;
    const double rangeX = xMax - xMin;
    xMin -= rangeX * kPadFracX;
    xMax += rangeX * kPadFracX;

    m_autoXMin = xMin;
    m_autoXMax = xMax;
    m_autoYMin = yMin;
    m_autoYMax = yMax;
    if (m_fitMode) {
        m_dataXMin = m_autoXMin;
        m_dataXMax = m_autoXMax;
        m_dataYMin = m_autoYMin;
        m_dataYMax = m_autoYMax;
    }
}

void MeshProfilePlotWidget::fitToExtent()
{
    m_fitMode = true;
    m_dataXMin = m_autoXMin;
    m_dataXMax = m_autoXMax;
    m_dataYMin = m_autoYMin;
    m_dataYMax = m_autoYMax;
    update();
}

void MeshProfilePlotWidget::zoomBy(double factor)
{
    if (factor <= 0.0)
        return;
    m_fitMode = false;
    const double cx = (m_dataXMin + m_dataXMax) / 2.0;
    const double cy = (m_dataYMin + m_dataYMax) / 2.0;
    const double halfX = (m_dataXMax - m_dataXMin) / 2.0 * factor;
    const double halfY = (m_dataYMax - m_dataYMin) / 2.0 * factor;
    m_dataXMin = cx - halfX;
    m_dataXMax = cx + halfX;
    m_dataYMin = cy - halfY;
    m_dataYMax = cy + halfY;
    update();
}

void MeshProfilePlotWidget::setMode(Mode m)
{
    if (m_mode == m)
        return;
    m_mode = m;
    switch (m) {
    case Mode::Pan:
        setCursor(Qt::OpenHandCursor);
        break;
    case Mode::ZoomIn:
        setCursor(Qt::CrossCursor);
        break;
    case Mode::ZoomOut:
        setCursor(Qt::CrossCursor);
        break;
    case Mode::Identify:
        setCursor(Qt::ArrowCursor);
        break;
    }
    m_panActive = false;
    m_zoomActive = false;
    m_pressedAxisEdge = AxisEdge::None;
    if (m_rubberBand)
        m_rubberBand->hide();
}

MeshProfilePlotWidget::AxisEdge MeshProfilePlotWidget::axisEdgeAt(const QPoint &widgetPos) const
{
    const QRectF r = plotRect();
    const QPointF p = widgetPos;

    const bool nearLeft = std::abs(p.x() - r.left()) <= kAxisEdgeAlongPx;
    const bool nearRight = std::abs(p.x() - r.right()) <= kAxisEdgeAlongPx;
    const bool nearTop = std::abs(p.y() - r.top()) <= kAxisEdgeAlongPx;
    const bool nearBot = std::abs(p.y() - r.bottom()) <= kAxisEdgeAlongPx;

    const bool inBottomBand = p.y() >= r.bottom() && p.y() <= r.bottom() + kAxisLabelBandPx;
    if (inBottomBand) {
        if (nearLeft)
            return AxisEdge::XMinimum;
        if (nearRight)
            return AxisEdge::XMaximum;
    }

    const bool inLeftBand = p.x() <= r.left() && p.x() >= r.left() - kAxisLabelBandPx;
    if (inLeftBand) {
        if (nearBot)
            return AxisEdge::YMinimum;
        if (nearTop)
            return AxisEdge::YMaximum;
    }

    return AxisEdge::None;
}

bool MeshProfilePlotWidget::setVisibleXRange(double xMinimum, double xMaximum)
{
    if (!std::isfinite(xMinimum) || !std::isfinite(xMaximum) || !(xMinimum < xMaximum))
        return false;
    m_dataXMin = xMinimum;
    m_dataXMax = xMaximum;
    m_fitMode = false;
    update();
    return true;
}

bool MeshProfilePlotWidget::setAxisEdgeValue(AxisEdge edge, double value)
{
    if (!std::isfinite(value))
        return false;

    switch (edge) {
    case AxisEdge::XMinimum:
        if (value >= m_dataXMax)
            return false;
        m_dataXMin = value;
        break;
    case AxisEdge::XMaximum:
        if (value <= m_dataXMin)
            return false;
        m_dataXMax = value;
        break;
    case AxisEdge::YMinimum:
        if (value >= m_dataYMax)
            return false;
        m_dataYMin = value;
        break;
    case AxisEdge::YMaximum:
        if (value <= m_dataYMin)
            return false;
        m_dataYMax = value;
        break;
    case AxisEdge::None:
        return false;
    }

    m_fitMode = false;
    update();
    return true;
}

QRectF MeshProfilePlotWidget::visibleDataRange() const
{
    return QRectF(QPointF(m_dataXMin, m_dataYMin), QPointF(m_dataXMax, m_dataYMax)).normalized();
}

bool MeshProfilePlotWidget::editAxisEdge(AxisEdge edge)
{
    if (edge == AxisEdge::None)
        return false;
    const double current = edge == AxisEdge::XMinimum   ? m_dataXMin
                           : edge == AxisEdge::XMaximum ? m_dataXMax
                           : edge == AxisEdge::YMinimum ? m_dataYMin
                                                        : m_dataYMax;
    bool accepted = false;
    const QString text =
        QInputDialog::getText(this, tr("Edit Axis Range"), tr("%1:").arg(labelForEdge(edge)),
                              QLineEdit::Normal, QLocale().toString(current, 'g', 15), &accepted);
    if (!accepted)
        return false;

    double value = 0.0;
    if (!parseDoubleLocaleAware(text, value) || !setAxisEdgeValue(edge, value)) {
        QMessageBox::warning(
            this, tr("Invalid Axis Range"),
            isMinEdge(edge)
                ? tr("The minimum must be a finite value less than the current maximum.")
                : tr("The maximum must be a finite value greater than the current minimum."));
        return false;
    }
    return true;
}

// ── Coordinate transforms ─────────────────────────────────────────────────

int MeshProfilePlotWidget::leftMargin() const
{
    using openswmmvis::plot::NumberFormat;
    using openswmmvis::plot::NumberFormatMode;
    const NumberFormat yFmt =
        m_options ? m_options->yFormat() : NumberFormat{NumberFormatMode::Decimals, 1};
    const QFontMetricsF fm(font());
    double widest = 0.0;
    for (const QString &label : openswmmvis::plot::axisTickLabels(yFmt, yTicks()))
        widest = std::max(widest, fm.horizontalAdvance(label));
    // The rotated title is centered at x = 14 and 16 px tall; the labels end 4 px before the axis.
    return std::max(kMarginLeft, kYTitleBand + qCeil(widest) + 4);
}

QList<double> MeshProfilePlotWidget::yTicks() const
{
    return openswmmvis::plot::roundTicks(m_dataYMin, m_dataYMax);
}

QList<double> MeshProfilePlotWidget::xTicks() const
{
    return openswmmvis::plot::roundTicks(m_dataXMin, m_dataXMax);
}

int MeshProfilePlotWidget::rightMargin() const
{
    const bool beside = m_gwStyle && hasGroundwater() && m_gwStyle->shadeUnsaturated() &&
                        m_gwStyle->showColorBar() && !m_gwStyle->colorBarInside();
    return beside ? GroundwaterSection::kBesideWidth : kMarginRight;
}

QRectF MeshProfilePlotWidget::plotRect() const
{
    const int left = leftMargin();
    return QRectF(left, kMarginTop, std::max(1, width() - left - rightMargin()),
                  std::max(1, height() - kMarginTop - kMarginBottom));
}

QPointF MeshProfilePlotWidget::dataToPixel(double chainage, double elev) const
{
    const QRectF r = plotRect();
    const double xFrac = (chainage - m_dataXMin) / (m_dataXMax - m_dataXMin);
    const double yFrac = (elev - m_dataYMin) / (m_dataYMax - m_dataYMin);
    return {r.left() + xFrac * r.width(), r.bottom() - yFrac * r.height()};
}

double MeshProfilePlotWidget::pixelToChainage(double px) const
{
    const QRectF r = plotRect();
    if (r.width() <= 0.0)
        return m_dataXMin;
    const double xFrac = (px - r.left()) / r.width();
    return m_dataXMin + xFrac * (m_dataXMax - m_dataXMin);
}

bool MeshProfilePlotWidget::sampleAtChainage(double chain, double &ground, double &wse) const
{
    const auto &s = m_profile.samples;
    if (s.isEmpty())
        return false;
    if (m_profile.exactWaterGeometry) {
        for (int i = 1; i < s.size(); ++i) {
            const auto &a = s[i - 1];
            const auto &b = s[i];
            if (b.breakBefore || chain < a.chainage || chain > b.chainage || !finiteGround(a) ||
                !finiteGround(b))
                continue;
            const double t = (chain - a.chainage) / (b.chainage - a.chainage);
            ground = a.ground + t * (b.ground - a.ground);
            const double q = a.signedDepthNow + t * (b.signedDepthNow - a.signedDepthNow);
            wse = ground + std::max(0.0, q);
            return true;
        }
        return false;
    }
    // Find the bracketing samples and linearly interpolate ground + depth.
    for (int i = 1; i < s.size(); ++i) {
        if (chain > s[i].chainage)
            continue;
        const auto &a = s[i - 1];
        const auto &b = s[i];
        if (!finiteGround(a) || !finiteGround(b))
            return false;
        const double span = b.chainage - a.chainage;
        const double t = (span > 1e-12) ? std::clamp((chain - a.chainage) / span, 0.0, 1.0) : 0.0;
        ground = a.ground + (b.ground - a.ground) * t;
        const double depth = a.depthNow + (b.depthNow - a.depthNow) * t;
        wse = ground + std::max(0.0, depth);
        return true;
    }
    // chain past the last sample — clamp to it.
    if (!finiteGround(s.last()))
        return false;
    ground = s.last().ground;
    wse = ground + std::max(0.0, s.last().depthNow);
    return true;
}

// ── Events ────────────────────────────────────────────────────────────────

void MeshProfilePlotWidget::resizeEvent(QResizeEvent *)
{
    update();
}

void MeshProfilePlotWidget::paintEvent(QPaintEvent *)
{
    const QRectF range = visibleDataRange();
    if (range != m_lastEmittedViewRange) {
        m_lastEmittedViewRange = range;
        emit viewRangeChanged(range);
    }
    if (const int left = leftMargin(); left != m_lastEmittedLeftMargin) {
        m_lastEmittedLeftMargin = left;
        emit leftMarginChanged(left);
    }
    if (const int right = rightMargin(); right != m_lastEmittedRightMargin) {
        m_lastEmittedRightMargin = right;
        emit rightMarginChanged(right);
    }
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    paintBackgroundAndAxes(p);
    if (m_profile.samples.isEmpty())
        return;

    paintSoilFill(p);
    const auto toPixel = [this](double c, double e) { return dataToPixel(c, e); };
    if (m_gwStyle && hasGroundwater())
        GroundwaterSection::paintShading(p, m_gwDrawn, *m_gwStyle, toPixel, plotRect());
    if (m_profile.hasResults) {
        paintMaxEnvelope(p);
        paintDepthFill(p);
        paintWseLine(p);
    }
    paintGroundLine(p);
    if (m_gwStyle && hasGroundwater())
        GroundwaterSection::paintTable(p, m_gwDrawn, *m_gwStyle, toPixel, plotRect());
    paintAdditionalElevations(p);
    paintCellBoundaryDots(p);
    paintLegend(p);
    paintTimeLabel(p);
    m_colorBarRect = m_gwStyle && hasGroundwater()
                         ? GroundwaterSection::paintColorBar(p, *m_gwStyle, plotRect())
                         : QRectF();
    // The marker and its readout over everything, the legend included (the mock's order).
    paintCursor(p);
}

QString MeshProfilePlotWidget::elementAt(const QPointF &pos) const
{
    if (!m_colorBarRect.isNull() && m_colorBarRect.contains(pos))
        return QStringLiteral("colorbar");
    if (!m_legendRect.isNull() && m_legendRect.contains(pos))
        return QStringLiteral("legend");
    if (!m_timeLabelRect.isNull() && m_timeLabelRect.contains(pos))
        return QStringLiteral("time");
    if (m_profile.samples.isEmpty() || !plotRect().contains(pos))
        return {};
    // Draw one element alone into a small image centred on pos: a line counts within kPick px,
    // a fill only under the pointer.
    constexpr int kPick = 4;
    QImage image(2 * kPick + 1, 2 * kPick + 1, QImage::Format_ARGB32_Premultiplied);
    const auto drawn = [&](const std::function<void(QPainter &)> &paint, bool line) {
        image.fill(Qt::transparent);
        {
            QPainter p(&image);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.translate(kPick - pos.x(), kPick - pos.y());
            paint(p);
        }
        const int reach = line ? kPick : 1;
        for (int y = kPick - reach; y <= kPick + reach; ++y)
            for (int x = kPick - reach; x <= kPick + reach; ++x)
                if ((x - kPick) * (x - kPick) + (y - kPick) * (y - kPick) <= reach * reach &&
                    qAlpha(image.pixel(x, y)) > 0)
                    return true;
        return false;
    };
    const auto toPixel = [this](double c, double e) { return dataToPixel(c, e); };
    const bool groundwater = m_gwStyle && hasGroundwater();
    if (drawn([this](QPainter &p) { paintCursor(p); }, true))
        return QStringLiteral("marker");
    for (auto it = m_profile.series.crbegin(); it != m_profile.series.crend(); ++it) {
        const QString id = it->definition.id;
        if (it->definition.role == ProfileSection::SeriesRole::Elevation &&
            drawn([this, id](QPainter &p) { paintAdditionalElevations(p, id); }, true))
            return QStringLiteral("series:") + id;
    }
    if (groundwater && drawn(
                           [&](QPainter &p) {
                               GroundwaterSection::paintTable(p, m_gwDrawn, *m_gwStyle, toPixel,
                                                              plotRect());
                           },
                           true))
        return QStringLiteral("table");
    if (drawn([this](QPainter &p) { paintCellBoundaryDots(p); }, true))
        return QStringLiteral("cells");
    if (drawn([this](QPainter &p) { paintGroundLine(p); }, true))
        return QStringLiteral("ground");
    if (m_profile.hasResults) {
        if (drawn([this](QPainter &p) { paintWseLine(p); }, true))
            return QStringLiteral("surface");
        if (drawn([this](QPainter &p) { paintMaxEnvelopeParts(p, false, true); }, true))
            return QStringLiteral("max");
        if (drawn([this](QPainter &p) { paintDepthFill(p); }, false))
            return QStringLiteral("depth");
        if (drawn([this](QPainter &p) { paintMaxEnvelopeParts(p, true, false); }, false))
            return QStringLiteral("maxfill");
    }
    if (groundwater && drawn(
                           [&](QPainter &p) {
                               GroundwaterSection::paintShading(p, m_gwDrawn, *m_gwStyle, toPixel,
                                                                plotRect());
                           },
                           false))
        return QStringLiteral("shade");
    if (drawn([this](QPainter &p) { paintSoilFill(p); }, false))
        return QStringLiteral("soil");
    return {};
}

void MeshProfilePlotWidget::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        // Which element a click names is decided here, before the click moves the marker.
        const QString element = elementAt(event->position());
        const bool overlay = element == QLatin1String("legend") ||
                             element == QLatin1String("time") ||
                             element == QLatin1String("colorbar");
        m_pressElement = m_mode == Mode::Identify || overlay ? element : QString();
        m_pressElementPos = event->pos();
    }
    if (event->button() == Qt::LeftButton && !m_colorBarRect.isNull() &&
        m_colorBarRect.contains(event->position())) {
        emit groundwaterSettingsRequested();
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && m_options) {
        const QPointF pos = event->position();
        if (!m_timeLabelRect.isNull() && m_timeLabelRect.contains(pos)) {
            m_overlayDrag = OverlayDrag::TimeLabel;
            m_overlayDragLastPos = event->pos();
            setCursor(Qt::ClosedHandCursor);
            event->accept();
            return;
        }
        if (!m_legendRect.isNull() && m_legendRect.contains(pos)) {
            m_overlayDrag = OverlayDrag::Legend;
            m_overlayDragLastPos = event->pos();
            setCursor(Qt::ClosedHandCursor);
            event->accept();
            return;
        }
    }
    if (event->button() == Qt::MiddleButton) {
        m_panActive = true;
        m_lastMousePos = event->pos();
        setCursor(Qt::ClosedHandCursor);
        return;
    }
    if (event->button() == Qt::LeftButton) {
        const AxisEdge edge = axisEdgeAt(event->pos());
        if (edge != AxisEdge::None) {
            m_pressedAxisEdge = edge;
            m_lastMousePos = event->pos();
            event->accept();
            return;
        }

        if (m_mode == Mode::Pan) {
            m_panActive = true;
            m_lastMousePos = event->pos();
            setCursor(Qt::ClosedHandCursor);
            return;
        }
        if (m_mode == Mode::ZoomIn || m_mode == Mode::ZoomOut) {
            m_zoomActive = true;
            m_zoomAnchor = event->pos();
            if (!m_rubberBand)
                m_rubberBand = new QRubberBand(QRubberBand::Rectangle, this);
            m_rubberBand->setGeometry(QRect(m_zoomAnchor, QSize()));
            m_rubberBand->show();
            return;
        }
        if (m_mode == Mode::Identify && !m_profile.samples.isEmpty() &&
            plotRect().contains(event->position())) {
            // Click-to-place / grab the position cursor, then drag it.
            m_cursorDragging = true;
            m_hasCursor = true;
            m_cursorChainage = std::clamp(pixelToChainage(event->position().x()), 0.0,
                                          m_profile.samples.last().chainage);
            emit cursorChainageChanged(m_cursorChainage);
            setCursor(Qt::SizeHorCursor);
            update();
            return;
        }
    }
    QWidget::mousePressEvent(event);
}

void MeshProfilePlotWidget::mouseMoveEvent(QMouseEvent *event)
{
    if (m_pressedAxisEdge != AxisEdge::None) {
        event->accept();
        return;
    }

    if (m_overlayDrag != OverlayDrag::None && m_options) {
        const QPoint dPx = event->pos() - m_overlayDragLastPos;
        m_overlayDragLastPos = event->pos();
        if (m_overlayDrag == OverlayDrag::TimeLabel)
            m_options->setTimeLabelOffset(m_options->timeLabelOffset() + QPointF(dPx));
        else
            m_options->setLegendOffset(m_options->legendOffset() + QPointF(dPx));
        return;
    }
    if (m_cursorDragging && !m_profile.samples.isEmpty()) {
        m_cursorChainage = std::clamp(pixelToChainage(event->position().x()), 0.0,
                                      m_profile.samples.last().chainage);
        emit cursorChainageChanged(m_cursorChainage);
        update();
        return;
    }
    if (m_panActive) {
        const QRectF r = plotRect();
        const double dxData =
            -(event->pos().x() - m_lastMousePos.x()) / r.width() * (m_dataXMax - m_dataXMin);
        const double dyData =
            (event->pos().y() - m_lastMousePos.y()) / r.height() * (m_dataYMax - m_dataYMin);
        m_fitMode = false;
        m_dataXMin += dxData;
        m_dataXMax += dxData;
        m_dataYMin += dyData;
        m_dataYMax += dyData;
        m_lastMousePos = event->pos();
        update();
        return;
    }
    if (m_zoomActive && m_rubberBand) {
        m_rubberBand->setGeometry(QRect(m_zoomAnchor, event->pos()).normalized());
        return;
    }
    if (m_mode == Mode::Identify) {
        const QPointF pos = event->position();
        const bool overOverlay = (!m_timeLabelRect.isNull() && m_timeLabelRect.contains(pos)) ||
                                 (!m_legendRect.isNull() && m_legendRect.contains(pos));
        const bool overBar = !m_colorBarRect.isNull() && m_colorBarRect.contains(pos);
        setCursor(overBar       ? Qt::PointingHandCursor
                  : overOverlay ? Qt::OpenHandCursor
                                : Qt::ArrowCursor);
    }
    QWidget::mouseMoveEvent(event);
}

void MeshProfilePlotWidget::mouseReleaseEvent(QMouseEvent *event)
{
    QString clicked;
    if (event->button() == Qt::LeftButton && !m_pressElement.isEmpty()) {
        if ((event->pos() - m_pressElementPos).manhattanLength() <= 4)
            clicked = m_pressElement;
        m_pressElement.clear();
    }
    // Announced after the release has done its usual work.
    const auto announce = qScopeGuard([this, clicked] {
        if (!clicked.isEmpty())
            emit elementClicked(clicked);
    });
    auto restoreCursor = [this] {
        setCursor(m_mode == Mode::Pan       ? Qt::OpenHandCursor
                  : m_mode == Mode::ZoomIn  ? Qt::CrossCursor
                  : m_mode == Mode::ZoomOut ? Qt::CrossCursor
                                            : Qt::ArrowCursor);
    };
    if (m_overlayDrag != OverlayDrag::None && event->button() == Qt::LeftButton) {
        m_overlayDrag = OverlayDrag::None;
        restoreCursor();
        return;
    }
    if (m_pressedAxisEdge != AxisEdge::None && event->button() == Qt::LeftButton) {
        const AxisEdge edge = m_pressedAxisEdge;
        m_pressedAxisEdge = AxisEdge::None;
        const bool click = std::abs(event->pos().x() - m_lastMousePos.x()) < 5 &&
                           std::abs(event->pos().y() - m_lastMousePos.y()) < 5;
        if (click && axisEdgeAt(event->pos()) == edge)
            editAxisEdge(edge);
        event->accept();
        return;
    }
    if (m_cursorDragging && event->button() == Qt::LeftButton) {
        m_cursorDragging = false;
        restoreCursor();
        return;
    }
    if (m_panActive && (event->button() == Qt::LeftButton || event->button() == Qt::MiddleButton)) {
        m_panActive = false;
        restoreCursor();
        return;
    }
    if (m_zoomActive && event->button() == Qt::LeftButton) {
        m_zoomActive = false;
        const QRect band = m_rubberBand ? m_rubberBand->geometry()
                                        : QRect(m_zoomAnchor, event->pos()).normalized();
        if (m_rubberBand)
            m_rubberBand->hide();
        const QRectF plot = plotRect();
        const QRect clipped = band.intersected(plot.toRect());

        auto pixelToData = [&](const QPoint &px) {
            const double xFrac = (px.x() - plot.left()) / plot.width();
            const double yFrac = (plot.bottom() - px.y()) / plot.height();
            return QPointF(m_dataXMin + xFrac * (m_dataXMax - m_dataXMin),
                           m_dataYMin + yFrac * (m_dataYMax - m_dataYMin));
        };
        m_fitMode = false;
        const bool isClick = clipped.width() < 4 && clipped.height() < 4;
        if (isClick) {
            const QPointF anchor = pixelToData(event->pos());
            const double factor = (m_mode == Mode::ZoomIn) ? 0.5 : 2.0;
            const double halfX = (m_dataXMax - m_dataXMin) / 2.0 * factor;
            const double halfY = (m_dataYMax - m_dataYMin) / 2.0 * factor;
            m_dataXMin = anchor.x() - halfX;
            m_dataXMax = anchor.x() + halfX;
            m_dataYMin = anchor.y() - halfY;
            m_dataYMax = anchor.y() + halfY;
        } else {
            const QPointF a = pixelToData(clipped.topLeft());
            const QPointF b = pixelToData(clipped.bottomRight());
            const double xMin = std::min(a.x(), b.x()), xMax = std::max(a.x(), b.x());
            const double yMin = std::min(a.y(), b.y()), yMax = std::max(a.y(), b.y());
            if (m_mode == Mode::ZoomIn) {
                m_dataXMin = xMin;
                m_dataXMax = xMax;
                m_dataYMin = yMin;
                m_dataYMax = yMax;
            } else {
                const double sx = (m_dataXMax - m_dataXMin) / std::max(1e-9, xMax - xMin);
                const double sy = (m_dataYMax - m_dataYMin) / std::max(1e-9, yMax - yMin);
                const double cx = (xMin + xMax) / 2.0, cy = (yMin + yMax) / 2.0;
                const double halfX = (m_dataXMax - m_dataXMin) / 2.0 * sx;
                const double halfY = (m_dataYMax - m_dataYMin) / 2.0 * sy;
                m_dataXMin = cx - halfX;
                m_dataXMax = cx + halfX;
                m_dataYMin = cy - halfY;
                m_dataYMax = cy + halfY;
            }
        }
        update();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void MeshProfilePlotWidget::wheelEvent(QWheelEvent *event)
{
    const double steps = event->angleDelta().y() / 120.0;
    if (steps == 0.0)
        return;
    const double factor = std::pow(0.85, steps);
    m_fitMode = false;

    const QRectF r = plotRect();
    const QPointF widgetPos = event->position();
    const double xFrac = (widgetPos.x() - r.left()) / r.width();
    const double yFrac = (r.bottom() - widgetPos.y()) / r.height();
    const double dataX = m_dataXMin + xFrac * (m_dataXMax - m_dataXMin);
    const double dataY = m_dataYMin + yFrac * (m_dataYMax - m_dataYMin);
    const double halfXNew = (m_dataXMax - m_dataXMin) / 2.0 * factor;
    const double halfYNew = (m_dataYMax - m_dataYMin) / 2.0 * factor;
    const double newCx = dataX + (0.5 - xFrac) * halfXNew * 2.0;
    const double newCy = dataY + (0.5 - yFrac) * halfYNew * 2.0;
    m_dataXMin = newCx - halfXNew;
    m_dataXMax = newCx + halfXNew;
    m_dataYMin = newCy - halfYNew;
    m_dataYMax = newCy + halfYNew;

    event->accept();
    update();
}

// ── Paint helpers ──────────────────────────────────────────────────────────

void MeshProfilePlotWidget::paintBackgroundAndAxes(QPainter &p) const
{
    const QRectF r = plotRect();
    p.fillRect(r, Qt::white);

    QPen gridPen(plotTheme().plotGrid);
    gridPen.setWidthF(1.0);
    p.setPen(gridPen);
    const QList<double> ticksY = yTicks();
    const auto yAt = [&](double v) {
        return r.bottom() - r.height() * (v - m_dataYMin) / (m_dataYMax - m_dataYMin);
    };
    for (double v : ticksY)
        p.drawLine(QPointF(r.left(), yAt(v)), QPointF(r.right(), yAt(v)));

    QPen axisPen(plotTheme().plotAxis);
    axisPen.setWidthF(1.2);
    p.setPen(axisPen);
    p.drawRect(r);

    // Axis number format comes from the plot options (which inherit the
    // global Preferences default); fall back to the legacy precision when no
    // options object is attached.
    using openswmmvis::plot::NumberFormat;
    using openswmmvis::plot::NumberFormatMode;
    const NumberFormat yFmt =
        m_options ? m_options->yFormat() : NumberFormat{NumberFormatMode::Decimals, 1};
    const NumberFormat xFmt =
        m_options ? m_options->xFormat() : NumberFormat{NumberFormatMode::Decimals, 0};
    QFontMetricsF fm(p.font());
    p.setPen(plotTheme().plotAxis);
    const QStringList yLabels = openswmmvis::plot::axisTickLabels(yFmt, ticksY);
    for (int i = 0; i < ticksY.size(); ++i) {
        const double y = yAt(ticksY.at(i));
        p.drawText(QRectF(0, y - 8, r.left() - 4, 16), Qt::AlignRight | Qt::AlignVCenter,
                   yLabels.at(i));
        p.drawLine(QPointF(r.left() - 3, y), QPointF(r.left(), y));
    }
    // A label that would touch the previous one is left out.
    double lastRight = -std::numeric_limits<double>::infinity();
    const QList<double> ticksX = xTicks();
    const QStringList xLabels = openswmmvis::plot::axisTickLabels(xFmt, ticksX);
    for (int i = 0; i < ticksX.size(); ++i) {
        const double val = ticksX.at(i);
        const double x = r.left() + r.width() * (val - m_dataXMin) / (m_dataXMax - m_dataXMin);
        const QString &s = xLabels.at(i);
        const double w = fm.horizontalAdvance(s);
        if (x - w / 2.0 < lastRight + 6.0)
            continue;
        lastRight = x + w / 2.0;
        p.drawText(QRectF(x - w / 2.0 - 1.0, r.bottom() + 2, w + 2.0, 16),
                   Qt::AlignHCenter | Qt::AlignTop, s);
        p.drawLine(QPointF(x, r.bottom()), QPointF(x, r.bottom() + 3));
    }

    p.drawText(QRectF(r.left(), r.bottom() + 18, r.width(), 14),
               Qt::AlignHCenter | Qt::AlignVCenter, m_xLabel);
    p.save();
    p.translate(14, r.center().y());
    p.rotate(-90);
    p.drawText(QRectF(-80, -8, 160, 16), Qt::AlignHCenter | Qt::AlignVCenter, m_yLabel);
    p.restore();
}

void MeshProfilePlotWidget::paintSoilFill(QPainter &p) const
{
    const auto &s = m_profile.samples;
    const QRectF r = plotRect();
    const QBrush brush = m_options ? m_options->soilFill() : QBrush(QColor(0xC6, 0xA9, 0x7A, 160));
    p.save();
    p.setPen(Qt::NoPen);
    p.setBrush(brush);
    // Build per-run polygons (split at off-mesh NaN gaps) from the ground
    // line down to the plot floor. Rasterize the compound fill once so
    // adjoining cell edges do not blend against the background separately.
    QPainterPath path;
    path.setFillRule(Qt::WindingFill);
    int i = 0;
    while (i < s.size()) {
        if (!finiteGround(s[i])) {
            ++i;
            continue;
        }
        int j = i;
        path.moveTo(dataToPixel(s[i].chainage, s[i].ground));
        while (j < s.size() && finiteGround(s[j]) && (j == i || !s[j].breakBefore)) {
            path.lineTo(dataToPixel(s[j].chainage, s[j].ground));
            ++j;
        }
        const int last = j - 1;
        path.lineTo(QPointF(dataToPixel(s[last].chainage, 0).x(), r.bottom()));
        path.lineTo(QPointF(dataToPixel(s[i].chainage, 0).x(), r.bottom()));
        path.closeSubpath();
        i = j;
    }
    p.drawPath(path);
    p.restore();
}

namespace
{
// Clip each cell interval independently, then rasterize one compound fill.
// Shared edges cancel without alpha seams; dry intervals remain gaps.
/**
 * @brief Clip signed-depth cell intervals to wet subintervals and draw one compound water band.
 * @param[in,out] p Active painter; state saved/restored.
 * @param[in] s Ordered finite-ground interval endpoints, with breakBefore separating independent cells.
 * @param[in] maximum True selects signedMaxDepth, false signedDepthNow.
 * @param[in] fill Fill brush.
 * @param[in] doFill Whether to rasterize the compound fill.
 * @param[in] line WSE stroke pen.
 * @param[in] doLine Whether to stroke wet interval tops.
 * @param[in] toPx Required chainage/elevation-to-pixel callback, valid throughout the call.
 * @note Skips nonpositive chainage spans and invalid/dry intervals. Exact shorelines are clipped through CellWaterGeometry::wetInterval(), preserving breaks and avoiding alpha seams.
 */
void paintExactWetBand(QPainter &p, const QVector<MeshProfileSampler::Sample> &s, bool maximum,
                       const QBrush &fill, bool doFill, const QPen &line, bool doLine,
                       const std::function<QPointF(double, double)> &toPx)
{
    p.save();
    QPainterPath waterLine;
    QPainterPath waterFill;
    waterFill.setFillRule(Qt::WindingFill);
    for (int i = 1; i < s.size(); ++i) {
        const auto &a = s[i - 1];
        const auto &b = s[i];
        if (b.breakBefore || !(b.chainage > a.chainage) || !finiteGround(a) || !finiteGround(b))
            continue;
        const double qa = maximum ? a.signedMaxDepth : a.signedDepthNow;
        const double qb = maximum ? b.signedMaxDepth : b.signedDepthNow;
        double lo, hi;
        if (!CellWaterGeometry::wetInterval(qa, qb, 0, lo, hi))
            continue;
        auto ground = [&](double t) { return a.ground + t * (b.ground - a.ground); };
        auto chain = [&](double t) { return a.chainage + t * (b.chainage - a.chainage); };
        auto top = [&](double t) { return ground(t) + std::max(0.0, qa + t * (qb - qa)); };
        const QPointF left = toPx(chain(lo), top(lo)), right = toPx(chain(hi), top(hi));
        if (doFill) {
            waterFill.moveTo(left);
            waterFill.lineTo(right);
            waterFill.lineTo(toPx(chain(hi), ground(hi)));
            waterFill.lineTo(toPx(chain(lo), ground(lo)));
            waterFill.closeSubpath();
        }
        if (doLine) {
            if (waterLine.isEmpty() || QLineF(waterLine.currentPosition(), left).length() > 1e-7)
                waterLine.moveTo(left);
            waterLine.lineTo(right);
        }
    }
    if (doFill) {
        p.setPen(Qt::NoPen);
        p.setBrush(fill);
        p.drawPath(waterFill);
    }
    if (doLine) {
        p.setPen(line);
        p.setBrush(Qt::NoBrush);
        p.drawPath(waterLine);
    }
    p.restore();
}

template <typename TopFn>
/**
 * @brief Draw legacy sampled wet runs with shallow-film bridging and shoreline taper.
 * @tparam TopFn Callable mapping one profile sample to its raw WSE in profile vertical units.
 * @param[in,out] p Active painter, saved/restored around draw operations.
 * @param[in] s Ordered sample series with coherent chainage/ground units and dry-gap surface flags.
 * @param[in] topElev Required raw-top callback; finite elevations or NaN expected.
 * @param[in] fillBrush Water-band fill brush.
 * @param[in] doFill Whether to draw ground-to-top polygons with at least two top points.
 * @param[in] linePen WSE outline pen.
 * @param[in] doLine Whether to stroke top runs with at least two points.
 * @param[in] toPx Required chainage/elevation pixel mapper.
 * @note Uses bridgedTops() then optional shorelineIntercept() at each run edge; intended for legacy continuous profiles, not exact breakBefore-separated cell intervals.
 */
void paintWetBand(QPainter &p, const QVector<MeshProfileSampler::Sample> &s, TopFn topElev,
                  const QBrush &fillBrush, bool doFill, const QPen &linePen, bool doLine,
                  const std::function<QPointF(double, double)> &toPx)
{
    const QVector<double> top = MeshProfileInterp::bridgedTops(
        s, [&](const MeshProfileSampler::Sample &x) { return topElev(x); });
    int i = 0;
    while (i < s.size()) {
        if (std::isnan(top[i])) {
            ++i;
            continue;
        }
        int j = i;
        QPolygonF topPoly;
        while (j < s.size() && !std::isnan(top[j])) {
            topPoly << toPx(s[j].chainage, top[j]);
            ++j;
        }
        const int last = j - 1;
        // Shoreline intercepts: taper each run end to the exact point where
        // the (wet-side-extrapolated) water surface crosses the ground,
        // instead of stopping with a vertical cliff at the last wet sample up
        // to a resample step short of the shoreline. The intercept elevation
        // lies on the drawn ground segment by construction, so the fill's
        // closing edges hug the ground line (premature-truncation fix; the
        // sub-sample counterpart of CellSurfaceInterp's sub-cell waterline).
        double icC = 0.0, icE = 0.0;
        if (MeshProfileInterp::shorelineIntercept(s, top, i, last,
                                                  /*trailing=*/false, &icC, &icE))
            topPoly.prepend(toPx(icC, icE));
        if (MeshProfileInterp::shorelineIntercept(s, top, i, last,
                                                  /*trailing=*/true, &icC, &icE))
            topPoly.append(toPx(icC, icE));
        if (doFill && topPoly.size() >= 2) {
            QPolygonF poly = topPoly;
            for (int k = last; k >= i; --k)
                poly << toPx(s[k].chainage, s[k].ground);
            p.save();
            p.setPen(Qt::NoPen);
            p.setBrush(fillBrush);
            p.drawPolygon(poly);
            p.restore();
        }
        if (doLine && topPoly.size() >= 2) {
            p.save();
            p.setPen(linePen);
            p.setBrush(Qt::NoBrush);
            p.drawPolyline(topPoly);
            p.restore();
        }
        i = j;
    }
}
} // namespace

void MeshProfilePlotWidget::paintMaxEnvelope(QPainter &p) const
{
    paintMaxEnvelopeParts(p, true, true);
}

void MeshProfilePlotWidget::paintMaxEnvelopeParts(QPainter &p, bool fill, bool line) const
{
    const bool doFill = fill && (!m_options || m_options->showMaxEnvelopeFill());
    const bool doLine = line && (!m_options || m_options->showMaxEnvelopeLine());
    if (!doFill && !doLine)
        return;
    const QBrush brush =
        m_options ? m_options->maxEnvelopeBrush() : QBrush(QColor(0x55, 0xA8, 0xE6, 60));
    const QPen pen =
        m_options ? m_options->maxEnvelopePen() : QPen(QColor(0x1F, 0x6F, 0xB7), 1.4, Qt::DashLine);
    auto toPx = [this](double c, double e) { return dataToPixel(c, e); };
    if (m_profile.exactWaterGeometry) {
        paintExactWetBand(p, m_profile.samples, true, brush, doFill, pen, doLine, toPx);
        return;
    }
    paintWetBand(
        p, m_profile.samples,
        [](const MeshProfileSampler::Sample &s) { return s.ground + std::max(0.0, s.maxDepth); },
        brush, doFill, pen, doLine, toPx);
}

void MeshProfilePlotWidget::paintDepthFill(QPainter &p) const
{
    if (m_options && !m_options->showDepthFill())
        return;
    const QBrush brush =
        m_options ? m_options->depthFillBrush() : QBrush(QColor(0x55, 0xA8, 0xE6, 120));
    auto toPx = [this](double c, double e) { return dataToPixel(c, e); };
    if (m_profile.exactWaterGeometry) {
        paintExactWetBand(p, m_profile.samples, false, brush, true, QPen(Qt::NoPen), false, toPx);
        return;
    }
    paintWetBand(
        p, m_profile.samples,
        [](const MeshProfileSampler::Sample &s) { return s.ground + std::max(0.0, s.depthNow); },
        brush, /*doFill=*/true, QPen(Qt::NoPen), /*doLine=*/false, toPx);
}

void MeshProfilePlotWidget::paintWseLine(QPainter &p) const
{
    if (m_options && !m_options->showWseLine())
        return;
    const QPen pen =
        m_options ? m_options->wseLinePen() : QPen(QColor(0x1F, 0x6F, 0xB7), 2.0, Qt::SolidLine);
    auto toPx = [this](double c, double e) { return dataToPixel(c, e); };
    if (m_profile.exactWaterGeometry) {
        paintExactWetBand(p, m_profile.samples, false, QBrush(Qt::NoBrush), false, pen, true, toPx);
        return;
    }
    paintWetBand(
        p, m_profile.samples,
        [](const MeshProfileSampler::Sample &s) { return s.ground + std::max(0.0, s.depthNow); },
        QBrush(Qt::NoBrush), /*doFill=*/false, pen, /*doLine=*/true, toPx);
}

void MeshProfilePlotWidget::paintAdditionalElevations(QPainter &p, const QString &onlyId) const
{
    p.save();
    p.setClipRect(plotRect());
    p.setBrush(Qt::NoBrush);
    for (const auto &series : m_profile.series) {
        if ((!onlyId.isEmpty() && series.definition.id != onlyId) || !series.definition.visible ||
            series.definition.role != ProfileSection::SeriesRole::Elevation ||
            !series.error.isEmpty())
            continue;
        p.setPen(series.definition.pen);
        p.setOpacity(series.definition.opacity);
        QPainterPath path;
        bool active = false;
        for (const auto &point : series.points) {
            if (point.status != openswmmvis::io::Mesh2DValueStatus::Valid ||
                !std::isfinite(point.value)) {
                active = false;
                continue;
            }
            const QPointF pixel = dataToPixel(point.chainage, point.value);
            if (!active || point.breakBefore)
                path.moveTo(pixel);
            else
                path.lineTo(pixel);
            active = true;
        }
        p.drawPath(path);
    }
    p.restore();
}

void MeshProfilePlotWidget::keyPressEvent(QKeyEvent *event)
{
    QVector<double> stations;
    for (const auto &sample : m_profile.samples)
        stations.append(sample.chainage);
    for (const auto &series : m_profile.series)
        for (const auto &point : series.points)
            stations.append(point.chainage);
    std::sort(stations.begin(), stations.end());
    stations.erase(std::unique(stations.begin(), stations.end()), stations.end());
    if (stations.isEmpty()) {
        QWidget::keyPressEvent(event);
        return;
    }
    double station = m_hasCursor ? m_cursorChainage : -1;
    if (event->key() == Qt::Key_Home)
        station = stations.front();
    else if (event->key() == Qt::Key_End)
        station = stations.back();
    else if (event->key() == Qt::Key_Right) {
        auto it = std::upper_bound(stations.begin(), stations.end(), station);
        station = it == stations.end() ? stations.back() : *it;
    } else if (event->key() == Qt::Key_Left) {
        auto it = std::lower_bound(stations.begin(), stations.end(), station);
        station = it == stations.begin() ? stations.front() : *--it;
    } else {
        QWidget::keyPressEvent(event);
        return;
    }
    setCursorChainage(station);
    emit cursorChainageChanged(station);
    event->accept();
}

void MeshProfilePlotWidget::paintGroundLine(QPainter &p) const
{
    const auto &s = m_profile.samples;
    const QPen pen =
        m_options ? m_options->groundLinePen() : QPen(QColor(0x4A, 0x3B, 0x2A), 1.8, Qt::SolidLine);
    QVector<QPolygonF> runs;
    int i = 0;
    while (i < s.size()) {
        if (!finiteGround(s[i])) {
            ++i;
            continue;
        }
        QPolygonF run;
        int j = i;
        while (j < s.size() && finiteGround(s[j]) && (j == i || !s[j].breakBefore)) {
            run << dataToPixel(s[j].chainage, s[j].ground);
            ++j;
        }
        if (run.size() >= 2)
            runs << run;
        i = j;
    }
    p.save();
    p.setBrush(Qt::NoBrush);
    // A white edge under the line, so the ground reads over the groundwater shading and water.
    QPen edge = m_options ? m_options->groundEdgePen() : QPen(QColor(255, 255, 255, 200), 4.2);
    if (edge.style() != Qt::NoPen && pen.style() != Qt::NoPen) {
        edge.setJoinStyle(Qt::RoundJoin);
        p.setPen(edge);
        for (const QPolygonF &run : runs)
            p.drawPolyline(run);
    }
    p.setPen(pen);
    for (const QPolygonF &run : runs)
        p.drawPolyline(run);
    p.restore();
}

void MeshProfilePlotWidget::paintCellBoundaryDots(QPainter &p) const
{
    if (m_options && !m_options->showCellBoundaries())
        return;
    if (m_profile.crossings.isEmpty())
        return;
    const QColor color = m_options ? m_options->cellBoundaryColor() : QColor(0xD9, 0x53, 0x1E);
    const QRectF r = plotRect();
    p.save();
    p.setPen(QPen(color.darker(120), 0.8));
    p.setBrush(color);
    constexpr double kR = 3.0;
    for (const auto &c : m_profile.crossings) {
        const QPointF px = dataToPixel(c.chainage, c.ground);
        if (px.x() < r.left() - kR || px.x() > r.right() + kR || px.y() < r.top() - kR ||
            px.y() > r.bottom() + kR)
            continue; // outside the (possibly zoomed) view
        p.drawEllipse(px, kR, kR);
    }
    p.restore();
}

void MeshProfilePlotWidget::paintCursor(QPainter &p) const
{
    if (!m_hasCursor || m_profile.samples.isEmpty())
        return;
    // One line: distance · ground · water surface (or dry) · water table and its depth.
    const QString unit = ProfileStationCursor::unitOf(m_yLabel);
    const QString suffix = unit.isEmpty() ? QString() : QLatin1Char(' ') + unit;
    const auto elev = [&](double v) { return QLocale().toString(v, 'f', 2) + suffix; };
    const double length = m_profile.samples.last().chainage;
    QStringList parts;
    parts << QLocale().toString(m_cursorChainage, 'f', length < 100.0 ? 1 : 0) + suffix;
    double ground = 0.0, wse = 0.0;
    double handleY = std::numeric_limits<double>::quiet_NaN();
    if (sampleAtChainage(m_cursorChainage, ground, wse)) {
        handleY = dataToPixel(0.0, ground).y();
        parts << tr("Ground %1").arg(elev(ground));
        if (m_profile.hasResults)
            parts << (wse > ground + kDry ? tr("Water surface %1").arg(elev(wse)) : tr("Dry"));
    }
    if (m_gwStyle && m_gwStyle->showTable()) {
        const double table = GroundwaterSection::tableAt(m_gwDrawn, m_cursorChainage);
        if (std::isfinite(table)) {
            const double down = std::isfinite(handleY) ? std::max(ground - table, 0.0)
                                                       : std::numeric_limits<double>::quiet_NaN();
            parts << (std::isfinite(down)
                          ? tr("Water table %1, %2 down").arg(elev(table), elev(down))
                          : tr("Water table %1").arg(elev(table)));
        }
    }
    ProfileStationCursor::paint(p, plotRect(), dataToPixel(m_cursorChainage, 0.0).x(), handleY,
                                parts.join(QStringLiteral("  \u00B7  ")), 8.0,
                                ProfileStationCursor::styleOf(m_options.data()), m_legendRect);
}

void MeshProfilePlotWidget::paintLegend(QPainter &p) const
{
    m_legendRect = QRectF();
    if (m_options && !m_options->legendVisible())
        return;

    struct Row {
        QString text;
        bool hasFill;
        bool hasLine;
        QBrush fill;
        QPen pen;
    };
    QVector<Row> rows;
    rows.push_back({tr("Ground"), true, true,
                    m_options ? m_options->soilFill() : QBrush(QColor(0xC6, 0xA9, 0x7A, 160)),
                    m_options ? m_options->groundLinePen() : QPen(QColor(0x6B, 0x52, 0x2E), 1.6)});
    if (m_profile.hasResults) {
        if (!m_options || m_options->showDepthFill())
            rows.push_back(
                {tr("Depth (current)"), true, false,
                 m_options ? m_options->depthFillBrush() : QBrush(QColor(0x55, 0xA8, 0xE6, 120)),
                 QPen(Qt::NoPen)});
        if (!m_options || m_options->showWseLine())
            rows.push_back(
                {tr("Water surface"), false, true, QBrush(Qt::NoBrush),
                 m_options ? m_options->wseLinePen() : QPen(QColor(0x1F, 0x6F, 0xB7), 2.0)});
        if (!m_options || m_options->showMaxEnvelopeLine() || m_options->showMaxEnvelopeFill())
            rows.push_back(
                {tr("Max depth"), (!m_options || m_options->showMaxEnvelopeFill()),
                 (!m_options || m_options->showMaxEnvelopeLine()),
                 m_options ? m_options->maxEnvelopeBrush() : QBrush(QColor(0x55, 0xA8, 0xE6, 60)),
                 m_options ? m_options->maxEnvelopePen()
                           : QPen(QColor(0x1F, 0x6F, 0xB7), 1.4, Qt::DashLine)});
    }
    for (const auto &series : m_profile.series) {
        if (!series.definition.visible ||
            series.definition.role != ProfileSection::SeriesRole::Elevation)
            continue;
        QPen pen = series.definition.pen;
        QColor color = pen.color();
        color.setAlphaF(color.alphaF() * series.definition.opacity);
        pen.setColor(color);
        const QString units = series.unitsKnown ? series.units : tr("units unknown");
        const QString timing = ProfileSection::effectiveTimeLabel(series);
        const QString label =
            QStringLiteral("%1 [%2] — %3").arg(series.definition.label, units, timing);
        rows.push_back({label, false, true, QBrush(Qt::NoBrush), pen});
    }
    if (m_gwStyle && m_gwStyle->showTable() && hasGroundwater())
        rows.push_back({tr("Water table"), false, true, QBrush(Qt::NoBrush),
                        GroundwaterSection::tablePen(*m_gwStyle)});
    if (rows.isEmpty())
        return;

    const QRectF r = plotRect();
    const QFont legendFont = m_options ? m_options->legendFont() : p.font();
    const QFontMetricsF fm(legendFont);
    p.save();
    p.setFont(legendFont);
    const qreal swatchW = 40, padX = 8, padY = 6;
    const qreal rowH = fm.height() + 2;
    qreal maxTextW = 0;
    for (const Row &row : rows)
        maxTextW = std::max(maxTextW, fm.horizontalAdvance(row.text));
    const qreal boxW = swatchW + 6 + maxTextW + padX * 2;
    const qreal boxH = rows.size() * rowH + padY * 2;

    using LP = MeshProfilePlotOptions::LegendPosition;
    LP pos = m_options ? m_options->legendPosition() : LP::TopRight;
    qreal bx = r.right() - boxW - 10;
    qreal by = r.top() + 10;
    if (pos == LP::TopLeft || pos == LP::BottomLeft)
        bx = r.left() + 10;
    if (pos == LP::BottomLeft || pos == LP::BottomRight)
        by = r.bottom() - boxH - 10;
    if (m_options) {
        bx += m_options->legendOffset().x();
        by += m_options->legendOffset().y();
    }
    const QRectF box(bx, by, boxW, boxH);
    m_legendRect = box;

    const double opacity = m_options ? m_options->legendOpacity() : 0.86;
    const int alpha = std::clamp(int(opacity * 255 + 0.5), 0, 255);
    p.setPen(QPen(QColor(0x80, 0x80, 0x80, std::min(255, alpha + 30)), 1.0));
    p.setBrush(QColor(0xFF, 0xFF, 0xFF, alpha));
    p.drawRoundedRect(box, 4, 4);

    qreal y = box.top() + padY;
    for (const Row &row : rows) {
        const qreal cy = y + rowH / 2.0;
        const QRectF swatchRect(box.left() + padX, cy - (rowH - 4) / 2.0, swatchW, rowH - 4);
        if (row.hasFill) {
            p.setPen(Qt::NoPen);
            p.setBrush(row.fill);
            p.drawRect(swatchRect);
        }
        if (row.hasLine) {
            p.setBrush(Qt::NoBrush);
            p.setPen(row.pen);
            p.drawLine(QPointF(swatchRect.left(), cy), QPointF(swatchRect.right(), cy));
        }
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(0x80, 0x80, 0x80, 120), 0.6));
        p.drawRect(swatchRect);
        p.setPen(QColor(0x20, 0x20, 0x20));
        p.drawText(QPointF(swatchRect.right() + 6, cy + fm.ascent() / 2.0 - 1), row.text);
        y += rowH;
    }
    p.restore();
}

void MeshProfilePlotWidget::paintTimeLabel(QPainter &p) const
{
    m_timeLabelRect = QRectF();
    if (!m_currentDateTime.isValid())
        return;
    if (m_options && !m_options->showTimeLabel())
        return;

    const QString fmt =
        m_options ? m_options->timeLabelFormat() : QStringLiteral("dd-MMM-yyyy HH:mm:ss");
    const QString text = m_currentDateTime.toString(fmt);
    if (text.isEmpty())
        return;

    const QFont font = m_options ? m_options->timeLabelFont() : p.font();
    const QColor color = m_options ? m_options->timeLabelColor() : QColor(0x10, 0x10, 0x10);
    const QFontMetricsF fm(font);
    constexpr qreal kPad = 6.0, kEdge = 8.0;
    const qreal boxW = fm.horizontalAdvance(text) + 2 * kPad;
    const qreal boxH = fm.height() + 2 * kPad;

    using TP = MeshProfilePlotOptions::TimeLabelPosition;
    TP pos = m_options ? m_options->timeLabelPosition() : TP::TimeTopLeft;
    const QRectF r = plotRect();
    qreal bx = r.right() - boxW - kEdge;
    qreal by = r.top() + kEdge;
    if (pos == TP::TimeTopLeft || pos == TP::TimeBottomLeft)
        bx = r.left() + kEdge;
    if (pos == TP::TimeBottomLeft || pos == TP::TimeBottomRight)
        by = r.bottom() - boxH - kEdge;
    if (m_options) {
        bx += m_options->timeLabelOffset().x();
        by += m_options->timeLabelOffset().y();
    }

    const QRectF box(bx, by, boxW, boxH);
    m_timeLabelRect = box;
    p.save();
    p.setFont(font);
    p.setPen(QPen(QColor(0x80, 0x80, 0x80, 130), 0.8));
    p.setBrush(QColor(0xFF, 0xFF, 0xFF, 200));
    p.drawRoundedRect(box, 3, 3);
    p.setPen(color);
    p.drawText(box, Qt::AlignCenter, text);
    p.restore();
}
