/**
 * @file      gisvectorlayer.cpp
 * @brief     rendering features as QGraphicsItems in the canvas overlay.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/gisvectorlayer.h"
#include "layers/gisvectorsymboladapter.h"
#include "ui/dialogs/ilayerstylesubject.h"
#include "map/graphicsitems.h"
#include "map/mapcanvas.h"
#include "map/spatialreferencesystem.h"
#include "map/mapextent.h"

#include "render/ifeaturerenderer.h"
#include "render/renderers/singlesymbolrenderer.h"
// Slice B.3 — renderer ownership migrated to the Rule Model RuleList.
#include "render/rule.h"
#include "render/rulelist.h"
#include "render/symbollayer.h"
#include "core/preferencesmanager.h"
#include "render/symbolstyle.h"
#include "render/featureref.h"
#include "render/maskclipresolver.h"
#include "render/labelpainter.h"

#include <QGraphicsScene>
#include <QCache>
#include <QGlobalStatic>
#include <QImage>
#include <QDebug>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QFontMetricsF>
#include <QPainter>
#include <QPaintEngine>
#include <QLoggingCategory>
#include <QPointer>
#include <QScopeGuard>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>

#include <gdal_priv.h>
#include <ogrsf_frmts.h>
#include <ogr_spatialref.h>
#include <ogr_geometry.h>

// Load-phase profiling (opt-in). Enable with:
//   QT_LOGGING_RULES="openswmm.load.*=true"
// Times sublayer enumeration (GetFeatureCount forces a full scan on some
// drivers) and the open path (GDALOpenEx vs. GetExtent). Off by default.
Q_LOGGING_CATEGORY(lcLoadVector, "openswmm.load.vector")

// ---------------------------------------------------------------------------
// Rule ↔ GISVectorSymbol bridge
// ---------------------------------------------------------------------------
//
// The Rule Model (RENDERING_RULE_MODEL_PLAN.md §3) holds styling in a
// SymbolStyle of compositional SymbolLayers, each carrying an opaque
// QVariantMap of props. The SymbolStyleAdapter (Slice B.6c) writes user
// edits into the first SymbolLayer's prop bag using archetype-agnostic
// keys: "fillColor", "color", "outlineColor", "outlineWidth", "width",
// "size", "shape", "penStyle".
//
// GISVectorLayer's paint loop still consumes the typed GISVectorSymbol
// (point/line/polygon defaults in one value type). These helpers
// translate between the two so Symbology-tab edits reach the canvas
// without rewriting populateScene's per-geometry-type item construction.

namespace
{

/**
 * @brief Seed one simple-marker rule from legacy vector symbology.
 * @param[out] style Existing layers are replaced and opacity set to one.
 * @param[in] sym Marker fields and line color/width/dash source; richer labels/polygon brush settings are not transferred.
 */
void seedSymbolStyleFromGISVectorSymbol(OpenSWMM::Render::SymbolStyle &style,
                                        const GISVectorSymbol &sym)
{
    using OpenSWMM::Render::SymbolLayer;
    using OpenSWMM::Render::SymbolLayerKind;

    SymbolLayer sl;
    sl.kind = SymbolLayerKind::SimpleMarker;
    // Marker props — read by point paint and by the SymbolStyleAdapter's
    // markerSize / markerShape / fillColor / outlineColor accessors.
    sl.props.insert(QStringLiteral("shape"), int(sym.markerShape));
    sl.props.insert(QStringLiteral("size"), sym.markerSize);
    sl.props.insert(QStringLiteral("fillColor"), sym.markerFill);
    sl.props.insert(QStringLiteral("outlineColor"), sym.markerOutline);
    sl.props.insert(QStringLiteral("outlineWidth"), sym.markerOutlineW);
    sl.props.insert(QStringLiteral("outlinePenStyle"), int(Qt::SolidLine));
    // Line / polygon props — adapter writes "color"/"width" alongside
    // "outlineColor"/"outlineWidth" so line + polygon outline track the
    // marker outline edit. Seed them with the existing line pen + polygon
    // outline so the panel reads sensible initial values.
    sl.props.insert(QStringLiteral("color"), sym.linePen.color());
    sl.props.insert(QStringLiteral("width"), sym.linePen.widthF());
    sl.props.insert(QStringLiteral("penStyle"), int(sym.linePen.style()));

    style.layers.clear();
    style.layers.append(sl);
    style.opacity = 1.0;
}

/**
 * @brief Project the first compositional symbol layer onto typed vector defaults.
 * @param[in] style First layer supplies marker/line/outline/fill properties; additional layers and overall opacity are ignored.
 * @param[in] fallback Values retained for missing/nonconvertible properties, or returned unchanged for an empty layer list.
 * @return Owned typed symbol; numeric/enum ranges are unchecked and polygon fill becomes a solid color brush.
 */
GISVectorSymbol deriveGISVectorSymbolFromStyle(const OpenSWMM::Render::SymbolStyle &style,
                                               const GISVectorSymbol &fallback)
{
    if (style.layers.isEmpty())
        return fallback;

    GISVectorSymbol out = fallback;
    const auto &p = style.layers.first().props;

    auto readColor = [&](const QString &key, const QColor &def) {
        const auto it = p.constFind(key);
        if (it == p.constEnd())
            return def;
        const QColor c = it.value().value<QColor>();
        if (c.isValid())
            return c;
        // SymbolStyleAdapter sometimes stores colors as their #AARRGGBB
        // name string — accept that form too.
        const QColor s(it.value().toString());
        return s.isValid() ? s : def;
    };
    auto readReal = [&](const QString &key, qreal def) {
        const auto it = p.constFind(key);
        if (it == p.constEnd())
            return def;
        bool ok = false;
        const qreal v = it.value().toReal(&ok);
        return ok ? v : def;
    };
    auto readInt = [&](const QString &key, int def) {
        const auto it = p.constFind(key);
        if (it == p.constEnd())
            return def;
        bool ok = false;
        const int v = it.value().toInt(&ok);
        return ok ? v : def;
    };

    // ── Marker (point features) ─────────────────────────────────────
    out.markerShape = static_cast<GISVectorSymbol::MarkerShape>(
        readInt(QStringLiteral("shape"), int(out.markerShape)));
    out.markerSize = readReal(QStringLiteral("size"), out.markerSize);
    out.markerFill = readColor(QStringLiteral("fillColor"), out.markerFill);
    out.markerOutline = readColor(QStringLiteral("outlineColor"), out.markerOutline);
    out.markerOutlineW = readReal(QStringLiteral("outlineWidth"), out.markerOutlineW);

    // ── Line (linestring features) ──────────────────────────────────
    // SymbolStyleAdapter writes "color"/"width" for the stroke; fall
    // back to the marker outline so a single color edit affects both.
    QPen linePen = out.linePen;
    linePen.setColor(readColor(QStringLiteral("color"), linePen.color()));
    linePen.setWidthF(readReal(QStringLiteral("width"), linePen.widthF()));
    linePen.setStyle(
        static_cast<Qt::PenStyle>(readInt(QStringLiteral("penStyle"), int(linePen.style()))));
    out.linePen = linePen;

    // ── Polygon (polygon features) ──────────────────────────────────
    out.polygonFill = QBrush(readColor(QStringLiteral("fillColor"), out.polygonFill.color()));
    QPen polyOutline = out.polygonOutline;
    polyOutline.setColor(readColor(QStringLiteral("outlineColor"), polyOutline.color()));
    polyOutline.setWidthF(readReal(QStringLiteral("outlineWidth"), polyOutline.widthF()));
    out.polygonOutline = polyOutline;

    return out;
}

/** @brief One lazily rasterized immutable label and the painter state baked into it. */
struct GisLabelRaster {
    QImage image;  ///< Premultiplied raster at the current device pixel ratio.
    QPointF origin; ///< Local logical-pixel position of the raster's top-left corner.
    qreal opacity; ///< Effective source opacity already included in every label paint stage.
};
/** @brief GUI-thread label cache, bounded independently of application pixmap preferences.
 * @details Cost includes image bytes and a conservative per-entry allowance. Entries are
 * created only for painted visible labels and removed when their owning item is destroyed. */
using GisLabelRasterCache = QCache<quintptr, GisLabelRaster>;
Q_GLOBAL_STATIC_WITH_ARGS(GisLabelRasterCache, gisLabelRasters, (64 * 1024 * 1024))

/** @brief A static GIS annotation with cached glyphs and bounded lazy pixel rasters.
 * @details The scene owns this noninteractive item alongside its feature marker.
 * Geometry, text shaping and font metrics are resolved once during population;
 * raster repaint reuses a visible label's image within a shared 64 MiB LRU budget.
 * Vector output and unusually large labels retain the shared glyph painter. */
class GisFeatureLabelItem final : public QGraphicsItem
{
public:
    /** @brief Copy one label and bind its projected map anchor.
     * @param[in] owner Borrowed layer used only for guarded visibility checks.
     * @param[in] canvas Optional borrowed map used for the configured scale window.
     * @param[in] anchor Projected scene coordinate, with map Y inverted.
     * @param[in] text Resolved plain feature text, copied without HTML interpretation.
     * @param[in] config Complete owning label style. */
    GisFeatureLabelItem(GISVectorLayer *owner, MapCanvas *canvas, const QPointF &anchor,
                       QString text, const OpenSWMM::Render::LabelConfig &config)
        : mOwner(owner), mCanvas(canvas), mConfig(config)
    {
        setPos(anchor);
        setFlag(ItemIgnoresTransformations);
        setAcceptedMouseButtons(Qt::NoButton);
        const QFont font = config.effectiveFont();
        const QFontMetricsF metrics(font);
        const auto textRect = OpenSWMM::Render::LabelPainter::labelRect(
            config, {}, {metrics.horizontalAdvance(text), metrics.height()});
        mGlyphs.addText({textRect.x(), textRect.y() + metrics.ascent()}, font, text);
        mBounds = textRect.united(mGlyphs.boundingRect());
        const qreal halo = config.haloEnabled ? std::max(qreal(1.), config.haloRadiusPx) : 0.;
        const qreal background = config.backgroundEnabled
                                     ? std::max(qreal(0.), config.backgroundPaddingPx)
                                     : 0.;
        const qreal padding = std::max(halo, background) + 1.;
        mRasterBounds = mGlyphs.boundingRect().adjusted(-padding, -padding, padding, padding);
        mBounds.adjust(-padding, -padding, padding, padding);
        // Cosmetic-item scene indexing must retain the map anchor as well as
        // the pixel-sized text offset. An offset-only box can lie degrees
        // outside a geographic viewport before the device transform is applied.
        mBounds = mBounds.united(QRectF(0., 0., 1e-6, 1e-6));
    }

