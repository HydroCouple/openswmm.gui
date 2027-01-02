/**
 * @file      fakemapsurface.h
 * @brief     A map view with a fixed affine transform, for driving tools without a MapCanvas.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef FAKEMAPSURFACE_H
#define FAKEMAPSURFACE_H

#include "map/imapsurface.h"
#include "map/mapsurfacenotifier.h"
#include "map/mapundostack.h"

#include <QList>
#include <QPoint>
#include <QStringList>
#include <QWidget>

class OpenSWMMVisLayer;

/*!
 * \class FakeMapSurface
 * \brief An 800x600 px view over (500000, 6100000)-(500800, 6100600): 1 m per pixel, Y up.
 * \details Holds an empty layer list, its own undo stack and notifier, and logs every interface
 *          call by member name in calls(). setExtent() stores the extent; the other view
 *          operations only log.
 */
class FakeMapSurface : public QWidget, public IMapSurface
{
public:
    static constexpr int WidthPx = 800;
    static constexpr int HeightPx = 600;
    static constexpr double XMin = 500000.0;
    static constexpr double YMin = 6100000.0;
    static constexpr double MetersPerPixel = 1.0;

    FakeMapSurface()
        : m_notifier(new MapSurfaceNotifier(this)), m_undoStack(new MapUndoStack(this)),
          m_extent(XMin, YMin, XMin + WidthPx * MetersPerPixel, YMin + HeightPx * MetersPerPixel)
    {
        resize(WidthPx, HeightPx);
    }

    /*! \brief Interface calls in order, by member name. */
    [[nodiscard]] const QStringList &calls() const { return m_calls; }

    QWidget *surfaceWidget() const override { return const_cast<FakeMapSurface *>(this); }
    MapSurfaceNotifier *notifier() const override { return m_notifier; }

    void toMapCoords(int px, int py, double &mapX, double &mapY) const override
    {
        log(QStringLiteral("toMapCoords"));
        mapX = m_extent.xMin() + px * MetersPerPixel;
        mapY = m_extent.yMax() - py * MetersPerPixel;
    }
    void toPixelCoords(double mapX, double mapY, int &px, int &py) const override
    {
        log(QStringLiteral("toPixelCoords"));
        px = static_cast<int>((mapX - m_extent.xMin()) / MetersPerPixel);
        py = static_cast<int>((m_extent.yMax() - mapY) / MetersPerPixel);
    }

    const QList<OpenSWMMVisLayer *> &layers() const override
    {
        log(QStringLiteral("layers"));
        return m_layers;
    }
    MapUndoStack *undoStack() const override
    {
        log(QStringLiteral("undoStack"));
        return m_undoStack;
    }
    SpatialReferenceSystem *canvasSRS() const override
    {
        log(QStringLiteral("canvasSRS"));
        return nullptr;
    }
    MapExtent extentInCanvasCRS(const OpenSWMMVisLayer *,
                                const MapExtent &nativeExtent) const override
    {
        log(QStringLiteral("extentInCanvasCRS"));
        return nativeExtent;
    }
    MapExtent layerExtentInCanvasCRS(const OpenSWMMVisLayer *) const override
    {
        log(QStringLiteral("layerExtentInCanvasCRS"));
        return MapExtent();
    }

    MapExtent extent() const override
    {
        log(QStringLiteral("extent"));
        return m_extent;
    }
    void setExtent(const MapExtent &extent, bool) override
    {
        log(QStringLiteral("setExtent"));
        m_extent = extent;
    }
    bool zoomToExtent(const MapExtent &) override
    {
        log(QStringLiteral("zoomToExtent"));
        return true;
    }
    bool zoomToSelection(const OpenSWMMVisLayer *) override
    {
        log(QStringLiteral("zoomToSelection"));
        return false;
    }
    void zoomOut(double) override { log(QStringLiteral("zoomOut")); }
    void zoomAroundCursor(double, const QPoint &) override
    {
        log(QStringLiteral("zoomAroundCursor"));
    }
    void translateViewBy(int, int) override { log(QStringLiteral("translateViewBy")); }
    void beginPan() override { log(QStringLiteral("beginPan")); }
    void endPan() override { log(QStringLiteral("endPan")); }
    void invalidate(DirtyChannels, const QString &) override { log(QStringLiteral("invalidate")); }
    void flashSelection() override { log(QStringLiteral("flashSelection")); }

    OpenSWMMVisMapTool *activeTool() const override
    {
        log(QStringLiteral("activeTool"));
        return m_activeTool;
    }
    void setActiveTool(OpenSWMMVisMapTool *tool) override
    {
        log(QStringLiteral("setActiveTool"));
        m_activeTool = tool;
    }
    void setProfilePathOverlay(ProfilePathOverlay *) override
    {
        log(QStringLiteral("setProfilePathOverlay"));
    }
    MeshProfileOverlay *meshProfileOverlay() const override
    {
        log(QStringLiteral("meshProfileOverlay"));
        return nullptr;
    }
    void setMeshProfileOverlay(MeshProfileOverlay *) override
    {
        log(QStringLiteral("setMeshProfileOverlay"));
    }
    void selectOverlayStyle(QObject *, const QString &) override
    {
        log(QStringLiteral("selectOverlayStyle"));
    }

private:
    void log(const QString &member) const { m_calls.append(member); }

    MapSurfaceNotifier *m_notifier;
    MapUndoStack *m_undoStack;
    MapExtent m_extent;
    QList<OpenSWMMVisLayer *> m_layers;
    OpenSWMMVisMapTool *m_activeTool = nullptr;
    mutable QStringList m_calls;
};

#endif // FAKEMAPSURFACE_H
