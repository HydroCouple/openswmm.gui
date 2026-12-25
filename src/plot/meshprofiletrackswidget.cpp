/**
 * @file      meshprofiletrackswidget.cpp
 * @brief     Mesh Profile Tracks Widget implementation.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "plot/meshprofiletrackswidget.h"
#include "plot/profilesectionpresentation.h"
#include <QAccessible>
#include <utility>
#include <QKeyEvent>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <limits>

using namespace ProfileSection;
using openswmmvis::io::Mesh2DValueStatus;
using openswmmvis::io::Mesh2DResultVariable;
namespace
{
/**
 * @brief Translate the explicit scientific sample availability status.
 * @param[in] status Valid/Missing/Waterless/NotApplicable value.
 * @return Matching translated label, falling back to Missing for unknown values.
 */
QString statusText(Mesh2DValueStatus status)
{
    switch (status) {
    case Mesh2DValueStatus::Valid:
        return QObject::tr("Valid");
    case Mesh2DValueStatus::Missing:
        return QObject::tr("Missing");
    case Mesh2DValueStatus::Waterless:
        return QObject::tr("Waterless");
    case Mesh2DValueStatus::NotApplicable:
        return QObject::tr("Not applicable");
    }
    return QObject::tr("Missing");
}
/**
 * @brief Resolve one series's unit text without inferring unknown units.
 * @param[in] s Sampled series metadata.
 * @return Stored units when unitsKnown, otherwise translated units unknown.
 */
QString units(const SampledSeries &s)
{
    return s.unitsKnown ? s.units : QObject::tr("units unknown");
}
/**
 * @brief Decide whether a point can be drawn/exported as a numeric table value here.
 * @param[in] p Sample point.
 * @return True only for Valid status and finite value; finite Waterless/NotApplicable values are excluded.
 */
bool valid(const SeriesPoint &p)
{
    return p.status == Mesh2DValueStatus::Valid && std::isfinite(p.value);
}
// The mock's track: 4 px apart, a 16 px header, then a 52 px box.
constexpr int kTrackTop = 4;
constexpr int kTrackHeight = 72;
constexpr int kHeaderHeight = 16;
constexpr int kBoxHeight = 52;
constexpr int kEmptyHeight = 36;
constexpr double kRemoveWidth = 68, kRemoveHeight = 26;
QColor mix(const QColor &a, const QColor &b, double t)
{
    return QColor::fromRgbF(float(a.redF() + (b.redF() - a.redF()) * t),
                            float(a.greenF() + (b.greenF() - a.greenF()) * t),
                            float(a.blueF() + (b.blueF() - a.blueF()) * t));
}
/*! \brief What the series' value is: now, a maximum or an attribute. */
QString timingText(const SampledSeries &s)
{
    using T = Mesh2DResultVariable::Temporal;
    switch (s.descriptor.temporal) {
    case T::Envelope:
        return QObject::tr("maximum");
    case T::Static:
        return QObject::tr("attribute");
    default:
        return QObject::tr("at the current time");
    }
}
bool isStatic(const SampledSeries &s)
{
    return s.descriptor.temporal == Mesh2DResultVariable::Temporal::Static;
}
/*! \brief The series' value at \p chainage: between its neighbours, or its cell's for an
 *         attribute; NaN off the drawn values. */