    /** @brief Retire this item's sole cached DPR/opacity variant before its identity is reused. */
    ~GisFeatureLabelItem() override
    {
        if (gisLabelRasters.exists())
            gisLabelRasters->remove(reinterpret_cast<quintptr>(this));
    }

    /** @brief Include anchor, glyph bearings, halo, background and antialiasing in scene culling.
     * @return Local logical-pixel annotation bounds. */
    QRectF boundingRect() const override { return mBounds; }

    /** @brief Draw with the shared label painter, honoring layer and configured scale visibility.
     * @param[in,out] painter Borrowed active scene painter; shared helpers restore paint state.
     * @param[in] UnusedOption Native style option, unused because labels are not selectable.
     * @param[in] UnusedWidget Optional paint widget, unused. */
    void paint(QPainter *painter, const QStyleOptionGraphicsItem *UnusedOption,
               QWidget *UnusedWidget) override
    {
        Q_UNUSED(UnusedOption);
        Q_UNUSED(UnusedWidget);
        if (!mOwner || !mOwner->isVisible() || !mOwner->labelConfig().enabled)
            return;
        // Cosmetic scene items can be offered to the painter outside a geographic
        // viewport. Reject them in device coordinates before any label drawing.
        const QRectF deviceRect(0., 0., painter->device()->width(), painter->device()->height());
        if (!painter->deviceTransform().mapRect(mBounds).intersects(deviceRect))
            return;
        // Most labels have no scale limits. Avoid querying screen DPI and map
        // units once per feature when the visibility decision is unconditional.
        if ((mConfig.minScale > 0. || mConfig.maxScale > 0.) &&
            !OpenSWMM::Render::LabelPainter::scaleVisible(
                mConfig, mCanvas ? mCanvas->scaleDenominator() : 0.))
            return;
        if (const auto *raster = cachedRaster(*painter)) {
            // The cached stages already include effective opacity. Applying it
            // again would fade halo/background intersections differently.
            const QImage image = raster->image;
            const QPointF origin = raster->origin;
            painter->save();
            painter->setOpacity(1.);
            painter->drawImage(origin, image);
            painter->restore();
        } else {
            OpenSWMM::Render::LabelPainter::drawGlyphPath(*painter, mGlyphs, mConfig);
        }
    }

private:
    /** @brief Borrow or lazily create one cache entry for ordinary screen-raster painting.
     * @param[in] painter Active item painter; no font/layout work is repeated here.
     * @return LRU-owned raster for translation-only raster/source-over painting, or null
     * for vector/rotated/scaled/custom-composition output, empty glyphs or oversized images.
     * @note GUI thread only. A DPR or effective-opacity change replaces this item's entry.
     * Each image is at most 1 MiB and 4096 pixels per side; larger labels remain vector.
     * The returned value is used immediately and must not survive another cache mutation. */
    const GisLabelRaster *cachedRaster(const QPainter &painter) const
    {
        if (!painter.paintEngine() || painter.paintEngine()->type() != QPaintEngine::Raster ||
            painter.compositionMode() != QPainter::CompositionMode_SourceOver ||
            painter.combinedTransform().type() > QTransform::TxTranslate || mGlyphs.isEmpty())
            return nullptr;
        const qreal ratio = painter.device()->devicePixelRatioF();
        const qreal opacity = painter.opacity();
        if (!std::isfinite(ratio) || ratio <= 0. || !std::isfinite(opacity))
            return nullptr;
        auto &cache = *gisLabelRasters;
        const auto key = reinterpret_cast<quintptr>(this);
        if (auto *raster = cache.object(key)) {
            if (qFuzzyCompare(raster->image.devicePixelRatioF(), ratio) &&
                qFuzzyCompare(raster->opacity, opacity))
                return raster;
            cache.remove(key);
        }
        const QPointF origin(std::floor(mRasterBounds.left() * ratio) / ratio,
                              std::floor(mRasterBounds.top() * ratio) / ratio);
        const qreal width = std::ceil(mRasterBounds.right() * ratio) - origin.x() * ratio;
        const qreal height = std::ceil(mRasterBounds.bottom() * ratio) - origin.y() * ratio;
        if (!std::isfinite(width) || !std::isfinite(height) || width <= 0. || height <= 0. ||
            width > 4096. || height > 4096. || width * height * 4. > 1024. * 1024.)
            return nullptr;
        QImage image(qRound(width), qRound(height), QImage::Format_ARGB32_Premultiplied);
        if (image.isNull())
            return nullptr;
        image.setDevicePixelRatio(ratio);
        image.fill(Qt::transparent);
        {
            QPainter rasterPainter(&image);
            rasterPainter.setOpacity(opacity);
            rasterPainter.translate(-origin);
            OpenSWMM::Render::LabelPainter::drawGlyphPath(rasterPainter, mGlyphs, mConfig);
        }
        const int cost = int(image.sizeInBytes() + sizeof(GisLabelRaster) + 128);
        if (!cache.insert(key, new GisLabelRaster{std::move(image), origin, opacity}, cost))
            return nullptr;
        return cache.object(key);
    }
    QPointer<GISVectorLayer> mOwner; ///< Guarded source lifetime and layer visibility.
    QPointer<MapCanvas> mCanvas;    ///< Guarded canvas for scale-denominator visibility.
    QPainterPath mGlyphs;           ///< Immutable prepared glyphs; never reshaped during repaint.
    OpenSWMM::Render::LabelConfig mConfig; ///< Owning style snapshot rebuilt on label changes.
    QRectF mBounds; ///< Conservative logical-pixel paint/index envelope including the anchor.
    QRectF mRasterBounds; ///< Actual paint bounds without the scene-index anchor envelope.
};

/** @brief Resolve a configured OGR field or token into the normal numeric/text label convention.
 * @param[in] feature Borrowed current feature; null fields produce empty values.
 * @param[in] key Physical field name; absent fid/name tokens fall back to the stable OGR identity.
 * @param[in] decimals Floating-point precision from LabelConfig.
 * @return Owning plain text without geometry or attribute mutation. */
QString gisLabelValue(const OGRFeature &feature, const QString &key, int decimals)
{
    const int index = feature.GetFieldIndex(key.toUtf8().constData());
    if (index < 0)
        return key == QLatin1String("fid") || key == QLatin1String("name")
                   ? QString::number(feature.GetFID()) : QString{};
    if (!feature.IsFieldSetAndNotNull(index))
        return {};
    const auto type = feature.GetFieldDefnRef(index)->GetType();
    if (type == OFTReal)
        return OpenSWMM::Render::LabelConfig::formatValue(QVariant(feature.GetFieldAsDouble(index)),
                                                          decimals);
    return QString::fromUtf8(feature.GetFieldAsString(index));
}

/** @brief Resolve the same field/token-template convention used by other layer label passes.
 * @param[in] feature Borrowed feature carrying copied display attributes.
 * @param[in] config Field, expression and numeric formatting settings.
 * @return Owning label; absent configured fields/tokens contribute empty text. */
QString gisLabelText(const OGRFeature &feature, const OpenSWMM::Render::LabelConfig &config)
{
    if (config.expression.isEmpty())
        return config.fieldName.isEmpty() ? QString::number(feature.GetFID())
                                          : gisLabelValue(feature, config.fieldName, config.decimals);
    QString result;
    for (qsizetype i = 0; i < config.expression.size();) {
        if (config.expression.at(i) != QLatin1Char('{')) {
            result += config.expression.at(i++);
            continue;
        }
        const auto end = config.expression.indexOf(QLatin1Char('}'), i + 1);
        if (end < 0) {
            result += config.expression.mid(i);
            break;
        }
        result += gisLabelValue(feature, config.expression.mid(i + 1, end - i - 1).trimmed(),
                                config.decimals);
        i = end + 1;
    }
    return result;
}

} // namespace

// ---------------------------------------------------------------------------
// Constructor / Destructor
// ---------------------------------------------------------------------------

GISVectorLayer::GISVectorLayer(const QString &filePath, const QString &layerName,
                               OpenSWMMVisWorkspace *parent)
    : OpenSWMMVisLayer(parent)
{
    setLayerType(SWMMVectorLayer);

    // Slice BI Phase 8.13.6.6 — renderer plumbing.  Default to a
    // SingleSymbolRenderer so renderer() never returns null.  Paint loop
    // still reads m_symbol directly; refactor deferred to 8.13.6.4.
    // Slice B.3 — RuleList is the canonical renderer home. Seed with one
    // Rule wrapping a default SingleSymbolRenderer so renderer() never
    // returns null. LayerStyleDialog's Symbology tab (Slice B.2) reads
    // m_ruleList and mounts RuleSymbologyTab.
    m_ruleList = std::make_unique<OpenSWMM::Render::RuleList>(this);
    {
        // Seed the default Rule's SingleSymbolRenderer with a SymbolStyle
        // populated from the layer's GISVectorSymbol defaults. Without
        // this seed the renderer ships an empty SymbolStyle and the
        // Symbology tab reads invalid colors / size 0 on first open.
        auto single = std::make_unique<OpenSWMM::Render::SingleSymbolRenderer>();
        OpenSWMM::Render::SymbolStyle style;
        seedSymbolStyleFromGISVectorSymbol(style, m_symbol);
        single->setSymbol(std::move(style));
        m_ruleList->append(
            std::make_unique<OpenSWMM::Render::Rule>(tr("Default"), std::move(single)));
    }

    // Propagate Rule-side edits to the canvas. The SymbolStyleAdapter
    // writes user edits into the active Rule's renderer prop bag and
    // calls notifyRendererStateChanged() — that surfaces here as
    // RuleList::ruleChanged. Derive a fresh GISVectorSymbol from the
    // renderer and feed it through setSymbol(), which marks the scene
    // dirty + emits repaintRequested.
    connect(m_ruleList.get(), &OpenSWMM::Render::RuleList::ruleChanged, this, [this](int) {
        syncSymbolFromRenderer();
        emit rendererChanged();
    });

    // A checkbox edit must affect existing scene items immediately, including
    // direct scene renders and the interval before the canvas's debounced refresh.
    connect(this, &OpenSWMMVisLayer::visibilityChanged, this, [this](bool visible) {
        if (visible && m_sceneItems.isEmpty())
            m_needsRebuild = true;
        for (auto *item : std::as_const(m_sceneItems))
            if (item)
                item->setVisible(visible);
    });

    GDALAllRegister(); // Idempotent – safe to call multiple times

    // Default open mode. Seeded here rather than in the header so the GDAL
    // constants stay out of it. A subclass that needs write access (FeatureLayer)
    // calls setOpenFlags() and then openDataset() itself — it must therefore be
    // constructed with an EMPTY filePath, because this ctor runs first.
    m_openFlags = GDAL_OF_VECTOR | GDAL_OF_READONLY;

    if (!filePath.isEmpty())
        openDataset(filePath, layerName);
}

