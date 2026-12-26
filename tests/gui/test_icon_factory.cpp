// UI redesign P3 — IconFactory / ThemedIconEngine: every catalog icon
// alias renders a non-null themed pixmap, glyph colors differ between
// light scheme, dark scheme, and disabled mode (the whole point of the
// engine), repeated requests hit the pixmap cache stably, and unknown
// aliases yield null icons instead of crashing.
//
// Links the real swmmvis.qrc so aliases resolve exactly as in the app.

/**
 * @file      test_icon_factory.cpp
 * @brief     Tests for icon factory.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <QtTest/QtTest>

#include <QDir>
#include <QFile>
#include <QFont>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QRegularExpression>
#include <QSvgRenderer>
#include <QImage>
#include <QPixmap>

#include <algorithm>
#include <cmath>

#include "ui/actioncatalog.h"
#include "ui/theme/iconfactory.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

using openswmmvis::ui::IconFactory;
using openswmmvis::ui::ThemeManager;
using openswmmvis::ui::kActionCatalog;

namespace
{
struct ReviewedIcon {
    const char *alias;
    const char *action;
    const char *label;
};
const ReviewedIcon reviewedIcons[] = {
    {"Aquifer", "actionNewAquifer", "Aquifer (1D)"},
    {"GW2DParams", "actionMesh2DGWParams", "Aquifer parameters (2D)"},
    {"GW2DSettings", "actionMesh2DGWSettings", "Groundwater model settings (2D)"},
    {"AssignGroundwater", "actionAssignGroundwater", "Assign groundwater"},
    {"GW2DInit", "actionMesh2DGWInitCond", "Groundwater initial state"},
    {"Select", "actionSelect", "Pointer / rectangle selection"},
    {"SelectByPolygon", "actionSelectByPolygon", "Polygon selection"},
    {"SelectTriNode", "actionMeshSelectVertex", "Mesh vertex selection"},
    {"SelectTriEdge", "actionMeshSelectEdge", "Mesh edge selection"},
    {"SelectCell", "actionPick2DCells", "Results cell selection"},
    {"MeshAssignRaster", "actionMeshAssignFromRaster", "Assign raster to cells"},
    {"MeshAssignVector", "actionMeshAssignFromVector", "Assign features to cells"},
    {"Profile", "actionPlotProfile", "Network profile"},
    {"Profile2D", "actionPlotProfile2D", "2D section profile"},
    {"Saved2DSections", "actionSaved2DSections", "Saved 2D sections"},
    {"ImportGIS", "actionImportFeatureLayer", "Import GIS features"},
    {"ExportMap", "actionExportMap", "Export map"},
    {"Export2DResults", "actionExport2DResults", "Export 2D results"},
    {"Style", "actionSetStyle", "Results appearance"},
    {"Pollutant", "actionNewPollutant", "Pollutant"},
    {"ReactionSystem", "actionEditReactionSystem", "Reaction system / species"},
};

/*! Every alias the Layers tree can show: the dispatch in src/ui/panels/layertreepanel.cpp
 *  (iconAliasForSwmmCategory, iconAliasForResultKey, iconAliasForSublayer) and the category rows. */
const char *const kLayerTreeAliases[] = {
    "MeshTerrain",
    "MeshEdges",
    "MeshVertices",
    "MeshBoundary",
    "CoupledNodes",
    "CoupledCells",
    "GroundwaterWell",
    "DepthFill",
    "DepthBands",
    "DepthIsolines",
    "ElevationBands",
    "ElevationIsolines",
    "VelocityVectors",
    "FlowArrows",
    "FlowStreaks",
    "VelocityMagnitude",
    "WaterSurface",
    "ResultRamp",
    "Concentration",
    "SoilMoisture",
    "Infiltration",
    "Evaporation",
    "Exchange",
    "BalanceError",
    "Turbulence",
    "Roughness",
    "GroundwaterTable",
    "GroundwaterFlow",
    "Thermometer",
    "Snow",
    "Rainfall",
    "Junction",
    "Outfall",
    "Storage",
    "Divider",
    "Polyline",
    "Pump",
    "Orifice",
    "Weir",
    "Outlet",
    "Subcatchment",
    "Layers",
    "CreateMesh",
    "Chart",
    "AddVector",
    "AddRaster",
    "Globe",
    "TableView",
    "PipeFullness",
};

/*! Rows shown together under one layer: the kinds of a SWMM model layer, and the rows of a 2D
 *  mesh with its results (mesh drawing, couplings, contours, vectors, result variables). */
const QStringList kSwmmLayerRows{
    "Junction", "Outfall", "Storage", "Divider", "Polyline", "Pump",
    "Orifice",  "Weir",    "Outlet",  "Subcatchment", "Rainfall"};
