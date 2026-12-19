/**
 * @file      meshfillsublayer.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Static cell row of the 2D mesh: one cell attribute, drawn as a fill, filled
 *            contours, contour lines and/or value labels.
 *
 *         Plan: RENDERING_OUTPUT_SUBLAYERS_PLAN.md §3 (SWMM2DResultsLayer
 *         default mix — MeshFill is the bottom static layer underneath
 *         the dynamic depth ramp / contours / vectors).
 *
 *         Static — isDynamic() == false. The fill does not change with the
 *         animation period; the host dispatch skips it.
 *
 *         A row colors every cell by ONE attribute from the cell-data catalog
 *         (render/meshattributes.h): bed elevation by default, or any value
 *         column of the cell attribute table. Numeric attributes classify
 *         through the shared ClassificationScheme; categorical ones get one
 *         color per distinct value (AttributeColoredStyle). Like a 2D results
 *         row, the style carries every display of its attribute: the fill,
 *         filled contours (an embedded ContourBandStyle), contour lines (an
 *         embedded IsolineStyle) and cell value labels, each with its own
 *         toggle. A row never changes attribute; a second attribute is a
 *         second row (SWMM2DMeshLayer::addCellSublayer).
 *
 *         Slice S5.1; cell-data styling 2026-12-03; mesh style rows
 *         (workplans/MESH_STYLE_ROWS_2026-12-03.md).
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMM_RENDER_SUBLAYERS_MESHFILLSUBLAYER_H
#define OPENSWMM_RENDER_SUBLAYERS_MESHFILLSUBLAYER_H

#include "render/classificationscheme.h"
#include "render/isublayer.h"
#include "render/sublayers/attributecoloredstyle.h"
#include "render/sublayers/contourbandsublayer.h"
#include "render/sublayers/isolinesublayer.h"

#include <QColor>
#include <QJsonObject>
#include <QString>

namespace OpenSWMM::Render
{

class MeshFillStyle : public AttributeColoredStyle
{
    Q_OBJECT

    Q_PROPERTY(QColor fillColor READ fillColor WRITE setFillColor NOTIFY styleChanged)
    Q_PROPERTY(double hillshadeStrength READ hillshadeStrength WRITE setHillshadeStrength NOTIFY
                   styleChanged)
    Q_PROPERTY(
        bool useElevationRamp READ useElevationRamp WRITE setUseElevationRamp NOTIFY styleChanged)
    // Slice US (mesh) — the fill is classified through the shared
    // ClassificationScheme (Continuous = smooth ramp, Classified = discrete
    // bands). useElevationRamp stays the on/off gate.
    Q_PROPERTY(OpenSWMM::Render::ClassificationScheme classification READ scheme WRITE setScheme
                   NOTIFY styleChanged)
    // The cell-data catalog key the row colors by ("elevation", "mannings",
    // "infil.method", "tag", …). A key, not an enumerator, so the list follows
    // the cell attribute table and the registry; persisted as this string.
    Q_PROPERTY(QString colorByAttribute READ colorByAttribute WRITE setColorByAttribute NOTIFY
                   styleChanged)
    // Color for cells whose attribute is unset (NaN) — every gw.* key today,
    // or an untagged cell when coloring by tag.
    Q_PROPERTY(QColor noDataColor READ noDataColor WRITE setNoDataColor NOTIFY styleChanged)
    // Palette for a CATEGORICAL attribute: one entry per distinct value, in
    // value order, before any per-category override.
    Q_PROPERTY(
        QString categoryPalette READ categoryPalette WRITE setCategoryPalette NOTIFY styleChanged)
    // The displays of the row's attribute, any combination at once (the 2D results idiom).
    Q_PROPERTY(bool fill READ fill WRITE setFill NOTIFY styleChanged)
    Q_PROPERTY(bool filledContours READ filledContours WRITE setFilledContours NOTIFY styleChanged)
    Q_PROPERTY(bool isolines READ isolines WRITE setIsolines NOTIFY styleChanged)
    Q_PROPERTY(bool showLabels READ showLabels WRITE setShowLabels NOTIFY styleChanged)
    Q_PROPERTY(int labelDecimals READ labelDecimals WRITE setLabelDecimals NOTIFY styleChanged)
    Q_PROPERTY(int labelFontPt READ labelFontPt WRITE setLabelFontPt NOTIFY styleChanged)
    Q_PROPERTY(QColor labelColor READ labelColor WRITE setLabelColor NOTIFY styleChanged)
    Q_PROPERTY(bool labelHalo READ labelHalo WRITE setLabelHalo NOTIFY styleChanged)

    Q_CLASSINFO("group:fillColor", "Fill")
    Q_CLASSINFO("group:hillshadeStrength", "Shading")
    Q_CLASSINFO("group:useElevationRamp", "Fill")
    Q_CLASSINFO("group:colorByAttribute", "Fill")
    Q_CLASSINFO("group:noDataColor", "Fill")
    Q_CLASSINFO("group:categoryPalette", "Fill")
    Q_CLASSINFO("group:classification", "Classification")
    Q_CLASSINFO("group:fill", "Display")
    Q_CLASSINFO("group:filledContours", "Display")
    Q_CLASSINFO("group:isolines", "Display")
    Q_CLASSINFO("group:showLabels", "Labels")
    Q_CLASSINFO("group:labelDecimals", "Labels")
    Q_CLASSINFO("group:labelFontPt", "Labels")
    Q_CLASSINFO("group:labelColor", "Labels")
    Q_CLASSINFO("group:labelHalo", "Labels")

public:
    /*! The catalog key of the historic fill: mean bed elevation per cell. */
    static constexpr const char *kElevationKey = "elevation";

    /** @brief Construct terrain styling: bed elevation, a Continuous Terrain ramp with five
     *  stored classes, the fill shown, filled contours and contour lines off, and the two
     *  embedded contour styles set to the same attribute.
     * @param parent Optional QObject owner; destroys this style with itself.
     * Ordinary reads/edits occur on the owning Qt thread. */
    explicit MeshFillStyle(QObject *parent = nullptr);

    /** @brief Read the flat terrain/fallback fill color.
     * @return Stored value, initially RGB(190,180,150); may be invalid after setter input. */
    [[nodiscard]] QColor fillColor() const { return m_fillColor; }
    /** @brief Read the hillshade darkness multiplier.
     * @return Stored value, initially 0.5; finite setter inputs are clamped to [0,1]. */
    [[nodiscard]] double hillshadeStrength() const { return m_hillshadeStrength; }
    /*! On/off gate for graduated fill. Historic name: it gates the ramp or
     *  category colors for *whatever* attribute is selected, not just
     *  elevation. Not renamed because the key ships in .swmm-style.json files
     *  and in projectserializer.cpp. */
    [[nodiscard]] bool useElevationRamp() const { return m_useElevationRamp; }

    /*! True when the row is driven by bed elevation (the default). */
    [[nodiscard]] bool colorsByElevation() const { return colorByAttributeKey() == kElevationKey; }

    /** @return The per-cell fill shown; initially true. */
    [[nodiscard]] bool fill() const { return m_fill; }
    /** @return Filled contour bands of the attribute shown (bandStyle()); initially false. */
    [[nodiscard]] bool filledContours() const { return m_filledContours; }
    /** @return Contour lines of the attribute shown (isolineStyle()); initially false. */
    [[nodiscard]] bool isolines() const { return m_isolines; }
    /** @return Any display on (fill, filled contours, contour lines or labels). */
    [[nodiscard]] bool anyDisplay() const
    {
        return m_fill || m_filledContours || m_isolines || m_showLabels;
    }

    [[nodiscard]] bool showLabels() const { return m_showLabels; }
    [[nodiscard]] int labelDecimals() const { return m_labelDecimals; }
    [[nodiscard]] int labelFontPt() const { return m_labelFontPt; }
    [[nodiscard]] QColor labelColor() const { return m_labelColor; }
    [[nodiscard]] bool labelHalo() const { return m_labelHalo; }

    /*! The embedded filled-contour style (band count, ramp, smooth or flat bands). Its
     *  attribute follows the row's; edits bump this style's revision and emit styleChanged. */
    [[nodiscard]] ContourBandStyle *bandStyle() const { return m_bandStyle; }
    /*! The embedded contour-line style (levels, line, labels). */
    [[nodiscard]] IsolineStyle *isolineStyle() const { return m_isolineStyle; }

    /** @brief Set the flat fallback color and notify on QColor inequality. */
    void setFillColor(const QColor &v);
    /** @brief Clamp shading strength to [0,1] and notify on a changed value. */
    void setHillshadeStrength(double v);
    /** @brief Enable or disable attribute-driven ramp/category coloring. */
    void setUseElevationRamp(bool v);
    /*! \brief Select the attribute the row colors by. An empty or unchanged key is a no-op: a
     *  cell row always colors by something. The scheme and category settings stay as they are;
     *  the embedded contour styles follow the key. */
    void setColorByAttributeKey(const QByteArray &key) override;

    void setFill(bool on);
    void setFilledContours(bool on);
    void setIsolines(bool on);
    void setShowLabels(bool on);
    void setLabelDecimals(int decimals); ///< Clamped to [0, 6].
    void setLabelFontPt(int pt);         ///< Clamped to [6, 24].
    void setLabelColor(const QColor &c);
    void setLabelHalo(bool on);

    /** @brief Set the number format of the fill's class labels and of both embedded contour
     *  styles (notifies on a change). */
    bool setNumberFormat(const NumberLabelFormat &f) override;

    /** @brief Serialize colors, shading, the ramp gate, the display toggles, the attribute block
     *  (AttributeColoredStyle), the label settings and the embedded styles under
     *  "contourBandStyle" / "isolineStyle". */
    [[nodiscard]] QJsonObject toJson() const override;
    /** @brief Read partial styling and emit styleChanged unconditionally.
     * @param j Borrowed object; absent/mistyped fields retain current values, so a pre-rows
     * file (no toggles, no embedded styles) shows the fill only. An unknown
     * "colorByAttribute" key selects elevation. "perAttribute" bundles of the single-fill
     * design are ignored. */
    void fromJson(const QJsonObject &j) override;

