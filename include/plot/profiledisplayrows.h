/**
 * @file      profiledisplayrows.h
 * @brief     The Display panel's rows and looks for a profile (2D section and 1D profile).
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#pragma once

#include "plot/plotattribute.h"
#include "plot/profileelementmodel.h"
#include "plot/profilesectionseries.h"

#include <QJsonObject>
#include <QStringList>
#include <QVector>

#include <functional>

class GroundwaterSectionStyle;
class MeshProfilePlotOptions;
class ProfileAttributeTrackOptions;
class ProfilePlotOptions;

namespace ProfileDisplayRows
{
/** @brief What the 2D section's rows read and write. */
struct MeshSectionAccess {
    MeshProfilePlotOptions *options = nullptr; ///< required
    GroundwaterSectionStyle *groundwater = nullptr; ///< null: no groundwater rows
    /// The section's series; empty functions: no series rows.
    std::function<QVector<ProfileSection::SeriesDefinition>()> series;
    std::function<void(const QVector<ProfileSection::SeriesDefinition> &)> setSeries;
    /// The marker's show/hide (the "Marker on map and 3D" button); empty: the row has no eye.
    std::function<bool()> markerShown;
    std::function<void(bool)> setMarkerShown;
};

/**
 * @brief The 2D section's rows, in the panel's order.
 * @return Section (ground, soil, cells), Water (surface, depth, max, maxfill), Groundwater
 * (table, shade, colorbar), Other sources and Scalars (one "series:<id>" row per series), and
 * Annotations (marker, legend, time). The functions hold the given pointers: rebuild the rows
 * before any of them is destroyed.
 */
QVector<ProfileElementModel::Element> meshSection(const MeshSectionAccess &access);

/** @brief The built-in looks of a 2D section: Standard, Presentation, Print. */
QStringList meshSectionLooks();
/** @brief A built-in look's style object (ProfileElementModel::applyStyle); empty if unknown. */
QJsonObject meshSectionLook(const QString &name);
/** @brief Standard with each row's default visibility: what Reset applies. */
QJsonObject meshSectionDefaults();

/** @brief One compared run of a 1D profile: its checked state and its own HGL pen. */
struct NetworkRun {
    QString id;   ///< stable per run (the results file); the row is "run:<id>"
    QString name; ///< shown
    std::function<bool()> shown;
    std::function<void(bool)> setShown;
    std::function<QPen()> pen;
    std::function<void(const QPen &)> setPen;
};

/** @brief What the 1D profile's rows read and write. */
struct NetworkProfileAccess {
    ProfilePlotOptions *options = nullptr;          ///< required
    GroundwaterSectionStyle *groundwater = nullptr; ///< null: no groundwater rows
    ProfileAttributeTrackOptions *tracks = nullptr; ///< null: no track rows
    QVector<NetworkRun> runs;                       ///< rows only with two or more runs
    /// The LID switches (dialog actions); empty: no LID rows.
    std::function<bool()> lidWaterShown;
    std::function<void(bool)> setLidWaterShown;
    std::function<bool()> lidHeadShown;
    std::function<void(bool)> setLidHeadShown;
    /// The marker's show/hide (the "Marker on map and 3D" button); empty: the row has no eye.
    std::function<bool()> markerShown;
    std::function<void(bool)> setMarkerShown;
};

/**
 * @brief The 1D profile's rows, in the mock's order.
 * @return Ground and structures (ground, soil, nodes, pipes), Hydraulics (hgl, egl, water,
 * surcharge, flooding, arrows), Overland and LID (inundation, maxinundation, lidwater, lidhead),
 * Groundwater (table, shade, colorbar), Compared runs ("run:<id>"), Tracks (trackId()), and
 * Labels (nodenames, pipelabels, legend, time, marker). Track rows are listed for the tracks
 * shown when the rows are built: rebuild them when the tracks or runs change.
 */
QVector<ProfileElementModel::Element> networkProfile(const NetworkProfileAccess &access);
/** @brief The row id of an attribute track. */
QString trackId(openswmmvis::plot::PlotAttribute attribute);
/** @brief The row id of a species track at nodes (\p nodeScope) or links. */
QString trackId(const QString &species, bool nodeScope);

/** @brief The built-in looks of a 1D profile: Standard, Presentation, Print. */
QStringList networkProfileLooks();
/** @brief A built-in 1D look's style object; empty if unknown. */
QJsonObject networkProfileLook(const QString &name);
/** @brief The 1D Standard with each row's default visibility (marker off): what Reset applies. */
QJsonObject networkProfileDefaults();
} // namespace ProfileDisplayRows