const QStringList kMeshLayerRows{
    "MeshTerrain",     "MeshEdges",        "MeshVertices",     "MeshBoundary",
    "CoupledNodes",    "CoupledCells",     "GroundwaterWell",  "ElevationBands",
    "ElevationIsolines", "DepthFill",      "DepthBands",       "DepthIsolines",
    "VelocityVectors", "FlowArrows",       "FlowStreaks",      "WaterSurface",
    "VelocityMagnitude", "Infiltration",   "GroundwaterTable", "GroundwaterFlow",
    "SoilMoisture",    "Concentration",    "Roughness",        "BalanceError",
    "Turbulence",      "Exchange",         "ResultRamp",       "Thermometer",
    "Snow",            "Rainfall",         "Evaporation"};

/**
 * @brief Describe how an SVG departs from the icon style (design spec section 6).
 * @param svg Resource bytes.
 * @return Empty when the drawing is on the 24 px grid, outline only, with 1.5 px strokes that
 *   have round caps and joins, and uses only the two sentinel colors (#777777 glyph, #0071BF
 *   accent; tints are fills in one of them); otherwise the first rule it breaks.
 */
QString styleProblem(const QByteArray &svg)
{
    const QString text = QString::fromUtf8(svg);
    if (!text.contains(QLatin1String("viewBox=\"0 0 24 24\"")))
        return QStringLiteral("not on the 24 px grid");
    if (!text.contains(QLatin1String("fill=\"none\"")))
        return QStringLiteral("not an outline drawing");
    static const QRegularExpression width(QStringLiteral("stroke-width=\"([^\"]*)\""));
    for (auto it = width.globalMatch(text); it.hasNext();) {
        const QString value = it.next().captured(1);
        if (value != QLatin1String("1.5"))
            return QStringLiteral("stroke width %1").arg(value);
    }
    static const QRegularExpression stroke(QStringLiteral("stroke=\"#"));
    const qsizetype strokes = text.count(stroke);
    if (strokes == 0)
        return QStringLiteral("no stroked outline");
    if (text.count(QLatin1String("stroke-linecap=\"round\"")) != strokes ||
        text.count(QLatin1String("stroke-linejoin=\"round\"")) != strokes)
        return QStringLiteral("caps or joins are not round");
    static const QRegularExpression color(QStringLiteral("#(?:[0-9A-Fa-f]{6}|[0-9A-Fa-f]{3})\\b"));
    for (auto it = color.globalMatch(text); it.hasNext();) {
        const QString value = it.next().captured(0).toUpper();
        if (value != QLatin1String("#777777") && value != QLatin1String("#0071BF"))
            return QStringLiteral("color %1").arg(value);
    }
    return {};
}

/**
 *
 * @brief Check whether the first matching catalog action uses the reviewed icon alias.
 * @param icon Borrowed fixture with valid alias/action C strings.
 * @return True for an exact action objectName and matching alias, false for a
 * different alias or absent action. Does not inspect a live main-window action.
 *
 */
bool receivesCatalogTheme(const ReviewedIcon &icon)
{
    for (const auto &entry : kActionCatalog)
        if (QLatin1String(entry.objectName) == QLatin1String(icon.action))
            return QLatin1String(entry.icon) == QLatin1String(icon.alias);
    return false;
}

/**
 *
 * @brief Mirror the catalog icon sweep for one reviewed binding.
 * @param icon Borrowed fixture with valid alias/action C strings.
 * @return Owned themed icon for a matching catalog binding, otherwise a direct
 * Qt resource icon. Missing resources can yield null; no action is mutated.
 *
 */
QIcon effectiveReviewedIcon(const ReviewedIcon &icon)
{
    // Mirrors the final registerActions() icon sweep. The sole uncataloged
    // reviewed action currently starts with its raw qrc icon in swmmvis.cpp.
    return receivesCatalogTheme(icon)
               ? IconFactory::icon(QLatin1String(icon.alias))
               : QIcon(QStringLiteral(":/swmmvis/%1").arg(QLatin1String(icon.alias)));
}
}

class TestIconFactory : public QObject
{
    Q_OBJECT

private slots:
    void cleanup();

    void registeredSvgResourcesHaveExplicitThemePolicy();
    void writeReviewContactSheets();
    void cellSelectionUsesThemedCatalogBinding();
    void reviewedGlyphsStayInsideCanvas();
    void reviewedAliasesRenderAcrossStatesAndSizes();
    void allCatalogAliasesRender();
    void schemesAndModesDiffer();
    void twoToneGlyphsFollowTheState();
    void barGlyphsAreOneTone();
    void commandAndLayerTreeGlyphsCarryTheNewStyle();
    void eachCommandHasItsOwnGlyph();
    void layerRowsAreToldApartAtSixteenPixels();
    void crossSectionDiagramsSitOnTheGrid();
    void cacheIsStable();
    void unknownAliasIsNull();
};

/**
 *
 * @brief Restore the process theme singleton to System mode and automatic contrast after each
 * case, rather than restoring the prior mode.
 *
 */
