/**
 * @file      meshedgesublayer.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Stylable wireframe-edge row for the 2D mesh.
 *
 *         Static — isDynamic() == false. Edge geometry depends on the mesh
 *         topology, not on the animation period.
 *
 *         Replaces the hard-coded edge pass in SWMM2DMeshQSGRenderer with
 *         a property bag the user can edit through the layer-tree
 *         "Edit Sublayer Style..." dialog. The slope-driven thin/wide
 *         split shipped in AU.6 is preserved by useSlopeDrivenWidth, enabled
 *         by default. Turning it off selects the uniform lineWidthPx path.
 *
 *         Mesh style rows (workplans/MESH_STYLE_ROWS_2026-12-03.md): a row
 *         may color its edges by one edge attribute (AttributeColoredStyle;
 *         an empty key keeps the look above) and scale their width by a
 *         numeric one between widthMinPx and widthMaxPx.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMM_RENDER_SUBLAYERS_MESHEDGESUBLAYER_H
#define OPENSWMM_RENDER_SUBLAYERS_MESHEDGESUBLAYER_H

#include "render/classificationscheme.h"
#include "render/isublayer.h"
#include "render/sublayers/attributecoloredstyle.h"

#include <QColor>
#include <QJsonObject>
#include <QString>
#include <Qt>

namespace OpenSWMM::Render
{

class MeshEdgeStyle : public AttributeColoredStyle
{
    Q_OBJECT
    Q_PROPERTY(QColor color READ color WRITE setColor NOTIFY styleChanged)
    Q_PROPERTY(double lineWidthPx READ lineWidthPx WRITE setLineWidthPx NOTIFY styleChanged)
    Q_PROPERTY(Qt::PenStyle dashPattern READ dashPattern WRITE setDashPattern NOTIFY styleChanged)
    Q_PROPERTY(bool useSlopeDrivenWidth READ useSlopeDrivenWidth WRITE setUseSlopeDrivenWidth NOTIFY
                   styleChanged)
    Q_PROPERTY(double slopeBreak READ slopeBreak WRITE setSlopeBreak NOTIFY styleChanged)
    Q_PROPERTY(double wideWidthPx READ wideWidthPx WRITE setWideWidthPx NOTIFY styleChanged)
    Q_PROPERTY(QColor wideColor READ wideColor WRITE setWideColor NOTIFY styleChanged)

    // Boundary-condition coloring moved to MeshBcStyle (meshbcsublayer.h)
    // — BC indicators are their own sublayer now, with per-type visibility.
    // Legacy "bc*"-prefixed JSON keys migrate in
    // SWMM2DMeshLayer::onSublayersJsonLoaded.
    // Slice US (mesh) — the inherited scheme classifies edges. With no
    // colorByAttribute it holds the legacy slope split (the default 2-class
    // scheme mirrors thin/wide: color = low class, wideColor = high class;
    // the renderer keeps the historic two-tier path until the scheme is
    // customized; useSlopeDrivenWidth stays the on/off gate). With a key it
    // classifies that attribute's values.
    Q_PROPERTY(OpenSWMM::Render::ClassificationScheme classification READ scheme WRITE setScheme
                   NOTIFY styleChanged)
    Q_PROPERTY(QString colorByAttribute READ colorByAttribute WRITE setColorByAttribute NOTIFY
                   styleChanged)
    Q_PROPERTY(QColor noDataColor READ noDataColor WRITE setNoDataColor NOTIFY styleChanged)
    Q_PROPERTY(
        QString categoryPalette READ categoryPalette WRITE setCategoryPalette NOTIFY styleChanged)
    Q_PROPERTY(QString widthByAttribute READ widthByAttribute WRITE setWidthByAttribute NOTIFY
                   styleChanged)
    Q_PROPERTY(double widthMinPx READ widthMinPx WRITE setWidthMinPx NOTIFY styleChanged)
    Q_PROPERTY(double widthMaxPx READ widthMaxPx WRITE setWidthMaxPx NOTIFY styleChanged)

    Q_CLASSINFO("group:color", "Symbology")
    Q_CLASSINFO("group:lineWidthPx", "Symbology")
    Q_CLASSINFO("group:dashPattern", "Symbology")
    Q_CLASSINFO("group:useSlopeDrivenWidth", "Slope emphasis")
    Q_CLASSINFO("group:slopeBreak", "Slope emphasis")
    Q_CLASSINFO("group:wideWidthPx", "Slope emphasis")
    Q_CLASSINFO("group:wideColor", "Slope emphasis")
    Q_CLASSINFO("group:classification", "Classification")
    Q_CLASSINFO("group:colorByAttribute", "Color by attribute")
    Q_CLASSINFO("group:noDataColor", "Color by attribute")
    Q_CLASSINFO("group:categoryPalette", "Color by attribute")
    Q_CLASSINFO("group:widthByAttribute", "Width by attribute")
    Q_CLASSINFO("group:widthMinPx", "Width by attribute")
    Q_CLASSINFO("group:widthMaxPx", "Width by attribute")

public:
    /** @brief Construct translucent black wireframe styling and a two-class slope scheme.
     * @param parent Optional QObject owner. Base/wide widths default to 0.35/0.9
     * logical pixels, slope emphasis enabled, normalized split 0.35 and solid dash;
     * no color or width attribute. Seeds scheme values without emitting styleChanged(). */
    explicit MeshEdgeStyle(QObject *parent = nullptr);

    /** @brief Read the legacy base-edge color.
     * @return Stored QColor copy; changing it does not automatically reseed scheme overrides. */
    [[nodiscard]] QColor color() const { return m_color; }
    /** @brief Read base wireframe width.
     * @return Logical-pixel width, initially 0.35, with finite input clamped to [0.1,20]. */
    [[nodiscard]] double lineWidthPx() const { return m_lineWidthPx; }
    /** @brief Read the stroke's dash-style selection.
     * @return Stored Qt enum, initially SolidLine; unknown values are accepted. */
    [[nodiscard]] Qt::PenStyle dashPattern() const { return m_dashPattern; }
    /** @brief Read the slope emphasis gate.
     * @return Stored flag, initially true; renderer interpretation is separate. */
    [[nodiscard]] bool useSlopeDrivenWidth() const { return m_useSlopeDrivenWidth; }
    /** @brief Read the legacy split in slope/maxSlope units.
     * @return Stored fraction, initially 0.35; finite setter inputs clamp to [0,1]. */
    [[nodiscard]] double slopeBreak() const { return m_slopeBreak; }
    /** @brief Read emphasized edge width.
     * @return Logical-pixel width, initially 0.9; finite setter inputs clamp to [0.1,20]. */
    [[nodiscard]] double wideWidthPx() const { return m_wideWidthPx; }
    /** @brief Read emphasized edge color.
     * @return Stored QColor copy, initially black with alpha 210. */
    [[nodiscard]] QColor wideColor() const { return m_wideColor; }

    /*! The numeric edge attribute the line width follows (widthMinPx at its minimum,
     *  widthMaxPx at its maximum, lineWidthPx where it has no value); empty = lineWidthPx. */
    [[nodiscard]] QByteArray widthByAttributeKey() const { return m_widthByAttributeKey; }
    [[nodiscard]] QString widthByAttribute() const
    {
        return QString::fromUtf8(m_widthByAttributeKey);
    }
    [[nodiscard]] double widthMinPx() const { return m_widthMinPx; }
    [[nodiscard]] double widthMaxPx() const { return m_widthMaxPx; }

    /** @brief Store the base color and emit styleChanged() on exact change.
     * @param v Color copied verbatim, including invalid input. Embedded scheme
     * colors/overrides are retained rather than reseeded. */
    void setColor(const QColor &v)
    {
        if (m_color == v)
            return;
        m_color = v;
        touch();
    }
    /** @brief Clamp base width and notify when it changes fuzzily.
     * @param v Finite logical-pixel width clamped to [0.1,20]; no explicit finite check occurs.
     * Uses qFuzzyCompare after adding one, then emits styleChanged() once on change. */
    void setLineWidthPx(double v);
    /** @brief Store the dash-style enum and notify on exact change.
     * @param v Qt pen style stored without enum-range validation. */
    void setDashPattern(Qt::PenStyle v)
    {
        if (m_dashPattern == v)
            return;
        m_dashPattern = v;
        touch();
    }
    /** @brief Toggle slope emphasis and emit styleChanged() on exact change.
     * @param v True enables the renderer's slope styling; false requests uniform styling. */
    void setUseSlopeDrivenWidth(bool v)
    {
        if (m_useSlopeDrivenWidth == v)
            return;
        m_useSlopeDrivenWidth = v;
        touch();
    }
    /** @brief Clamp the legacy slope threshold and notify on fuzzy change.
     * @param v Finite dimensionless slope/maxSlope fraction clamped to [0,1].
     * Does not reseed the embedded scheme; no explicit nonfinite check occurs. */
    void setSlopeBreak(double v);
    /** @brief Clamp emphasized width and notify on fuzzy change.
     * @param v Finite logical-pixel width clamped to [0.1,20], without a finiteness guard. */
    void setWideWidthPx(double v);
    /** @brief Store emphasized color and notify on exact change.
     * @param v Color copied without validation or automatic scheme reseeding. */
    void setWideColor(const QColor &v)
    {
        if (m_wideColor == v)
            return;
        m_wideColor = v;
        touch();
    }

    /*! \brief Pick the attribute the row colors by. Leaving the uniform look (empty key to a
     *  keyed one) replaces the slope-split scheme with the catalog default (viridis, five equal
     *  intervals over the data), so attribute classes never inherit the [0,1] slope range;
     *  returning to the uniform look reseeds the split. A change between two attributes keeps the
     *  scheme. */
    void setColorByAttributeKey(const QByteArray &key) override;
    /*! \brief Scale the width by a NUMERIC edge attribute of the catalog; any other key (a
     *  categorical one, an unknown one) clears it. */
    void setWidthByAttributeKey(const QByteArray &key);
    void setWidthByAttribute(const QString &key) { setWidthByAttributeKey(key.trimmed().toUtf8()); }
    void setWidthMinPx(double v); ///< Clamped to [0.1, 20].
    void setWidthMaxPx(double v); ///< Clamped to [0.1, 20].

    /** @brief Serialize legacy widths/slope/colors, the attribute block and the width-by fields.
     * @return Owned JSON with ARGB colors, logical-pixel widths and enum integers. */
    [[nodiscard]] QJsonObject toJson() const override;
    /** @brief Restore present legacy fields, the attribute block and the width-by fields, then
     * notify once.
     * @param j Style object; missing legacy fields retain current values, invalid
     * color strings are ignored, finite widths/threshold clamp as their setters,
     * and dash enum integers are not validated. A classification object replaces
     * the scheme; when absent, seedSchemeFromLegacy() updates selected scheme
     * fields while retaining others. A "colorByAttribute" the edge catalog does not
     * know becomes empty (the uniform look). Legacy BC keys are ignored for host
     * migration. styleChanged() fires once unconditionally after assignment. */
    void fromJson(const QJsonObject &j) override;

