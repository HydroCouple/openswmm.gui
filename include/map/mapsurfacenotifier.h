/**
 * @file      mapsurfacenotifier.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     The signals of a map view, for code that holds the view as an IMapSurface.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef MAPSURFACENOTIFIER_H
#define MAPSURFACENOTIFIER_H

#include "map/mapextent.h"

#include <QObject>
#include <QString>

class OpenSWMMVisLayer;
class OpenSWMMVisMapTool;
class SpatialReferenceSystem;

/*!
 * \class MapSurfaceNotifier
 * \brief Re-emits a map view's signals with the view's own signatures.
 * \details IMapSurface is not a QObject, so it cannot declare signals. Each view owns one
 *          notifier (a child of its surface widget) and forwards its signals to it signal to
 *          signal; connect to IMapSurface::notifier() instead of the view's class.
 */
class MapSurfaceNotifier : public QObject
{
    Q_OBJECT

public:
    /*! \brief A notifier owned by \p parent (the view's surface widget). */
    explicit MapSurfaceNotifier(QObject *parent = nullptr);

signals:
    /*! \brief An overlay's style was chosen for editing. */
    void overlayStyleSelected(QObject *style, const QString &title);
    /*! \brief The visible extent changed. */
    void extentChanged(const MapExtent &extent);
    /*! \brief The map scale changed. */
    void scaleChanged(double scale);
    /*! \brief The canvas coordinate reference system changed. */
    void canvasSRSChanged(SpatialReferenceSystem *srs);
    /*! \brief A layer joined the document's layer list. */
    void layerAdded(OpenSWMMVisLayer *layer);
    /*! \brief A layer left the document's layer list. */
    void layerRemoved(OpenSWMMVisLayer *layer);
    /*! \brief The layer order changed. */
    void layerOrderChanged();
    /*! \brief The sublayer order of \p host changed. */
    void sublayerOrderChanged(OpenSWMMVisLayer *host);
    /*! \brief The active tool changed. */
    void activeToolChanged(OpenSWMMVisMapTool *tool);
    /*! \brief The cursor moved to a map position (canvas CRS). */
    void cursorPositionChanged(double mapX, double mapY);
};

#endif // MAPSURFACENOTIFIER_H