void TestIconFactory::cleanup()
{
    ThemeManager::instance()->setMode(ThemeManager::Mode::System);
    ThemeManager::instance()->setContrastPreference(ThemeManager::Preference::Automatic);
}

/**
 *
 * @brief Require every nonempty catalog alias to resolve to a non-null icon and a non-null
 * twenty-pixel pixmap.
 *
 */
void TestIconFactory::allCatalogAliasesRender()
{
    for (const auto &entry : kActionCatalog) {
        if (!entry.icon || !*entry.icon)
            continue;
        const QString alias = QString::fromLatin1(entry.icon);
        const QIcon icon = IconFactory::icon(alias);
        QVERIFY2(!icon.isNull(),
                 qPrintable(QStringLiteral("alias '%1' (entry '%2') did not resolve")
                                .arg(alias, QLatin1String(entry.id))));
        const QPixmap pm = icon.pixmap(20, 20);
        QVERIFY2(!pm.isNull(),
                 qPrintable(QStringLiteral("alias '%1' rendered a null pixmap").arg(alias)));
    }
}

/**
 *
 * @brief Require the Open icon to render differently for light/dark schemes and normal/disabled
 * modes at twenty-four pixels.
 *
 */
void TestIconFactory::schemesAndModesDiffer()
{
    auto *theme = ThemeManager::instance();
    const QIcon icon = IconFactory::icon(QStringLiteral("Open"));
    QVERIFY(!icon.isNull());

    theme->setMode(ThemeManager::Mode::Light);
    const QImage light = icon.pixmap(24, 24, QIcon::Normal).toImage();
    const QImage lightDisabled = icon.pixmap(24, 24, QIcon::Disabled).toImage();

    theme->setMode(ThemeManager::Mode::Dark);
    const QImage dark = icon.pixmap(24, 24, QIcon::Normal).toImage();

    QVERIFY(!light.isNull() && !dark.isNull());
    QVERIFY2(light != dark, "light and dark renders are identical — "
                            "glyph substitution is not happening");
    QVERIFY2(light != lightDisabled, "normal and disabled renders are identical");
}

/**
 * @brief Design spec §6, Icons: glyphs carry two tones, the glyph gray `#777777` and the accent
 * `#0071BF`. Normal = text + accent; Selected = one tone (the selection text); Disabled = both
 * tones mixed 42 % toward the window; checked (state On) = one tone, `accentInk`. Read from a
 * test glyph whose left half is the gray and right half the accent, in every scheme.
 */
void TestIconFactory::twoToneGlyphsFollowTheState()
{
    using openswmmvis::ui::ThemeColors;
    const QIcon icon = IconFactory::icon(QStringLiteral("IconFactoryTestTwoTone"));
    QVERIFY(!icon.isNull());
    const auto mixed = [](const QColor &tone, const QColor &surface) {
        constexpr qreal share = 0.42;
        return QColor(int(tone.red() * share + surface.red() * (1.0 - share)),
                      int(tone.green() * share + surface.green() * (1.0 - share)),
                      int(tone.blue() * share + surface.blue() * (1.0 - share)));
    };
    const auto tones = [&icon](QIcon::Mode mode, QIcon::State state) {
        const QImage image = icon.pixmap(QSize(24, 24), 1.0, mode, state).toImage();
        return std::pair<QRgb, QRgb>(image.pixel(6, 12), image.pixel(17, 12));
    };
    auto *theme = ThemeManager::instance();
    for (const auto contrast : {ThemeManager::Preference::Off, ThemeManager::Preference::On}) {
        theme->setContrastPreference(contrast);
        for (const auto scheme : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
            theme->setMode(scheme);
            const ThemeColors &c = theme->colors();
            const QString where =
                QStringLiteral("scheme %1 contrast %2").arg(int(scheme)).arg(int(contrast));
            const auto [glyph, accent] = tones(QIcon::Normal, QIcon::Off);
            QVERIFY2(glyph == c.text.rgb(), qPrintable(where + QStringLiteral(" normal glyph")));
            QVERIFY2(accent == c.accent.rgb(),
                     qPrintable(where + QStringLiteral(" normal accent")));
            const auto [selectedGlyph, selectedAccent] = tones(QIcon::Selected, QIcon::Off);
            QVERIFY2(selectedGlyph == c.selectionText.rgb() &&
                         selectedAccent == c.selectionText.rgb(),
                     qPrintable(where + QStringLiteral(" selected")));
            const auto [disabledGlyph, disabledAccent] = tones(QIcon::Disabled, QIcon::Off);
            QVERIFY2(disabledGlyph == mixed(c.text, c.surfaceWindow).rgb() &&
                         disabledAccent == mixed(c.accent, c.surfaceWindow).rgb(),
                     qPrintable(where + QStringLiteral(" disabled")));
            const auto [checkedGlyph, checkedAccent] = tones(QIcon::Normal, QIcon::On);
            QVERIFY2(checkedGlyph == c.accentInk.rgb() && checkedAccent == c.accentInk.rgb(),
                     qPrintable(where + QStringLiteral(" checked")));
        }
    }
}