protected:
    [[nodiscard]] QByteArray acceptedAttributeKey(const QByteArray &key) const override;

private:
    QColor m_fillColor = QColor(190, 180, 150);
    double m_hillshadeStrength = 0.5;
    bool m_useElevationRamp = true;
    bool m_fill = true;
    bool m_filledContours = false;
    bool m_isolines = false;
    bool m_showLabels = false;
    int m_labelDecimals = 2;
    int m_labelFontPt = 9;
    QColor m_labelColor = QColor(26, 26, 26);
    bool m_labelHalo = true;
    ContourBandStyle *m_bandStyle = nullptr;
    IsolineStyle *m_isolineStyle = nullptr;
};

class MeshFillSublayer : public ISublayer
{
    Q_OBJECT
public:
    /** @brief Construct a visible, opacity-one static pass and its owned style.
     * @param id_ Stable identifier moved into storage without checking uniqueness.
     * @param parent Optional QObject owner; destroys this pass and child style.
     * Style changes forward to invalidated(); access occurs on the owning Qt thread. */
    explicit MeshFillSublayer(QString id_, QObject *parent = nullptr);

    /** @brief Identify the scene pass kind.
     * @return FillKind. */
    Kind kind() const override { return FillKind; }
    /** @brief Copy the immutable host identifier. */
    QString id() const override { return m_id; }
    /** @brief The attribute's label (with the depth unit for length-valued attributes) and,
     *  unless the row is a plain fill, the displays shown: "Bed elevation [m] — fill,
     *  contours". */
    QString displayName() const override;

