/**
 * @file      terraindisplaymodel.h
 * @brief     3D globe viewer P3: the one terrain-display model of a document (plan section 4.2).
 * @details   What the relief looks like (exaggeration, opacity, hillshade, elevation tint), where
 *            the heights come from (the active terrain chosen on the Terrain tab, and the Ground:
 *            that terrain, a 2D mesh's bed or the flat plane) and where the network and the 2D
 *            mesh sit. Every choice is explicit (owner 2026-12-10): the model applies a Ground's
 *            default placements when the Ground's kind changes, and chooses the first terrain or
 *            mesh a document gets as its Ground. The terrain popover, the View tab's 3D Display
 *            group and the Terrain tab's Terrain Display group edit it; the globe view and its
 *            height tile source read it, and the view reports back the datum (baseHeight) and the
 *            surface kind that is really there. The display values are saved per document beside
 *            the camera.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_TERRAINDISPLAYMODEL_H
#define OPENSWMMVIS_SCENE_TERRAINDISPLAYMODEL_H

#include "scene/surfacekind.h"

#include <QColor>
#include <QList>
#include <QObject>
#include <QString>

#include <optional>
#include <utility>

namespace openswmmvis::scene
{

/*! \brief Where the heights come from: a raster file, or nothing (the ellipsoid). */
struct TerrainSource {
    QString path;               ///< GDAL raster path; empty = no terrain.
    int band = 1;               ///< The height band.
    double metersPerUnit = 1.0; ///< The raster's vertical unit in meters: 1 (m) or 0.3048 (ft).
    QString name;               ///< Shown by the popover's header.
    /*! \brief Online terrain: \ref path is an XYZ service's address ({z}, {x}, {y}), not a file. */
    bool online = false;
    /*! \brief Of a raster: the XYZ service shown where the raster has no data; empty: none. Only
     *         the 3D view sets it (Display::onlineBeyond); the active terrain never has one. */
    QString beyond;

    bool operator==(const TerrainSource &o) const
    {
        return path == o.path && band == o.band && metersPerUnit == o.metersPerUnit &&
               name == o.name && online == o.online && beyond == o.beyond;
    }
    bool operator!=(const TerrainSource &o) const { return !(*this == o); }
};

/*!
 * \brief The online ground (2026-12-19): Mapterhorn's worldwide elevation tiles, shown only.
 *        The one place that names the service. Its sources and their terms are in
 *        resources/licenses/mapterhorn.txt.
 */
[[nodiscard]] TerrainSource onlineTerrainSource();
/*! \brief Tests serve the tiles from this machine; an empty \p address puts the service back. */
void setOnlineTerrainAddressForTests(const QString &address);

/*! \brief A terrain the Ground can be: a raster of the document (the Terrain tab's list). */
struct TerrainChoice {
    QString name; ///< The layer's name.
    QString path; ///< The raster's file; what chooseTerrain() takes.

    bool operator==(const TerrainChoice &) const = default;
};

/*!
 * \enum NetworkPlacement
 * \brief P4.7 (R17): where the model's network goes in 3D (the View tab's Network combo).
 *        Explicit (owner 2026-12-10); always selectable (owner 2026-12-09).
 */
enum class NetworkPlacement : int {
    OnSurface = 0,           ///< On the ground, the 2D symbols, drawn on top; flat on the plane.
    AtInverts = 1,           ///< At the model's elevations; what the ground hides is ghosted.
    AtInvertsSeeThrough = 2, ///< At the model's elevations, drawn on top of the ground.
};

/*!
 * \enum HeightSource
 * \brief The Ground: where the 3D view takes the ground from (the View tab's Ground combo).
 *        Explicit (owner 2026-12-10).
 */
enum class HeightSource : int {
    Terrain = 0,        ///< The active terrain (TerrainDisplayModel::source).
    MeshBed = 1,        ///< A 2D mesh's bed, the plane outside it; the terrain is not used.
    ReferencePlane = 2, ///< The flat plane at the datum (the lowest model elevation).
    Online = 3,         ///< Online terrain (onlineTerrainSource()); never the active terrain.
};