/**
 * @brief Plan section 4.5: on the status bar a glyph is one tone, the white of the bar's values
 * (mock `main_window_*`: the CRS globe), so it reads on the ink bar in every scheme; Disabled mixes
 * that tone 42 % toward the bar. Read from the two-tone test glyph: both halves draw the same
 * color, at least 4.5:1 against `barSurface`.
 */
void TestIconFactory::barGlyphsAreOneTone()
{
    using openswmmvis::ui::ThemeColors;
    const QIcon icon =
        IconFactory::icon(QStringLiteral("IconFactoryTestTwoTone"), IconFactory::Surface::Bar);
    QVERIFY(!icon.isNull());
    const auto luminance = [](const QColor &color) {
        const auto channel = [](qreal v) {
            return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * channel(color.redF()) + 0.7152 * channel(color.greenF()) +
               0.0722 * channel(color.blueF());
    };
    const auto contrast = [&luminance](const QColor &a, const QColor &b) {
        const qreal la = luminance(a), lb = luminance(b);
        return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
    };
    auto *theme = ThemeManager::instance();
    for (const auto preference : {ThemeManager::Preference::Off, ThemeManager::Preference::On}) {
        theme->setContrastPreference(preference);
        for (const auto scheme : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
            theme->setMode(scheme);
            const ThemeColors &c = theme->colors();
            const QString where =
                QStringLiteral("scheme %1 contrast %2").arg(int(scheme)).arg(int(preference));
            const QImage normal = icon.pixmap(QSize(24, 24), 1.0).toImage();
            const QColor glyph = normal.pixelColor(6, 12);
            QVERIFY2(glyph == normal.pixelColor(17, 12),
                     qPrintable(where + QStringLiteral(" one tone")));
            QVERIFY2(contrast(glyph, c.barSurface) >= 4.5,
                     qPrintable(where +
                                QStringLiteral(" contrast %1").arg(contrast(glyph, c.barSurface))));
            const QImage disabled = icon.pixmap(QSize(24, 24), 1.0, QIcon::Disabled).toImage();
            QVERIFY2(disabled.pixelColor(6, 12) == disabled.pixelColor(17, 12) &&
                         disabled.pixelColor(6, 12) != glyph,
                     qPrintable(where + QStringLiteral(" disabled")));
        }
    }
}

/**
 * @brief V5: every glyph a command or a Layers-tree row shows (batch 1), and every other chrome
 * SVG of the dock, panel, dialog and playback toolbars (batch 2), is drawn in the new style
 * (design spec section 6), read from the resource the alias resolves to. The rule status badges
 * keep their status colors (section 4.5) and are the only exception.
 */
void TestIconFactory::commandAndLayerTreeGlyphsCarryTheNewStyle()
{
    const QStringList statusBadges{QStringLiteral("RuleValid"), QStringLiteral("RuleInvalid"),
                                   QStringLiteral("RulePending")};
    QStringList aliases;
    for (const auto &entry : kActionCatalog)
        if (*entry.icon)
            aliases << QLatin1String(entry.icon);
    for (const char *alias : kLayerTreeAliases)
        aliases << QLatin1String(alias);
    for (const QString &alias : QDir(QStringLiteral(":/swmmvis")).entryList(QDir::Files))
        if (!statusBadges.contains(alias) && alias != QLatin1String("IconFactoryTestTwoTone"))
            aliases << alias; // the probe of twoToneGlyphsFollowTheState is two filled halves
    aliases.removeDuplicates();
    QStringList problems;
    for (const QString &alias : aliases) {
        QFile file(QStringLiteral(":/swmmvis/%1").arg(alias));
        QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(alias));
        const QByteArray bytes = file.readAll();
        if (!bytes.contains("<svg"))
            continue; // the splash screen collage is a picture, not a glyph
        const QString problem = styleProblem(bytes);
        if (!problem.isEmpty())
            problems << alias + QStringLiteral(": ") + problem;
    }
    QVERIFY2(problems.isEmpty(), qPrintable(QStringLiteral("%1 of %2 glyphs: %3")
                                                .arg(problems.size())
                                                .arg(aliases.size())
                                                .arg(problems.join(QStringLiteral("; ")))));
}

/**
 * @brief V5: one drawing per command (design spec section 6). No two commands share an alias,
 * except the Toggle and Focus commands of one dock (one panel, one glyph), and no two aliases
 * resolve to the same drawing.
 */
