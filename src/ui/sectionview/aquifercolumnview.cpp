/**
 * @file      aquifercolumnview.cpp
 * @brief     A soil column drawn to scale whose water table and base can be dragged.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/sectionview/aquifercolumnview.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"
#include "ui/widgets/overlaychrome.h"
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <algorithm>
#include <cmath>

namespace openswmmvis::sectionview
{
namespace
{
// The approved drawing: 372 x 165 with the soil block from 46 to 196 and the scale left of it.
constexpr double kTop = 10, kBottom = 7; // room for half a label above the ground and below 0
constexpr double kLeft = 46, kAxis = 38;
constexpr double kGrab = 10; // how near a line must be pressed
constexpr int kMaxMarkedLayers = 16;
// Sand and water keep their colors in the dark theme; only the lines and the text follow it.
const QColor kSand(0xE8, 0xC9, 0x8F), kLayerLine(0x7A, 0x5A, 0x1E);
const QColor kWater(0x6A, 0xA9, 0xDB), kWaterLine(0x0F, 0x4C, 0x81);

/*! A 1-2-5 step that splits \p span into four to ten parts. */
double niceStep(double span)
{
    const double raw = span / 5, power = std::pow(10., std::floor(std::log10(raw)));
    const double unit = raw / power;
    return power * (unit < 1.5 ? 1 : unit < 3.5 ? 2 : unit < 7.5 ? 5 : 10);
}
} // namespace

AquiferColumnView::AquiferColumnView(QWidget *parent) : QWidget(parent)
{
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setAccessibleName(tr("Soil column"));
}

void AquiferColumnView::setColumn(double thickness, double water, int layers, const QString &unit)
{
    m_thickness = std::isfinite(thickness) ? std::max(thickness, 0.) : 0.;
    m_water = std::isfinite(water) ? std::clamp(water, 0., m_thickness) : 0.;
    m_layers = layers;
    m_unit = unit;
    m_drag = Handle::None;
    const double step = niceStep(std::max(m_thickness, 1e-3) * 1.25);
    m_extent = step * std::ceil(std::max(m_thickness, 1e-3) * 1.15 / step);
    setAccessibleDescription(
        tr("Thickness %1 %3, water table %2 %3 above the base. The fields below set the same "
           "values.")
            .arg(m_thickness)
            .arg(m_water)
            .arg(m_unit));
    update();
}

void AquiferColumnView::setEditable(bool editable)
{
    m_editable = editable;
    if (!editable)
        m_drag = Handle::None;
    unsetCursor();
}

double AquiferColumnView::yOfDepth(double depth) const
{
    return kTop + depth / m_extent * (height() - kTop - kBottom);
}

double AquiferColumnView::step() const
{
    return niceStep(m_extent) / 20;
}

AquiferColumnView::Handle AquiferColumnView::handleAt(double y) const
{
    if (!m_editable || m_thickness <= 0)
        return Handle::None;
    const double water = std::abs(y - yOfDepth(m_thickness - m_water));
    const double base = std::abs(y - yOfDepth(m_thickness));
    if (std::min(water, base) > kGrab)
        return Handle::None;
    // On top of each other (a dry column) the pointer's side decides: above moves the water.
    if (water == base)
        return y <= yOfDepth(m_thickness) ? Handle::WaterTable : Handle::Base;
    return water < base ? Handle::WaterTable : Handle::Base;
}

