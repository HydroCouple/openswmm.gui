/**
 * @file      attributecoloredstyle.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Shared base of the mesh row styles that color by one attribute, the legend
 *            inputs a row's host pushes, and the legend rows built from both.
 *
 *         Mesh style rows (workplans/MESH_STYLE_ROWS_2026-12-03.md, Phase 2). A cell, edge
 *         or vertex row colors its features by ONE key of its domain's catalog
 *         (render/meshattributes.h): a numeric key classifies through the shared
 *         ClassificationScheme, a categorical key takes one color per distinct value (a
 *         palette plus per-category overrides, labels and visibility). The derived classes
 *         keep their own Q_PROPERTY declarations for these fields: the style dialog groups a
 *         style's OWN properties (QMetaObject::propertyOffset), so a property declared only
 *         here would never reach its grid.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMM_RENDER_SUBLAYERS_ATTRIBUTECOLOREDSTYLE_H
#define OPENSWMM_RENDER_SUBLAYERS_ATTRIBUTECOLOREDSTYLE_H

#include "render/classificationscheme.h"
#include "render/legendsymbolitem.h"
#include "render/meshattributes.h"
#include "render/sublayerstyle.h"
#include "render/symbollayer.h"
#include "render/symbolstyle.h"

#include <QByteArray>
#include <QColor>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QVector>

namespace OpenSWMM::Render
{

class AttributeColoredStyle : public SublayerStyle
{
    Q_OBJECT

public:
    /** @brief Construct a style coloring the features of \p domain by no attribute yet (an empty
     *  key); the derived class installs its default key and scheme. */
    explicit AttributeColoredStyle(MeshDomain domain, QObject *parent = nullptr);

    [[nodiscard]] MeshDomain domain() const { return m_domain; }

    /*! The catalog key the row colors by; empty = a uniform color (edge and vertex rows). */
    [[nodiscard]] QByteArray colorByAttributeKey() const { return m_colorByAttributeKey; }
    /** @brief The key as text (the Q_PROPERTY face of colorByAttributeKey()). */
    [[nodiscard]] QString colorByAttribute() const
    {
        return QString::fromUtf8(m_colorByAttributeKey);
    }
    [[nodiscard]] bool colorsByAttribute() const { return !m_colorByAttributeKey.isEmpty(); }
    /** @return The catalog entry of the current key in this domain, or nullptr. A style with a
     *  catalog of its own (a particle trace's rows) overrides it. */
    [[nodiscard]] virtual const MeshAttribute *attribute() const;
    /*! True when the selected attribute is CATEGORICAL in the catalog: features take
     *  categoryColorForValue() instead of the scheme, and the legend lists the present values. */
    [[nodiscard]] bool colorsByCategory() const;
    /*! The value a categorical key's palette starts at: a registry enumeration's first value
     *  (mesh::InfilMethod::None is -1); 0 for every collected category. */
    [[nodiscard]] int categoryBase() const;

    /** @brief Color for features whose attribute is unset (NaN); initially RGBA(205,205,205,120). */
    [[nodiscard]] QColor noDataColor() const { return m_noDataColor; }
    /** @brief The categorical palette name; initially Tab10. */
    [[nodiscard]] QString categoryPalette() const { return m_categoryPalette; }
    /*! \brief Color for value \p v of the current categorical attribute: the per-category
     *  override when set, else the palette entry (\p v offset by categoryBase(), wrapping). */
    [[nodiscard]] QColor categoryColorForValue(int v) const;
    /** @return The override for \p v, or an invalid color when the palette applies. */
    [[nodiscard]] QColor categoryColorOverride(int v) const { return m_categoryColors.value(v); }
    [[nodiscard]] const QHash<int, QColor> &categoryColors() const { return m_categoryColors; }
    /** @return The label override for \p v when set, else \p fallback. */
    [[nodiscard]] QString categoryLabel(int v, const QString &fallback) const;
    [[nodiscard]] const QHash<int, QString> &categoryLabels() const { return m_categoryLabels; }
    /** @return False when the user hid category \p v: its features are not painted. */
    [[nodiscard]] bool categoryVisible(int v) const { return !m_hiddenCategories.contains(v); }
    [[nodiscard]] const QSet<int> &hiddenCategories() const { return m_hiddenCategories; }

    /*! The classification of a numeric attribute (mode, ramp, class count, range). */
    [[nodiscard]] const ClassificationScheme &scheme() const { return m_scheme; }

    /*! Monotonic edit stamp: bumped by every setter and by fromJson(). Renderers fold it into
     *  their per-feature color cache keys. */
    [[nodiscard]] quint64 revision() const { return m_revision; }

    /*! \brief Select the attribute the row colors by. The scheme, palette and overrides stay as
     *  they are (a row is created for one attribute; its host installs the defaults). The same
     *  key is a no-op. Derived classes may refuse keys (the cell fill refuses an empty one). */
    virtual void setColorByAttributeKey(const QByteArray &key);
    /** @brief Q_PROPERTY face of setColorByAttributeKey(). */
    void setColorByAttribute(const QString &key) { setColorByAttributeKey(key.trimmed().toUtf8()); }
    void setNoDataColor(const QColor &v);
    /** @brief Store a palette token (unknown names resolve to Tab10 at lookup). */
    void setCategoryPalette(const QString &v);
    /** @brief Override (valid color) or clear (invalid color) the color of category \p v. */
    void setCategoryColor(int v, const QColor &c);
    /** @brief Drop every per-category color override; the palette applies again. */
    void resetCategoryColors();
    /** @brief Override (non-empty) or clear (empty) the legend/label text of category \p v. */
    void setCategoryLabel(int v, const QString &label);
    /** @brief Hide or show the features of category \p v. */
    void setCategoryHidden(int v, bool hidden);
    /** @brief Copy a complete numeric scheme and notify on inequality. */
    void setScheme(const ClassificationScheme &s);

    /** @brief The number format of the scheme's class labels. @return True. */
    bool numberFormat(NumberLabelFormat *out) const override;
    /** @brief Set the number format of the scheme's class labels (notifies on a change). */
    bool setNumberFormat(const NumberLabelFormat &f) override;