private:
    /*! Seed the 2-class scheme from the legacy slopeBreak/color/wideColor so
     *  the default look (and pre-scheme saved styles) are preserved.
     * Updates mode, manual split, count, explicit [0,1] range, endpoint colors
     * and overrides zero/one on the existing scheme. Other configuration, labels,
     * inversion and dormant overrides are retained; no style signal is emitted. */
    void seedSchemeFromLegacy();

    QColor m_color = QColor(0, 0, 0, 130);
    double m_lineWidthPx = 0.35;
    Qt::PenStyle m_dashPattern = Qt::SolidLine;
    bool m_useSlopeDrivenWidth = true;
    double m_slopeBreak = 0.35; // fraction of maxSlope above which edges go wide
    double m_wideWidthPx = 0.90;
    QColor m_wideColor = QColor(0, 0, 0, 210);
    QByteArray m_widthByAttributeKey;
    double m_widthMinPx = 0.5;
    double m_widthMaxPx = 3.0;
};

class MeshEdgeSublayer : public ISublayer
{
    Q_OBJECT
public:
    /** @brief Construct a visible static wireframe sublayer and owned MeshEdgeStyle.
     * @param id_ Stable ID moved verbatim; the host must ensure uniqueness.
     * @param parent Optional QObject owner. Opacity starts at one; style changes
     * forward invalidated(). Construction emits no invalidation. */
    explicit MeshEdgeSublayer(QString id_, QObject *parent = nullptr);

