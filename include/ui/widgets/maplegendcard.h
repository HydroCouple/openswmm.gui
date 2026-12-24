/**
 * @file      maplegendcard.h
 * @brief     A map overlay's legend as a card the user can drag about the map.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The compare overlay and the result deltas overlay each have a legend (issue #26). A
 * MapLegendCard shows one over the map as a child widget of the canvas, so over the 2D and the
 * 3D views alike, as the layer legend is shown. It starts in the bottom-left corner, or the
 * bottom-right one when the scale bar is at the bottom left; dragged, it stays where it is
 * dropped, inside the map, until "Reset position" in its context menu puts it back.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef MAPLEGENDCARD_H
#define MAPLEGENDCARD_H

#include <QPointF>
#include <QRect>
#include <QWidget>

#include <functional>
#include <optional>

namespace openswmmvis::ui
{

class MapLegendCard final : public QWidget
{
    Q_OBJECT

public:
    /// The legend's size for a base font; empty when there is no legend to show.
    using Measure = std::function<QSizeF(const QFont &base)>;
    /// Paints the legend with its top-left corner at @p topLeft, in the painter's font.
    using Paint = std::function<void(QPainter &p, const QPointF &topLeft)>;

    /// @param map The widget the card floats over and stays inside: the map canvas.
    MapLegendCard(Measure measure, Paint paint, QWidget *map);

    /// Whether the map's scale bar is in the bottom-left corner: the card then starts in the
    /// bottom-right one (the design has the legend at the left and the scale at the right).
    void setScaleBarAtLeft(std::function<bool()> atLeft) { mScaleBarAtLeft = std::move(atLeft); }
    /// The part of the map the card keeps to, in the map's coordinates: all of it when unset or
    /// empty. Call refresh() when it changes.
    void setArea(std::function<QRect()> area) { mArea = std::move(area); }

    /// Where the user dropped the card: its top-left corner as a fraction of the room the map
    /// leaves it each way (0 at the left or top edge, 1 at the right or bottom one), so a card
    /// dropped in a corner stays in it as the map is resized. Empty while it sits in its corner.
    std::optional<QPointF> placement() const { return mPlacement; }
    /// Put the card where a placement says, or in its corner for none.
    void setPlacement(std::optional<QPointF> placement);

    /// Measure and place the card again, shown when there is a legend and hidden otherwise:
    /// call when what the legend shows changes.
    void refresh();

signals:
    /// The user dropped the card or put it back in its corner.
    void placementChanged();

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    /// Move to the placement, or to the corner, inside the map.
    void place();
    /// The part of the map the card keeps to.
    QRect area() const;

    Measure mMeasure;
    Paint mPaint;
    std::function<bool()> mScaleBarAtLeft;
    std::function<QRect()> mArea;
    std::optional<QPointF> mPlacement;
    std::optional<QPoint> mGrab; ///< Where the card was taken, while it is dragged.
};

} // namespace openswmmvis::ui

#endif // MAPLEGENDCARD_H
