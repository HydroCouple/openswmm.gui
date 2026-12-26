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
 * object gets a 2 px dashed accent ring. Its legend is shown by a MapLegendCard (issue #26).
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

class QFont;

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

    /// Which map the overlay is drawn on (G15). Both: the one map of the overlay compare. Target:
    /// the compare's target beside its base (the working copy, on the left): every change but a
    /// removed object. Base: the base revision's map: removed and modified objects, and moved
    /// ones at their old spot ("J7 before the move").
    enum class Side { Both, Target, Base };

    explicit ScenarioChangesOverlay(openswmmvis::history::ChangeSetModel *model = nullptr);

    void setModel(openswmmvis::history::ChangeSetModel *model);
    openswmmvis::history::ChangeSetModel *model() const { return mModel; }
    /// Model coordinates to scene coordinates (x, −y of the canvas CRS); identity flip by default.
    void setModelToScene(std::function<QPointF(const QPointF &)> toScene);

    void setVisible(bool visible) { mVisible = visible; }
    bool isVisible() const { return mVisible; }
    void setSide(Side side);
    Side side() const { return mSide; }
    /// Show where moved objects were ("Ghost of base revision").
    void setGhostVisible(bool visible) { mGhost = visible; }
    bool ghostVisible() const { return mGhost; }

    /// Re-read the model: call after its compare, filters or selection change.
    void rebuild();
    const QVector<Shape> &shapes() const { return mShapes; }

    void paintOverlay(QPainter &p, const SceneToPixel &toPixel) const override;

    /// The legend card's size for a base font; empty while the overlay is not drawn.
    QSizeF legendSize(const QFont &base) const;
    /// The legend card: a swatch and a name for each kind of change, at @p topLeft.
    void paintLegend(QPainter &p, const QPointF &topLeft) const;

private:
    void paintShape(QPainter &p, const Shape &s, const SceneToPixel &toPixel) const;
    void paintSelection(QPainter &p, const Shape &s, const SceneToPixel &toPixel) const;

    QPointer<openswmmvis::history::ChangeSetModel> mModel;
    std::function<QPointF(const QPointF &)> mToScene;
    QVector<Shape> mShapes;
    bool mVisible = true;
    bool mGhost = true;
    Side mSide = Side::Both;
};

#endif // SCENARIOCHANGESOVERLAY_H
