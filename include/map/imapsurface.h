/**
 * @file      imapsurface.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     The calls map tools, panels, dialogs and overlay widgets make on a map view.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef IMAPSURFACE_H
#define IMAPSURFACE_H

#include "map/mapextent.h"

#include <QFlags>
#include <QList>
#include <QPointer>
#include <QString>
#include <QWidget>

#include <optional>

class MapSurfaceNotifier;
class MapUndoStack;
class MeshProfileOverlay;
class OpenSWMMVisLayer;
class OpenSWMMVisMapTool;
class ProfilePathOverlay;
class QObject;
class QPoint;
class SpatialReferenceSystem;

/*!
 * \struct MapSurfacePick
 * \brief A model object a surface drew under a pixel (3D globe viewer P4.8, R29): the 3D view
 *        knows what its picture shows where the 2D tools' map-distance search would not (a buried
 *        pipe beside a manhole). Named as SWMMModelLayer::identifyAt names a hit.
 */
struct MapSurfacePick {
    /*! \brief The SWMMModelLayer the object belongs to, or the SWMM2DResultsLayer of a cell. */
    OpenSWMMVisLayer *layer = nullptr;
    QString elementType; ///< "Node", "Link", "Subcatchment", "RainGage" or "Cell" (P5.4).
    QString name;        ///< The object's name in that layer; a cell's index.
};

/*!
 * \class IMapSurface
 * \brief A map view as tools, panels, dialogs and overlay widgets see it.
 * \details Every member keeps the signature and default arguments of the MapCanvas member it
 *          replaces; MapCanvas implements the interface, and a future globe view implements it too.
 *          The view's own widget (size, cursor, repaint, dialog parent, the project window above
 *          it, dynamic properties) is reached through surfaceWidget(), and its signals through
 *          notifier(). The document's layer list is read here and managed on MapCanvas.
 */
class IMapSurface
{
public:
    /*!
     * \enum DirtyChannel
     * \brief Independent redraw channels. Each channel has a separate debounce timer so cheap
     *        updates don't pay for expensive ones.
     */
    enum DirtyChannel {
        NoChannel = 0x0,
        Raster = 0x1,  ///< WMS/WMTS/GIS-raster composite (150 ms debounce)
        Scene = 0x2,   ///< QGraphicsScene vector items   (50 ms debounce)
        Overlay = 0x4, ///< Decorations / selection highlights (immediate)
        Extent = 0x8,  ///< Extent committed (immediate; usually implies Raster|Scene)
    };
    Q_DECLARE_FLAGS(DirtyChannels, DirtyChannel)

    virtual ~IMapSurface() = default;

    /*! \brief The widget that is the view; owns notifier(). Never null. */
    [[nodiscard]] virtual QWidget *surfaceWidget() const = 0;

    /*! \brief Re-emits the view's and the layer list's signals; a child of surfaceWidget(). */
    [[nodiscard]] virtual MapSurfaceNotifier *notifier() const = 0;

    /*! \brief Pixel of surfaceWidget() (Y down) to canvas-CRS map coordinates (Y up). */
    virtual void toMapCoords(int px, int py, double &mapX, double &mapY) const = 0;

    /*! \brief Canvas-CRS map coordinates (Y up) to a pixel of surfaceWidget() (Y down), truncated
     *         toward zero. */
    virtual void toPixelCoords(double mapX, double mapY, int &px, int &py) const = 0;

    /*!
     * \brief The model object drawn under logical pixel \p pixel of surfaceWidget(), when the
     *        surface knows what it drew there; nothing by default, and the tools search the map
     *        around toMapCoords() as they always have.
     */
    [[nodiscard]] virtual std::optional<MapSurfacePick> pickFeatureAt(const QPoint &pixel) const
    {
        Q_UNUSED(pixel);
        return std::nullopt;
    }

    /*! \brief The document's layers, bottom to top. */
    [[nodiscard]] virtual const QList<OpenSWMMVisLayer *> &layers() const = 0;

    /*! \brief The document's undo stack. */
    [[nodiscard]] virtual MapUndoStack *undoStack() const = 0;

    /*! \brief The canvas coordinate reference system; null until one is set. */
    [[nodiscard]] virtual SpatialReferenceSystem *canvasSRS() const = 0;