double valueAt(const SampledSeries &s, double chainage)
{
    const auto &pts = s.points;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    if (pts.isEmpty() || !std::isfinite(chainage))
        return nan;
    int after = 0;
    while (after < pts.size() && pts[after].chainage < chainage)
        ++after;
    if (isStatic(s)) {
        // The step whose cell holds the chainage: the nearer station's.
        int best = -1;
        double gap = std::numeric_limits<double>::infinity();
        for (int i : {after - 1, after})
            if (i >= 0 && i < pts.size() && std::abs(pts[i].chainage - chainage) < gap) {
                gap = std::abs(pts[i].chainage - chainage);
                best = i;
            }
        return best >= 0 && valid(pts[best]) ? pts[best].value : nan;
    }
    if (after < pts.size() && pts[after].chainage == chainage)
        return valid(pts[after]) ? pts[after].value : nan;
    if (after <= 0 || after >= pts.size())
        return nan;
    const SeriesPoint &a = pts[after - 1], &b = pts[after];
    if (!valid(a) || !valid(b) || b.breakBefore || !(b.chainage > a.chainage))
        return nan;
    const double t = (chainage - a.chainage) / (b.chainage - a.chainage);
    return a.value + t * (b.value - a.value);
}
}
void MeshProfileSamplesModel::setSection(const Section &section, const Definition &definition)
{
    beginResetModel();
    m_section = section;
    m_definition = definition;
    m_rows.clear();
    m_section.series = builtInSeries(section, definition) + section.series;
    for (int s = 0; s < m_section.series.size(); ++s)
        for (int p = 0; p < m_section.series[s].points.size(); ++p)
            m_rows.append({s, p});
    endResetModel();
}
int MeshProfileSamplesModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_rows.size();
}
int MeshProfileSamplesModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : 10;
}
QVariant MeshProfileSamplesModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size())
        return {};
    const auto row = m_rows[index.row()];
    const auto &s = m_section.series[row.first];
    const auto &point = s.points[row.second];
    if (role == Qt::UserRole)
        return point.chainage;
    if (role == Qt::ToolTipRole || role == Qt::AccessibleDescriptionRole)
        return accessibleSeriesSummary(s);
    if (role == Qt::EditRole) {
        switch (index.column()) {
        case 1:
            return point.chainage;
        case 2:
            return point.scenePt.x();
        case 3:
            return -point.scenePt.y();
        case 4:
            return valid(point) ? QVariant(point.value) : QVariant();
        case 7:
            return s.requestedTime;
        case 8:
            return s.effectiveTime;
        default:
            return data(index, Qt::DisplayRole);
        }
    }
    if (role != Qt::DisplayRole && role != Qt::AccessibleTextRole)
        return {};
    switch (index.column()) {
    case 0:
        return s.definition.label.isEmpty() ? s.descriptor.label : s.definition.label;
    case 1:
        return QString::number(point.chainage, 'g', 12);
    case 2:
        return QString::number(point.scenePt.x(), 'g', 12);
    case 3:
        return QString::number(-point.scenePt.y(), 'g', 12);
    case 4:
        return valid(point) ? QString::number(point.value, 'g', 12) : QStringLiteral("—");
    case 5:
        return units(s);
    case 6:
        return statusText(point.status);
    case 7:
        return s.requestedTime.isValid() ? s.requestedTime.toString(Qt::ISODate)
                                         : tr("Not specified");
    case 8:
        return effectiveTimeLabel(s);
    case 9:
        return s.sourcePath.isEmpty() ? s.definition.sourceId : s.sourcePath;
    }
    return {};
}
QVariant MeshProfileSamplesModel::headerData(int section, Qt::Orientation orientation,
                                             int role) const
{
    if (role != Qt::DisplayRole && role != Qt::AccessibleTextRole)
        return {};
    if (orientation == Qt::Vertical)
        return section + 1;
    const QStringList headers{
        tr("Series"),         tr("Distance [%1]").arg(m_definition.horizontalUnits),
        tr("Map X"),          tr("Map Y"),
        tr("Value"),          tr("Units"),
        tr("Status"),         tr("Requested time"),
        tr("Effective time"), tr("Source")};
    return section >= 0 && section < headers.size() ? headers[section] : QVariant();
}
MeshProfileTracksWidget::MeshProfileTracksWidget(QWidget *parent) : QWidget(parent)
{
    setFocusPolicy(Qt::StrongFocus);
    setAccessibleName(tr("Scalar profile tracks"));
    setToolTip(
        tr("Each quantity retains its own units. Left and Right move the shared station cursor."));
    refreshAccessibleDescription();
    setMouseTracking(true);
    setMinimumHeight(kTrackTop + kEmptyHeight);
}
QSize MeshProfileTracksWidget::sizeHint() const
{
    return QSize(400, minimumHeight());
}
int MeshProfileTracksWidget::trackCount() const
{
    int count = 0;
    for (const auto &s : m_section.series)
        if (s.definition.visible && s.definition.role == SeriesRole::Scalar)
            ++count;
    return count;
}
void MeshProfileTracksWidget::setSection(const Section &section)
{
    m_section = section;
    if (!section.samples.isEmpty()) {
        m_xMin = section.samples.front().chainage;
        m_xMax = section.samples.back().chainage;
    }
    if (!(m_xMax > m_xMin))
        m_xMax = m_xMin + 1;
    refreshAccessibleDescription();
    const int count = trackCount();
    setMinimumHeight(count ? kTrackTop + count * kTrackHeight + 6 : kTrackTop + kEmptyHeight);
    m_hoverRemove = -1;
    update();
}
void MeshProfileTracksWidget::refreshAccessibleDescription()
{
    QStringList names;
    if (m_cursor >= 0)
        names.append(tr("Station %1.").arg(m_cursor, 0, 'g', 12));
    names.append(tr(
        "Left and Right move between section stations. Home and End move to the first and last station."));
    for (const auto &s : m_section.series)
        if (s.definition.visible && s.definition.role == SeriesRole::Scalar)
            names.append(accessibleSeriesSummary(s));
    setAccessibleDescription(names.join(QStringLiteral("; ")));
}
void MeshProfileTracksWidget::setViewRange(const QRectF &range)
{
    if (!std::isfinite(range.left()) || !std::isfinite(range.right()) || range.width() <= 0)
        return;
    m_xMin = range.left();
    m_xMax = range.right();
    update();
}
void MeshProfileTracksWidget::setCursorChainage(double chainage)
{
    if (!std::isfinite(chainage))
        return;
    m_cursor = chainage;
    refreshAccessibleDescription();
    QAccessibleValueChangeEvent event(this, chainage);
    QAccessible::updateAccessibility(&event);
    update();
}
void MeshProfileTracksWidget::setLeftMargin(int px)
{
    if (px <= 0 || px == m_marginLeft)
        return;
    m_marginLeft = px;
    update();
}
void MeshProfileTracksWidget::setRightMargin(int px)
{
    if (px <= 0 || px == m_marginRight)
        return;
    m_marginRight = px;
    update();
}
QVector<const SampledSeries *> MeshProfileTracksWidget::tracks() const
{
    QVector<const SampledSeries *> out;
    for (const auto &s : m_section.series)
        if (s.definition.visible && s.definition.role == SeriesRole::Scalar)
            out.append(&s);
    return out;
}
double MeshProfileTracksWidget::trackHeight() const
{
    const int count = trackCount();
    if (count <= 0)
        return kTrackHeight;
    return std::max<double>(kTrackHeight, double(height() - kTrackTop - 6) / count);
}
QRectF MeshProfileTracksWidget::trackBox(int i) const
{
    const double rowHeight = trackHeight();
    const double top = kTrackTop + i * rowHeight + kHeaderHeight;
    return QRectF(m_marginLeft, top, std::max(1, width() - m_marginLeft - m_marginRight),
                  rowHeight - (kTrackHeight - kBoxHeight));
}
QString MeshProfileTracksWidget::seriesAt(const QPointF &pos) const
{
    const auto list = tracks();
    const double rowHeight = trackHeight();
    for (int i = 0; i < list.size(); ++i) {
        const double top = kTrackTop + i * rowHeight;
        if (pos.y() >= top && pos.y() < top + rowHeight && pos.x() >= 0 && pos.x() < width())
            return list[i]->definition.id;
    }
    return {};
}
QRectF MeshProfileTracksWidget::removeButton(int i) const
{
    const QRectF box = trackBox(i);
    // The mock's place: the right gutter, beside the box; a narrow gutter puts it in the header.
    if (m_marginRight >= kRemoveWidth + 18)
        return QRectF(box.right() + 12, box.top() + 12, kRemoveWidth, kRemoveHeight);
    return QRectF(box.right() - kRemoveWidth + 10, box.top() - kHeaderHeight - 2, kRemoveWidth - 10,
                  kHeaderHeight + 1);
}
int MeshProfileTracksWidget::removeAt(const QPointF &pos) const
{
    const int count = int(tracks().size());
    for (int i = 0; i < count; ++i)
        if (removeButton(i).contains(pos))
            return i;
    return -1;
}
void MeshProfileTracksWidget::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QPalette pal = palette();
    const QColor base = pal.color(QPalette::Base), text = pal.color(QPalette::Text);
    const QColor muted = mix(text, base, 0.30);   // #57606a on white
    const QColor outline = mix(text, base, 0.75); // #c9c9c5
    const QColor control = mix(text, base, 0.70); // #b9b9b4
    painter.fillRect(rect(), pal.window());
    QFont small = font();
    small.setPixelSize(11);
    QFont tiny = font();
    tiny.setPixelSize(10);
    QFont bold = small;
    bold.setWeight(QFont::DemiBold);
    const auto list = tracks();
    if (list.isEmpty()) {
        painter.setFont(font());
        painter.setPen(muted);
        painter.drawText(QRectF(m_marginLeft, kTrackTop + 10, width() - m_marginLeft - 8, 20),
                         Qt::AlignLeft | Qt::AlignVCenter,
                         tr("No scalar tracks yet. Use Add scalar to plot any result or attribute "
                            "along this section."));
        return;
    }
    const bool cursorShown = m_cursor >= m_xMin && m_cursor <= m_xMax;
    for (int i = 0; i < list.size(); ++i) {
        const SampledSeries &s = *list[i];
        const QRectF box = trackBox(i);
        const double head = box.top() - kHeaderHeight;
        const QColor color = s.definition.pen.color();
        const QString unitText = units(s);
        const bool ratio = unitText == QStringLiteral("\u2013") || unitText == QStringLiteral("-");

        // The data's range, padded as the mock pads it (a nonnegative quantity keeps 0).
        double low = std::numeric_limits<double>::infinity(), high = -low;
        for (const auto &point : s.points)
            if (valid(point)) {
                low = std::min(low, point.value);
                high = std::max(high, point.value);
            }
        const bool any = std::isfinite(low) && std::isfinite(high);
        const int decimals = any ? (std::abs(high) < 1 ? 3 : std::abs(high) < 100 ? 2 : 0) : 2;
        if (any) {
            if (s.definition.customRange) {
                low = s.definition.minimum;
                high = s.definition.maximum;
            } else {
                double pad = (high - low) * 0.12;
                if (!(pad > 0))
                    pad = std::abs(high) * 0.1;
                if (!(pad > 0))
                    pad = 1;
                low = low >= 0 ? std::max(0.0, low - pad) : low - pad;
                high += pad;
            }
            if (!(high > low))
                high = low + 1;
        }

        // Header: a dot, "Label (units)", the timing; the value at the marker on the right.
        const QRectF remove = removeButton(i);
        const bool removeInHeader = remove.top() < box.top();
        const double rightEdge = removeInHeader ? remove.left() - 10 : box.right();
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawEllipse(QPointF(m_marginLeft + 4.5, head + kHeaderHeight / 2.0), 4.5, 4.5);
        double x = m_marginLeft + 15;
        painter.setFont(bold);
        painter.setPen(text);
        const QString title = QStringLiteral("%1 (%2)").arg(s.definition.label, unitText);
        const double titleWidth = painter.fontMetrics().horizontalAdvance(title);
        painter.drawText(QRectF(x, head, titleWidth + 2, kHeaderHeight),
                         Qt::AlignLeft | Qt::AlignVCenter, title);
        x += titleWidth + 6;
        painter.setFont(small);
        painter.setPen(muted);
        const QString timing = timingText(s);
        painter.drawText(QRectF(x, head, painter.fontMetrics().horizontalAdvance(timing) + 2,
                                kHeaderHeight),
                         Qt::AlignLeft | Qt::AlignVCenter, timing);
        if (cursorShown && s.error.isEmpty()) {
            const double v = valueAt(s, m_cursor);
            const QString value =
                std::isfinite(v)
                    ? QLocale().toString(v, 'f', decimals) + (ratio ? QString() : QStringLiteral(" ") + unitText)
                    : QStringLiteral("\u2014");
            painter.setFont(bold);
            painter.setPen(text);
            const double valueWidth = painter.fontMetrics().horizontalAdvance(value);
            painter.drawText(QRectF(rightEdge - valueWidth - 1, head, valueWidth + 2, kHeaderHeight),
                             Qt::AlignRight | Qt::AlignVCenter, value);
            painter.setFont(small);
            const QString lead = tr("At the marker: ");
            const double leadWidth = painter.fontMetrics().horizontalAdvance(lead);
            painter.drawText(QRectF(rightEdge - valueWidth - leadWidth - 1, head, leadWidth,
                                    kHeaderHeight),
                             Qt::AlignRight | Qt::AlignVCenter, lead);
        }

        // The box, and its range in the left gutter.
        painter.setPen(QPen(outline, 1));
        painter.setBrush(base);
        painter.drawRect(box.adjusted(0.5, 0.5, -0.5, -0.5));
        if (!s.error.isEmpty() || !any) {
            painter.setFont(small);
            painter.setPen(muted);
            painter.drawText(box.adjusted(6, 2, -6, -2), Qt::AlignCenter | Qt::TextWordWrap,
                             s.error.isEmpty() ? tr("No valid values") : s.error);
        } else {
            painter.setFont(tiny);
            painter.setPen(muted);
            painter.drawText(QRectF(0, box.top(), m_marginLeft - 7, 14),
                             Qt::AlignRight | Qt::AlignTop, QLocale().toString(high, 'f', decimals));
            painter.drawText(QRectF(0, box.bottom() - 14, m_marginLeft - 7, 14),
                             Qt::AlignRight | Qt::AlignBottom, QLocale().toString(low, 'f', decimals));
            const auto px = [&](double chainage) {
                return box.left() + (chainage - m_xMin) / (m_xMax - m_xMin) * box.width();
            };
            const auto py = [&](double value) {
                return box.bottom() - (value - low) / (high - low) * box.height();
            };
            QPainterPath path;
            const auto &pts = s.points;
            if (isStatic(s)) {
                // One step per cell: each station's value held to the midpoints either side.
                bool active = false;
                for (int k = 0; k < pts.size(); ++k) {
                    if (!valid(pts[k])) {
                        active = false;
                        continue;
                    }
                    const bool joined = active && !pts[k].breakBefore;
                    const double from = k > 0 && joined
                                            ? 0.5 * (pts[k - 1].chainage + pts[k].chainage)
                                            : pts[k].chainage;
                    const bool nextJoined = k + 1 < pts.size() && valid(pts[k + 1]) &&
                                            !pts[k + 1].breakBefore;
                    const double to = nextJoined ? 0.5 * (pts[k].chainage + pts[k + 1].chainage)
                                                 : pts[k].chainage;
                    if (joined)
                        path.lineTo(px(from), py(pts[k].value));
                    else
                        path.moveTo(px(from), py(pts[k].value));
                    path.lineTo(px(to), py(pts[k].value));
                    active = true;
                }
            } else {
                bool active = false;
                for (const auto &point : pts) {
                    if (!valid(point)) {
                        active = false;
                        continue;
                    }
                    const QPointF at(px(point.chainage), py(point.value));
                    if (!active || point.breakBefore)
                        path.moveTo(at);
                    else
                        path.lineTo(at);
                    active = true;
                }
            }
            painter.save();
            painter.setClipRect(box);
            painter.setOpacity(s.definition.opacity);
            QPen pen(color, std::max(1.8, s.definition.pen.widthF()));
            pen.setJoinStyle(Qt::RoundJoin);
            pen.setCapStyle(Qt::RoundCap);
            pen.setStyle(s.definition.pen.style());
            painter.setPen(pen);
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(path);
            painter.restore();
        }
        if (cursorShown) {
            const double cx = box.left() + (m_cursor - m_xMin) / (m_xMax - m_xMin) * box.width();
            painter.setPen(QPen(QColor(0xD9, 0x58, 0x0D), 1.5));
            painter.drawLine(QPointF(cx, box.top() + 1), QPointF(cx, box.bottom() - 1));
        }

        // Remove.
        painter.setFont(removeInHeader ? small : font());
        painter.setPen(QPen(m_hoverRemove == i ? text : control, 1));
        painter.setBrush(m_hoverRemove == i ? mix(text, base, 0.94) : base);
        painter.drawRoundedRect(remove.adjusted(0.5, 0.5, -0.5, -0.5), 5, 5);
        painter.setPen(text);
        painter.drawText(remove, Qt::AlignCenter, tr("Remove"));
    }
}
void MeshProfileTracksWidget::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::MiddleButton) { // pan, as on the elevation plot
        m_panActive = true;
        m_lastPanX = event->position().x();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton) {
        const int remove = removeAt(event->position());
        if (remove >= 0) {
            const auto list = tracks();
            if (remove < list.size())
                emit removeRequested(list[remove]->definition.id);
            event->accept();
            return;
        }
        m_pressSeries = seriesAt(event->position());
        m_pressSeriesPos = event->position();
        const double fraction = std::clamp((event->position().x() - m_marginLeft) /
                                               std::max(1, width() - m_marginLeft - m_marginRight),
                                           0., 1.);
        setCursorChainage(m_xMin + fraction * (m_xMax - m_xMin));
        emit cursorChainageChanged(m_cursor);
        event->accept();
    } else
        QWidget::mousePressEvent(event);
}
void MeshProfileTracksWidget::mouseMoveEvent(QMouseEvent *event)
{
    if (m_panActive) {
        const double boxWidth = std::max(1, width() - m_marginLeft - m_marginRight);
        const double shift = -(event->position().x() - m_lastPanX) / boxWidth * (m_xMax - m_xMin);
        m_lastPanX = event->position().x();
        m_xMin += shift;
        m_xMax += shift;
        update();
        emit viewRangeRequested(m_xMin, m_xMax);
        event->accept();
        return;
    }
    const int hover = removeAt(event->position());
    if (hover != m_hoverRemove) {
        m_hoverRemove = hover;
        setCursor(hover >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
    QWidget::mouseMoveEvent(event);
}
void MeshProfileTracksWidget::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && !m_pressSeries.isEmpty()) {
        const QString clicked = std::exchange(m_pressSeries, QString());
        if ((event->position() - m_pressSeriesPos).manhattanLength() <= 4)
            emit trackClicked(clicked);
    }
    if (event->button() == Qt::MiddleButton && m_panActive) {
        m_panActive = false;
        unsetCursor();
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}
void MeshProfileTracksWidget::wheelEvent(QWheelEvent *event)
{
    const double steps = event->angleDelta().y() / 120.0;
    if (steps == 0.0) {
        QWidget::wheelEvent(event);
        return;
    }
    const double factor = std::pow(0.85, steps); // below one zooms in, as on the elevation plot
    const double boxWidth = std::max(1, width() - m_marginLeft - m_marginRight);
    const double fraction = std::clamp((event->position().x() - m_marginLeft) / boxWidth, 0., 1.);
    const double anchor = m_xMin + fraction * (m_xMax - m_xMin);
    const double span = (m_xMax - m_xMin) * factor;
    m_xMin = anchor - fraction * span;
    m_xMax = m_xMin + span;
    update();
    emit viewRangeRequested(m_xMin, m_xMax);
    event->accept();
}
void MeshProfileTracksWidget::leaveEvent(QEvent *event)
{
    if (m_hoverRemove >= 0) {
        m_hoverRemove = -1;
        unsetCursor();
        update();
    }
    QWidget::leaveEvent(event);
}
void MeshProfileTracksWidget::keyPressEvent(QKeyEvent *event)
{
    QVector<double> stations;
    for (const auto &s : m_section.series)
        for (const auto &point : s.points)
            stations.append(point.chainage);
    std::sort(stations.begin(), stations.end());
    stations.erase(std::unique(stations.begin(), stations.end()), stations.end());
    if (stations.isEmpty()) {
        QWidget::keyPressEvent(event);
        return;
    }
    if (event->key() == Qt::Key_Home)
        m_cursor = stations.front();
    else if (event->key() == Qt::Key_End)
        m_cursor = stations.back();
    else if (event->key() == Qt::Key_Right) {
        auto it = std::upper_bound(stations.begin(), stations.end(), m_cursor);
        m_cursor = it == stations.end() ? stations.back() : *it;
    } else if (event->key() == Qt::Key_Left) {
        auto it = std::lower_bound(stations.begin(), stations.end(), m_cursor);
        m_cursor = it == stations.begin() ? stations.front() : *--it;
    } else {
        QWidget::keyPressEvent(event);
        return;
    }
    setCursorChainage(m_cursor);
    emit cursorChainageChanged(m_cursor);
    event->accept();
}