GISVectorLayer::~GISVectorLayer()
{
    closeDataset();
}

// ---------------------------------------------------------------------------
// Dataset info
// ---------------------------------------------------------------------------

QString GISVectorLayer::filePath() const
{
    // Properties window shows full on-disk path for the dataset.
    return m_filePath.isEmpty() ? m_filePath : QFileInfo(m_filePath).absoluteFilePath();
}
QString GISVectorLayer::ogrLayerName() const
{
    return m_ogrLayerName;
}

QString GISVectorLayer::sourceDescription() const
{
    const QString p = filePath();
    return p.isEmpty() ? tr("(in-memory)") : p;
}

QVector<QPair<QString, QString>> GISVectorLayer::extendedMetadata() const
{
    QVector<QPair<QString, QString>> md;
    md.append({tr("Features"), QString::number(featureCount())});
    const QStringList fields = fieldNames();
    md.append({tr("Fields"), QString::number(fields.size())});
    if (!fields.isEmpty())
        md.append({tr("Field names"), fields.join(QStringLiteral(", "))});
    return md;
}

int GISVectorLayer::featureCount() const
{
    if (!m_ogrLayer)
        return 0;

    return static_cast<int>(m_ogrLayer->GetFeatureCount(/*bForce=*/false));
}

QStringList GISVectorLayer::fieldNames() const
{
    if (!m_ogrLayer)
        return {};

    OGRFeatureDefn *defn = m_ogrLayer->GetLayerDefn();
    QStringList names;
    for (int i = 0; i < defn->GetFieldCount(); ++i)
        names.append(QString::fromUtf8(defn->GetFieldDefn(i)->GetNameRef()));

    return names;
}

// ---------------------------------------------------------------------------
// Slice DM.3 — IAttributeProvider
// ---------------------------------------------------------------------------
//
// Walks the OGR field defn and wraps each entry as an AttributeField.
// Type maps OGR field types to Qt metatype enums best-effort. All
// fields are isDynamic=false (vector attributes are static). Category
// arg ignored — GIS layers don't carry a SWMM category.

QVector<OpenSWMM::Render::AttributeField>
GISVectorLayer::availableAttributes(OpenSWMMVis::SwmmCategory /*cat*/) const
{
    using OpenSWMM::Render::AttributeField;
    QVector<AttributeField> out;
    if (!m_ogrLayer)
        return out;

    OGRFeatureDefn *defn = m_ogrLayer->GetLayerDefn();
    out.reserve(defn->GetFieldCount());
    for (int i = 0; i < defn->GetFieldCount(); ++i) {
        OGRFieldDefn *fd = defn->GetFieldDefn(i);
        AttributeField f;
        f.name = QString::fromUtf8(fd->GetNameRef());
        f.displayName = f.name;
        f.isDynamic = false;
        switch (fd->GetType()) {
        case OFTInteger:
        case OFTInteger64:
            f.type = QMetaType::LongLong;
            break;
        case OFTReal:
            f.type = QMetaType::Double;
            break;
        case OFTString:
            f.type = QMetaType::QString;
            break;
        case OFTDate:
        case OFTDateTime:
            f.type = QMetaType::QDateTime;
            break;
        default:
            f.type = QMetaType::QString;
            break;
        }
        out.append(f);
    }
    return out;
}

void GISVectorLayer::appendScenePolygonsTo(QPainterPath &out) const
{
    // Slice Z.14-paint — Yields the layer's polygon geometry in scene
    // coords for the mask-clip resolver. The OGR walk + Y-flip mirrors
    // populateScene's polygon branch (avoiding a refactor of that path
    // which is hot during canvas paint).
    if (!m_ogrLayer)
        return;

    // Save + clear the canvas's spatial filter so we walk every feature
    // regardless of what canvasExtent populateScene last set. Restore
    // on the way out so concurrent canvas painting isn't disturbed.
    OGRGeometry *priorFilter = m_ogrLayer->GetSpatialFilter();
    OGRGeometry *priorFilterCopy = priorFilter ? priorFilter->clone() : nullptr;
    m_ogrLayer->SetSpatialFilter(nullptr);
    m_ogrLayer->ResetReading();

    auto addRing = [&](OGRLinearRing *ring) {
        const int n = ring ? ring->getNumPoints() : 0;
        if (n < 3)
            return;
        // Mirror populateScene: scene-coords are map-coords with Y
        // flipped. populateScene calls toScene(x, y) after the OGR
        // transform; we replicate that step inline since toScene is
        // file-local in gisvectorlayer.cpp.
        out.moveTo(QPointF(ring->getX(0), -ring->getY(0)));
        for (int i = 1; i < n; ++i)
            out.lineTo(QPointF(ring->getX(i), -ring->getY(i)));
        out.closeSubpath();
    };

    OGRFeature *feat = nullptr;
    while ((feat = m_ogrLayer->GetNextFeature()) != nullptr) {
        OGRGeometry *geom = feat->GetGeometryRef();
        if (geom && m_transform)
            geom->transform(m_transform);
        if (!geom) {
            OGRFeature::DestroyFeature(feat);
            continue;
        }

        const OGRwkbGeometryType gt = wkbFlatten(geom->getGeometryType());
        if (gt == wkbPolygon) {
            auto *poly = geom->toPolygon();
            addRing(poly->getExteriorRing());
            for (int h = 0; h < poly->getNumInteriorRings(); ++h)
                addRing(poly->getInteriorRing(h));
        } else if (gt == wkbMultiPolygon) {
            auto *mp = geom->toMultiPolygon();
            for (int p = 0; p < mp->getNumGeometries(); ++p) {
                auto *poly = mp->getGeometryRef(p)->toPolygon();
                if (!poly)
                    continue;
                addRing(poly->getExteriorRing());
                for (int h = 0; h < poly->getNumInteriorRings(); ++h)
                    addRing(poly->getInteriorRing(h));
            }
        }
        // Non-polygon types (lines / points) silently skipped — the
        // mask-source contract is "polygon vector layer".
        OGRFeature::DestroyFeature(feat);
    }

    m_ogrLayer->SetSpatialFilter(priorFilterCopy);
    OGRGeometryFactory::destroyGeometry(priorFilterCopy);
}

QVector<GISVectorLayer::CanvasPart>
GISVectorLayer::canvasLinesAndPoints(const SpatialReferenceSystem *canvasSRS) const
{
    QVector<CanvasPart> out;
    if (!m_ogrLayer)
        return out;
    ensureTransform(canvasSRS);
    // Every feature, whatever extent populateScene last filtered to (appendScenePolygonsTo's way).
    OGRGeometry *priorFilter = m_ogrLayer->GetSpatialFilter();
    OGRGeometry *priorFilterCopy = priorFilter ? priorFilter->clone() : nullptr;
    m_ogrLayer->SetSpatialFilter(nullptr);
    m_ogrLayer->ResetReading();

    const auto addLine = [&](qint64 fid, const OGRLineString *line) {
        if (!line || line->getNumPoints() < 2)
            return;
        CanvasPart part;
        part.fid = fid;
        part.line = true;
        part.points.reserve(line->getNumPoints());
        for (int i = 0; i < line->getNumPoints(); ++i)
            part.points.append(QPointF(line->getX(i), line->getY(i)));
        out.append(std::move(part));
    };
    const auto addPoint = [&](qint64 fid, const OGRPoint *point) {
        if (!point || point->IsEmpty())
            return;
        CanvasPart part;
        part.fid = fid;
        part.points.append(QPointF(point->getX(), point->getY()));
        out.append(std::move(part));
    };

    OGRFeature *feat = nullptr;
    while ((feat = m_ogrLayer->GetNextFeature()) != nullptr) {
        const qint64 fid = static_cast<qint64>(feat->GetFID());
        OGRGeometry *geom = feat->GetGeometryRef();
        if (geom && m_transform)
            geom->transform(m_transform);
        const OGRwkbGeometryType gt = geom ? wkbFlatten(geom->getGeometryType()) : wkbUnknown;
        if (gt == wkbPoint) {
            addPoint(fid, geom->toPoint());
        } else if (gt == wkbLineString) {
            addLine(fid, geom->toLineString());
        } else if (gt == wkbMultiPoint) {
            const auto *points = geom->toMultiPoint();
            for (int j = 0; j < points->getNumGeometries(); ++j)
                addPoint(fid, points->getGeometryRef(j)->toPoint());
        } else if (gt == wkbMultiLineString) {
            const auto *lines = geom->toMultiLineString();
            for (int j = 0; j < lines->getNumGeometries(); ++j)
                addLine(fid, lines->getGeometryRef(j)->toLineString());
        }
        OGRFeature::DestroyFeature(feat);
    }

    m_ogrLayer->SetSpatialFilter(priorFilterCopy);
    OGRGeometryFactory::destroyGeometry(priorFilterCopy);
    return out;
}