    /** @brief Identify the paint family.
     * @return LineKind. */
    Kind kind() const override { return LineKind; }
    /** @brief Read the immutable construction ID.
     * @return Owned text, including empty text if supplied. */
    QString id() const override { return m_id; }
    /** @brief "Mesh Edges", or "Mesh Edges — <attribute>" for a colored row, plus
     *  ", width by <attribute>" when the width follows one. */
    QString displayName() const override;

    /** @brief Read sublayer visibility independently of its parent.
     * @return Stored flag, initially true. */
    bool isVisible() const override { return m_visible; }
    /** @brief Store visibility and invalidate once on exact change.
     * @param v True enables wireframe contribution; false hides it. */
    void setVisible(bool v) override;
    /** @brief Read sublayer opacity.
     * @return Dimensionless multiplier, initially one; host opacity is separate. */
    qreal opacity() const override { return m_opacity; }
    /** @brief Clamp opacity and invalidate when it changes fuzzily.
     * @param o Finite dimensionless value clamped to [0,1], without an explicit finite check. */
    void setOpacity(qreal o) override;

    /** @brief Report that topology/edge rendering is independent of animation time.
     * @return False unconditionally. */
    bool isDynamic() const override { return false; }

    /** @brief Access the owned wireframe style.
     * @return Borrowed non-null style, valid for the sublayer's lifetime; do not delete it. */
    SublayerStyle *style() override { return m_style; }