void AquiferColumnView::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const ui::OverlayColors colors = ui::OverlayColors::current();
    if (m_thickness <= 0) {
        p.setPen(colors.hint);
        p.drawText(rect(), Qt::AlignCenter | Qt::TextWordWrap,
                   tr("The cells of this zone have different thicknesses."));
        return;
    }
    const double ground = yOfDepth(0), base = yOfDepth(m_thickness);
    const double water = yOfDepth(m_thickness - m_water);
    const double right = kLeft + std::clamp((width() - kLeft) * 0.46, 70., 260.);
    // The depth scale: a tick at every step, a number at every second one, the unit at the end.
    p.setFont(ui::overlayFont(11));
    p.setPen(QPen(colors.hint, 1));
    p.drawLine(QPointF(kAxis, ground), QPointF(kAxis, yOfDepth(m_extent)));
    const double tick = niceStep(m_extent);
    const int last = int(std::floor(m_extent / tick + 1e-6));
    for (int i = 0; i <= last; ++i) {
        const double y = yOfDepth(i * tick);
        p.drawLine(QPointF(kAxis - 4, y), QPointF(kAxis, y));
        if (i == last || i % 2 == 0)
            p.drawText(QRectF(0, y - 8, kAxis - 8, 16), Qt::AlignRight | Qt::AlignVCenter,
                       i == last ? m_unit : locale().toString(i * tick, 'g', 4));
    }
    p.fillRect(QRectF(kLeft, ground, right - kLeft, water - ground), kSand);
    p.fillRect(QRectF(kLeft, water, right - kLeft, base - water), kWater);
    const int marked = std::min(m_layers, kMaxMarkedLayers);
    if (marked > 1) {
        QPen dash(kLayerLine, 1);
        dash.setDashPattern({4, 3});
        p.setPen(dash);
        for (int i = 1; i < marked; ++i) {
            const double y = ground + (water - ground) * i / marked;
            p.drawLine(QPointF(kLeft, y), QPointF(right, y));
        }
    }
    const auto line = [&](double y, const QColor &color, double width) {
        p.setPen(QPen(color, width, Qt::SolidLine, Qt::FlatCap));
        p.drawLine(QPointF(kLeft - 4, y), QPointF(right + 4, y));
    };
    line(ground, ui::ThemeManager::instance()->colors().success, 3);
    line(base, colors.text, m_drag == Handle::Base ? 4 : 3);
    line(water, kWaterLine, m_drag == Handle::WaterTable ? 3.5 : 2.5);
    if (m_editable) { // the grips
        const double middle = (kLeft + right) / 2;
        p.setPen(QPen(Qt::white, 1.5));
        p.setBrush(kWaterLine);
        p.drawEllipse(QPointF(middle, water), 6, 6);
        p.setPen(QPen(colors.raised, 1.5));
        p.setBrush(colors.text);
        p.drawRoundedRect(QRectF(middle - 8, base - 4, 16, 8), 3, 3);
    }
    // The water table's label stays clear of the ground's and the base's.
    p.setFont(ui::overlayFont(12));
    p.setPen(colors.text);
    const QFontMetrics metrics = p.fontMetrics();
    const double x = right + 12, gap = 16;
    const auto label = [&](double y, const QString &text) {
        p.drawText(QRectF(x, y - 10, width() - x, 20), Qt::AlignLeft | Qt::AlignVCenter,
                   metrics.elidedText(text, Qt::ElideRight, int(width() - x)));
    };
    const auto depth = [&](double d) { return locale().toString(d, 'g', 4) + ' ' + m_unit; };
    label(ground, tr("Ground"));
    label(base, tr("Base, %1 deep").arg(depth(m_thickness)));
    label(std::max(ground + gap, std::min(water, base - gap)),
          m_water > 0 ? tr("Water table, %1 deep").arg(depth(m_thickness - m_water))
                      : tr("Dry, no water table"));
}

void AquiferColumnView::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return;
    m_drag = handleAt(event->position().y());
    m_startThickness = m_thickness;
    m_startWater = m_water;
    if (m_drag != Handle::None)
        setFocus(Qt::MouseFocusReason); // for Esc
    update();
}

void AquiferColumnView::mouseMoveEvent(QMouseEvent *event)
{
    const double y = event->position().y();
    if (m_drag == Handle::None) {
        if (handleAt(y) != Handle::None)
            setCursor(Qt::SizeVerCursor);
        else
            unsetCursor();
        return;
    }
    const double raw = (y - kTop) / (height() - kTop - kBottom) * m_extent;
    const double depth = std::round(raw / step()) * step();
    if (m_drag == Handle::WaterTable)
        m_water = std::clamp(m_thickness - depth, 0., m_thickness);
    else
        m_thickness = std::clamp(depth, std::max(m_startWater, step()), m_extent);
    update();
    emit dragged(m_thickness, m_water);
}

void AquiferColumnView::mouseReleaseEvent(QMouseEvent *)
{
    const Handle handle = m_drag;
    m_drag = Handle::None;
    update();
    if (handle != Handle::None && (m_thickness != m_startThickness || m_water != m_startWater))
        emit edited(handle, m_thickness, m_water);
}

void AquiferColumnView::keyPressEvent(QKeyEvent *event)
{
    if (event->key() != Qt::Key_Escape || m_drag == Handle::None)
        return QWidget::keyPressEvent(event);
    m_drag = Handle::None;
    m_thickness = m_startThickness;
    m_water = m_startWater;
    update();
    emit dragged(m_thickness, m_water);
}
} // namespace openswmmvis::sectionview