void TestIconFactory::eachCommandHasItsOwnGlyph()
{
    static const QRegularExpression dock(QStringLiteral("^action(?:Toggle|Focus)(Dock\\w+)$"));
    QHash<QString, QString> commandOf;
    QHash<QByteArray, QString> aliasOf;
    QStringList clashes;
    for (const auto &entry : kActionCatalog) {
        if (!*entry.icon)
            continue;
        const QString alias = QLatin1String(entry.icon);
        const QRegularExpressionMatch match = dock.match(QLatin1String(entry.objectName));
        const QString command =
            match.hasMatch() ? match.captured(1) : QString::fromLatin1(entry.objectName);
        if (commandOf.contains(alias) && commandOf.value(alias) != command)
            clashes << QStringLiteral("%1 shows on %2 and %3")
                           .arg(alias, commandOf.value(alias), command);
        commandOf.insert(alias, command);
        QFile file(QStringLiteral(":/swmmvis/%1").arg(alias));
        QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(alias));
        const QByteArray drawing = file.readAll();
        if (aliasOf.contains(drawing) && aliasOf.value(drawing) != alias)
            clashes << QStringLiteral("%1 draws the same as %2").arg(alias, aliasOf.value(drawing));
        aliasOf.insert(drawing, alias);
    }
    QVERIFY2(clashes.isEmpty(), qPrintable(clashes.join(QStringLiteral("; "))));
}

/**
 * @brief V5: the rows of one layer are told apart at 16 px (section 4.5 clarity rule) in light
 * and dark, in Normal, Disabled and the one-tone Selected state: every pair differs in at least
 * eight pixels, over the surface the row is painted on. A pixel differs when a channel moves by
 * more than 28 % of the state's ink-to-surface contrast (64 levels for text on the light window;
 * a disabled glyph is drawn at 42 % of that contrast, so a fixed level would never be reached).
 */
void TestIconFactory::layerRowsAreToldApartAtSixteenPixels()
{
    constexpr int kMinDifferentPixels = 8; // the sample depth/elevation pair differed in 2
    const auto picture = [](const QString &alias, QIcon::Mode mode, const QColor &surface) {
        QImage image(16, 16, QImage::Format_RGB32);
        image.fill(surface);
        QPainter painter(&image);
        painter.drawPixmap(0, 0, IconFactory::icon(alias).pixmap(QSize(16, 16), 1.0, mode));
        return image;
    };
    const auto distance = [](QRgb p, QRgb q) {
        return qMax(qMax(qAbs(qRed(p) - qRed(q)), qAbs(qGreen(p) - qGreen(q))),
                    qAbs(qBlue(p) - qBlue(q)));
    };
    const auto different = [&distance](const QImage &a, const QImage &b, int level) {
        int count = 0;
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 16; ++x)
                count += distance(a.pixel(x, y), b.pixel(x, y)) > level;
        return count;
    };
    QStringList alike;
    for (const auto scheme : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
        ThemeManager::instance()->setMode(scheme);
        const auto &c = ThemeManager::instance()->colors();
        for (const auto mode : {QIcon::Normal, QIcon::Disabled, QIcon::Selected}) {
            const QColor surface = mode == QIcon::Selected ? c.selectionFill : c.surfaceWindow;
            QImage ink(1, 1,
                       QImage::Format_RGB32); // the glyph tone of this state, over the surface
            ink.fill(surface);
            {
                QPainter painter(&ink);
                painter.drawImage(QPoint(0, 0),
                                  IconFactory::icon(QStringLiteral("IconFactoryTestTwoTone"))
                                      .pixmap(QSize(24, 24), 1.0, mode)
                                      .toImage()
                                      .copy(6, 12, 1, 1));
            }
            const int level = int(0.28 * distance(ink.pixel(0, 0), surface.rgb()));
            for (const QStringList *rows : {&kSwmmLayerRows, &kMeshLayerRows}) {
                QList<QImage> images;
                for (const QString &alias : *rows)
                    images << picture(alias, mode, surface);
                for (int i = 0; i < rows->size(); ++i)
                    for (int j = i + 1; j < rows->size(); ++j) {
                        const int n = different(images.at(i), images.at(j), level);
                        if (n < kMinDifferentPixels)
                            alike << QStringLiteral("%1/%2 (scheme %3 mode %4: %5 px)")
                                         .arg(rows->at(i), rows->at(j))
                                         .arg(int(scheme))
                                         .arg(int(mode))
                                         .arg(n);
                    }
            }
        }
    }
    QVERIFY2(alike.isEmpty(), qPrintable(alike.join(QStringLiteral("; "))));
}

/**
 * @brief V5 batch 3: the cross-section diagrams (25 files; the plan counted 26) keep their
 * shapes but sit on the 24 px grid
 * (2 px margin) with round strokes in the glyph gray only, without the old drop-shadow filters
 * and masks.
 */