    bool isVisible() const override { return m_visible; }
    void setVisible(bool v) override;
    qreal opacity() const override { return m_opacity; }
    void setOpacity(qreal o) override;

    /** @brief Report that this pass does not depend on the animation period. */
    bool isDynamic() const override { return false; }

    /** @brief Borrow the owned property bag through its base interface. */
    SublayerStyle *style() override { return m_style; }

    /** @brief Legend rows per shown display, in paint order: the fill's attribute rows
     *  (attributeLegendRows(), or one uniform swatch when the ramp gate is off), the filled
     *  contours' class rows (keyed "bands."), one line row for contour lines and one for cell
     *  value labels. */
    QList<LegendSymbolItem> legendSymbolItems() const override;
    /** @brief Preserve an existing node while the host renderer builds actual geometry. */
    QSGNode *buildOrUpdateNode(QSGNode *existing, const SublayerContext &ctx) override;

    /** @brief Borrow the concrete owned style. */
    [[nodiscard]] MeshFillStyle *fillStyle() const { return m_style; }

    /*! \brief What the legend and the class editors know about the row's attribute, pushed by
     *  SWMM2DMeshLayer (the model): data present, range and samples of a numeric attribute,
     *  present values, names and counts of a categorical one, the depth unit label. */
    [[nodiscard]] const AttributeLegendInputs &legendInputs() const { return m_inputs; }
    /** @brief Replace the inputs (a non-finite range is dropped); emits invalidated on a change. */
    void setLegendInputs(const AttributeLegendInputs &in);
    /** @brief The default name of category \p value (legendInputs().categoryName()). */
    [[nodiscard]] QString categoryName(int value) const { return m_inputs.categoryName(value); }

private:
    QString m_id;
    bool m_visible = true;
    qreal m_opacity = 1.0;
    MeshFillStyle *m_style;
    AttributeLegendInputs m_inputs;
};

} // namespace OpenSWMM::Render

#endif
