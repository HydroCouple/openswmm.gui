/**
 * @file      meshfillsublayer.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Static cell-fill sublayer for the 2D mesh.
 *
 *         Plan: RENDERING_OUTPUT_SUBLAYERS_PLAN.md §3 (SWMM2DResultsLayer
 *         default mix — MeshFill is the bottom static layer underneath
 *         the dynamic depth ramp / contours / vectors).
 *
 *         Static — isDynamic() == false. The fill does not change with the
 *         animation period; the host dispatch skips it.
 *
 *         The fill colors every cell by ONE attribute from the cell-data
 *         catalog (render/meshcellattributes.h): bed elevation by default, or
 *         any value column of the cell attribute table. Numeric attributes
 *         classify through the shared ClassificationScheme; categorical ones
 *         get one color per distinct value (a palette plus per-category
 *         overrides, labels and visibility). Each attribute's settings are
 *         remembered, so switching away and back restores them.
 *
 *         Slice S5.1; cell-data styling 2026-12-03.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMM_RENDER_SUBLAYERS_MESHFILLSUBLAYER_H
#define OPENSWMM_RENDER_SUBLAYERS_MESHFILLSUBLAYER_H

#include "render/classificationscheme.h"
#include "render/isublayer.h"
#include "render/sublayerstyle.h"

#include <QColor>
#include <QHash>
#include <QJsonObject>
#include <QSet>
#include <QStringList>
#include <QString>
#include <QVector>

namespace OpenSWMM::Render
{

class MeshFillStyle : public SublayerStyle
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
    // The cell-data catalog key the fill colors by ("elevation", "mannings",
    // "infil.method", "tag", …). A key, not an enumerator, so the list follows
    // the cell attribute table and the registry; persisted as this string.
    Q_PROPERTY(QString colorByAttribute READ colorByAttribute WRITE setColorByAttribute NOTIFY
                   styleChanged)
    // Color for cells whose selected attribute is unset (NaN) — every gw.* key
    // today, or an untagged cell when coloring by tag.
    Q_PROPERTY(QColor noDataColor READ noDataColor WRITE setNoDataColor NOTIFY styleChanged)
    // Palette for a CATEGORICAL attribute: one entry per distinct value, in
    // value order, before any per-category override. A ClassificationScheme
    // has only numeric modes — binning an enumeration at 0.5/1.5/… is a lie
    // about the data and leaks into the legend labels.
    Q_PROPERTY(
        QString categoryPalette READ categoryPalette WRITE setCategoryPalette NOTIFY styleChanged)
    // Cell value labels (the attribute's value, or the category name, at the cell center).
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
    Q_CLASSINFO("group:showLabels", "Labels")
    Q_CLASSINFO("group:labelDecimals", "Labels")
    Q_CLASSINFO("group:labelFontPt", "Labels")
    Q_CLASSINFO("group:labelColor", "Labels")
    Q_CLASSINFO("group:labelHalo", "Labels")

public:
    /*! The catalog key of the historic fill: mean bed elevation per cell. */
    static constexpr const char *kElevationKey = "elevation";

    /** @brief Construct terrain styling with a Continuous Terrain ramp and five stored classes.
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
    /** @brief Read the unavailable-attribute color.
     * @return Stored value, initially RGBA(205,205,205,120). */
    [[nodiscard]] QColor noDataColor() const { return m_noDataColor; }
    /** @brief Read the categorical palette name.
     * @return Stored token, initially Tab10; unknown names are retained until lookup. */
    [[nodiscard]] QString categoryPalette() const { return m_categoryPalette; }

    /*! The cell-data catalog key the fill colors by; what the renderer and the
     *  layer's cellAttributeValues() take. Initially "elevation". */
    [[nodiscard]] QByteArray colorByAttributeKey() const { return m_colorByAttributeKey; }
    /** @brief The key as text (the Q_PROPERTY face of colorByAttributeKey()). */
    [[nodiscard]] QString colorByAttribute() const
    {
        return QString::fromUtf8(m_colorByAttributeKey);
    }

    /*! True when the fill is driven by bed elevation (the default). */
    [[nodiscard]] bool colorsByElevation() const { return m_colorByAttributeKey == kElevationKey; }

    /*! True when the selected attribute is CATEGORICAL in the catalog. The
     *  renderer then colors each cell by categoryColorForValue() instead of
     *  running the value through the ClassificationScheme, and the legend
     *  emits one row per present value. Unknown keys are numeric. */
    [[nodiscard]] bool colorsByCategory() const;

    /*! \brief Color for value \p v of the current categorical attribute: the
     *  per-category override when set, else the palette entry. \p v is the
     *  value's own integer (mesh::InfilMethod::None is -1), offset internally
     *  by a registry spec's first value so the palette index starts at 0.
     *  Wraps; out-of-range values fold back into the palette. */
    [[nodiscard]] QColor categoryColorForValue(int v) const;
    /** @return The override for \p v, or an invalid color when the palette applies. */
    [[nodiscard]] QColor categoryColorOverride(int v) const { return m_categoryColors.value(v); }
    [[nodiscard]] const QHash<int, QColor> &categoryColors() const { return m_categoryColors; }
    /** @return The label override for \p v when set, else \p fallback. */
    [[nodiscard]] QString categoryLabel(int v, const QString &fallback) const;
    [[nodiscard]] const QHash<int, QString> &categoryLabels() const { return m_categoryLabels; }
    /** @return False when the user hid category \p v: its cells are not painted. */
    [[nodiscard]] bool categoryVisible(int v) const { return !m_hiddenCategories.contains(v); }
    [[nodiscard]] const QSet<int> &hiddenCategories() const { return m_hiddenCategories; }

    [[nodiscard]] bool showLabels() const { return m_showLabels; }
    [[nodiscard]] int labelDecimals() const { return m_labelDecimals; }
    [[nodiscard]] int labelFontPt() const { return m_labelFontPt; }
    [[nodiscard]] QColor labelColor() const { return m_labelColor; }
    [[nodiscard]] bool labelHalo() const { return m_labelHalo; }

    /*! Monotonic edit stamp: bumped by every setter and by fromJson(). The
     *  renderer folds it into its per-cell color cache key, so any change —
     *  palette, an override, a remembered-style swap — invalidates the cache. */
    [[nodiscard]] quint64 revision() const { return m_revision; }

    /*! Keys whose settings are remembered besides the current one. */
    [[nodiscard]] QList<QByteArray> rememberedAttributeKeys() const
    {
        return m_perAttribute.keys();
    }

    /** @brief Set the flat fallback color and notify on QColor inequality. */
    void setFillColor(const QColor &v);
    /** @brief Clamp shading strength to [0,1] and notify on a changed value. */
    void setHillshadeStrength(double v);
    /** @brief Enable or disable attribute-driven ramp/category coloring. */
    void setUseElevationRamp(bool v);
    /*! \brief Select the attribute the fill colors by. The current attribute's
     *  classification, palette, category overrides and label settings are
     *  remembered under its key; \p key's remembered settings are restored, or
     *  defaults are installed (the Terrain ramp for elevation, a Continuous
     *  Viridis ramp for other numeric attributes, the Tab10 palette for
     *  categories). An empty or unchanged key is a no-op. */
    void setColorByAttributeKey(const QByteArray &key);
    /** @brief Q_PROPERTY face of setColorByAttributeKey(). */
    void setColorByAttribute(const QString &key) { setColorByAttributeKey(key.trimmed().toUtf8()); }
    /** @brief Set the unavailable-attribute color and notify on inequality. */
    void setNoDataColor(const QColor &v);
    /** @brief Store a categorical palette token and notify on an exact string change. */
    void setCategoryPalette(const QString &v);
    /** @brief Override (valid color) or clear (invalid color) the color of category \p v. */
    void setCategoryColor(int v, const QColor &c);
    /** @brief Drop every per-category color override; the palette applies again. */
    void resetCategoryColors();
    /** @brief Override (non-empty) or clear (empty) the legend/label text of category \p v. */
    void setCategoryLabel(int v, const QString &label);
    /** @brief Hide or show the cells of category \p v. */
    void setCategoryHidden(int v, bool hidden);

    void setShowLabels(bool on);
    void setLabelDecimals(int decimals); ///< Clamped to [0, 6].
    void setLabelFontPt(int pt);         ///< Clamped to [6, 24].
    void setLabelColor(const QColor &c);
    void setLabelHalo(bool on);

    /*! The embedded classification scheme (mode, ramp, class count, range) of
     *  the current numeric attribute. Consumed by the mesh QSG renderer's fill pass. */
    [[nodiscard]] const ClassificationScheme &scheme() const { return m_scheme; }
    /** @brief Copy a complete numeric scheme and notify on inequality. */
    void setScheme(const ClassificationScheme &s);

    /** @brief The number format of this style's class labels.
     * @param[out] out Receives the format. @return True. */
    bool numberFormat(NumberLabelFormat *out) const override
    {
        *out = m_scheme.numberFormat();
        return true;
    }
    /** @brief Set the number format of this style's class labels (notifies on a change). */
    bool setNumberFormat(const NumberLabelFormat &f) override
    {
        ClassificationScheme s = m_scheme;
        s.setNumberFormat(f);
        setScheme(s);
        return true;
    }

    /** @brief Serialize colors, shading, the ramp gate, the current attribute's settings
     *  (top level, as before) and every remembered attribute under "perAttribute". */
    [[nodiscard]] QJsonObject toJson() const override;
    /** @brief Read partial styling and emit styleChanged unconditionally.
     * @param j Borrowed object; absent/mistyped fields retain current values. An unknown
     * "colorByAttribute" key selects elevation. Unlike setColorByAttributeKey(), this path
     * installs the stored settings as they are, without stashing or defaults. */
    void fromJson(const QJsonObject &j) override;