void TestIconFactory::crossSectionDiagramsSitOnTheGrid()
{
    const QStringList files = QDir(QStringLiteral(":/swmmvis/xsects")).entryList(QDir::Files);
    QVERIFY(!files.isEmpty());
    QStringList problems;
    for (const QString &name : files) {
        QFile file(QStringLiteral(":/swmmvis/xsects/%1").arg(name));
        QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(name));
        const QByteArray svg = file.readAll();
        QSvgRenderer renderer(svg);
        QVERIFY2(renderer.isValid(), qPrintable(name));
        const QString text = QString::fromUtf8(svg);
        QString problem;
        if (renderer.viewBoxF() != QRectF(0, 0, 24, 24))
            problem = QStringLiteral("not on the 24 px grid");
        else if (text.contains(QLatin1String("filter")) || text.contains(QLatin1String("mask")))
            problem = QStringLiteral("shadow filter or mask");
        else if (text.count(QLatin1String("stroke-linecap=\"round\"")) !=
                     text.count(QLatin1String("stroke=\"#")) ||
                 text.count(QLatin1String("stroke-linejoin=\"round\"")) !=
                     text.count(QLatin1String("stroke=\"#")))
            problem = QStringLiteral("caps or joins are not round");
        else {
            static const QRegularExpression color(QStringLiteral("#[0-9A-Fa-f]{6}\\b"));
            for (auto it = color.globalMatch(text); it.hasNext();)
                if (it.next().captured(0).toUpper() != QLatin1String("#777777"))
                    problem = QStringLiteral("a color other than the glyph gray");
        }
        if (problem.isEmpty()) {
            QImage image(24, 24, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            QPainter painter(&image);
            renderer.render(&painter);
            painter.end();
            for (int i = 0; i < 24 && problem.isEmpty(); ++i)
                for (const QPoint edge :
                     {QPoint(i, 0), QPoint(i, 1), QPoint(0, i), QPoint(1, i), QPoint(i, 23),
                      QPoint(i, 22), QPoint(23, i), QPoint(22, i)})
                    if (qAlpha(image.pixel(edge)) > 32)
                        problem = QStringLiteral("drawn inside the 2 px margin");
        }
        if (!problem.isEmpty())
            problems << name + QStringLiteral(": ") + problem;
    }
    QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QStringLiteral("; "))));
}

/**
 *
 * @brief Require two identical Save pixmap requests under Light mode to retain the same pixmap
 * cache key.
 *
 */
void TestIconFactory::cacheIsStable()
{
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
    const QIcon icon = IconFactory::icon(QStringLiteral("Save"));
    const QPixmap first = icon.pixmap(20, 20);
    const QPixmap second = icon.pixmap(20, 20);
    QCOMPARE(first.cacheKey(), second.cacheKey()); // served from QPixmapCache
}

/**
 *
 * @brief Require an unknown alias to return a null icon.
 *
 */
void TestIconFactory::unknownAliasIsNull()
{
    QVERIFY(IconFactory::icon(QStringLiteral("NoSuchAliasEver")).isNull());
}

/**
 *
 * @brief Require registered SVG resources to parse and adapt between light/dark, except the two
 * intentionally full-color rule status badges.
 *
 */
void TestIconFactory::registeredSvgResourcesHaveExplicitThemePolicy()
{
    // These colored badges deliberately retain status color, white check/X,
    // and dark outline in both themes. Other chrome SVGs must adapt.
    const QStringList fullColorAliases{QStringLiteral("RuleValid"), QStringLiteral("RuleInvalid")};
    int svgCount = 0;
    for (const QString &alias : QDir(QStringLiteral(":/swmmvis")).entryList(QDir::Files)) {
        QFile file(QStringLiteral(":/swmmvis/%1").arg(alias));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray bytes = file.readAll();
        if (!bytes.contains("<svg"))
            continue;
        ++svgCount;
        QVERIFY2(QSvgRenderer(bytes).isValid(), qPrintable(alias));
        const QIcon icon = IconFactory::icon(alias);
        ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
        const QImage light = icon.pixmap(24, 24).toImage();
        ThemeManager::instance()->setMode(ThemeManager::Mode::Dark);
        const QImage dark = icon.pixmap(24, 24).toImage();
        QVERIFY2(!light.isNull() && !dark.isNull(), qPrintable(alias));
        if (fullColorAliases.contains(alias))
            QCOMPARE(light, dark);
        else
            QVERIFY2(
                light != dark,
                qPrintable(
                    QStringLiteral(
                        "%1 does not adapt; use a supported glyph token or document a full-color exception.")
                        .arg(alias)));
    }
    QVERIFY(svgCount > 0);
}

/**
 *
 * @brief Write optional reviewed icon-binding JSON and six light/dark state contact sheets, plus
 * six grids of every command and Layers-tree glyph.
 * Returns without output unless SWMMVIS_ICON_REVIEW_OUTPUT is nonempty. Renders
 * normal/disabled/selected states at native sizes and enlarged double-DPR samples;
 * checks pixmaps/PNG saves but not the manifest byte count. Changes the shared theme
 * during rendering; cleanup restores System. Existing named artifacts are replaced.
 *
 */
