/**
 * @file      resultdeltasoverlay.h
 * @brief     Result deltas on the map (G11): nodes and links colored by how a run changed.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * A view of a ResultDeltaModel painted over the map, as the change overlay of screen 01: each
 * object in both runs is drawn on a diverging ramp centered on zero (red where the value rose,
 * blue where it fell, grey where it did not change), over a dark casing so light colors read on
 * any basemap. The legend sits where the change legend does, at the bottom left.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef RESULTDELTASOVERLAY_H
#define RESULTDELTASOVERLAY_H

#include "history/resultdeltamodel.h"
#include "map/mapoverlay.h"

#include <QColor>
#include <QPointer>
#include <QPolygonF>
#include <QSizeF>
#include <QVector>

#include <functional>

class ResultDeltasOverlay final : public MapOverlay
{
public:
    /// One object as drawn, in scene coordinates.
    struct Shape {
        QString id;
        QPolygonF scene; ///< One point for a node, a line for a link.
        double change = 0.0;
    };
    /// An object's place in model coordinates; empty when it has none.
    using Geometry = std::function<QPolygonF(const QString &kind, const QString &id)>;

    explicit ResultDeltasOverlay(openswmmvis::history::ResultDeltaModel *model = nullptr);

    void setModel(openswmmvis::history::ResultDeltaModel *model);
    openswmmvis::history::ResultDeltaModel *model() const { return mModel; }
    void setGeometry(Geometry geometry) { mGeometry = std::move(geometry); }
    /// Model coordinates to scene coordinates (x, -y of the canvas CRS); identity by default.
    void setModelToScene(std::function<QPointF(const QPointF &)> toScene);
    /// The view's size in pixels, for the legend's corner.
    void setViewSize(std::function<QSizeF()> size) { mViewSize = std::move(size); }
    /// Whether the map's scale bar is in the bottom-left corner: the legend then takes the
    /// bottom-right one (the design has the legend at the left and the scale at the right).
    void setScaleBarAtLeft(std::function<bool()> atLeft) { mScaleBarAtLeft = std::move(atLeft); }

    void setVisible(bool visible) { mVisible = visible; }
    bool isVisible() const { return mVisible; }

    /// Re-read the model and the geometry: call after either changes.
    void rebuild();
    const QVector<Shape> &shapes() const { return mShapes; }

    /// The color of a change: red for a rise, blue for a fall, grey for none.
    QColor colorFor(double change) const;

    void paintOverlay(QPainter &p, const SceneToPixel &toPixel) const override;

private:
    void paintLegend(QPainter &p) const;

    QPointer<openswmmvis::history::ResultDeltaModel> mModel;
    Geometry mGeometry;
    std::function<QPointF(const QPointF &)> mToScene;
    std::function<QSizeF()> mViewSize;
    std::function<bool()> mScaleBarAtLeft;
    QVector<Shape> mShapes;
    bool mVisible = true;
};

#endif // RESULTDELTASOVERLAY_H
