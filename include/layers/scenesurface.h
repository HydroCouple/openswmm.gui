/**
 * @file      scenesurface.h
 * @brief     Where an imagery layer is draped in the 3D view (stream I2, owner 2026-12-11).
 * @details   The basemap, WMTS and WMS layers each choose the surface they lie on in the 3D view:
 *            the 3D Display's Ground (the default), a named terrain (by its raster's file, as
 *            TerrainChoice::path), the 2D mesh bed, the flat plane, or not shown in 3D. The value
 *            lives on the layer (OpenSWMMVisLayer::sceneSurface) and in the project file.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_LAYERS_SCENESURFACE_H
#define OPENSWMMVIS_LAYERS_SCENESURFACE_H

#include <QJsonObject>
#include <QLatin1String>
#include <QString>

/*! \brief An imagery layer's surface in the 3D view. */
struct SceneSurface {
    enum class Kind {
        FollowGround, ///< The Ground chosen in the View tab's 3D Display group (the default).
        Terrain,      ///< The terrain at terrainPath.
        MeshBed,      ///< The 2D mesh's bed alone; the plane around it keeps the surface color.
        FlatPlane,    ///< The flat plane at the model's lowest elevation.
        Hidden        ///< Not shown in 3D.
    };
    Kind kind = Kind::FollowGround;
    QString terrainPath; ///< Kind::Terrain: the raster's file; empty otherwise.

    bool operator==(const SceneSurface &) const = default;

    /*! \brief The project file's name of \p kind. */
    static constexpr const char *kindName(Kind kind)
    {
        switch (kind) {
        case Kind::Terrain:
            return "terrain";
        case Kind::MeshBed:
            return "meshBed";
        case Kind::FlatPlane:
            return "plane";
        case Kind::Hidden:
            return "hidden";
        case Kind::FollowGround:
            break;
        }
        return "ground";
    }

    /*! \brief The project file's form: {"kind": name[, "terrain": path]}. */
    [[nodiscard]] QJsonObject toJson() const
    {
        QJsonObject out;
        out.insert(QStringLiteral("kind"), QLatin1String(kindName(kind)));
        if (kind == Kind::Terrain)
            out.insert(QStringLiteral("terrain"), terrainPath);
        return out;
    }

    /*! \brief The value \p object holds; the default for an empty record or an unknown kind. */
    [[nodiscard]] static SceneSurface fromJson(const QJsonObject &object)
    {
        SceneSurface out;
        const QString name = object.value(QStringLiteral("kind")).toString();
        for (Kind kind :
             {Kind::FollowGround, Kind::Terrain, Kind::MeshBed, Kind::FlatPlane, Kind::Hidden})
            if (name == QLatin1String(kindName(kind)))
                out.kind = kind;
        if (out.kind == Kind::Terrain)
            out.terrainPath = object.value(QStringLiteral("terrain")).toString();
        return out;
    }
};

#endif // OPENSWMMVIS_LAYERS_SCENESURFACE_H