protected:
    void touch(); ///< ++revision, then setDirty().
    /*! Write the attribute block with the keys saved fills already carry: colorByAttribute,
     *  classification, noDataColor, categoryPalette, categoryColors, categoryLabels,
     *  hiddenCategories. */
    void writeAttributeJson(QJsonObject &j) const;
    /*! Read the attribute block; absent fields keep their values, except the three category
     *  maps, which the block always defines (absent = empty). No signal: the caller touches. */
    void readAttributeJson(const QJsonObject &j);
    /*! The key a saved "colorByAttribute" becomes: by default the key when the domain's catalog
     *  knows it, else empty (uniform). The cell fill falls back to elevation instead. */
    [[nodiscard]] virtual QByteArray acceptedAttributeKey(const QByteArray &key) const;

    ClassificationScheme m_scheme; ///< Derived classes seed defaults (the edge slope split).

private:
    MeshDomain m_domain;
    QByteArray m_colorByAttributeKey;
    QColor m_noDataColor = QColor(205, 205, 205, 120);
    QString m_categoryPalette = QStringLiteral("Tab10");
    QHash<int, QColor> m_categoryColors;
    QHash<int, QString> m_categoryLabels;
    QSet<int> m_hiddenCategories;
    quint64 m_revision = 0;
};

/*! \brief What a row's legend and class editors need from the model about the row's attribute:
 *  pushed by SWMM2DMeshLayer (the host) so the const, context-free legendSymbolItems() can say
 *  "no data" or list the present categories instead of guessing. */
struct AttributeLegendInputs {
    bool hasData = true;   ///< Any finite value in the mesh.
    bool hasRange = false; ///< lo/hi valid (numeric attribute with data).
    double lo = 0.0;
    double hi = 0.0;
    QVector<double> samples; ///< Strided finite sample (quantile / Jenks / std-dev edges).
    QVector<int> present;    ///< Categorical: the values that occur, ascending.
    QStringList names;       ///< Categorical: name i labels value categoryBase + i.
    int categoryBase = 0;    ///< First value of a registry enumeration; else 0.
    QHash<int, int> counts;  ///< Categorical: features per present value.
    QString depthUnitLabel;  ///< "m" / "ft" for length-valued attributes' titles.

    /** @brief The default name of category \p value, or its number when unnamed. */
    [[nodiscard]] QString categoryName(int value) const;
    bool operator==(const AttributeLegendInputs &o) const;
    bool operator!=(const AttributeLegendInputs &o) const { return !(*this == o); }
};

/** @brief One legend row: \p label beside a \p kind swatch of \p color with \p props. */
[[nodiscard]] LegendSymbolItem legendSwatch(const QString &sublayerId, const QString &classKey,
                                            const QString &label, const QColor &color,
                                            qreal opacity,
                                            SymbolLayerKind kind = SymbolLayerKind::SimpleFill,
                                            const QVariantMap &props = {});

/** @brief The legend title of \p style's attribute: its catalog label, suffixed with the depth
 *  unit for length-valued attributes; the raw key for an unknown one. */
[[nodiscard]] QString attributeLegendTitle(const AttributeColoredStyle &style,
                                           const AttributeLegendInputs &in);

/*! \brief The legend rows of one attribute-colored row. Categorical: one row per present,
 *  visible value with its (overridden) label and color. No data: one no-data swatch, labeled so.
 *  Numeric with a range: class rows (Classified) or six ramp samples tagged as one color bar
 *  (Continuous), plus the outside-range rows. Numeric without a range: one summary swatch in
 *  \p uniformColor plus the outside-range rows. Swatches are \p swatchKind with \p swatchProps
 *  (line width, marker size and shape). */
[[nodiscard]] QList<LegendSymbolItem>
attributeLegendRows(const AttributeColoredStyle &style, const AttributeLegendInputs &in,
                    const QString &sublayerId, const QString &title, SymbolLayerKind swatchKind,
                    const QVariantMap &swatchProps, const QColor &uniformColor, qreal opacity);

} // namespace OpenSWMM::Render

#endif