// ---------------------------------------------------------------------------
// Filtering
// ---------------------------------------------------------------------------

QString GISVectorLayer::filterExpression() const
{
    return m_filterExpr;
}

void GISVectorLayer::setFilterExpression(const QString &expr)
{
    if (m_ogrLayer) {
        QString error;
        if (!setValidatedFilterExpression(expr, &error))
            qWarning().noquote() << error;
        return;
    }
    if (m_filterExpr == expr)
        return;
    m_filterExpr = expr;
    OpenSWMM::Render::invalidateMaskClipCache(layerId());
    m_needsRebuild = true;
    const QPointer<GISVectorLayer> owner(this);
    emit filterExpressionChanged(expr);
    if (owner)
        emit repaintRequested();
}

bool GISVectorLayer::setValidatedFilterExpression(const QString &expr, QString *error)
{
    if (error)
        error->clear();
    if (!m_ogrLayer) {
        if (error)
            *error = tr("Open a vector source before applying an attribute filter.");
        return false;
    }
    const auto previousApplied = QString::fromUtf8(m_ogrLayer->GetAttrQueryString());
    if (m_filterExpr == expr && previousApplied == expr)
        return true;

    CPLErrorReset();
    CPLPushErrorHandler(CPLQuietErrorHandler);
    const auto accepted =
        m_ogrLayer->SetAttributeFilter(expr.isEmpty() ? nullptr : expr.toUtf8().constData());
    const auto diagnostic = QString::fromUtf8(CPLGetLastErrorMsg());
    if (accepted != OGRERR_NONE)
        m_ogrLayer->SetAttributeFilter(previousApplied.isEmpty()
                                         ? nullptr
                                         : previousApplied.toUtf8().constData());
    CPLPopErrorHandler();
    if (accepted != OGRERR_NONE) {
        if (error)
            *error = diagnostic.isEmpty() ? tr("The vector source rejected the attribute filter.")
                                         : diagnostic;
        return false;
    }
    m_filterExpr = expr;
    OpenSWMM::Render::invalidateMaskClipCache(layerId());
    m_needsRebuild = true;
    const QPointer<GISVectorLayer> owner(this);
    emit filterExpressionChanged(expr);
    if (owner)
        emit repaintRequested();
    return true;
}

// ---------------------------------------------------------------------------
// Symbology
// ---------------------------------------------------------------------------

GISVectorSymbol GISVectorLayer::symbol() const
{
    return m_symbol;
}

// ---------------------------------------------------------------------------
// GISVectorSymbol JSON round-trip (Slice X.19)
// ---------------------------------------------------------------------------
//
// Stored flat — older readers can pick out the fields they understand
// and ignore newer ones.  Pens/brushes round-trip via color + width to
// stay schema-friendly (Qt's QPen::write isn't human-readable JSON).

QJsonObject GISVectorSymbol::toJson() const
{
    QJsonObject j;
    j[QStringLiteral("markerShape")] = int(markerShape);
    j[QStringLiteral("markerSize")] = markerSize;
    j[QStringLiteral("markerFill")] = markerFill.name(QColor::HexArgb);
    j[QStringLiteral("markerOutline")] = markerOutline.name(QColor::HexArgb);
    j[QStringLiteral("markerOutlineW")] = markerOutlineW;

    j[QStringLiteral("lineColor")] = linePen.color().name(QColor::HexArgb);
    j[QStringLiteral("lineWidth")] = linePen.widthF();
    j[QStringLiteral("lineDash")] = int(linePen.style());

    j[QStringLiteral("polygonFill")] = polygonFill.color().name(QColor::HexArgb);
    j[QStringLiteral("polygonOutline")] = polygonOutline.color().name(QColor::HexArgb);
    j[QStringLiteral("polygonOutlineW")] = polygonOutline.widthF();

    // Labels — write both the legacy scalars AND the rich LabelConfig.
    j[QStringLiteral("showLabels")] = showLabels;
    if (!labelField.isEmpty())
        j[QStringLiteral("labelField")] = labelField;
    j[QStringLiteral("labelColor")] = labelColor.name(QColor::HexArgb);
    j[QStringLiteral("labelFontFamily")] = labelFont.family();
    j[QStringLiteral("labelFontSize")] = labelFont.pointSizeF() > 0 ? labelFont.pointSizeF() : 9.0;
    j[QStringLiteral("labelConfig")] = labelConfig.toJson();
    return j;
}

void GISVectorSymbol::fromJson(const QJsonObject &j)
{
    if (j.contains(QStringLiteral("markerShape")))
        markerShape =
            static_cast<MarkerShape>(j.value(QStringLiteral("markerShape")).toInt(int(Circle)));
    if (j.contains(QStringLiteral("markerSize")))
        markerSize = j.value(QStringLiteral("markerSize")).toDouble(6.0);
    if (j.contains(QStringLiteral("markerFill"))) {
        const QColor c(j.value(QStringLiteral("markerFill")).toString());
        if (c.isValid())
            markerFill = c;
    }
    if (j.contains(QStringLiteral("markerOutline"))) {
        const QColor c(j.value(QStringLiteral("markerOutline")).toString());
        if (c.isValid())
            markerOutline = c;
    }
    if (j.contains(QStringLiteral("markerOutlineW")))
        markerOutlineW = j.value(QStringLiteral("markerOutlineW")).toDouble(1.0);

    if (j.contains(QStringLiteral("lineColor"))) {
        const QColor c(j.value(QStringLiteral("lineColor")).toString());
        if (c.isValid())
            linePen.setColor(c);
    }
    if (j.contains(QStringLiteral("lineWidth")))
        linePen.setWidthF(j.value(QStringLiteral("lineWidth")).toDouble(2.0));
    if (j.contains(QStringLiteral("lineDash")))
        linePen.setStyle(static_cast<Qt::PenStyle>(
            j.value(QStringLiteral("lineDash")).toInt(int(Qt::SolidLine))));

    if (j.contains(QStringLiteral("polygonFill"))) {
        const QColor c(j.value(QStringLiteral("polygonFill")).toString());
        if (c.isValid())
            polygonFill = QBrush(c);
    }
    if (j.contains(QStringLiteral("polygonOutline"))) {
        const QColor c(j.value(QStringLiteral("polygonOutline")).toString());
        if (c.isValid())
            polygonOutline.setColor(c);
    }
    if (j.contains(QStringLiteral("polygonOutlineW")))
        polygonOutline.setWidthF(j.value(QStringLiteral("polygonOutlineW")).toDouble(2.0));

    if (j.contains(QStringLiteral("showLabels")))
        showLabels = j.value(QStringLiteral("showLabels")).toBool(false);
    if (j.contains(QStringLiteral("labelField")))
        labelField = j.value(QStringLiteral("labelField")).toString();
    if (j.contains(QStringLiteral("labelColor"))) {
        const QColor c(j.value(QStringLiteral("labelColor")).toString());
        if (c.isValid())
            labelColor = c;
    }
    if (j.contains(QStringLiteral("labelFontFamily")))
        labelFont.setFamily(j.value(QStringLiteral("labelFontFamily")).toString());
    if (j.contains(QStringLiteral("labelFontSize")))
        labelFont.setPointSizeF(j.value(QStringLiteral("labelFontSize")).toDouble(9.0));
    if (j.contains(QStringLiteral("labelConfig")))
        labelConfig.fromJson(j.value(QStringLiteral("labelConfig")).toObject());
}

void GISVectorLayer::setSymbol(const GISVectorSymbol &symbol)
{
    m_symbol = symbol;
    // Keep the persistent adapter truthful for changes made through other
    // paths (rule back-prop, style import, Cancel rollback). resyncFrom
    // never re-invokes the writer, so there is no recursion.
    if (m_symbolAdapter)
        m_symbolAdapter->resyncFrom(m_symbol);
    m_needsRebuild = true;
    emit symbolChanged(symbol);
    emit repaintRequested();
}

void GISVectorLayer::syncSymbolFromRenderer()
{
    auto *single = dynamic_cast<OpenSWMM::Render::SingleSymbolRenderer *>(renderer());
    if (!single)
        return; // Graduated / Categorized — per-feature dispatch follow-up.

    // SingleSymbol returns the same style for every feature, so an
    // empty FeatureRef + empty attrs is sufficient.
    const OpenSWMM::Render::SymbolStyle style =
        single->symbolFor(OpenSWMM::Render::FeatureRef{}, QVariantMap{});
    const GISVectorSymbol derived = deriveGISVectorSymbolFromStyle(style, m_symbol);
    if (derived.markerShape == m_symbol.markerShape &&
        qFuzzyCompare(derived.markerSize + 1.0, m_symbol.markerSize + 1.0) &&
        derived.markerFill == m_symbol.markerFill &&
        derived.markerOutline == m_symbol.markerOutline &&
        qFuzzyCompare(derived.markerOutlineW + 1.0, m_symbol.markerOutlineW + 1.0) &&
        derived.linePen == m_symbol.linePen && derived.polygonFill == m_symbol.polygonFill &&
        derived.polygonOutline == m_symbol.polygonOutline)
        return; // No-op edits (e.g. blendMode-only change) skip the rebuild.
    setSymbol(derived);
}

// ---------------------------------------------------------------------------
// Label configuration (Slice X.18)
// ---------------------------------------------------------------------------

// VS.10 — labelConfig() inherited from OpenSWMMVisLayer; only the setter is
// overridden to mirror the relevant fields onto the legacy GISVectorSymbol
// bag, then chain to the base which stores the config + emits the signals.
void GISVectorLayer::setLabelConfig(const OpenSWMM::Render::LabelConfig &cfg)
{
    if (labelConfig() == cfg)
        return;
    m_needsRebuild = true; // Labels are scene items, including enable/disable and field changes.
    GISVectorSymbol sym = m_symbol;
    sym.showLabels = cfg.enabled;
    sym.labelField = cfg.fieldName;
    sym.labelColor = cfg.color;
    sym.labelFont = cfg.effectiveFont();
    sym.labelConfig = cfg; // Slice X.19 — full mirror for JSON round-trip.
    if (sym.showLabels != m_symbol.showLabels || sym.labelField != m_symbol.labelField ||
        sym.labelColor != m_symbol.labelColor || sym.labelFont != m_symbol.labelFont) {
        m_symbol = sym;
        emit symbolChanged(m_symbol);
    }
    m_needsRebuild = true; // A symbol observer may have rendered before the base label store.
    OpenSWMMVisLayer::setLabelConfig(cfg); // stores + emits labelConfigChanged + repaint
}

