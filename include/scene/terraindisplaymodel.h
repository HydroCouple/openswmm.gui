/**
 * @file      terraindisplaymodel.h
 * @brief     3D globe viewer P3: the one terrain-display model of a document (plan section 4.2).
 * @details   What the relief looks like (exaggeration, opacity, hillshade, elevation tint), where
 *            the heights come from (the active terrain chosen on the Terrain tab, and the height
 *            source: terrain, mesh bed or the reference plane) and where the network sits. The
 *            terrain popover, the View tab's 3D Display group and the Terrain tab's Terrain Display
 *            group edit it; the globe view and its height tile source read it, and the view reports
 *            back the datum (baseHeight) and the resolved surface kind. The display values are
 *            saved per document beside the camera.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_TERRAINDISPLAYMODEL_H
#define OPENSWMMVIS_SCENE_TERRAINDISPLAYMODEL_H

#include "scene/surfacekind.h"

#include <QColor>
#include <QObject>
#include <QString>

namespace openswmmvis::scene
{

/*! \brief Where the heights come from: a raster file, or nothing (the ellipsoid). */
struct TerrainSource {
    QString path;               ///< GDAL raster path; empty = no terrain.
    int band = 1;               ///< The height band.
    double metersPerUnit = 1.0; ///< The raster's vertical unit in meters: 1 (m) or 0.3048 (ft).
    QString name;               ///< Shown by the popover's header.

    bool operator==(const TerrainSource &o) const
    {
        return path == o.path && band == o.band && metersPerUnit == o.metersPerUnit &&
               name == o.name;
    }
    bool operator!=(const TerrainSource &o) const { return !(*this == o); }
};

/*!
 * \enum NetworkPlacement
 * \brief P4.7 (R17): where the ground (a terrain or a 2D mesh's bed) puts the model's network in
 *        3D. Owner 2026-12-09: Automatic, the default, drapes it on a ground and stands it at its
 *        inverts over the reference plane; the choice is always selectable.
 */
enum class NetworkPlacement : int {
    Automatic = 0,           ///< On surface over a ground; at inverts over the reference plane.
    OnSurface = 1,           ///< On the ground, the 2D symbols, drawn on top; flat on the plane.
    AtInverts = 2,           ///< At the model's elevations; what the ground hides is ghosted.
    AtInvertsSeeThrough = 3, ///< At the model's elevations, drawn on top of the ground.
};

/*!
 * \enum HeightSource
 * \brief Where the 3D view takes the ground from (the View tab's Surface combo).
 */
enum class HeightSource : int {
    Automatic = 0,      ///< The terrain when one is active, else a 2D mesh's bed, else the plane.
    MeshBed = 1,        ///< A 2D mesh's bed, else the plane; the terrain is not used.
    ReferencePlane = 2, ///< The reference plane at the datum; no ground.
};

/*!
 * \class TerrainDisplayModel
 * \brief The terrain display of one document: four display values and the height source.
 */
class TerrainDisplayModel : public QObject
{
    Q_OBJECT

public:
    static constexpr double kMinExaggeration = 1.0;
    static constexpr double kMaxExaggeration = 50.0;
    static constexpr double kSunAzimuth =
        315.0; ///< Degrees clockwise from north (spec section 12).
    static constexpr double kSunAltitude = 45.0; ///< Degrees above the horizon.

    /*! \brief The display values, as the project file stores them. */
    struct Display {
        double exaggeration = 1.0; ///< kMinExaggeration to kMaxExaggeration.
        double opacity = 1.0;      ///< 0 to 1.
        bool hillshade = true;
        bool elevationTint = false;
        /// P4.7 (R23): the bundled world (Natural Earth land over the ocean shading) under the
        /// imagery; off, the surface color shows where no imagery covers.
        bool worldBasemap = false;
        /// R23: the 3D surface's color without the world; invalid: the 2D map's background.
        /// Opaque.
        QColor surfaceColor;
        /// P4.7 (R17): where a terrain puts the network.
        NetworkPlacement networkPlacement = NetworkPlacement::Automatic;
        /// Where the ground comes from: terrain, then mesh bed, then the plane, unless forced.
        HeightSource heightSource = HeightSource::Automatic;
        /// Mesh drape (owner 2026-12-09): where the 2D mesh and its results go.
        MeshPlacement meshPlacement = MeshPlacement::Automatic;

        bool operator==(const Display &o) const
        {
            return exaggeration == o.exaggeration && opacity == o.opacity &&
                   hillshade == o.hillshade && elevationTint == o.elevationTint &&
                   worldBasemap == o.worldBasemap && surfaceColor == o.surfaceColor &&
                   networkPlacement == o.networkPlacement && heightSource == o.heightSource &&
                   meshPlacement == o.meshPlacement;
        }
        bool operator!=(const Display &o) const { return !(*this == o); }
    };

    explicit TerrainDisplayModel(QObject *parent = nullptr);

    [[nodiscard]] double exaggeration() const { return m_display.exaggeration; }
    void setExaggeration(double exaggeration);
    [[nodiscard]] double opacity() const { return m_display.opacity; }
    void setOpacity(double opacity);
    [[nodiscard]] bool hillshade() const { return m_display.hillshade; }
    void setHillshade(bool on);
    [[nodiscard]] bool elevationTint() const { return m_display.elevationTint; }
    void setElevationTint(bool on);
    [[nodiscard]] bool worldBasemap() const { return m_display.worldBasemap; }
    void setWorldBasemap(bool on);
    [[nodiscard]] QColor surfaceColor() const { return m_display.surfaceColor; }
    /*! \brief R23: \p color made opaque; an invalid color follows the 2D map's background. */
    void setSurfaceColor(const QColor &color);
    [[nodiscard]] NetworkPlacement networkPlacement() const { return m_display.networkPlacement; }
    void setNetworkPlacement(NetworkPlacement placement);
    [[nodiscard]] HeightSource heightSource() const { return m_display.heightSource; }
    void setHeightSource(HeightSource source);
    [[nodiscard]] MeshPlacement meshPlacement() const { return m_display.meshPlacement; }
    void setMeshPlacement(MeshPlacement placement);
    [[nodiscard]] const Display &display() const { return m_display; }
    /*! \brief Sets every display value at once (clamped); one displayChanged. */
    void setDisplay(const Display &display);
    [[nodiscard]] bool isDefaultDisplay() const { return m_display == Display(); }

    [[nodiscard]] const TerrainSource &source() const { return m_source; }
    void setSource(const TerrainSource &source);
    [[nodiscard]] bool hasTerrain() const { return !m_source.path.isEmpty(); }

    /*!
     * \brief The datum: the height the exaggeration works about and the plane the model rests on
     *        without a ground. With a terrain its lowest point under the model (R6); else the
     *        lowest displayed elevation (the mesh bed and the network's inverts). The view sets it.
     */
    [[nodiscard]] double baseHeight() const { return m_baseHeight; }
    void setBaseHeight(double height);
    /*! \brief The ground the view resolved from the height source and the document; the view sets
     *         it. Not a display value: never saved. */
    [[nodiscard]] SurfaceKind surfaceKind() const { return m_surfaceKind; }
    void setSurfaceKind(SurfaceKind kind);

signals:
    void displayChanged();
    void sourceChanged();
    void baseHeightChanged();
    void surfaceKindChanged();

private:
    Display m_display;
    TerrainSource m_source;
    double m_baseHeight = 0.0;
    SurfaceKind m_surfaceKind = SurfaceKind::Reference;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_TERRAINDISPLAYMODEL_H