void TestIconFactory::writeReviewContactSheets()
{
    const QString output = qEnvironmentVariable("SWMMVIS_ICON_REVIEW_OUTPUT");
    if (output.isEmpty())
        return;
    QVERIFY2(QDir().mkpath(output), qPrintable(output));
    QJsonArray bindings;
    for (const auto &entry : reviewedIcons)
        bindings.append(QJsonObject{{"action", QLatin1String(entry.action)},
                                    {"alias", QLatin1String(entry.alias)},
                                    {"label", QLatin1String(entry.label)},
                                    {"effectiveBinding", receivesCatalogTheme(entry)
                                                             ? "IconFactory catalog sweep"
                                                             : "direct QIcon resource"}});
    QFile manifest(QDir(output).filePath(QStringLiteral("reviewed-bindings.json")));
    QVERIFY(manifest.open(QIODevice::WriteOnly));
    manifest.write(QJsonDocument(bindings).toJson());
    for (const auto scheme : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
        ThemeManager::instance()->setMode(scheme);
        const auto &colors = ThemeManager::instance()->colors();
        const QString schemeName =
            scheme == ThemeManager::Mode::Light ? QStringLiteral("light") : QStringLiteral("dark");
        for (const auto mode : {QIcon::Normal, QIcon::Disabled, QIcon::Selected}) {
            const QString modeName = mode == QIcon::Normal     ? QStringLiteral("normal")
                                     : mode == QIcon::Disabled ? QStringLiteral("disabled")
                                                               : QStringLiteral("selected");
            const QColor background =
                mode == QIcon::Selected ? colors.selectionFill : colors.surfaceWindow;
            const QColor text = mode == QIcon::Selected ? colors.selectionText : colors.text;
            QImage sheet(780, 90 + int(std::size(reviewedIcons)) * 78,
                         QImage::Format_ARGB32_Premultiplied);
            sheet.fill(background);
            QPainter painter(&sheet);
            painter.setPen(text);
            QFont font = painter.font();
            font.setPixelSize(13);
            painter.setFont(font);
            painter.drawText(
                QRect(16, 8, 752, 26),
                QStringLiteral("Effective action icons — %1 / %2").arg(schemeName, modeName));
            painter.drawText(
                QRect(16, 35, 752, 22),
                QStringLiteral(
                    "Native pixels at 1×; last column is 32 logical pixels at 2× DPR, shown enlarged."));
            const int sizes[] = {16, 20, 24, 32, 64};
            for (int column = 0; column < 5; ++column)
                painter.drawText(QRect(325 + column * 88, 63, 86, 22), Qt::AlignCenter,
                                 column == 4 ? QStringLiteral("32 @ 2×")
                                             : QString::number(sizes[column]));
            int row = 0;
            for (const auto &entry : reviewedIcons) {
                const int top = 90 + row * 78;
                painter.drawText(QRect(16, top + 15, 300, 20), QLatin1String(entry.label));
                painter.drawText(QRect(16, top + 37, 300, 20),
                                 QStringLiteral("%1 · %2").arg(
                                     QLatin1String(entry.alias),
                                     receivesCatalogTheme(entry) ? QStringLiteral("themed")
                                                                 : QStringLiteral("raw resource")));
                const QIcon icon = effectiveReviewedIcon(entry);
                for (int column = 0; column < 5; ++column) {
                    QPixmap pixmap =
                        column == 4 ? icon.pixmap(QSize(32, 32), 2.0, mode)
                                    : icon.pixmap(QSize(sizes[column], sizes[column]), 1.0, mode);
                    QVERIFY(!pixmap.isNull());
                    QImage image = pixmap.toImage();
                    image.setDevicePixelRatio(1.0);
                    painter.drawImage(QPoint(325 + column * 88 + (86 - image.width()) / 2,
                                             top + (78 - image.height()) / 2),
                                      image);
                }
                ++row;
            }
            painter.end();
            QVERIFY(sheet.save(QDir(output).filePath(
                QStringLiteral("icons_%1_%2.png").arg(schemeName, modeName))));

            // Every glyph a command or a Layers-tree row shows, at the spec sizes (16 trees and
            // menus, 18 stack rows, 22 map wheel, 26 large faces) and 26 at 2x.
            QStringList aliases;
            for (const auto &entry : kActionCatalog)
                if (*entry.icon)
                    aliases << QLatin1String(entry.icon);
            for (const char *alias : kLayerTreeAliases)
                aliases << QLatin1String(alias);
            aliases.removeDuplicates();
            constexpr int kColumns = 6, kTileWidth = 250, kTileHeight = 74;
            const int rows = int((aliases.size() + kColumns - 1) / kColumns);
            QImage grid(kColumns * kTileWidth, 40 + rows * kTileHeight,
                        QImage::Format_ARGB32_Premultiplied);
            grid.fill(background);
            QPainter gridPainter(&grid);
            gridPainter.setPen(text);
            QFont small = gridPainter.font();
            small.setPixelSize(11);
            gridPainter.setFont(font);
            gridPainter.drawText(QRect(12, 8, grid.width() - 24, 24),
                                 QStringLiteral("Command and Layers-tree glyphs — %1 / %2 — 16, 18, 22, "
                                                "26 and 26 @ 2×")
                                     .arg(schemeName, modeName));
            gridPainter.setFont(small);
            for (int i = 0; i < aliases.size(); ++i) {
                const QPoint origin((i % kColumns) * kTileWidth, 40 + (i / kColumns) * kTileHeight);
                const QIcon icon = IconFactory::icon(aliases.at(i));
                int x = origin.x() + 8;
                for (const int size : {16, 18, 22, 26, 52}) {
                    QPixmap pixmap = size == 52 ? icon.pixmap(QSize(26, 26), 2.0, mode)
                                                : icon.pixmap(QSize(size, size), 1.0, mode);
                    QVERIFY2(!pixmap.isNull(), qPrintable(aliases.at(i)));
                    QImage image = pixmap.toImage();
                    image.setDevicePixelRatio(1.0);
                    gridPainter.drawImage(QPoint(x, origin.y() + 4 + (52 - image.height()) / 2),
                                          image);
                    x += image.width() + 12;
                }
                gridPainter.drawText(QRect(origin.x() + 8, origin.y() + 56, kTileWidth - 12, 16),
                                     aliases.at(i));
            }
            gridPainter.end();
            QVERIFY(grid.save(QDir(output).filePath(
                QStringLiteral("glyphs_%1_%2.png").arg(schemeName, modeName))));
        }
    }
}