QStringList GISVectorLayer::ogrFieldNames() const
{
    if (!m_ogrLayer)
        return {};
    QStringList names;
    OGRFeatureDefn *defn = m_ogrLayer->GetLayerDefn();
    if (!defn)
        return names;
    for (int i = 0; i < defn->GetFieldCount(); ++i) {
        if (OGRFieldDefn *fd = defn->GetFieldDefn(i))
            names << QString::fromUtf8(fd->GetNameRef());
    }
    return names;
}

// Slice U-7 — expose the GISVectorSymbol via a QObject adapter (owned by
// this layer) as the single styleable subject. The adapter forwards
// edits to setSymbol() which already flags the rebuild + emits
// symbolChanged + repaintRequested.
//
// Adapter-ownership refactor: one PERSISTENT adapter per layer (created on
// first call, resynced afterwards) instead of a fresh allocation per call —
// stops the leak-per-dialog-open and makes the dialog's Cancel snapshot
// restore the same instance every surface edits.
std::vector<std::unique_ptr<openswmmvis::ui::ILayerStyleSubject>> GISVectorLayer::styleSubjects()
{
    using openswmmvis::ui::ILayerStyleSubject;
    using openswmmvis::ui::LayerStyleSubject;

    if (!m_symbolAdapter) {
        m_symbolAdapter = new GisVectorSymbolAdapter(
            m_symbol, [this](const GISVectorSymbol &s) { setSymbol(s); }, this);
    } else {
        m_symbolAdapter->resyncFrom(m_symbol);
    }

    std::vector<std::unique_ptr<ILayerStyleSubject>> out;
    out.push_back(std::make_unique<LayerStyleSubject>(tr("Symbology"), m_symbolAdapter,
                                                      QStringLiteral("vector.symbol"), QString()));
    return out;
}

// ---------------------------------------------------------------------------
// Renderer (Slice BI Phase 8.13.6.6)
// ---------------------------------------------------------------------------

bool GISVectorLayer::legendNumberFormat(OpenSWMM::Render::NumberLabelFormat *out) const
{
    return legendNumberFormatOf({renderer()}, out);
}

bool GISVectorLayer::setLegendNumberFormat(const OpenSWMM::Render::NumberLabelFormat &f)
{
    return setLegendNumberFormatOn({renderer()}, f);
}

OpenSWMM::Render::IFeatureRenderer *GISVectorLayer::renderer() const
{
    // Slice B.3 — delegate to the active Rule's owned renderer.
    if (!m_ruleList)
        return nullptr;
    OpenSWMM::Render::Rule *r = m_ruleList->activeRule();
    return r ? r->renderer() : nullptr;
}

void GISVectorLayer::setRenderer(std::unique_ptr<OpenSWMM::Render::IFeatureRenderer> r)
{
    if (!r || !m_ruleList)
        return;
    OpenSWMM::Render::Rule *active = m_ruleList->activeRule();
    if (!active)
        return;
    if (active->renderer() == r.get())
        return;
    active->setRenderer(std::move(r));
    // Rule's ruleChanged signal already routes through to
    // rendererChanged via the connect() in the ctor. Emit explicitly
    // here too so callers that bypass the Rule path still see the
    // signal in the same dispatch.
    emit rendererChanged();
}

OpenSWMM::Render::RuleList *GISVectorLayer::ruleList()
{
    return m_ruleList.get();
}

const OpenSWMM::Render::RuleList *GISVectorLayer::ruleList() const
{
    return m_ruleList.get();
}

// ---------------------------------------------------------------------------
// Selection
// ---------------------------------------------------------------------------

QSet<long long> GISVectorLayer::selectedFeatureIds() const
{
    return m_selectedIds;
}

void GISVectorLayer::setSelectedFeatureIds(const QSet<long long> &ids)
{
    m_selectedIds = ids;
    m_needsRebuild = true;
    emit selectionChanged(ids);
    emit repaintRequested();
}

void GISVectorLayer::clearSelection()
{
    setSelectedFeatureIds({});
}

// ---------------------------------------------------------------------------
// Identify (legacy source-coordinate and explicit canvas-coordinate queries)
// ---------------------------------------------------------------------------

QList<QVariantMap> GISVectorLayer::identifyAt(double mapX, double mapY, double tolerance) const
{
    return identifyAt(mapX, mapY, nullptr, tolerance);
}

QList<QVariantMap> GISVectorLayer::identifyAt(double mapX, double mapY,
                                              const SpatialReferenceSystem *canvasSRS,
                                              double tolerance) const
{
    QList<QVariantMap> results;
    if (!m_ogrLayer || !std::isfinite(mapX) || !std::isfinite(mapY) || !std::isfinite(tolerance) ||
        tolerance < 0)
        return results;

    // A null CRS keeps the legacy overload in source coordinates, even when
    // rendering has cached a transform for a different canvas CRS.
    ensureTransform(canvasSRS);
    const auto *targetSRS = canvasSRS ? canvasSRS->ogrSpatialReference() : nullptr;
    if (canvasSRS && !targetSRS)
        return results;
    const auto *sourceSRS = m_ogrLayer->GetSpatialRef();
    const bool reproject = targetSRS && sourceSRS && !sourceSRS->IsSame(targetSRS);
    if (reproject && !m_transform)
        return results;

    OGRPoint click(mapX, mapY);
    OGRLinearRing bounds;
    bounds.addPoint(mapX - tolerance, mapY - tolerance);
    bounds.addPoint(mapX + tolerance, mapY - tolerance);
    bounds.addPoint(mapX + tolerance, mapY + tolerance);
    bounds.addPoint(mapX - tolerance, mapY + tolerance);
    bounds.closeRings();
    // Sample the edges before inverse projection so the source prefilter also
    // encloses curved projected edges of the small canvas tolerance box.
    if (tolerance > 0)
        bounds.segmentize(tolerance / 2);
    std::unique_ptr<OGRGeometry> sourceBounds;
    if (tolerance > 0)
        sourceBounds.reset(bounds.clone());
    else
        sourceBounds.reset(click.clone());
    if (reproject) {
        auto *inverse = m_transform->GetInverse();
        if (!inverse)
            return results;
        const OGRErr error = sourceBounds->transform(inverse);
        OGRCoordinateTransformation::DestroyCT(inverse);
        if (error != OGRERR_NONE)
            return results;
    }
    OGREnvelope envelope;
    sourceBounds->getEnvelope(&envelope);

    std::unique_ptr<OGRGeometry> savedFilter(
        m_ogrLayer->GetSpatialFilter() ? m_ogrLayer->GetSpatialFilter()->clone() : nullptr);
    const auto restoreFilter = qScopeGuard([&]() {
        m_ogrLayer->SetSpatialFilter(savedFilter.get());
        m_ogrLayer->ResetReading();
    });
    m_ogrLayer->SetSpatialFilterRect(envelope.MinX, envelope.MinY, envelope.MaxX, envelope.MaxY);
    m_ogrLayer->ResetReading();

    QList<QPair<double, QVariantMap>> canvasHits;
    OGRFeature *feat = nullptr;
    while ((feat = m_ogrLayer->GetNextFeature()) != nullptr) {
        double distance = 0;
        if (canvasSRS) {
            const OGRGeometry *geometry = feat->GetGeometryRef();
            std::unique_ptr<OGRGeometry> projected(geometry ? geometry->clone() : nullptr);
            if (!projected || (reproject && projected->transform(m_transform) != OGRERR_NONE)) {
                OGRFeature::DestroyFeature(feat);
                continue;
            }
            distance = projected->Distance(&click);
            if (!std::isfinite(distance) || distance < 0 || distance > tolerance) {
                OGRFeature::DestroyFeature(feat);
                continue;
            }
        }
        QVariantMap attrs;
        attrs[QStringLiteral("fid")] = static_cast<long long>(feat->GetFID());

        const OGRFeatureDefn *defn = feat->GetDefnRef();
        for (int i = 0; i < defn->GetFieldCount(); ++i) {
            QString fname = QString::fromUtf8(defn->GetFieldDefn(i)->GetNameRef());
            OGRFieldType type = defn->GetFieldDefn(i)->GetType();

            if (!feat->IsFieldSet(i) || feat->IsFieldNull(i)) {
                attrs[fname] = QVariant{};
            } else if (type == OFTInteger) {
                attrs[fname] = feat->GetFieldAsInteger(i);
            } else if (type == OFTInteger64) {
                attrs[fname] = static_cast<long long>(feat->GetFieldAsInteger64(i));
            } else if (type == OFTReal) {
                attrs[fname] = feat->GetFieldAsDouble(i);
            } else {
                attrs[fname] = QString::fromUtf8(feat->GetFieldAsString(i));
            }
        }

        if (canvasSRS)
            canvasHits.append({distance, attrs});
        else
            results.append(attrs);
        OGRFeature::DestroyFeature(feat);
    }

    std::stable_sort(canvasHits.begin(), canvasHits.end(),
                     [](const auto &a, const auto &b) { return a.first < b.first; });
    for (const auto &hit : canvasHits)
        results.append(hit.second);
    return results;
}

