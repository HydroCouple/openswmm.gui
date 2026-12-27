/**
 * @file      profiledisplayrows.cpp
 * @brief     The Display panel's rows and looks for a profile (2D section and 1D profile).
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#include "plot/profiledisplayrows.h"

#include "plot/groundwatersectionstyle.h"
#include "plot/meshprofileplotoptions.h"
#include "plot/profileattributetrackoptions.h"
#include "plot/profileplotoptions.h"

#include <QCoreApplication>
#include <QHash>
#include <QLinearGradient>
#include <QPointer>

using Element = ProfileElementModel::Element;
using Kind = ProfileElementModel::Kind;
using Pattern = ProfileElementModel::Pattern;
using ProfileSection::SeriesDefinition;

namespace
{
QString tr(const char *text)
{
    return QCoreApplication::translate("ProfileDisplayRows", text);
}

/** @brief A line row over a pen property: color, width and pattern, keeping cap and join. */
template <typename Get, typename Set> void bindPen(Element &e, Get get, Set set)
{
    e.color = [get] { return get().color(); };
    e.setColor = [get, set](const QColor &c) {
        QPen pen = get();
        QColor color = c;
        color.setAlphaF(pen.color().alphaF());
        pen.setColor(color);
        set(pen);
    };
    e.width = [get] { return get().widthF(); };
    e.setWidth = [get, set](double w) {
        QPen pen = get();
        pen.setWidthF(w);
        set(pen);
    };
    e.pattern = [get] { return ProfileElementModel::patternOf(get().style()); };
    e.setPattern = [get, set](Pattern p) {
        QPen pen = get();
        pen.setStyle(ProfileElementModel::penStyleOf(p));
        set(pen);
    };
}

/** @brief A fill row over a brush property: color and opacity (alpha), keeping the style. */
template <typename Get, typename Set> void bindBrush(Element &e, Get get, Set set)
{
    e.color = [get] { return get().color(); };
    e.setColor = [get, set](const QColor &c) {
        QBrush brush = get();
        QColor color = c;
        color.setAlpha(brush.color().alpha());
        brush.setColor(color);
        set(brush);
    };
    e.opacity = [get] { return get().color().alphaF(); };
    e.setOpacity = [get, set](double o) {
        QBrush brush = get();
        QColor color = brush.color();
        color.setAlpha(qRound(o * 255.0));
        brush.setColor(color);
        set(brush);
    };
}

Element row(const QString &id, const QString &name, const QString &group, Kind kind)
{
    Element e;
    e.id = id;
    e.name = name;
    e.group = group;
    e.kind = kind;
    return e;
}