/*! \brief What a document with no ground of its own gets (the user's preference). */
enum class OnlineUse : int {
    Off,    ///< The flat plane; not settled yet, or the question was put off.
    Ask,    ///< The flat plane, and online terrain is offered (onlineOffered()).
    Always, ///< Online terrain.
    Never,  ///< The flat plane, also in place of an online ground there is.
};

/*! \brief Where a Ground of kind \p ground puts the network until the user says otherwise: on a
 *         terrain or a mesh bed, at its inverts over the flat plane. */
[[nodiscard]] constexpr NetworkPlacement defaultNetworkPlacement(HeightSource ground)
{
    return ground == HeightSource::ReferencePlane ? NetworkPlacement::AtInverts
                                                  : NetworkPlacement::OnSurface;
}

/*! \brief Where a Ground of kind \p ground puts the 2D mesh until the user says otherwise: on a
 *         terrain, also an online one, else at its bed. */
[[nodiscard]] constexpr MeshPlacement defaultMeshPlacement(HeightSource ground)
{
    return ground == HeightSource::Terrain || ground == HeightSource::Online ? MeshPlacement::Draped
                                                                             : MeshPlacement::AtBed;
}

/*!
 * \class TerrainDisplayModel
 * \brief The terrain display of one document: its display values, its Ground and placements.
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
        /// 0 to 1: how much the ground hides what lies under it (owner 2026-12-12); the network
        /// below the ground draws at 1 - this. The ground itself is solid.
        double opacity = 0.4;
        bool hillshade = true;
        bool elevationTint = false;
        /// P4.7 (R23): the bundled world (Natural Earth land over the ocean shading) under the
        /// imagery; off, the surface color shows where no imagery covers.
        bool worldBasemap = false;
        /// R23: the 3D surface's color without the world; invalid: the 2D map's background.
        /// Opaque.
        QColor surfaceColor;
        /// P4.7 (R17): where the network goes.
        NetworkPlacement networkPlacement = NetworkPlacement::AtInverts;
        /// The Ground. A document with no terrain and no 2D mesh has the flat plane.
        HeightSource heightSource = HeightSource::ReferencePlane;
        /// Mesh drape (owner 2026-12-09): where the 2D mesh and its results go.
        MeshPlacement meshPlacement = MeshPlacement::AtBed;
        /// A terrain was on offer when these choices were settled: its arrival (a project's
        /// rasters load after its display) then changes nothing. Saved with the choices.
        bool terrainSeen = false;
        /// The same for a 2D mesh.
        bool meshSeen = false;
        /// The user chose the Ground (setHeightSource, chooseTerrain); false when the document
        /// came to it by itself. Online terrain only ever replaces a plane nobody chose.
        bool groundChosen = false;
        /// Owner 2026-12-20: online terrain where a Ground of Terrain has no data. The user's tick
        /// is the yes to download for this document; never on by itself.
        bool onlineBeyond = false;

        bool operator==(const Display &o) const
        {
            return exaggeration == o.exaggeration && opacity == o.opacity &&
                   hillshade == o.hillshade && elevationTint == o.elevationTint &&
                   worldBasemap == o.worldBasemap && surfaceColor == o.surfaceColor &&
                   networkPlacement == o.networkPlacement && heightSource == o.heightSource &&
                   meshPlacement == o.meshPlacement && terrainSeen == o.terrainSeen &&
                   meshSeen == o.meshSeen && groundChosen == o.groundChosen &&
                   onlineBeyond == o.onlineBeyond;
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
    /*! \brief Chooses the Ground. A change of its kind applies that kind's default placements
     *         (defaultNetworkPlacement, defaultMeshPlacement) in the same displayChanged. */
    void setHeightSource(HeightSource source);
    /*! \brief Chooses the terrain at \p path as the Ground: asks the document to make it the
     *         active terrain (terrainRequested) when it is not, then setHeightSource(Terrain). */
    void chooseTerrain(const QString &path);
    [[nodiscard]] bool onlineBeyond() const { return m_display.onlineBeyond; }
    void setOnlineBeyond(bool on);
    [[nodiscard]] MeshPlacement meshPlacement() const { return m_display.meshPlacement; }
    void setMeshPlacement(MeshPlacement placement);
    [[nodiscard]] const Display &display() const { return m_display; }
    /*! \brief Sets every display value at once (clamped), the choices as given: no default
     *         placements. One displayChanged. */
    void setDisplay(const Display &display);
    /*! \brief Everything shown is as in a new document, whoever chose the Ground. */
    [[nodiscard]] bool isDefaultDisplay() const
    {
        Display plain;
        plain.groundChosen = m_display.groundChosen;
        return m_display == plain;
    }

    [[nodiscard]] const TerrainSource &source() const { return m_source; }
    /*!
     * \brief The active terrain; the document sets it. The first terrain a document gets becomes
     *        its Ground, with a terrain's default placements; another terrain in its place keeps
     *        the choices; the terrain going away hands a Ground of Terrain to the mesh bed, else
     *        the flat plane, with that kind's defaults.
     */
    void setSource(const TerrainSource &source);
    [[nodiscard]] bool hasTerrain() const { return !m_source.path.isEmpty(); }

    /*! \brief The terrains the Ground can be; the document sets them (its rasters). */
    [[nodiscard]] const QList<TerrainChoice> &terrainChoices() const { return m_terrainChoices; }
    void setTerrainChoices(const QList<TerrainChoice> &choices);
    /*!
     * \brief The document has a 2D mesh (a mesh layer or 2D results); the document sets it. The
     *        first mesh of a document on the flat plane, without a terrain, becomes its Ground;
     *        the last one going away hands a Ground of MeshBed to the terrain, else the plane.
     *        Owner 2026-12-13: back on the plane, the mesh bed takes the placements it had.
     */
    [[nodiscard]] bool meshAvailable() const { return m_meshAvailable; }
    void setMeshAvailable(bool available);

    /*! \brief Online terrain needs a place on the Earth: the map's coordinate system is a
     *         real-world one; the document sets it. */
    [[nodiscard]] bool onlineAvailable() const { return m_onlineAvailable; }
    void setOnlineAvailable(bool available);
    /*!
     * \brief What the document gets for a ground when it has no terrain, no 2D mesh and a plane
     *        nobody chose; the document sets it once it is open and as the preference changes.
     *        Always makes the Ground online terrain, then and later; Never takes it away, also
     *        from beyond a terrain (onlineBeyond()).
     */
    void setOnlineUse(OnlineUse use);
    /*! \brief Online terrain waits for the user's yes: the 3D view asks. */
    [[nodiscard]] bool onlineOffered() const { return m_onlineOffered; }

    /*!
     * \brief The datum: the height the exaggeration works about and the plane the model rests on
     *        without a ground. With a terrain its lowest point under the model (R6); else the
     *        lowest displayed elevation (the mesh bed and the network's inverts). The view sets it.
     */
    [[nodiscard]] double baseHeight() const { return m_baseHeight; }
    void setBaseHeight(double height);
    /*! \brief The ground that is really there (the chosen one may be hidden or still loading);
     *         the view sets it. Not a display value: never saved. */
    [[nodiscard]] SurfaceKind surfaceKind() const { return m_surfaceKind; }
    void setSurfaceKind(SurfaceKind kind);

signals:
    void displayChanged();
    void sourceChanged();
    void baseHeightChanged();
    void surfaceKindChanged();
    /*! \brief terrainChoices(), meshAvailable() or onlineAvailable() changed. */
    void groundChoicesChanged();
    void onlineOfferedChanged();
    /*! \brief chooseTerrain(): the document makes the raster at \p path its active terrain. */
    void terrainRequested(const QString &path);

private:
    Display m_display;
    TerrainSource m_source;
    QList<TerrainChoice> m_terrainChoices;
    bool m_meshAvailable = false;
    bool m_onlineAvailable = false;
    OnlineUse m_onlineUse = OnlineUse::Off;
    bool m_onlineOffered = false;
    /*! \brief Owner 2026-12-13: the placements on a Ground of MeshBed when its last mesh went (a
     *  rerun replaces the saved 2D results' layer with a live one); that mesh's return to the
     *  plane takes them in place of the defaults. Until a mesh is there again. */
    std::optional<std::pair<NetworkPlacement, MeshPlacement>> m_meshBedPlacements;
    double m_baseHeight = 0.0;
    SurfaceKind m_surfaceKind = SurfaceKind::Reference;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_TERRAINDISPLAYMODEL_H