bool GISVectorLayer::legendClassCounts(const MapExtent *extent,
                                       QHash<QString, qint64> *counts) const
{
    const OpenSWMM::Render::IFeatureRenderer *r = renderer();
    if (!m_ogrLayer || !r || !r->classifiesFeatures() || !counts)
        return false;
    const QSet<long long> inExtent = extent ? featureIdsInRect(*extent) : QSet<long long>{};
    // Read without the spatial filter; the attribute filter stays, as on the map.
    std::unique_ptr<OGRGeometry> savedFilter(
        m_ogrLayer->GetSpatialFilter() ? m_ogrLayer->GetSpatialFilter()->clone() : nullptr);
    const auto restoreFilter = qScopeGuard([&]() {
        m_ogrLayer->SetSpatialFilter(savedFilter.get());
        m_ogrLayer->ResetReading();
    });
    m_ogrLayer->SetSpatialFilter(nullptr);
    m_ogrLayer->ResetReading();
    const OpenSWMM::Render::FeatureRef ref{layerId(), -1, {}};
    OGRFeature *feat = nullptr;
    while ((feat = m_ogrLayer->GetNextFeature()) != nullptr) {
        const long long fid = feat->GetFID();
        if (extent && !inExtent.contains(fid)) {
            OGRFeature::DestroyFeature(feat);
            continue;
        }
        QVariantMap attrs;
        attrs[QStringLiteral("fid")] = fid;
        const OGRFeatureDefn *defn = feat->GetDefnRef();
        for (int i = 0; i < defn->GetFieldCount(); ++i) {
            const QString name = QString::fromUtf8(defn->GetFieldDefn(i)->GetNameRef());
            const OGRFieldType type = defn->GetFieldDefn(i)->GetType();
            if (!feat->IsFieldSet(i) || feat->IsFieldNull(i))
                attrs[name] = QVariant{};
            else if (type == OFTInteger)
                attrs[name] = feat->GetFieldAsInteger(i);
            else if (type == OFTInteger64)
                attrs[name] = static_cast<long long>(feat->GetFieldAsInteger64(i));
            else if (type == OFTReal)
                attrs[name] = feat->GetFieldAsDouble(i);
            else
                attrs[name] = QString::fromUtf8(feat->GetFieldAsString(i));
        }
        OGRFeature::DestroyFeature(feat);
        const QString key = r->classKeyFor(ref, attrs);
        if (!key.isEmpty())
            ++(*counts)[key];
    }
    return true;
}

QSet<long long> GISVectorLayer::featureIdsInRect(const MapExtent &rectCanvasCrs) const
{
    QSet<long long> out;
    if (!m_ogrLayer)
        return out;

    // Rect corners → layer CRS when reprojected. The 4-corner bbox is fine
    // HERE (unlike the old populate filter) because it is only a prefilter —
    // the precise Intersects below decides membership.
    double xMin = rectCanvasCrs.xMin(), yMin = rectCanvasCrs.yMin();
    double xMax = rectCanvasCrs.xMax(), yMax = rectCanvasCrs.yMax();
    if (m_transform) {
        if (auto *inv = m_transform->GetInverse()) {
            double xs[4] = {xMin, xMax, xMax, xMin};
            double ys[4] = {yMin, yMin, yMax, yMax};
            if (inv->Transform(4, xs, ys)) {
                xMin = xs[0];
                xMax = xs[0];
                yMin = ys[0];
                yMax = ys[0];
                for (int i = 1; i < 4; ++i) {
                    xMin = qMin(xMin, xs[i]);
                    xMax = qMax(xMax, xs[i]);
                    yMin = qMin(yMin, ys[i]);
                    yMax = qMax(yMax, ys[i]);
                }
            }
            OGRCoordinateTransformation::DestroyCT(inv);
        }
    }

    OGRLinearRing ring;
    ring.addPoint(xMin, yMin);
    ring.addPoint(xMax, yMin);
    ring.addPoint(xMax, yMax);
    ring.addPoint(xMin, yMax);
    ring.addPoint(xMin, yMin);
    OGRPolygon rectGeom;
    rectGeom.addRing(&ring);

    // Save/restore any pre-existing spatial filter (clone first —
    // SetSpatialFilter deletes the layer's internal filter, dangling the
    // GetSpatialFilter return; the attribute-model reload discipline).
    OGRGeometry *saved = m_ogrLayer->GetSpatialFilter();
    OGRGeometry *savedClone = saved ? saved->clone() : nullptr;

    m_ogrLayer->SetSpatialFilterRect(xMin, yMin, xMax, yMax);
    m_ogrLayer->ResetReading();
    OGRFeature *feat = nullptr;
    while ((feat = m_ogrLayer->GetNextFeature()) != nullptr) {
        const OGRGeometry *g = feat->GetGeometryRef();
        if (g && g->Intersects(&rectGeom))
            out.insert(static_cast<long long>(feat->GetFID()));
        OGRFeature::DestroyFeature(feat);
    }

    m_ogrLayer->SetSpatialFilter(savedClone);
    if (savedClone)
        OGRGeometryFactory::destroyGeometry(savedClone);
    m_ogrLayer->ResetReading();
    return out;
}

QSet<long long> GISVectorLayer::featureIdsInPolygon(const QPolygonF &polygonCanvasCrs,
                                                    const SpatialReferenceSystem *canvasSRS) const
{
    QSet<long long> out;
    if (!m_ogrLayer || polygonCanvasCrs.size() < 3)
        return out;
    ensureTransform(canvasSRS);

    OGRLinearRing ring;
    for (const QPointF &p : polygonCanvasCrs)
        ring.addPoint(p.x(), p.y());
    ring.closeRings();
    OGRPolygon polygon;
    polygon.addRing(&ring);
    if (m_transform) {
        auto *inverse = m_transform->GetInverse();
        if (!inverse)
            return out;
        const OGRErr error = polygon.transform(inverse);
        OGRCoordinateTransformation::DestroyCT(inverse);
        if (error != OGRERR_NONE)
            return out;
    }

    // The envelope narrows the OGR scan; exact geometry intersection keeps
    // concave lassos, polygon holes and multipart features accurate.
    OGREnvelope envelope;
    polygon.getEnvelope(&envelope);
    OGRGeometry *saved = m_ogrLayer->GetSpatialFilter();
    OGRGeometry *savedClone = saved ? saved->clone() : nullptr;
    m_ogrLayer->SetSpatialFilterRect(envelope.MinX, envelope.MinY, envelope.MaxX, envelope.MaxY);
    m_ogrLayer->ResetReading();
    OGRFeature *feature = nullptr;
    while ((feature = m_ogrLayer->GetNextFeature()) != nullptr) {
        const OGRGeometry *geometry = feature->GetGeometryRef();
        if (geometry && geometry->Intersects(&polygon))
            out.insert(static_cast<long long>(feature->GetFID()));
        OGRFeature::DestroyFeature(feature);
    }
    m_ogrLayer->SetSpatialFilter(savedClone);
    if (savedClone)
        OGRGeometryFactory::destroyGeometry(savedClone);
    m_ogrLayer->ResetReading();
    return out;
}

QVector<QPointF> GISVectorLayer::selectedFeatureAnchors() const
{
    QVector<QPointF> out;
    if (m_selectedIds.isEmpty())
        return out;
    const auto fidOf = [](QGraphicsItem *it) -> long long {
        if (auto *p = dynamic_cast<VectorPolygonPathItem *>(it))
            return p->featureId();
        if (auto *ln = dynamic_cast<VectorLineItem *>(it))
            return ln->featureId();
        if (auto *pt = dynamic_cast<VectorPointItem *>(it))
            return pt->featureId();
        return -1;
    };
    for (QGraphicsItem *it : m_sceneItems) {
        const long long fid = fidOf(it);
        if (fid >= 0 && m_selectedIds.contains(fid))
            out.append(it->sceneBoundingRect().center());
    }
    return out;
}

// ---------------------------------------------------------------------------
// Scene population (QGraphicsScene / QGraphicsItems)
// ---------------------------------------------------------------------------

/*!
 * \brief Converts a map coordinate to scene coordinates (Y-flipped).
 * @brief Convert ordinary map coordinates into the canvas scene convention.
 * @param[in] mapX Map X in the already selected target CRS.
 * @param[in] mapY Ordinary map Y in that CRS.
 * @return (mapX,-mapY); no reprojection or finite check.
 */
static inline QPointF toScene(double mapX, double mapY)
{
    return QPointF(mapX, -mapY);
}