private:
    void touch(); ///< ++revision, then setDirty().
    [[nodiscard]] QJsonObject attributeBundleJson() const;
    void applyAttributeBundle(const QJsonObject &bundle);
    void applyDefaultBundle(const QByteArray &key);

    QColor m_fillColor = QColor(190, 180, 150);
    double m_hillshadeStrength = 0.5;
    bool m_useElevationRamp = true;
    QByteArray m_colorByAttributeKey = kElevationKey;
    QColor m_noDataColor = QColor(205, 205, 205, 120);
    QString m_categoryPalette = QStringLiteral("Tab10");
    QHash<int, QColor> m_categoryColors;
    QHash<int, QString> m_categoryLabels;
    QSet<int> m_hiddenCategories;
    bool m_showLabels = false;
    int m_labelDecimals = 2;
    int m_labelFontPt = 9;
    QColor m_labelColor = QColor(26, 26, 26);
    bool m_labelHalo = true;
    ClassificationScheme m_scheme;
    QHash<QByteArray, QJsonObject> m_perAttribute;
    quint64 m_revision = 0;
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
    /** @brief Describe this pass for the UI. */
    QString displayName() const override { return tr("Cell Fill"); }

    bool isVisible() const override { return m_visible; }
    void setVisible(bool v) override;
    qreal opacity() const override { return m_opacity; }
    void setOpacity(qreal o) override;

    /** @brief Report that this pass does not depend on the animation period. */
    bool isDynamic() const override { return false; }

    /** @brief Borrow the owned property bag through its base interface. */
    SublayerStyle *style() override { return m_style; }

    /** @brief Legend rows from style and host-pushed data. Categorical: one row per present,
     *  visible value with its (overridden) label and color. Numeric with a pushed range:
     *  class rows (Classified) or six ramp samples tagged as one color bar (Continuous), with
     *  the outside-range rows. Without a pushed range: one summary swatch. An attribute
     *  without data: the no-data swatch, labeled so. */
    QList<LegendSymbolItem> legendSymbolItems() const override;
    /** @brief Preserve an existing node while the host renderer builds actual geometry. */
    QSGNode *buildOrUpdateNode(QSGNode *existing, const SublayerContext &ctx) override;

    /** @brief Borrow the concrete owned style. */
    [[nodiscard]] MeshFillStyle *fillStyle() const { return m_style; }

    /*! \brief Whether the currently selected attribute has any non-NaN value
     *  in the host mesh. Pushed by SWMM2DMeshLayer (the model) so the const,
     *  context-free legendSymbolItems() can say "no data" instead of showing
     *  a plausible-looking uniform swatch. */
    void setAttributeHasData(bool hasData);
    [[nodiscard]] bool attributeHasData() const { return m_attributeHasData; }

    /*! \brief Observed range of the selected numeric attribute, pushed by the layer; the legend
     *  classifies over it. @p valid false clears it (no numeric legend). */
    void setAttributeRange(double lo, double hi, bool valid = true);
    [[nodiscard]] bool hasAttributeRange() const { return m_hasRange; }
    [[nodiscard]] QPair<double, double> attributeRange() const { return {m_rangeLo, m_rangeHi}; }
    /*! \brief Strided samples of the selected numeric attribute (quantile / natural-breaks /
     *  std-dev class edges in the legend). Pushed by the layer. */
    void setAttributeSamples(const QVector<double> &samples);
    [[nodiscard]] const QVector<double> &attributeSamples() const { return m_attributeSamples; }

    /*! \brief Project depth-unit label ("m" / "ft"), used to suffix the
     *  legend title for length-valued attributes. Pushed by the layer. */
    void setDepthUnitLabel(const QString &l) { m_depthUnitLabel = l; }

    /*! \brief Values of the selected CATEGORICAL attribute that actually occur
     *  in the host mesh, ascending. Pushed by SWMM2DMeshLayer so the legend
     *  and the style panel list what is in use. Empty for a numeric attribute. */
    void setCategoriesPresent(const QVector<int> &values);
    [[nodiscard]] const QVector<int> &categoriesPresent() const { return m_categoriesPresent; }
    /*! \brief Default names of the categories: name i labels category value i (registry enums:
     *  their labels at value - min; collected strings: their sorted list). Pushed by the layer. */
    void setCategoryNames(const QStringList &names);
    [[nodiscard]] const QStringList &categoryNames() const { return m_categoryNames; }
    /** @brief The default name of category \p value, or its number when unnamed. */
    [[nodiscard]] QString categoryName(int value) const;
    /*! \brief Cells per present category, pushed by the layer for the style panel. */
    void setCategoryCounts(const QHash<int, int> &counts);
    [[nodiscard]] const QHash<int, int> &categoryCounts() const { return m_categoryCounts; }

private:
    QString m_id;
    bool m_visible = true;
    qreal m_opacity = 1.0;
    MeshFillStyle *m_style;
    bool m_attributeHasData = true;
    bool m_hasRange = false;
    double m_rangeLo = 0.0, m_rangeHi = 0.0;
    QVector<double> m_attributeSamples;
    QString m_depthUnitLabel;
    QVector<int> m_categoriesPresent;
    QStringList m_categoryNames;
    QHash<int, int> m_categoryCounts;
};

} // namespace OpenSWMM::Render

#endif