    /** @brief Legend rows regardless of visibility: one base wireframe row for the uniform
     *  look; the attribute rows (attributeLegendRows() with line swatches) for a colored row;
     *  plus the narrowest and widest line when the width follows an attribute. */
    QList<LegendSymbolItem> legendSymbolItems() const override;
    /** @brief Leave the supplied scene-graph node unchanged.
     * @param existing Optional borrowed node returned verbatim, without ownership changes.
     * @param ctx Per-frame context, intentionally ignored; actual wireframe geometry is built
     * by the host mesh renderer. No node is created, updated, deleted or attached here.
     * @return existing, including nullptr when supplied. */
    QSGNode *buildOrUpdateNode(QSGNode *existing, const SublayerContext &ctx) override;

    /** @brief Access the concrete wireframe style without transferring ownership.
     * @return Borrowed non-null style, valid for the sublayer's lifetime. */
    [[nodiscard]] MeshEdgeStyle *edgeStyle() const { return m_style; }

    /*! \brief What the legend and class editors know about the row's color attribute, pushed by
     *  SWMM2DMeshLayer (the model). */
    [[nodiscard]] const AttributeLegendInputs &legendInputs() const { return m_inputs; }
    /** @brief Replace the inputs (a non-finite range is dropped); emits invalidated on a change. */
    void setLegendInputs(const AttributeLegendInputs &in);

private:
    QString m_id;
    bool m_visible = true;
    qreal m_opacity = 1.0;
    MeshEdgeStyle *m_style;
    AttributeLegendInputs m_inputs;
};

} // namespace OpenSWMM::Render

#endif