void GISVectorLayer::populateScene(QGraphicsScene *scene, const MapExtent &canvasExtent,
                                   const SpatialReferenceSystem *canvasSRS)
{
    Q_UNUSED(canvasExtent);
    if (!m_ogrLayer || !isVisible())
        return;

    // Reproject to the canvas CRS. Cheap after the first call (cached on the
    // canvas WKT); without it the raw file coordinates are drawn as though
    // they were already in the canvas CRS.
    ensureTransform(canvasSRS);

    // NO spatial filter: the item set lives for the layer's lifetime and the
    // scene culls per frame (BSP index + render sourceRect), the same way
    // SWMMLayerItem's exposed-rect cull works. Filtering here to the viewport
    // froze the feature set to whatever extent was current at the last
    // rebuild — refreshScene() ignores extent by design — so polygons only
    // partially in view (or panned to later) simply vanished, and on
    // reprojected layers the 4-corner inverse bbox additionally dropped
    // edge-straddling features. The clear is defensive: identifyAt or an
    // attribute reload may have left a filter behind.
    m_ogrLayer->SetSpatialFilter(nullptr);
    m_ogrLayer->ResetReading();

    QElapsedTimer populateTimer;
    populateTimer.start();
    const int itemsBefore = m_sceneItems.size();

    const double baseZ = layerZValue();

    // Selection highlight follows the configured selection pen (the canvas
    // beacon's convention) instead of hardcoded yellow; yellow stays the
    // fallback when no preference is set.
    QColor selColor = PreferencesManager::instance()->selectionPen(QStringLiteral("node")).color();
    if (!selColor.isValid())
        selColor = Qt::yellow;
    QColor selFill = selColor;
    selFill.setAlpha(100);

    auto addPoint = [&](double mx, double my, qint64 fid, bool selected) {
        auto *item = new VectorPointItem(fid, mx, -my, m_symbol.markerSize / 2.0);
        item->setBrush(QBrush(selected ? selColor : m_symbol.markerFill));
        item->setPen(QPen(m_symbol.markerOutline, m_symbol.markerOutlineW));
        item->setMarkerShape(int(m_symbol.markerShape)); // G-1 — canonical shape
        item->setHighlighted(selected);
        item->setOwnerLayer(this);
        item->setZValue(baseZ + 2);
        item->setOpacity(opacity());
        item->setFlag(QGraphicsItem::ItemIsSelectable, true);
        scene->addItem(item);
        m_sceneItems.append(item);
    };

    auto addLine = [&](const QVector<QPointF> &scenePts, qint64 fid, bool selected) {
        if (scenePts.size() < 2)
            return;
        auto *item = new VectorLineItem(fid, scenePts);
        QPen pen = selected ? QPen(selColor, m_symbol.linePen.widthF() + 2) : m_symbol.linePen;
        // Cosmetic pen → width stays in screen pixels regardless of zoom.
        // Without this, a layer in a projected CRS (e.g. coords ~1e7) at
        // canvas scale ~1e-3 px/unit renders pen widths < 0.01 viewport
        // pixels — invisible. The SWMM model layer escapes this via
        // Slice R's per-frame painter, but generic GIS-vector items use
        // standard QGraphicsItems.
        pen.setCosmetic(true);
        item->setPen(pen);
        item->setHighlighted(selected);
        item->setOwnerLayer(this);
        item->setZValue(baseZ + 1);
        item->setOpacity(opacity());
        item->setFlag(QGraphicsItem::ItemIsSelectable, true);
        scene->addItem(item);
        m_sceneItems.append(item);
    };

    auto addPolygonWithHoles = [&](const QVector<QPointF> &exterior,
                                   const QVector<QVector<QPointF>> &interiors, qint64 fid,
                                   bool selected) {
        if (exterior.size() < 3)
            return;
        // Path-based item so interior rings render as holes (odd-even fill).
        auto *item = new VectorPolygonPathItem(fid, exterior, interiors);
        QBrush brush = selected ? QBrush(selFill) : m_symbol.polygonFill;
        item->setBrush(brush);
        QPen polyPen = m_symbol.polygonOutline;
        polyPen.setCosmetic(true);
        item->setPen(polyPen);
        item->setHighlighted(selected);
        item->setOwnerLayer(this);
        item->setZValue(baseZ);
        item->setOpacity(opacity());
        item->setFlag(QGraphicsItem::ItemIsSelectable, true);
        scene->addItem(item);
        m_sceneItems.append(item);
    };

    OGRFeature *feat = nullptr;
    while ((feat = m_ogrLayer->GetNextFeature()) != nullptr) {
        const int featureItemsBefore = m_sceneItems.size();
        qint64 fid = static_cast<qint64>(feat->GetFID());
        bool selected = m_selectedIds.contains(static_cast<long long>(fid));

        OGRGeometry *geom = feat->GetGeometryRef();
        if (!geom) {
            OGRFeature::DestroyFeature(feat);
            continue;
        }
        if (m_transform)
            geom->transform(m_transform);

        {
            OGRwkbGeometryType gt = wkbFlatten(geom->getGeometryType());

            if (gt == wkbPoint) {
                auto *pt = geom->toPoint();
                addPoint(pt->getX(), pt->getY(), fid, selected);
            } else if (gt == wkbLineString) {
                auto *ls = geom->toLineString();
                QVector<QPointF> pts;
                pts.reserve(ls->getNumPoints());
                for (int i = 0; i < ls->getNumPoints(); ++i)
                    pts.append(toScene(ls->getX(i), ls->getY(i)));
                addLine(pts, fid, selected);
            } else if (gt == wkbPolygon) {
                auto *poly = geom->toPolygon();
                const OGRLinearRing *ring = poly->getExteriorRing();
                QVector<QPointF> pts;
                if (ring) {
                    pts.reserve(ring->getNumPoints());
                    for (int i = 0; i < ring->getNumPoints(); ++i)
                        pts.append(toScene(ring->getX(i), ring->getY(i)));
                }
                QVector<QVector<QPointF>> holes;
                for (int h = 0; h < poly->getNumInteriorRings(); ++h) {
                    const OGRLinearRing *hr = poly->getInteriorRing(h);
                    if (!hr || hr->getNumPoints() < 3)
                        continue;
                    QVector<QPointF> hp;
                    hp.reserve(hr->getNumPoints());
                    for (int i = 0; i < hr->getNumPoints(); ++i)
                        hp.append(toScene(hr->getX(i), hr->getY(i)));
                    holes.append(hp);
                }
                addPolygonWithHoles(pts, holes, fid, selected);
            } else if (gt == wkbMultiPoint) {
                const auto *mp = geom->toMultiPoint();
                for (int j = 0; j < mp->getNumGeometries(); ++j) {
                    auto *pt = mp->getGeometryRef(j)->toPoint();
                    addPoint(pt->getX(), pt->getY(), fid, selected);
                }
            } else if (gt == wkbMultiLineString) {
                const auto *ml = geom->toMultiLineString();
                for (int j = 0; j < ml->getNumGeometries(); ++j) {
                    auto *ls = ml->getGeometryRef(j)->toLineString();
                    QVector<QPointF> pts;
                    for (int k = 0; k < ls->getNumPoints(); ++k)
                        pts.append(toScene(ls->getX(k), ls->getY(k)));
                    addLine(pts, fid, selected);
                }
            } else if (gt == wkbMultiPolygon) {
                const auto *mpoly = geom->toMultiPolygon();
                for (int j = 0; j < mpoly->getNumGeometries(); ++j) {
                    const auto *poly = mpoly->getGeometryRef(j)->toPolygon();
                    const OGRLinearRing *ring = poly->getExteriorRing();
                    if (!ring)
                        continue;
                    QVector<QPointF> pts;
                    pts.reserve(ring->getNumPoints());
                    for (int k = 0; k < ring->getNumPoints(); ++k)
                        pts.append(toScene(ring->getX(k), ring->getY(k)));
                    QVector<QVector<QPointF>> holes;
                    for (int h = 0; h < poly->getNumInteriorRings(); ++h) {
                        const OGRLinearRing *hr = poly->getInteriorRing(h);
                        if (!hr || hr->getNumPoints() < 3)
                            continue;
                        QVector<QPointF> hp;
                        hp.reserve(hr->getNumPoints());
                        for (int k = 0; k < hr->getNumPoints(); ++k)
                            hp.append(toScene(hr->getX(k), hr->getY(k)));
                        holes.append(hp);
                    }
                    addPolygonWithHoles(pts, holes, fid, selected);
                }
            }
        }

        if (labelConfig().enabled && m_sceneItems.size() > featureItemsBefore) {
            const auto text = gisLabelText(*feat, labelConfig());
            OGRPoint anchor;
            if (!text.isEmpty() && geom->Centroid(&anchor) == OGRERR_NONE && !anchor.IsEmpty()) {
                auto *item = new GisFeatureLabelItem(
                    this, qobject_cast<MapCanvas *>(scene->parent()),
                    QPointF(anchor.getX(), -anchor.getY()), text, labelConfig());
                item->setZValue(baseZ + 3);
                item->setOpacity(opacity());
                scene->addItem(item);
                m_sceneItems.append(item);
            }
        }
        OGRFeature::DestroyFeature(feat);
    }

    // Remove spatial filter when done
    m_ogrLayer->SetSpatialFilter(nullptr);

    // Perf evidence for any future batched-item port: full-populate is the
    // correctness-bearing design (see header comment), and this line prices
    // it per layer.
    qCInfo(lcLoadVector).nospace()
        << "[populate] " << name() << ": " << (m_sceneItems.size() - itemsBefore) << " items in "
        << populateTimer.elapsed() << " ms";

    // A populate IS a rebuild: the scene now matches layer state, so the
    // next refreshScene() must not churn the items. Without this, the
    // constructor's `true` survives the canvas's add-time populate and the
    // first refresh rebuilds every item for nothing.
    m_needsRebuild = false;
}

void GISVectorLayer::depopulateScene(QGraphicsScene *scene)
{
    if (!scene || m_sceneItems.isEmpty())
        return;

    for (auto *item : std::as_const(m_sceneItems)) {
        scene->removeItem(item);
        delete item;
    }
    m_sceneItems.clear();
    m_needsRebuild = true;
}

void GISVectorLayer::onCanvasCRSChanged(const SpatialReferenceSystem *newCanvasSRS)
{
    OpenSWMM::Render::invalidateMaskClipCache(layerId());
    // Drop the cache key so ensureTransform() rebuilds against the new CRS.
    m_transformCanvasWkt.clear();
    ensureTransform(newCanvasSRS);
    m_needsRebuild = true;
}

void GISVectorLayer::refreshScene(QGraphicsScene *scene, const MapExtent &canvasExtent,
                                  const SpatialReferenceSystem *canvasSRS)
{
    if (!m_needsRebuild) {
        // Geometry/symbol unchanged — but a layer-opacity edit (from the
        // tree's Opacity column) doesn't flag a rebuild, yet must still
        // reflect. Re-apply the current opacity to the cached items in
        // place; cheap and avoids a full re-read of the OGR source.
        for (auto *item : std::as_const(m_sceneItems))
            if (item) {
                item->setOpacity(opacity());
                item->setVisible(isVisible());
            }
        return;
    }

    depopulateScene(scene);
    populateScene(scene, canvasExtent, canvasSRS);
    m_needsRebuild = false;
}

// ---------------------------------------------------------------------------
// Multi-layer enumeration (static — no instance, no full load)
// ---------------------------------------------------------------------------

