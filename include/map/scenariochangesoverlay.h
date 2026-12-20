/**
 * @file      scenariochangesoverlay.h
 * @brief     The change overlay (screen 01, G6): the current compare drawn over the map.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * A view of the project's ChangeSetModel, painted over every layer in the 2D and 3D views
 * (MapOverlay). Each change kind has its own line style and glyph as well as its color (brief,
 * section 3), so the overlay reads in greyscale: added solid 4 px with a "+" badge; removed a
 * dashed 7/5 ghost of the base geometry with a "−" badge; modified a 12 px halo at 50 % with a
 * "~" badge; moved a dashed ring at the old spot and a dashed leader (the ghost). The selected
 * object gets a 2 px dashed accent ring; a legend sits at the bottom left.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef SCENARIOCHANGESOVERLAY_H
#define SCENARIOCHANGESOVERLAY_H

#include "history/changesetmodel.h"
#include "map/mapoverlay.h"

#include <QPointer>
#include <QPolygonF>
#include <QSizeF>
#include <QVector>

#include <functional>

class ScenarioChangesOverlay final : public MapOverlay
{
public:
    /// One changed object as drawn, in scene coordinates.
    struct Shape {
        openswmmvis::history::ChangeKind kind = openswmmvis::history::ChangeKind::Modified;
        QString objectKind;
        QString objectId;
        QPolygonF now;     ///< In the compare's target; empty for a removed object.
        QPolygonF old;     ///< Removed: its base geometry; moved: where it was.
        bool area = false; ///< A subcatchment's outline rather than a line.
        QString label;     ///< "C12", or "J7 moved 26 ft".
    };

    explicit ScenarioChangesOverlay(openswmmvis::history::ChangeSetModel *model = nullptr);

    void setModel(openswmmvis::history::ChangeSetModel *model);
    openswmmvis::history::ChangeSetModel *model() const { return mModel; }
    /// Model coordinates to scene coordinates (x, −y of the canvas CRS); identity flip by default.
    void setModelToScene(std::function<QPointF(const QPointF &)> toScene);
    /// The view's size in pixels, for the legend's corner.
    void setViewSize(std::function<QSizeF()> size) { mViewSize = std::move(size); }
    /// Whether the map's scale bar is in the bottom-left corner: the legend then takes the
    /// bottom-right one (the design has the legend at the left and the scale at the right).
    void setScaleBarAtLeft(std::function<bool()> atLeft) { mScaleBarAtLeft = std::move(atLeft); }

    void setVisible(bool visible) { mVisible = visible; }
    bool isVisible() const { return mVisible; }
    /// Show where moved objects were ("Ghost of base revision").
    void setGhostVisible(bool visible) { mGhost = visible; }
    bool ghostVisible() const { return mGhost; }

    /// Re-read the model: call after its compare, filters or selection change.
    void rebuild();
    const QVector<Shape> &shapes() const { return mShapes; }

    void paintOverlay(QPainter &p, const SceneToPixel &toPixel) const override;

private:
    void paintShape(QPainter &p, const Shape &s, const SceneToPixel &toPixel) const;
    void paintSelection(QPainter &p, const Shape &s, const SceneToPixel &toPixel) const;
    void paintLegend(QPainter &p) const;

    QPointer<openswmmvis::history::ChangeSetModel> mModel;
    std::function<QPointF(const QPointF &)> mToScene;
    std::function<QSizeF()> mViewSize;
    std::function<bool()> mScaleBarAtLeft;
    QVector<Shape> mShapes;
    bool mVisible = true;
    bool mGhost = true;
};

#endif // SCENARIOCHANGESOVERLAY_H