/**
 *
 * @brief Require actionPick2DCells to exist in the catalog with the SelectCell alias.
 *
 */
void TestIconFactory::cellSelectionUsesThemedCatalogBinding()
{
    bool found = false;
    for (const auto &entry : kActionCatalog) {
        if (QLatin1String(entry.objectName) != QLatin1String("actionPick2DCells"))
            continue;
        found = true;
        QCOMPARE(QLatin1String(entry.icon), QLatin1String("SelectCell"));
    }
    QVERIFY2(found,
             "The actual cell-selection toolbar action bypasses the theme-aware catalog sweep.");
}

/**
 *
 * @brief Require five reviewed icons to have transparent outer pixel borders at thirty-two
 * pixels, guarding clipped strokes.
 *
 */
void TestIconFactory::reviewedGlyphsStayInsideCanvas()
{
    for (const char *alias :
         {"GW2DParams", "GW2DInit", "SelectByPolygon", "SelectCell", "ImportGIS"}) {
        const QImage image = IconFactory::icon(QLatin1String(alias)).pixmap(32, 32).toImage();
        QVERIFY(!image.isNull());
        for (int pixel = 0; pixel < image.width(); ++pixel) {
            QVERIFY2(qAlpha(image.pixel(pixel, 0)) == 0 &&
                         qAlpha(image.pixel(pixel, image.height() - 1)) == 0 &&
                         qAlpha(image.pixel(0, pixel)) == 0 &&
                         qAlpha(image.pixel(image.width() - 1, pixel)) == 0,
                     qPrintable(QStringLiteral(
                                    "%1 touches the canvas boundary; check for clipped strokes.")
                                    .arg(QLatin1String(alias))));
        }
    }
}

/**
 *
 * @brief Require reviewed aliases to render nontrivial alpha coverage at four sizes in both
 * themes/three states and correct 64-pixel double-DPR metadata.
 *
 */
void TestIconFactory::reviewedAliasesRenderAcrossStatesAndSizes()
{
    for (const auto &entry : reviewedIcons) {
        const QIcon icon = IconFactory::icon(QLatin1String(entry.alias));
        for (const auto scheme : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
            ThemeManager::instance()->setMode(scheme);
            for (const auto mode : {QIcon::Normal, QIcon::Disabled, QIcon::Selected}) {
                for (const int size : {16, 20, 24, 32}) {
                    const QImage image = icon.pixmap(QSize(size, size), 1.0, mode).toImage();
                    QCOMPARE(image.size(), QSize(size, size));
                    int painted = 0;
                    for (int y = 0; y < size; ++y)
                        for (int x = 0; x < size; ++x)
                            painted += qAlpha(image.pixel(x, y)) > 0;
                    QVERIFY2(painted > size, entry.alias);
                    QVERIFY2(painted < size * size, entry.alias);
                }
            }
        }
        const QPixmap retina = icon.pixmap(QSize(32, 32), 2.0);
        QCOMPARE(retina.size(), QSize(64, 64));
        QCOMPARE(retina.devicePixelRatio(), 2.0);
    }
}

QTEST_MAIN(TestIconFactory)
#include "test_icon_factory.moc"