QList<GISVectorLayer::OgrSublayerInfo> GISVectorLayer::enumerateSublayers(const QString &filePath,
                                                                          QString *errorOut)
{
    QList<OgrSublayerInfo> out;

    QElapsedTimer enumTimer;
    enumTimer.start();

    GDALAllRegister(); // idempotent

    auto *ds = static_cast<GDALDataset *>(GDALOpenEx(filePath.toUtf8().constData(),
                                                     GDAL_OF_VECTOR | GDAL_OF_READONLY, nullptr,
                                                     nullptr, nullptr));
    if (!ds) {
        if (errorOut)
            *errorOut = QStringLiteral("Not a readable vector datasource: %1").arg(filePath);
        return out;
    }

    const int layerCount = ds->GetLayerCount();
    out.reserve(layerCount);
    for (int i = 0; i < layerCount; ++i) {
        OGRLayer *lyr = ds->GetLayer(i);
        if (!lyr)
            continue;

        OgrSublayerInfo info;
        info.index = i;
        info.name = QString::fromUtf8(lyr->GetName());
        info.geometryType = QString::fromUtf8(OGRGeometryTypeToName(lyr->GetGeomType()));
        info.featureCount = static_cast<long long>(lyr->GetFeatureCount(/*bForce=*/true));

        if (const OGRSpatialReference *srs = lyr->GetSpatialRef()) {
            if (const char *name = srs->GetName(); name && *name)
                info.crsDescription = QString::fromUtf8(name);
            else {
                const char *auth = srs->GetAuthorityName(nullptr);
                const char *code = srs->GetAuthorityCode(nullptr);
                if (auth && code)
                    info.crsDescription = QStringLiteral("%1:%2").arg(QString::fromUtf8(auth),
                                                                      QString::fromUtf8(code));
            }
        }

        out.append(info);
    }

    GDALClose(ds);
    qCInfo(lcLoadVector).noquote()
        << QStringLiteral("%1: enumerated %2 sublayer(s) in %3 ms "
                          "(GetFeatureCount forces a scan on some drivers)")
               .arg(QFileInfo(filePath).fileName())
               .arg(out.size())
               .arg(enumTimer.elapsed());
    return out;
}

// ---------------------------------------------------------------------------
// Private helpers
// ---------------------------------------------------------------------------

// Worker-thread payload — see gisvectorlayer.h. Plain values plus the owned
// GDALDataset handle and a non-owning OGRLayer pointer into it (single-owner,
// handed to the GUI thread on completion); no QObject state is touched
// off-thread.
struct GISVectorLayer::OpenResult {
    GDALDataset *dataset = nullptr;
    OGRLayer *ogrLayer = nullptr;
    QString filePath;
    QString layerName;
    bool hasExtent = false;
    MapExtent extent;
    QString wkt;
    qint64 msOpen = 0, msTotal = 0;
};

GISVectorLayer::OpenResult GISVectorLayer::doOpenWork(const QString &filePath,
                                                      const QString &layerName, unsigned openFlags)
{
    QElapsedTimer loadTimer;
    loadTimer.start();

    OpenResult r;
    r.filePath = filePath;

    // openFlags is passed rather than read from a member: this runs on a
    // worker thread from openAsync() and has no `this`.
    if (openFlags == 0)
        openFlags = GDAL_OF_VECTOR | GDAL_OF_READONLY;

    r.dataset = static_cast<GDALDataset *>(
        GDALOpenEx(filePath.toUtf8().constData(), openFlags, nullptr, nullptr, nullptr));
    if (!r.dataset) {
        qWarning() << "GISVectorLayer: failed to open" << filePath;
        return r;
    }

    r.ogrLayer = layerName.isEmpty() ? r.dataset->GetLayer(0)
                                     : r.dataset->GetLayerByName(layerName.toUtf8().constData());
    if (!r.ogrLayer) {
        qWarning() << "GISVectorLayer: layer not found in" << filePath;
        GDALClose(r.dataset); // otherwise the dataset would leak
        r.dataset = nullptr;
        return r;
    }
    r.msOpen = loadTimer.elapsed(); // GDALOpenEx + GetLayer
    r.layerName = QString::fromUtf8(r.ogrLayer->GetName());

    // Layer extent (forces a full scan on some drivers — the point of the
    // worker thread).
    OGREnvelope env;
    if (r.ogrLayer->GetExtent(&env) == OGRERR_NONE) {
        r.extent = MapExtent(env.MinX, env.MinY, env.MaxX, env.MaxY);
        r.hasExtent = true;
    }

    // CRS WKT copied to a QString; the SpatialReferenceSystem QObject is built
    // on the GUI thread in applyOpenResult (QObject affinity).
    if (const OGRSpatialReference *srs = r.ogrLayer->GetSpatialRef()) {
        char *wkt = nullptr;
        srs->exportToWkt(&wkt);
        if (wkt) {
            r.wkt = QString::fromUtf8(wkt);
            CPLFree(wkt);
        }
    }
    r.msTotal = loadTimer.elapsed();
    return r;
}

void GISVectorLayer::applyOpenResult(const OpenResult &r)
{
    OpenSWMM::Render::invalidateMaskClipCache(layerId());
    closeDataset(); // drop any previously-open dataset (re-open case)

    m_dataset = r.dataset;
    m_ogrLayer = r.ogrLayer;
    if (!m_dataset || !m_ogrLayer)
        return; // doOpenWork already logged + cleaned up

    // A stored filter is a draft while closed. Apply it to the newly adopted
    // handle before source observers query metadata, or clear a refused draft.
    if (!m_filterExpr.isEmpty()) {
        const QPointer<GISVectorLayer> owner(this);
        const QString pending = m_filterExpr;
        QString error;
        const bool accepted = setValidatedFilterExpression(pending, &error);
        if (!owner)
            return;
        if (!accepted) {
            qWarning().noquote() << error;
            m_ogrLayer->SetAttributeFilter(nullptr);
            m_filterExpr.clear();
            emit filterExpressionChanged({});
            if (!owner)
                return;
        }
    }

    m_filePath = r.filePath;
    m_ogrLayerName = r.layerName;

    if (r.hasExtent)
        setExtent(r.extent);

    if (!r.wkt.isEmpty())
        setSRS(SpatialReferenceSystem::fromWktOrProj(r.wkt), /*ownsSRS=*/true);

    setName(m_ogrLayerName);

    emit filePathChanged(r.filePath);
    emit layerNameChanged(m_ogrLayerName);
    emit featureCountChanged(featureCount());

    qCInfo(lcLoadVector).noquote()
        << QStringLiteral("%1 [%2]: open (ms): gdal_open=%3 extent+crs=%4 total=%5")
               .arg(QFileInfo(r.filePath).fileName(), m_ogrLayerName)
               .arg(r.msOpen)
               .arg(r.msTotal - r.msOpen)
               .arg(r.msTotal);
}

void GISVectorLayer::openDataset(const QString &filePath, const QString &layerName)
{
    applyOpenResult(doOpenWork(filePath, layerName, m_openFlags));
}

void GISVectorLayer::openAsync(const QString &filePath, const QString &layerName)
{
    // Same shape as loadModelAsync: GDALOpenEx + GetExtent on a worker,
    // adoption on the GUI thread. If the layer dies mid-load the finished
    // handler closes the orphaned dataset.
    QPointer<GISVectorLayer> self(this);
    auto *watcher = new QFutureWatcher<OpenResult>();
    QObject::connect(watcher, &QFutureWatcherBase::finished, watcher, [watcher, self]() {
        OpenResult r = watcher->result();
        watcher->deleteLater();
        if (!self) {
            if (r.dataset)
                GDALClose(r.dataset);
            return;
        }
        self->applyOpenResult(r);
        emit self->openFinished(r.dataset != nullptr && r.ogrLayer != nullptr);
    });
    const QString path = filePath, layer = layerName;
    const unsigned flags = m_openFlags; // by value — the worker has no `this`
    watcher->setFuture(
        QtConcurrent::run([path, layer, flags]() { return doOpenWork(path, layer, flags); }));
}

void GISVectorLayer::closeDataset()
{
    if (m_transform) {
        OGRCoordinateTransformation::DestroyCT(m_transform);
        m_transform = nullptr;
    }
    // Clear with the transform: a stale key would make ensureTransform() skip
    // the rebuild after a re-open, leaving the new dataset unprojected.
    m_transformCanvasWkt.clear();
    m_warnedNoCRS = false;

    m_ogrLayer = nullptr;

    if (m_dataset) {
        GDALClose(m_dataset);
        m_dataset = nullptr;
    }
}

OGRCoordinateTransformation *
GISVectorLayer::layerToCanvasTransform(const SpatialReferenceSystem *canvasSRS) const
{
    ensureTransform(canvasSRS);
    return m_transform;
}

void GISVectorLayer::ensureTransform(const SpatialReferenceSystem *canvasSRS) const
{
    if (!m_ogrLayer)
        return;

    // No canvas CRS to target — leave whatever transform exists alone.
    if (!canvasSRS || !canvasSRS->ogrSpatialReference())
        return;

    // File declares no CRS: its coordinates are taken to be in the canvas CRS
    // already. Say so once; a layer sitting in the wrong place should not be a
    // mystery.
    if (!m_ogrLayer->GetSpatialRef()) {
        if (!m_warnedNoCRS) {
            m_warnedNoCRS = true;
            qCWarning(lcLoadVector).noquote()
                << QStringLiteral("%1: file declares no CRS — assuming it is "
                                  "already in the canvas CRS (%2). Supply a "
                                  ".prj / CRS if the layer lands in the wrong "
                                  "place.")
                       .arg(QFileInfo(m_filePath).fileName(), canvasSRS->toAuthority());
            emit const_cast<GISVectorLayer *>(this)->crsAssumed(m_filePath);
        }
        return;
    }

    // Rebuild only when the target CRS actually changes: populateScene() runs
    // per repaint and OGRCreateCoordinateTransformation is far too costly to
    // redo per frame.
    const QString wkt = canvasSRS->toWkt();
    if (!m_transformCanvasWkt.isEmpty() && m_transformCanvasWkt == wkt)
        return;

    rebuildTransform(canvasSRS);
    m_transformCanvasWkt = wkt;
}

void GISVectorLayer::rebuildTransform(const SpatialReferenceSystem *canvasSRS) const
{
    if (m_transform) {
        OGRCoordinateTransformation::DestroyCT(m_transform);
        m_transform = nullptr;
    }

    if (!m_ogrLayer || !canvasSRS || !canvasSRS->ogrSpatialReference())
        return;

    const OGRSpatialReference *layerSRS = m_ogrLayer->GetSpatialRef();
    if (!layerSRS)
        return;

    // Only create a transform if the CRS differs
    if (!layerSRS->IsSame(canvasSRS->ogrSpatialReference())) {
        m_transform = OGRCreateCoordinateTransformation(layerSRS, canvasSRS->ogrSpatialReference());
    }
}
