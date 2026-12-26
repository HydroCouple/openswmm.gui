/**
 * @file      swmmelementsymboladapter.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     QObject wrapper exposing SWMMElementSymbol fields as Q_PROPERTYs.
 *
 *         Slice U-4. SWMMElementSymbol is a plain struct so it can't drive
 *         the QPropertyModel-backed editor directly. This adapter holds a
 *         live copy of the struct + a callback that writes the updated
 *         copy back to the parent SWMMModelLayer (via setJunctionSymbol,
 *         setConduitSymbol, …). Every Q_PROPERTY setter fires the writeback
 *         immediately so edits propagate live.
 *
 *         The adapter is owned by the parent SWMMModelLayer (QObject
 *         parent-child) so its lifetime tracks the layer.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_LAYERS_SWMMELEMENTSYMBOLADAPTER_H
#define OPENSWMMVIS_LAYERS_SWMMELEMENTSYMBOLADAPTER_H

#include "layers/swmmmodellayer.h"

#include <QColor>
#include <QFont>
#include <QObject>

#include <functional>

class SwmmElementSymbolAdapter : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QColor fillColor READ fillColor WRITE setFillColor NOTIFY symbolChanged)
    Q_PROPERTY(QColor outlineColor READ outlineColor WRITE setOutlineColor NOTIFY symbolChanged)
    Q_PROPERTY(double outlineWidth READ outlineWidth WRITE setOutlineWidth NOTIFY symbolChanged)
    Q_PROPERTY(double size READ size WRITE setSize NOTIFY symbolChanged)
    Q_PROPERTY(OpenSWMM::Render::MarkerShape markerShape READ markerShape WRITE setMarkerShape
                   NOTIFY symbolChanged)
    Q_PROPERTY(bool showLabel READ showLabel WRITE setShowLabel NOTIFY symbolChanged)
    Q_PROPERTY(QFont labelFont READ labelFont WRITE setLabelFont NOTIFY symbolChanged)
    Q_PROPERTY(QColor labelColor READ labelColor WRITE setLabelColor NOTIFY symbolChanged)
    Q_PROPERTY(bool showArrows READ showArrows WRITE setShowArrows NOTIFY symbolChanged)
    Q_PROPERTY(double arrowSize READ arrowSize WRITE setArrowSize NOTIFY symbolChanged)
    Q_PROPERTY(double arrowWidth READ arrowWidth WRITE setArrowWidth NOTIFY symbolChanged)
    Q_PROPERTY(QColor arrowColor READ arrowColor WRITE setArrowColor NOTIFY symbolChanged)
    Q_PROPERTY(bool arrowOnlyWhenFlowPos READ arrowOnlyWhenFlowPos WRITE setArrowOnlyWhenFlowPos
                   NOTIFY symbolChanged)
    // 3D globe viewer R39: the node kinds' ground marker (SWMMElementSymbol::GroundMarker as an
    // int: 0 Ring, 1 Glyph).
    Q_PROPERTY(
        bool showGroundMarker READ showGroundMarker WRITE setShowGroundMarker NOTIFY symbolChanged)
    Q_PROPERTY(int groundMarker READ groundMarker WRITE setGroundMarker NOTIFY symbolChanged)
    Q_PROPERTY(double groundSize READ groundSize WRITE setGroundSize NOTIFY symbolChanged)
    Q_PROPERTY(
        QColor groundFillColor READ groundFillColor WRITE setGroundFillColor NOTIFY symbolChanged)
    Q_PROPERTY(QColor groundOutlineColor READ groundOutlineColor WRITE setGroundOutlineColor NOTIFY
                   symbolChanged)
    Q_PROPERTY(double groundOutlineWidth READ groundOutlineWidth WRITE setGroundOutlineWidth NOTIFY
                   symbolChanged)
    Q_PROPERTY(double groundOpacity READ groundOpacity WRITE setGroundOpacity NOTIFY symbolChanged)
    // T1 (owner 2026-12-10): the Storage Units' 3D body.
    Q_PROPERTY(double bodyScale READ bodyScale WRITE setBodyScale NOTIFY symbolChanged)
    Q_PROPERTY(QColor bodyColor READ bodyColor WRITE setBodyColor NOTIFY symbolChanged)
    // 3D globe viewer (owner 2026-12-09): the Subcatchments' extrusion (source and transform as
    // ints: 0 Attribute, 1 Result; 0 Linear, 1 Sqrt, 2 Log).
    Q_PROPERTY(
        bool extrusionEnabled READ extrusionEnabled WRITE setExtrusionEnabled NOTIFY symbolChanged)
    Q_PROPERTY(
        int extrusionSource READ extrusionSource WRITE setExtrusionSource NOTIFY symbolChanged)
    Q_PROPERTY(QString extrusionAttribute READ extrusionAttribute WRITE setExtrusionAttribute NOTIFY
                   symbolChanged)
    Q_PROPERTY(int extrusionTransform READ extrusionTransform WRITE setExtrusionTransform NOTIFY
                   symbolChanged)
    Q_PROPERTY(double extrusionMinMeters READ extrusionMinMeters WRITE setExtrusionMinMeters NOTIFY
                   symbolChanged)
    Q_PROPERTY(double extrusionMaxMeters READ extrusionMaxMeters WRITE setExtrusionMaxMeters NOTIFY
                   symbolChanged)
    Q_PROPERTY(bool extrusionFixedRange READ extrusionFixedRange WRITE setExtrusionFixedRange NOTIFY
                   symbolChanged)
    Q_PROPERTY(double extrusionRangeMin READ extrusionRangeMin WRITE setExtrusionRangeMin NOTIFY
                   symbolChanged)
    Q_PROPERTY(double extrusionRangeMax READ extrusionRangeMax WRITE setExtrusionRangeMax NOTIFY
                   symbolChanged)

    Q_CLASSINFO("group:fillColor", "Fill")
    Q_CLASSINFO("group:outlineColor", "Outline")
    Q_CLASSINFO("group:outlineWidth", "Outline")
    Q_CLASSINFO("group:size", "Symbology")
    Q_CLASSINFO("group:markerShape", "Symbology")
    Q_CLASSINFO("group:showLabel", "Labels")
    Q_CLASSINFO("group:labelFont", "Labels")
    Q_CLASSINFO("group:labelColor", "Labels")
    Q_CLASSINFO("group:showArrows", "Flow arrows")
    Q_CLASSINFO("group:arrowSize", "Flow arrows")
    Q_CLASSINFO("group:arrowWidth", "Flow arrows")
    Q_CLASSINFO("group:arrowColor", "Flow arrows")
    Q_CLASSINFO("group:arrowOnlyWhenFlowPos", "Flow arrows")
    Q_CLASSINFO("group:showGroundMarker", "Ground marker (3D)")
    Q_CLASSINFO("group:groundMarker", "Ground marker (3D)")
    Q_CLASSINFO("group:groundSize", "Ground marker (3D)")
    Q_CLASSINFO("group:groundFillColor", "Ground marker (3D)")
    Q_CLASSINFO("group:groundOutlineColor", "Ground marker (3D)")
    Q_CLASSINFO("group:groundOutlineWidth", "Ground marker (3D)")
    Q_CLASSINFO("group:groundOpacity", "Ground marker (3D)")
    Q_CLASSINFO("group:bodyScale", "Body (3D)")
    Q_CLASSINFO("group:bodyColor", "Body (3D)")
    Q_CLASSINFO("group:extrusionEnabled", "Extrusion (3D)")
    Q_CLASSINFO("group:extrusionSource", "Extrusion (3D)")
    Q_CLASSINFO("group:extrusionAttribute", "Extrusion (3D)")
    Q_CLASSINFO("group:extrusionTransform", "Extrusion (3D)")
    Q_CLASSINFO("group:extrusionMinMeters", "Extrusion (3D)")
    Q_CLASSINFO("group:extrusionMaxMeters", "Extrusion (3D)")
    Q_CLASSINFO("group:extrusionFixedRange", "Extrusion (3D)")
    Q_CLASSINFO("group:extrusionRangeMin", "Extrusion (3D)")
    Q_CLASSINFO("group:extrusionRangeMax", "Extrusion (3D)")

public:
    using Writer = std::function<void(const SWMMElementSymbol &)>;

    /*!
     * \struct KindTraits
     * \brief Which of the symbol's fields the kind draws, in 2D and 3D alike; the layer sets them
     *        and the symbol editor offers only those controls (owner 2026-12-09: no flow arrows
     *        on nodes, no outline on links, no size on areas, no fill or size on outlets, whose
     *        pen is the preferences').
     */
    struct KindTraits {
        bool fill = true;         ///< Fill color; a link's line color.
        bool outlineColor = true; ///< Outline pen color (points, areas).
        bool outlineWidth = true; ///< Outline pen width; the inlet connector's line width.
        bool size = true;         ///< Marker size, or the line width when sizeIsLineWidth.
        bool sizeIsLineWidth = false;
        bool labels = true;        ///< The kind has its own label toggle, font and color.
        bool arrows = false;       ///< Flow direction arrows: the link kinds.
        bool groundMarker = false; ///< R39: the node kinds meet the ground in 3D.
        bool extrusion = false;    ///< The Subcatchments rise to a value in 3D (2026-12-09).
        bool body = false;         ///< T1: the Storage Units' 3D body has its own size and color.
    };

    /**
     * @brief Create a cached property-editing facade with synchronous write-back.
     * @param[in] initial Symbol copied/moved into local state; the source layer is not read automatically.
     * @param[in] writer Optional callback retained by value, invoked after each effective setter with the whole cached symbol. Captured objects must remain valid through callbacks.
     * @param[in] parent Optional QObject owner, normally the source layer.
     * @note Use on the owning GUI thread. No numeric clamping, renderer validation, source IO or error reporting is added.
     */
    explicit SwmmElementSymbolAdapter(SWMMElementSymbol initial, Writer writer,
                                      QObject *parent = nullptr)
        : QObject(parent), m_sym(std::move(initial)), m_writer(std::move(writer))
    {
    }

    /**
     * @brief Inspect the adapter's current cached symbol property.
     * @return Element fill color including alpha. Returned by value without consulting the source layer.
     */
    [[nodiscard]] QColor fillColor() const { return m_sym.fillColor; }
    /**
     * @brief Inspect the adapter's current cached symbol property.
     * @return Element outline/line pen color including alpha. Returned by value without consulting the source layer.
     */
    [[nodiscard]] QColor outlineColor() const { return m_sym.outlineColor; }
    /**
     * @brief Inspect the adapter's current cached symbol property.
     * @return Element outline/line pen width in logical pixels. Returned by value without consulting the source layer.
     */
    [[nodiscard]] double outlineWidth() const { return m_sym.outlineWidth; }
    /**
     * @brief Inspect the adapter's current cached symbol property.
     * @return Point marker diameter or category-dependent line size in logical pixels. Returned by value without consulting the source layer.
     */
    [[nodiscard]] double size() const { return m_sym.size; }
    /**
     * @brief Inspect the adapter's current cached symbol property.
     * @return Point-marker glyph, ignored by line/polygon categories. Returned by value without consulting the source layer.
     */
    [[nodiscard]] OpenSWMM::Render::MarkerShape markerShape() const { return m_sym.markerShape; }
    /**
     * @brief Inspect the adapter's current cached symbol property.
     * @return Whether names are requested as element labels. Returned by value without consulting the source layer.
     */
    [[nodiscard]] bool showLabel() const { return m_sym.showLabel; }
    /**
     * @brief Inspect the adapter's current cached symbol property.
     * @return Element label font with Qt point/pixel sizing. Returned by value without consulting the source layer.
     */
    [[nodiscard]] QFont labelFont() const { return m_sym.labelFont; }
    /**
     * @brief Inspect the adapter's current cached symbol property.
     * @return Element label color including alpha. Returned by value without consulting the source layer.
     */
    [[nodiscard]] QColor labelColor() const { return m_sym.labelColor; }
    /**
     * @brief Inspect the adapter's current cached symbol property.
     * @return Whether link-direction arrows are requested; ignored for point/polygon categories. Returned by value without consulting the source layer.
     */
    [[nodiscard]] bool showArrows() const { return m_sym.showArrows; }
    /**
     * @brief Inspect the adapter's current cached symbol property.
     * @return Link arrowhead length along the link in logical pixels. Returned by value without consulting the source layer.
     */
    [[nodiscard]] double arrowSize() const { return m_sym.arrowSize; }
    /**
     * @brief Inspect the adapter's current cached symbol property.
     * @return Link arrowhead width across the link in logical pixels, independent of length. Returned by value without consulting the source layer.
     */
    [[nodiscard]] double arrowWidth() const { return m_sym.arrowWidth; }
    /**
     * @brief Inspect the adapter's current cached symbol property.
     * @return Link arrow color including alpha. Returned by value without consulting the source layer.
     */
    [[nodiscard]] QColor arrowColor() const { return m_sym.arrowColor; }
    /**
     * @brief Inspect the adapter's current cached symbol property.
     * @return Whether arrow display requires positive bound result flow; this does not itself bind/load results. Returned by value without consulting the source layer.
     */
    [[nodiscard]] bool arrowOnlyWhenFlowPos() const { return m_sym.arrowOnlyWhenFlowPos; }

    /**
     * @brief Edit cached symbology and write the whole updated value back synchronously.
     * @param[in] v Element fill color including alpha. Numeric values should be finite and meaningful; the adapter adds no range/color/enum validation.
     * @note Exact equality is a no-op. Otherwise changes local state, invokes the optional writer and emits symbolChanged(). Writer-side resynchronization can emit additional notifications; no rollback/error result is provided.
     */
    void setFillColor(const QColor &v)
    {
        if (m_sym.fillColor == v)
            return;
        m_sym.fillColor = v;
        commit();
    }
    /**
     * @brief Edit cached symbology and write the whole updated value back synchronously.
     * @param[in] v Element outline/line pen color including alpha. Numeric values should be finite and meaningful; the adapter adds no range/color/enum validation.
     * @note Exact equality is a no-op. Otherwise changes local state, invokes the optional writer and emits symbolChanged(). Writer-side resynchronization can emit additional notifications; no rollback/error result is provided.
     */
    void setOutlineColor(const QColor &v)
    {
        if (m_sym.outlineColor == v)
            return;
        m_sym.outlineColor = v;
        commit();
    }
    /**
     * @brief Edit cached symbology and write the whole updated value back synchronously.
     * @param[in] v Element outline/line pen width in logical pixels. Numeric values should be finite and meaningful; the adapter adds no range/color/enum validation.
     * @note qFuzzyCompare equality is a no-op. Otherwise changes local state, invokes the optional writer and emits symbolChanged(). Writer-side resynchronization can emit additional notifications; no rollback/error result is provided.
     */
    void setOutlineWidth(double v)
    {
        if (qFuzzyCompare(m_sym.outlineWidth, v))
            return;
        m_sym.outlineWidth = v;
        commit();
    }
    /**
     * @brief Edit cached symbology and write the whole updated value back synchronously.
     * @param[in] v Point marker diameter or category-dependent line size in logical pixels. Numeric values should be finite and meaningful; the adapter adds no range/color/enum validation.
     * @note qFuzzyCompare equality is a no-op. Otherwise changes local state, invokes the optional writer and emits symbolChanged(). Writer-side resynchronization can emit additional notifications; no rollback/error result is provided.
     */
    void setSize(double v)
    {
        if (qFuzzyCompare(m_sym.size, v))
            return;
        m_sym.size = v;
        commit();
    }
    /**
     * @brief Edit cached symbology and write the whole updated value back synchronously.
     * @param[in] v Point-marker glyph, ignored by line/polygon categories. Numeric values should be finite and meaningful; the adapter adds no range/color/enum validation.
     * @note Exact equality is a no-op. Otherwise changes local state, invokes the optional writer and emits symbolChanged(). Writer-side resynchronization can emit additional notifications; no rollback/error result is provided.
     */
    void setMarkerShape(OpenSWMM::Render::MarkerShape v)
    {
        if (m_sym.markerShape == v)
            return;
        m_sym.markerShape = v;
        commit();
    }
    /**
     * @brief Edit cached symbology and write the whole updated value back synchronously.
     * @param[in] v Whether names are requested as element labels. Numeric values should be finite and meaningful; the adapter adds no range/color/enum validation.
     * @note Exact equality is a no-op. Otherwise changes local state, invokes the optional writer and emits symbolChanged(). Writer-side resynchronization can emit additional notifications; no rollback/error result is provided.
     */
    void setShowLabel(bool v)
    {
        if (m_sym.showLabel == v)
            return;
        m_sym.showLabel = v;
        commit();
    }
    /**
     * @brief Edit cached symbology and write the whole updated value back synchronously.
     * @param[in] v Element label font with Qt point/pixel sizing. Numeric values should be finite and meaningful; the adapter adds no range/color/enum validation.
     * @note Exact equality is a no-op. Otherwise changes local state, invokes the optional writer and emits symbolChanged(). Writer-side resynchronization can emit additional notifications; no rollback/error result is provided.
     */
    void setLabelFont(const QFont &v)
    {
        if (m_sym.labelFont == v)
            return;
        m_sym.labelFont = v;
        commit();
    }
    /**
     * @brief Edit cached symbology and write the whole updated value back synchronously.
     * @param[in] v Element label color including alpha. Numeric values should be finite and meaningful; the adapter adds no range/color/enum validation.
     * @note Exact equality is a no-op. Otherwise changes local state, invokes the optional writer and emits symbolChanged(). Writer-side resynchronization can emit additional notifications; no rollback/error result is provided.
     */
    void setLabelColor(const QColor &v)
    {
        if (m_sym.labelColor == v)
            return;
        m_sym.labelColor = v;
        commit();
    }
    /**
     * @brief Edit cached symbology and write the whole updated value back synchronously.
     * @param[in] v Whether link-direction arrows are requested; ignored for point/polygon categories. Numeric values should be finite and meaningful; the adapter adds no range/color/enum validation.
     * @note Exact equality is a no-op. Otherwise changes local state, invokes the optional writer and emits symbolChanged(). Writer-side resynchronization can emit additional notifications; no rollback/error result is provided.
     */
    void setShowArrows(bool v)
    {
        if (m_sym.showArrows == v)
            return;
        m_sym.showArrows = v;
        commit();
    }
    /**
     * @brief Edit cached symbology and write the whole updated value back synchronously.
     * @param[in] v Link arrowhead length along the link in logical pixels. Numeric values should be finite and meaningful; the adapter adds no range/color/enum validation.
     * @note qFuzzyCompare equality is a no-op. Otherwise changes local state, invokes the optional writer and emits symbolChanged(). Writer-side resynchronization can emit additional notifications; no rollback/error result is provided.
     */
    void setArrowSize(double v)
    {
        if (qFuzzyCompare(m_sym.arrowSize, v))
            return;
        m_sym.arrowSize = v;
        commit();
    }
    /**
     * @brief Edit cached symbology and write the whole updated value back synchronously.
     * @param[in] v Link arrowhead width across the link in logical pixels, independent of length. Numeric values should be finite and meaningful; the adapter adds no range/color/enum validation.
     * @note qFuzzyCompare equality is a no-op. Otherwise changes local state, invokes the optional writer and emits symbolChanged(). Writer-side resynchronization can emit additional notifications; no rollback/error result is provided.
     */
    void setArrowWidth(double v)
    {
        if (qFuzzyCompare(m_sym.arrowWidth, v))
            return;
        m_sym.arrowWidth = v;
        commit();
    }
    /**
     * @brief Edit cached symbology and write the whole updated value back synchronously.
     * @param[in] v Link arrow color including alpha. Numeric values should be finite and meaningful; the adapter adds no range/color/enum validation.
     * @note Exact equality is a no-op. Otherwise changes local state, invokes the optional writer and emits symbolChanged(). Writer-side resynchronization can emit additional notifications; no rollback/error result is provided.
     */
    void setArrowColor(const QColor &v)
    {
        if (m_sym.arrowColor == v)
            return;
        m_sym.arrowColor = v;
        commit();
    }
    /**
     * @brief Edit cached symbology and write the whole updated value back synchronously.
     * @param[in] v Whether arrow display requires positive bound result flow; this does not itself bind/load results. Numeric values should be finite and meaningful; the adapter adds no range/color/enum validation.
     * @note Exact equality is a no-op. Otherwise changes local state, invokes the optional writer and emits symbolChanged(). Writer-side resynchronization can emit additional notifications; no rollback/error result is provided.
     */
    void setArrowOnlyWhenFlowPos(bool v)
    {
        if (m_sym.arrowOnlyWhenFlowPos == v)
            return;
        m_sym.arrowOnlyWhenFlowPos = v;
        commit();
    }

    /*! \brief The kind's traits (the layer sets them; defaults: a point kind without arrows). */
    [[nodiscard]] const KindTraits &kindTraits() const { return m_traits; }
    void setKindTraits(const KindTraits &traits) { m_traits = traits; }
    /*! R39: whether the kind is a node, which meets the ground in the 3D view; the editor shows
     *  the ground marker's group only then. */
    [[nodiscard]] bool hasGroundMarker() const { return m_traits.groundMarker; }
    void setHasGroundMarker(bool v) { m_traits.groundMarker = v; }

    [[nodiscard]] bool showGroundMarker() const { return m_sym.showGroundMarker; }
    [[nodiscard]] int groundMarker() const { return int(m_sym.groundMarker); }
    [[nodiscard]] double groundSize() const { return m_sym.groundSize; }
    [[nodiscard]] QColor groundFillColor() const { return m_sym.groundFillColor; }
    [[nodiscard]] QColor groundOutlineColor() const { return m_sym.groundOutlineColor; }
    [[nodiscard]] double groundOutlineWidth() const { return m_sym.groundOutlineWidth; }
    [[nodiscard]] double groundOpacity() const { return m_sym.groundOpacity; }

    /*! R39 setters, as the others: an unchanged value is a no-op; otherwise write back and emit
     *  symbolChanged(). */
    void setShowGroundMarker(bool v)
    {
        if (m_sym.showGroundMarker == v)
            return;
        m_sym.showGroundMarker = v;
        commit();
    }
    /*! \param v 0 Ring, 1 Glyph; anything else is Ring. */
    void setGroundMarker(int v)
    {
        const auto marker =
            v == 1 ? SWMMElementSymbol::GroundMarker::Glyph : SWMMElementSymbol::GroundMarker::Ring;
        if (m_sym.groundMarker == marker)
            return;
        m_sym.groundMarker = marker;
        commit();
    }
    void setGroundSize(double v)
    {
        if (qFuzzyCompare(m_sym.groundSize, v))
            return;
        m_sym.groundSize = v;
        commit();
    }
    void setGroundFillColor(const QColor &v)
    {
        if (m_sym.groundFillColor == v)
            return;
        m_sym.groundFillColor = v;
        commit();
    }
    void setGroundOutlineColor(const QColor &v)
    {
        if (m_sym.groundOutlineColor == v)
            return;
        m_sym.groundOutlineColor = v;
        commit();
    }
    void setGroundOutlineWidth(double v)
    {
        if (qFuzzyCompare(m_sym.groundOutlineWidth, v))
            return;
        m_sym.groundOutlineWidth = v;
        commit();
    }
    void setGroundOpacity(double v)
    {
        if (qFuzzyCompare(m_sym.groundOpacity, v))
            return;
        m_sym.groundOpacity = v;
        commit();
    }

    /*! Whether the kind is the Subcatchments, which can rise to a value in the 3D view; the editor
     *  shows the extrusion's group only then. */
    [[nodiscard]] bool hasExtrusion() const { return m_traits.extrusion; }

    /*! T1: the Storage Units' 3D body (SWMMElementSymbol::bodyScale, bodyColor); setters as
     *  the others. */
    [[nodiscard]] double bodyScale() const { return m_sym.bodyScale; }
    [[nodiscard]] QColor bodyColor() const { return m_sym.bodyColor; }
    void setBodyScale(double v)
    {
        if (qFuzzyCompare(m_sym.bodyScale, v))
            return;
        m_sym.bodyScale = v;
        commit();
    }
    void setBodyColor(const QColor &v)
    {
        if (m_sym.bodyColor == v)
            return;
        m_sym.bodyColor = v;
        commit();
    }

    [[nodiscard]] bool extrusionEnabled() const { return m_sym.extrusionEnabled; }
    [[nodiscard]] int extrusionSource() const { return m_sym.extrusionSource; }
    [[nodiscard]] QString extrusionAttribute() const { return m_sym.extrusionAttribute; }
    [[nodiscard]] int extrusionTransform() const { return m_sym.extrusionTransform; }
    [[nodiscard]] double extrusionMinMeters() const { return m_sym.extrusionMinMeters; }
    [[nodiscard]] double extrusionMaxMeters() const { return m_sym.extrusionMaxMeters; }
    [[nodiscard]] bool extrusionFixedRange() const { return m_sym.extrusionFixedRange; }
    [[nodiscard]] double extrusionRangeMin() const { return m_sym.extrusionRangeMin; }
    [[nodiscard]] double extrusionRangeMax() const { return m_sym.extrusionRangeMax; }

    /*! Extrusion setters, as the others: an unchanged value is a no-op; otherwise write back and
     *  emit symbolChanged(). */
    void setExtrusionEnabled(bool v)
    {
        if (m_sym.extrusionEnabled == v)
            return;
        m_sym.extrusionEnabled = v;
        commit();
    }
    /*! \param v 0 Attribute, 1 Result; anything else is Attribute. */
    void setExtrusionSource(int v)
    {
        v = v == 1 ? 1 : 0;
        if (m_sym.extrusionSource == v)
            return;
        m_sym.extrusionSource = v;
        commit();
    }
    void setExtrusionAttribute(const QString &v)
    {
        if (m_sym.extrusionAttribute == v)
            return;
        m_sym.extrusionAttribute = v;
        commit();
    }
    /*! \param v 0 Linear, 1 Sqrt, 2 Log; anything else is Linear. */
    void setExtrusionTransform(int v)
    {
        v = v >= 0 && v <= 2 ? v : 0;
        if (m_sym.extrusionTransform == v)
            return;
        m_sym.extrusionTransform = v;
        commit();
    }
    void setExtrusionMinMeters(double v)
    {
        if (qFuzzyCompare(m_sym.extrusionMinMeters, v))
            return;
        m_sym.extrusionMinMeters = v;
        commit();
    }
    void setExtrusionMaxMeters(double v)
    {
        if (qFuzzyCompare(m_sym.extrusionMaxMeters, v))
            return;
        m_sym.extrusionMaxMeters = v;
        commit();
    }
    void setExtrusionFixedRange(bool v)
    {
        if (m_sym.extrusionFixedRange == v)
            return;
        m_sym.extrusionFixedRange = v;
        commit();
    }
    void setExtrusionRangeMin(double v)
    {
        if (qFuzzyCompare(m_sym.extrusionRangeMin, v))
            return;
        m_sym.extrusionRangeMin = v;
        commit();
    }
    void setExtrusionRangeMax(double v)
    {
        if (qFuzzyCompare(m_sym.extrusionRangeMax, v))
            return;
        m_sym.extrusionRangeMax = v;
        commit();
    }

    /**
     * @return Borrowed reference to the cached whole symbol, valid only while the adapter lives and changed by future setters/restore/resync. Copy it to retain an undo snapshot.
     */
    [[nodiscard]] const SWMMElementSymbol &snapshot() const { return m_sym; }
    /**
     * @brief Restore a whole undo/cancel snapshot through the normal write-back path.
     * @param[in] s Complete symbol copied without validation/equality suppression.
     * @note Always invokes the optional writer and emits symbolChanged(); use resyncFrom() to refresh without writing back.
     */
    void restore(const SWMMElementSymbol &s)
    {
        m_sym = s;
        commit();
    }

    /*! Refresh the adapter's cached struct from the layer WITHOUT invoking
     *  the writer (no write-back loop). Emits symbolChanged so mounted
     *  editors re-read. The layer uses this to keep its persistent adapter
     *  set truthful when a symbol changes through another path
     *  (setKindRenderer back-write, style import, Cancel rollback).
     * @param[in] s Whole source symbol copied unconditionally into the cache; writer is not called.
     * @note Always emits symbolChanged(), even for equal state, so editors reread the complete bag. GUI-thread operation; does not validate or update the source layer.
     */
    void resyncFrom(const SWMMElementSymbol &s)
    {
        m_sym = s;
        emit symbolChanged();
    }

signals:
    /**
     * @brief Tell property editors to reread cached state after commit or resynchronization.
     * @note May be emitted more than once for one edit when the writer updates a layer that resynchronizes this adapter. No payload or equality guarantee is supplied.
     */
    void symbolChanged();

private:
    /**
     * @brief Invoke the retained writer with current cached symbology, then emit symbolChanged().
     * @note Empty writer still permits local edits/notification. Callback runs synchronously on the caller thread; no error handling, rollback, reentrancy guard or thread dispatch is supplied.
     */
    void commit()
    {
        if (m_writer)
            m_writer(m_sym);
        emit symbolChanged();
    }
    SWMMElementSymbol m_sym;
    Writer m_writer;
    KindTraits m_traits;
};

#endif // OPENSWMMVIS_LAYERS_SWMMELEMENTSYMBOLADAPTER_H