/** @brief The series row \p id, read through \p access each time (rows outlive edits). */
QVector<Element> seriesRows(const ProfileDisplayRows::MeshSectionAccess &access,
                            ProfileSection::SeriesRole role)
{
    QVector<Element> rows;
    if (!access.series || !access.setSeries)
        return rows;
    const auto read = access.series;
    const auto write = access.setSeries;
    const bool scalar = role == ProfileSection::SeriesRole::Scalar;
    QString group = scalar ? tr("Scalars") : tr("Other sources");
    for (const SeriesDefinition &s : read()) {
        if (s.role != role)
            continue;
        const QString id = s.id;
        Element e = row(QStringLiteral("series:") + id,
                        s.label.isEmpty() ? s.variableKey : s.label, group, Kind::Line);
        group.clear(); // the group label heads its first row only
        e.inLooks = false;
        e.removable = scalar;
        // Read one series; a series removed elsewhere reads as absent until the rows rebuild.
        const auto find = [read, id]() -> std::optional<SeriesDefinition> {
            for (const SeriesDefinition &candidate : read())
                if (candidate.id == id)
                    return candidate;
            return std::nullopt;
        };
        const auto edit = [read, write, id](const std::function<void(SeriesDefinition &)> &f) {
            auto all = read();
            for (SeriesDefinition &candidate : all)
                if (candidate.id == id) {
                    f(candidate);
                    write(all);
                    return;
                }
        };
        e.visible = [find] { return find() ? find()->visible : false; };
        e.setVisible = [edit](bool on) { edit([on](SeriesDefinition &s) { s.visible = on; }); };
        e.color = [find] { return find() ? find()->pen.color() : QColor(); };
        e.setColor = [edit](const QColor &c) {
            edit([c](SeriesDefinition &s) {
                QColor color = c;
                color.setAlphaF(s.pen.color().alphaF());
                s.pen.setColor(color);
            });
        };
        e.width = [find] { return find() ? find()->pen.widthF() : 0.0; };
        e.setWidth = [edit](double w) { edit([w](SeriesDefinition &s) { s.pen.setWidthF(w); }); };
        e.pattern = [find] {
            return find() ? ProfileElementModel::patternOf(find()->pen.style()) : Pattern::Other;
        };
        e.setPattern = [edit](Pattern p) {
            edit([p](SeriesDefinition &s) { s.pen.setStyle(ProfileElementModel::penStyleOf(p)); });
        };
        e.opacity = [find] { return find() ? find()->opacity : 1.0; };
        e.setOpacity = [edit](double o) { edit([o](SeriesDefinition &s) { s.opacity = o; }); };
        if (scalar) {
            using Rule = ProfileElementModel::TimeRule;
            e.timeRule = [find] {
                return find() && find()->timePolicy == ProfileSection::TimePolicy::Exact
                           ? Rule::Exact
                           : Rule::Hold;
            };
            e.setTimeRule = [edit](Rule r) {
                edit([r](SeriesDefinition &s) {
                    s.timePolicy = r == Rule::Exact ? ProfileSection::TimePolicy::Exact
                                                    : ProfileSection::TimePolicy::Hold;
                });
            };
            e.autoRange = [find] { return find() ? !find()->customRange : true; };
            e.setAutoRange = [edit](bool on) {
                edit([on](SeriesDefinition &s) { s.customRange = !on; });
            };
            e.range = [find] {
                return find() ? qMakePair(find()->minimum, find()->maximum)
                              : qMakePair(0.0, 1.0);
            };
            e.setRange = [edit](double low, double high) {
                edit([low, high](SeriesDefinition &s) {
                    s.minimum = low;
                    s.maximum = high;
                });
            };
        }
        rows.append(e);
    }
    return rows;
}
/** @brief The water table, the saturation shading and its color bar; none without a style. */
QVector<Element> groundwaterRows(GroundwaterSectionStyle *style)
{
    QVector<Element> rows;
    if (!style)
        return rows;
    const QPointer<GroundwaterSectionStyle> g = style;
    Element table = row("table", tr("Water table"), tr("Groundwater"), Kind::Line);
    table.visible = [g] { return g && g->showTable(); };
    table.setVisible = [g](bool on) {
        if (g)
            g->setShowTable(on);
    };
    table.color = [g] { return g ? g->tableColor() : QColor(); };
    table.setColor = [g](const QColor &c) {
        if (g)
            g->setTableColor(c);
    };
    table.width = [g] { return g ? g->tableWidth() : 0.0; };
    table.setWidth = [g](double w) {
        if (g)
            g->setTableWidth(w);
    };
    table.pattern = [g] { return g && g->tableDashed() ? Pattern::Dashed : Pattern::Solid; };
    table.setPattern = [g](Pattern p) {
        if (g)
            g->setTableDashed(p == Pattern::Dashed);
    };
    table.patterns = {Pattern::Solid, Pattern::Dashed};
    rows << table;
    Element shade = row("shade", tr("Saturation shading"), QString(), Kind::Shading);
    shade.visible = [g] { return g && g->shadeUnsaturated(); };
    shade.setVisible = [g](bool on) {
        if (g)
            g->setShadeUnsaturated(on);
    };
    shade.opacity = [g] { return g ? g->shadingOpacity() : 1.0; };
    shade.setOpacity = [g](double v) {
        if (g)
            g->setShadingOpacity(v);
    };
    shade.swatch = [g] {
        QLinearGradient ramp(0.0, 0.0, 1.0, 0.0);
        ramp.setCoordinateMode(QGradient::ObjectBoundingMode);
        if (g)
            ramp.setStops(g->drawnRamp());
        return QBrush(ramp);
    };
    shade.moreLabel = tr("Color map and range…");
    rows << shade;
    Element bar = row("colorbar", tr("Color bar"), QString(), Kind::Toggle);
    bar.visible = [g] { return g && g->showColorBar(); };
    bar.setVisible = [g](bool on) {
        if (g)
            g->setShowColorBar(on);
    };
    rows << bar;
    return rows;
}

