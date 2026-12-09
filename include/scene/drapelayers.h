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

/*! \brief The model's subcatchment fills; nothing when the kind is hidden or there are none.
 *  \param results C4: \p layer's shown results layer, or null; its shown Subcatchments row colors
 *    each polygon as 2D paints it (subcatchmentFills), the kind's fill where it paints none. */
[[nodiscard]] std::optional<BasemapTileSource::Layer>
drapeSubcatchments(const SWMMModelLayer &layer, const GeoFrame &frame,
                   SWMMResultsLayer *results = nullptr);

/*!
 * \brief P5.3 (R1): the terrain mask of a 2D mesh: a mask layer (BasemapTileSource::Layer::mask)
 *        that fills the footprint inside \p mesh's boundary loops (holes left out), with
 *        renderRevision the snapshot's revision. Nothing when the mesh has no boundary.
 */
[[nodiscard]] std::optional<BasemapTileSource::Layer> drapeMeshMask(const MeshSnapshot &mesh,
                                                                    const GeoFrame &frame);

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_DRAPELAYERS_H
