/**
 * @file      drapelayers.h
 * @brief     3D globe viewer P3.5: the document's area layers drawn onto the globe's imagery tiles.
 * @details   P3 sub-plan P3.5. Besides the XYZ tile layers (R3), the globe's imagery shows the
 *            document's layers that the 2D canvas draws as areas. Each becomes a
 *            BasemapTileSource::Layer whose render function draws one Web Mercator tile on a
 *            worker from a snapshot taken on the GUI thread, so the source never reads a live
 *            layer:
 *            - A GISRasterLayer: the tile's EPSG:3857 extent warped from the raster's file through
 *              GISRasterLayer::warpToCanvas with the layer's warp parameters (renderer, band,
 *              nodata, hillshade), one GDAL handle and one EPSG:3857 target per worker, kept
 *              between tiles. maxZoom is the zoom whose texel is the raster's pixel (as the
 *              terrain's R8).
 *            - A GISVectorLayer's polygons: its symbol's fill and outline (an outline's width is
 *              in tile pixels).
 *            - The model layer's subcatchment fills: the kind's fill color at the kind's opacity
 *              (the outlines are the network's, P4a).
 *            - I1 (owner 2026-12-11): a WMTSLayer and a WMSLayer. A WMTS set on the Web Mercator
 *              pyramid is fetched by the globe itself (a URL layer whose {m} is the set's matrix
 *              identifier of each zoom); any other set, and every WMS, is drawn on the worker:
 *              the service's images that cover the tile are fetched there (a QNetworkAccessManager
 *              a worker, a bounded cache a drape) and resampled through the service's CRS on a
 *              16-pixel grid of PROJ transforms.
 *            Geometry is converted once, on the GUI thread, to longitude and Mercator y through the
 *            document's GeoFrame; a tile is then an affine map of that plane. The GlobeView builds
 *            a drape when the layer first appears and again after its style or geometry changes,
 *            sets the snapshot's renderRevision, and reads the layer's opacity at every sync.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_DRAPELAYERS_H
#define OPENSWMMVIS_SCENE_DRAPELAYERS_H

#include "scene/basemaptilesource.h"

#include <optional>

class GISRasterLayer;
class GISVectorLayer;
class MapExtent;
class SWMMModelLayer;
class SWMMResultsLayer;
class WMSLayer;
class WMTSLayer;

namespace openswmmvis::scene
{

class GeoFrame;
struct MeshSnapshot;

/*!
 * \brief The raster's drape; nothing when its file does not open.
 * \param extent The layer's extent in the canvas CRS, for the latitude the zoom is taken at.
 */
[[nodiscard]] std::optional<BasemapTileSource::Layer>
drapeRaster(const GISRasterLayer &layer, const MapExtent &extent, const GeoFrame &frame);

/*! \brief The vector layer's polygons; nothing when it has none. */
[[nodiscard]] std::optional<BasemapTileSource::Layer> drapePolygons(const GISVectorLayer &layer,
                                                                    const GeoFrame &frame);

/*!
 * \brief I1: the WMTS layer's drape: a Web Mercator set (EPSG:3857 and its aliases, 256-pixel tiles
 *        on the standard pyramid) as the globe's own URL tiles; any other set drawn from the
 *        tiles that cover each globe tile at the level whose pixel matches its texel. Nothing
 *        before the capabilities, without an active layer, or for a CRS not understood.
 * \param latitudeDeg The model's latitude, for the drawn layer's maxZoom (the zoom whose texel is
 *        the finest level's pixel).
 */
[[nodiscard]] std::optional<BasemapTileSource::Layer> drapeWmts(const WMTSLayer &layer,
                                                                double latitudeDeg);

/*!
 * \brief I1: the WMS layer's drape: one GetMap a globe tile, in Web Mercator when the service
 *        offers it (the tile's own extent), else in longitude and latitude or the first CRS
 *        offered, resampled to the tile. Nothing without an active layer or a CRS understood.
 */
[[nodiscard]] std::optional<BasemapTileSource::Layer> drapeWms(const WMSLayer &layer);

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_DRAPELAYERS_H