/** @brief Replace the colors of \p look's rows with \p palette's (rows the look holds only). */
QJsonObject withPalette(QJsonObject look, const QHash<QString, QString> &palette)
{
    QJsonObject rows = look.value(QStringLiteral("rows")).toObject();
    for (auto it = palette.cbegin(); it != palette.cend(); ++it) {
        QJsonObject r = rows.value(it.key()).toObject();
        if (r.contains(QStringLiteral("color"))) {
            r.insert(QStringLiteral("color"), it.value());
            rows.insert(it.key(), r);
        }
    }
    look.insert(QStringLiteral("rows"), rows);
    return look;
}
} // namespace

namespace ProfileDisplayRows
{
QVector<Element> meshSection(const MeshSectionAccess &access)
{
    QVector<Element> rows;
    if (!access.options)
        return rows;
    const QPointer<MeshProfilePlotOptions> o = access.options;
    // Getters fall back to defaults once the options are gone; setters do nothing then.
    const auto pen = [o](QPen (MeshProfilePlotOptions::*get)() const) {
        return [o, get] { return o ? (o.data()->*get)() : QPen(); };
    };
    const auto setPen = [o](void (MeshProfilePlotOptions::*set)(const QPen &)) {
        return [o, set](const QPen &p) {
            if (o)
                (o.data()->*set)(p);
        };
    };
    const auto brush = [o](QBrush (MeshProfilePlotOptions::*get)() const) {
        return [o, get] { return o ? (o.data()->*get)() : QBrush(); };
    };
    const auto setBrush = [o](void (MeshProfilePlotOptions::*set)(const QBrush &)) {
        return [o, set](const QBrush &b) {
            if (o)
                (o.data()->*set)(b);
        };
    };
    const auto flag = [o](bool (MeshProfilePlotOptions::*get)() const,
                          void (MeshProfilePlotOptions::*set)(bool), Element &e) {
        e.visible = [o, get] { return o ? (o.data()->*get)() : false; };
        e.setVisible = [o, set](bool on) {
            if (o)
                (o.data()->*set)(on);
        };
    };

    // Section
    Element ground = row("ground", tr("Ground line"), tr("Section"), Kind::Line);
    bindPen(ground, pen(&MeshProfilePlotOptions::groundLinePen),
            setPen(&MeshProfilePlotOptions::setGroundLinePen));
    rows << ground;
    Element soil = row("soil", tr("Soil fill"), QString(), Kind::Fill);
    bindBrush(soil, brush(&MeshProfilePlotOptions::soilFill),
              setBrush(&MeshProfilePlotOptions::setSoilFill));
    rows << soil;
    Element cells = row("cells", tr("Cell boundaries"), QString(), Kind::Fill);
    flag(&MeshProfilePlotOptions::showCellBoundaries, &MeshProfilePlotOptions::setShowCellBoundaries,
         cells);
    cells.color = [o] { return o ? o->cellBoundaryColor() : QColor(); };
    cells.setColor = [o](const QColor &c) {
        if (o)
            o->setCellBoundaryColor(c);
    };
    rows << cells;

    // Water
    Element surface = row("surface", tr("Water surface"), tr("Water"), Kind::Line);
    bindPen(surface, pen(&MeshProfilePlotOptions::wseLinePen),
            setPen(&MeshProfilePlotOptions::setWseLinePen));
    flag(&MeshProfilePlotOptions::showWseLine, &MeshProfilePlotOptions::setShowWseLine, surface);
    rows << surface;
    Element depth = row("depth", tr("Depth fill"), QString(), Kind::Fill);
    bindBrush(depth, brush(&MeshProfilePlotOptions::depthFillBrush),
              setBrush(&MeshProfilePlotOptions::setDepthFillBrush));
    flag(&MeshProfilePlotOptions::showDepthFill, &MeshProfilePlotOptions::setShowDepthFill, depth);
    rows << depth;
    Element max = row("max", tr("Maximum level"), QString(), Kind::Line);
    bindPen(max, pen(&MeshProfilePlotOptions::maxEnvelopePen),
            setPen(&MeshProfilePlotOptions::setMaxEnvelopePen));
    flag(&MeshProfilePlotOptions::showMaxEnvelopeLine,
         &MeshProfilePlotOptions::setShowMaxEnvelopeLine, max);
    rows << max;
    Element maxFill = row("maxfill", tr("Maximum fill"), QString(), Kind::Fill);
    bindBrush(maxFill, brush(&MeshProfilePlotOptions::maxEnvelopeBrush),
              setBrush(&MeshProfilePlotOptions::setMaxEnvelopeBrush));
    flag(&MeshProfilePlotOptions::showMaxEnvelopeFill,
         &MeshProfilePlotOptions::setShowMaxEnvelopeFill, maxFill);
    rows << maxFill;

    // Groundwater
    rows << groundwaterRows(access.groundwater);

    // Series: other sources' elevations, then scalar tracks.
    rows << seriesRows(access, ProfileSection::SeriesRole::Elevation);
    rows << seriesRows(access, ProfileSection::SeriesRole::Scalar);

    // Annotations
    Element marker = row("marker", tr("Marker and readout"), tr("Annotations"), Kind::Line);
    bindPen(marker, pen(&MeshProfilePlotOptions::cursorLinePen),
            setPen(&MeshProfilePlotOptions::setCursorLinePen));
    if (access.markerShown && access.setMarkerShown) {
        marker.visible = access.markerShown;
        marker.setVisible = access.setMarkerShown;
    }
    rows << marker;
    Element legend = row("legend", tr("Legend"), QString(), Kind::Toggle);
    flag(&MeshProfilePlotOptions::legendVisible, &MeshProfilePlotOptions::setLegendVisible, legend);
    rows << legend;
    Element time = row("time", tr("Time label"), QString(), Kind::Toggle);
    flag(&MeshProfilePlotOptions::showTimeLabel, &MeshProfilePlotOptions::setShowTimeLabel, time);
    rows << time;
    return rows;
}

QStringList meshSectionLooks()
{
    return {QStringLiteral("Standard"), QStringLiteral("Presentation"), QStringLiteral("Print")};
}

namespace
{
/** @brief What a new section draws, read from fresh options (and the marker shown). */
QJsonObject freshStyle(bool withVisibility)
{
    MeshProfilePlotOptions options;
    GroundwaterSectionStyle groundwater;
    MeshSectionAccess access;
    access.options = &options;
    access.groundwater = &groundwater;
    access.markerShown = [] { return true; };
    access.setMarkerShown = [](bool) {};
    ProfileElementModel model;
    model.setElements(meshSection(access));
    return model.styleOf(withVisibility);
}
} // namespace

QJsonObject meshSectionLook(const QString &name)
{
    // The mock's palettes, over Standard's widths, patterns and opacities.
    static const QHash<QString, QHash<QString, QString>> palettes{
        {QStringLiteral("Presentation"),
         {{"ground", "#1e1b16"},
          {"soil", "#c9b48a"},
          {"cells", "#b3125e"},
          {"surface", "#0b4f8a"},
          {"depth", "#6fb3e8"},
          {"max", "#0b4f8a"},
          {"maxfill", "#6fb3e8"},
          {"table", "#0a5e4d"},
          {"marker", "#c2410c"}}},
        {QStringLiteral("Print"),
         {{"ground", "#222222"},
          {"soil", "#e6e6e6"},
          {"cells", "#555555"},
          {"surface", "#333333"},
          {"depth", "#c4c4c4"},
          {"max", "#555555"},
          {"maxfill", "#dddddd"},
          {"table", "#6b6b6b"},
          {"marker", "#000000"}}},
    };
    if (!meshSectionLooks().contains(name))
        return {};
    return withPalette(freshStyle(false), palettes.value(name)); // Standard: no palette
}

QJsonObject meshSectionDefaults()
{
    return freshStyle(true);
}

QString trackId(openswmmvis::plot::PlotAttribute attribute)
{
    return QStringLiteral("track:") + QString::number(int(attribute));
}

QString trackId(const QString &species, bool nodeScope)
{
    return QStringLiteral("track:species:") + species +
           (nodeScope ? QStringLiteral("@node") : QStringLiteral("@link"));
}

QVector<Element> networkProfile(const NetworkProfileAccess &access)
{
    using O = ProfilePlotOptions;
    QVector<Element> rows;
    if (!access.options)
        return rows;
    const QPointer<O> o = access.options;
    // Getters fall back to defaults once the options are gone; setters do nothing then.
    const auto pen = [o](QPen (O::*get)() const) {
        return [o, get] { return o ? (o.data()->*get)() : QPen(); };
    };
    const auto setPen = [o](void (O::*set)(const QPen &)) {
        return [o, set](const QPen &p) {
            if (o)
                (o.data()->*set)(p);
        };
    };
    const auto brush = [o](QBrush (O::*get)() const) {
        return [o, get] { return o ? (o.data()->*get)() : QBrush(); };
    };
    const auto setBrush = [o](void (O::*set)(const QBrush &)) {
        return [o, set](const QBrush &b) {
            if (o)
                (o.data()->*set)(b);
        };
    };
    const auto flag = [o](bool (O::*get)() const, void (O::*set)(bool), Element &e) {
        e.visible = [o, get] { return o ? (o.data()->*get)() : false; };
        e.setVisible = [o, set](bool on) {
            if (o)
                (o.data()->*set)(on);
        };
    };
    const auto color = [o](QColor (O::*get)() const, void (O::*set)(const QColor &), Element &e) {
        e.color = [o, get] { return o ? (o.data()->*get)() : QColor(); };
        e.setColor = [o, get, set](const QColor &c) {
            if (!o)
                return;
            QColor keep = c;
            keep.setAlpha((o.data()->*get)().alpha());
            (o.data()->*set)(keep);
        };
    };

    // Ground and structures
    Element ground = row("ground", tr("Ground line"), tr("Ground and structures"), Kind::Line);
    bindPen(ground, pen(&O::groundLinePen), setPen(&O::setGroundLinePen));
    rows << ground;
    Element soil = row("soil", tr("Soil fill"), QString(), Kind::Fill);
    color(&O::soilFill, &O::setSoilFill, soil);
    soil.opacity = [o] { return o ? o->soilFill().alphaF() : 1.0; };
    soil.setOpacity = [o](double v) {
        if (!o)
            return;
        QColor c = o->soilFill();
        c.setAlpha(qRound(v * 255.0));
        o->setSoilFill(c);
    };
    rows << soil;
    Element nodes = row("nodes", tr("Manholes and storage"), QString(), Kind::Fill);
    nodes.color = [o] { return o ? o->junctionFill() : QColor(); };
    nodes.setColor = [o](const QColor &c) {
        if (!o)
            return;
        o->setJunctionFill(c);
        o->setStorageFill(c);
    };
    rows << nodes;
    Element pipes = row("pipes", tr("Pipes"), QString(), Kind::Fill);
    color(&O::conduitFill, &O::setConduitFill, pipes);
    rows << pipes;

    // Hydraulics
    Element hgl = row("hgl", tr("Hydraulic grade line"), tr("Hydraulics"), Kind::Line);
    bindPen(hgl, pen(&O::hglLinePen), setPen(&O::setHglLinePen));
    flag(&O::currentHglLine, &O::setCurrentHglLine, hgl);
    rows << hgl;
    Element egl = row("egl", tr("Energy grade line"), QString(), Kind::Line);
    bindPen(egl, pen(&O::eglLinePen), setPen(&O::setEglLinePen));
    flag(&O::currentEgl, &O::setCurrentEgl, egl);
    rows << egl;
    Element water = row("water", tr("Water in pipes"), QString(), Kind::Fill);
    bindBrush(water, brush(&O::hglFillBrush), setBrush(&O::setHglFillBrush));
    flag(&O::currentHglFill, &O::setCurrentHglFill, water);
    rows << water;
    Element surcharge = row("surcharge", tr("Pressure above the crown"), QString(), Kind::Fill);
    bindBrush(surcharge, brush(&O::surchargeFillBrush), setBrush(&O::setSurchargeFillBrush));
    flag(&O::showSurchargeBand, &O::setShowSurchargeBand, surcharge);
    rows << surcharge;
    Element flooding = row("flooding", tr("Flooding at nodes"), QString(), Kind::Fill);
    color(&O::floodColor, &O::setFloodColor, flooding);
    flag(&O::showFloodingGlyphs, &O::setShowFloodingGlyphs, flooding);
    rows << flooding;
    Element arrows = row("arrows", tr("Flow arrows"), QString(), Kind::Line);
    bindPen(arrows, pen(&O::flowChevronPen), setPen(&O::setFlowChevronPen));
    flag(&O::showFlowChevrons, &O::setShowFlowChevrons, arrows);
    rows << arrows;

    // Overland and LID
    Element inundation = row("inundation", tr("2D inundation"), tr("Overland and LID"), Kind::Fill);
    bindBrush(inundation, brush(&O::inundation2DFillBrush), setBrush(&O::setInundation2DFillBrush));
    flag(&O::show2DInundation, &O::setShow2DInundation, inundation);
    rows << inundation;
    Element maxInundation = row("maxinundation", tr("2D maximum inundation"), QString(), Kind::Fill);
    bindBrush(maxInundation, brush(&O::maxInundation2DFillBrush),
              setBrush(&O::setMaxInundation2DFillBrush));
    flag(&O::showMax2DInundation, &O::setShowMax2DInundation, maxInundation);
    rows << maxInundation;
    if (access.lidWaterShown && access.setLidWaterShown) {
        Element lid = row("lidwater", tr("LID water"), QString(), Kind::Toggle);
        lid.visible = access.lidWaterShown;
        lid.setVisible = access.setLidWaterShown;
        rows << lid;
    }
    if (access.lidHeadShown && access.setLidHeadShown) {
        Element head = row("lidhead", tr("LID head"), QString(), Kind::Toggle);
        head.visible = access.lidHeadShown;
        head.setVisible = access.setLidHeadShown;
        rows << head;
    }

    // Groundwater
    rows << groundwaterRows(access.groundwater);

    // Compared runs: each run's own HGL, and whether it is drawn.
    if (access.runs.size() > 1) {
        QString group = tr("Compared runs");
        for (const NetworkRun &run : access.runs) {
            Element e = row(QStringLiteral("run:") + run.id, run.name, group, Kind::Line);
            group.clear();
            e.inLooks = false;
            if (run.shown && run.setShown) {
                e.visible = run.shown;
                e.setVisible = run.setShown;
            }
            if (run.pen && run.setPen)
                bindPen(e, run.pen, run.setPen);
            rows << e;
        }
    }

    // Tracks: one row per track shown; Remove hides it.
    if (access.tracks) {
        const QPointer<ProfileAttributeTrackOptions> t = access.tracks;
        QString group = tr("Tracks");
        for (const auto attribute : t->visibleAttributes()) {
            Element e = row(trackId(attribute), openswmmvis::plot::labelFor(attribute), group,
                            Kind::Line);
            group.clear();
            e.inLooks = false;
            e.removable = true;
            bindPen(
                e, [t, attribute] { return t ? t->penFor(attribute) : QPen(); },
                [t, attribute](const QPen &p) {
                    if (t)
                        t->setPenFor(attribute, p);
                });
            rows << e;
        }
        for (const auto &[species, nodeScope] : t->visibleSpeciesTracks()) {
            Element e = row(trackId(species, nodeScope),
                            nodeScope ? tr("%1 at nodes").arg(species)
                                      : tr("%1 in links").arg(species),
                            group, Kind::Line);
            group.clear();
            e.inLooks = false;
            e.removable = true;
            const QString sp = species;
            const bool node = nodeScope;
            bindPen(
                e, [t, sp, node] { return t ? t->speciesTrackPenFor(sp, node) : QPen(); },
                [t, sp, node](const QPen &p) {
                    if (t)
                        t->setSpeciesTrackPenFor(sp, node, p);
                });
            rows << e;
        }
    }

    // Labels
    Element nodeNames = row("nodenames", tr("Node names"), tr("Labels"), Kind::Toggle);
    flag(&O::showNodePills, &O::setShowNodePills, nodeNames);
    rows << nodeNames;
    Element pipeLabels = row("pipelabels", tr("Pipe labels"), QString(), Kind::Toggle);
    flag(&O::showLinkStrip, &O::setShowLinkStrip, pipeLabels);
    rows << pipeLabels;
    Element legend = row("legend", tr("Legend"), QString(), Kind::Toggle);
    flag(&O::legendVisible, &O::setLegendVisible, legend);
    rows << legend;
    Element time = row("time", tr("Time label"), QString(), Kind::Toggle);
    flag(&O::showTimeLabel, &O::setShowTimeLabel, time);
    rows << time;
    Element marker = row("marker", tr("Marker and readout"), QString(), Kind::Line);
    bindPen(marker, pen(&O::cursorLinePen), setPen(&O::setCursorLinePen));
    if (access.markerShown && access.setMarkerShown) {
        marker.visible = access.markerShown;
        marker.setVisible = access.setMarkerShown;
    }
    rows << marker;
    return rows;
}

QStringList networkProfileLooks()
{
    return {QStringLiteral("Standard"), QStringLiteral("Presentation"), QStringLiteral("Print")};
}

namespace
{
/** @brief What a new 1D profile draws: fresh options, LID water on, LID head and marker off. */
QJsonObject freshNetworkStyle(bool withVisibility)
{
    ProfilePlotOptions options;
    GroundwaterSectionStyle groundwater;
    NetworkProfileAccess access;
    access.options = &options;
    access.groundwater = &groundwater;
    access.lidWaterShown = [] { return true; };
    access.setLidWaterShown = [](bool) {};
    access.lidHeadShown = [] { return false; };
    access.setLidHeadShown = [](bool) {};
    access.markerShown = [] { return false; };
    access.setMarkerShown = [](bool) {};
    ProfileElementModel model;
    model.setElements(networkProfile(access));
    return model.styleOf(withVisibility);
}
} // namespace

QJsonObject networkProfileLook(const QString &name)
{
    static const QHash<QString, QHash<QString, QString>> palettes{
        {QStringLiteral("Presentation"),
         {{"ground", "#1e1b16"},
          {"soil", "#c9b48a"},
          {"hgl", "#0b4f8a"},
          {"egl", "#0e7c66"},
          {"water", "#6fb3e8"},
          {"surcharge", "#e5484d"},
          {"flooding", "#c2410c"},
          {"arrows", "#0b4f8a"},
          {"inundation", "#6fb3e8"},
          {"maxinundation", "#2f7fd0"},
          {"table", "#0a5e4d"},
          {"marker", "#c2410c"}}},
        {QStringLiteral("Print"),
         {{"ground", "#222222"},
          {"soil", "#e6e6e6"},
          {"nodes", "#ffffff"},
          {"pipes", "#f2f2f2"},
          {"hgl", "#333333"},
          {"egl", "#555555"},
          {"water", "#c4c4c4"},
          {"surcharge", "#9a9a9a"},
          {"flooding", "#444444"},
          {"arrows", "#333333"},
          {"inundation", "#bdbdbd"},
          {"maxinundation", "#dddddd"},
          {"table", "#6b6b6b"},
          {"marker", "#000000"}}},
    };
    if (!networkProfileLooks().contains(name))
        return {};
    return withPalette(freshNetworkStyle(false), palettes.value(name));
}

QJsonObject networkProfileDefaults()
{
    return freshNetworkStyle(true);
}
} // namespace ProfileDisplayRows