    /*! \brief An extent in a layer's native CRS, reprojected to the canvas CRS. */
    [[nodiscard]] virtual MapExtent extentInCanvasCRS(const OpenSWMMVisLayer *layer,
                                                      const MapExtent &nativeExtent) const = 0;

    /*! \brief A layer's full extent in the canvas CRS. */
    [[nodiscard]] virtual MapExtent layerExtentInCanvasCRS(const OpenSWMMVisLayer *layer) const = 0;

    /*! \brief The visible extent in the canvas CRS. */
    [[nodiscard]] virtual MapExtent extent() const = 0;

    /*! \brief Show \p extent; \p pushUndo records a pan/zoom step. */
    virtual void setExtent(const MapExtent &extent, bool pushUndo = true) = 0;

    /*! \brief Fit \p canvasExtent into the view; false when it is empty. */
    virtual bool zoomToExtent(const MapExtent &canvasExtent) = 0;

    /*!
     * \brief Zoom to an object, or several, with the canvas-CRS bounds \p bounds (a point for a
     *        node). The map shows \p framed, the caller's margin included; a view that draws
     *        objects at their size frames \p bounds with a margin of its own.
     */
    virtual void zoomToObject(const MapExtent &bounds, const MapExtent &framed)
    {
        Q_UNUSED(bounds);
        setExtent(framed);
    }

    /*! \brief Fit the selection (of \p onlyLayer, or of every layer) into the view. */
    virtual bool zoomToSelection(const OpenSWMMVisLayer *onlyLayer = nullptr) = 0;

    /*! \brief Zoom out about the view center by \p factor. */
    virtual void zoomOut(double factor = 2.0) = 0;

    /*! \brief Zoom by \p factor keeping the map point under \p viewportPos fixed. */
    virtual void zoomAroundCursor(double factor, const QPoint &viewportPos) = 0;

    /*! \brief Move the view by a pixel offset during a pan gesture. */
    virtual void translateViewBy(int dx, int dy) = 0;

    /*! \brief Start a pan gesture. */
    virtual void beginPan() = 0;

    /*! \brief End a pan gesture and commit its extent. */
    virtual void endPan() = 0;

    /*! \brief Mark redraw channels dirty; \p reason feeds the redraw log. */
    virtual void invalidate(DirtyChannels channels, const QString &reason = QString()) = 0;

    /*! \brief Flash the selection locator. */
    virtual void flashSelection() = 0;

    /*! \brief The tool receiving the view's input; null when none. */
    [[nodiscard]] virtual OpenSWMMVisMapTool *activeTool() const = 0;

    /*! \brief Route the view's input to \p tool (null for none). */
    virtual void setActiveTool(OpenSWMMVisMapTool *tool) = 0;

    /*! \brief Paint \p overlay (borrowed) over the map; null removes it. */
    virtual void setProfilePathOverlay(ProfilePathOverlay *overlay) = 0;

    /*! \brief The 2D mesh profile overlay; null when none. */
    [[nodiscard]] virtual MeshProfileOverlay *meshProfileOverlay() const = 0;

    /*! \brief Paint \p overlay (borrowed) over the map; null removes it. */
    virtual void setMeshProfileOverlay(MeshProfileOverlay *overlay) = 0;

    /*! \brief Show an overlay's style (\p style, titled \p title) in the style editor. */
    virtual void selectOverlayStyle(QObject *style, const QString &title) = 0;
};

Q_DECLARE_OPERATORS_FOR_FLAGS(IMapSurface::DirtyChannels)

/*!
 * \class MapSurfacePointer
 * \brief A guarded IMapSurface pointer: reads null once the view's widget is destroyed, as
 *        QPointer does for a QObject (IMapSurface is not one).
 */
class MapSurfacePointer
{
public:
    MapSurfacePointer() = default;
    /*! \brief Guard \p surface (may be null). */
    MapSurfacePointer(IMapSurface *surface)
        : m_surface(surface), m_widget(surface ? surface->surfaceWidget() : nullptr)
    {
    }

    /*! \brief The view, or null once its widget is destroyed. */
    [[nodiscard]] IMapSurface *data() const { return m_widget ? m_surface : nullptr; }
    [[nodiscard]] bool isNull() const { return data() == nullptr; }
    IMapSurface *operator->() const { return data(); }
    operator IMapSurface *() const { return data(); }

private:
    IMapSurface *m_surface = nullptr;
    QPointer<QWidget> m_widget;
};

#endif // IMAPSURFACE_H
