/**
 * @file      importcommands.cpp
 * @brief     FEATURE_LAYER_TO_SWMM_IMPORT — undo commands used by the feature-layer import
 *            executor, complementing the Add*Commands in mapundostack.h.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "map/importcommands.h"

#include "layers/swmmmodellayer.h"
#include "map/imapsurface.h"
#include "ui/properties/swmmnodepropertyadapter.h"
#include "ui/properties/swmmlinkpropertyadapter.h"
#include "ui/properties/swmmraingagepropertyadapter.h"
#include "ui/properties/dataobjectref.h"
#include "ui/properties/xsectshapegeom.h"

#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_gages.h>

#include <QMetaProperty>

#include <algorithm>
#include <utility>

namespace
{

/// Pseudo property: a link's cross-section shape, which no adapter exposes as a Q_PROPERTY.
const QString kXsectShapeKey = QStringLiteral("xsectShape");

/*! Write order of one key: curve / series references first, then the selectors whose value
 *  changes what other rows mean (types, shapes, sources; enum-typed properties), then plain
 *  values. A storage shape switch keeps a curve already set and seeds valid dimensions that the
 *  dimension rows then overwrite; geometry rows follow the cross-section shape.
 */
int writeRank(const QMetaObject *mo, const QString &key)
{
    if (key == kXsectShapeKey)
        return 1;
    const int pi = mo->indexOfProperty(key.toUtf8().constData());
    if (pi < 0)
        return 2;
    const QMetaProperty mp = mo->property(pi);
    if (mp.metaType() == QMetaType::fromType<DataObjectRef>())
        return 0;
    return mp.isEnumType() ? 1 : 2;
}

/*! Set the shape of link \p name, keeping its four geometry values. */
void writeXsectShape(SWMM_Engine eng, const QString &name, int shape)
{
    const int idx = swmm_link_index(eng, name.toUtf8().constData());
    if (idx < 0)
        return;
    int current = 0;
    double g1 = 0.0, g2 = 0.0, g3 = 0.0, g4 = 0.0;
    if (swmm_link_get_xsect(eng, idx, &current, &g1, &g2, &g3, &g4) != SWMM_OK || current == shape)
        return;
    swmm_link_set_xsect(eng, idx, shape, g1, g2, g3, g4);
}

/*! The shape of link \p name, or an invalid QVariant when it cannot be read. */
QVariant readXsectShape(SWMM_Engine eng, const QString &name)
{
    const int idx = swmm_link_index(eng, name.toUtf8().constData());
    int shape = 0;
    if (idx < 0 ||
        swmm_link_get_xsect(eng, idx, &shape, nullptr, nullptr, nullptr, nullptr) != SWMM_OK)
        return {};
    return shape;
}

} // namespace

// ===========================================================================
// SetAdapterPropertiesCommand
// ===========================================================================

SetAdapterPropertiesCommand::SetAdapterPropertiesCommand(SWMMModelLayer *layer, quint8 kind,
                                                         QString name, QVariantMap newValues,
                                                         QVariantMap oldValues, IMapSurface *canvas,
                                                         QUndoCommand *parent)
    : MapCommand(QObject::tr("Set Attributes \"%1\"").arg(name), canvas, parent), m_layer(layer),
      m_kind(kind), m_name(std::move(name)), m_newValues(std::move(newValues)),
      m_oldValues(std::move(oldValues))
{
}

QObject *SetAdapterPropertiesCommand::createAdapter(SWMMModelLayer *layer, quint8 kind,
                                                    const QString &name)
{
    if (!layer)
        return nullptr;
    SWMM_Engine eng = layer->engine();
    if (!eng)
        return nullptr;
    const QByteArray utf8 = name.toUtf8();

    QObject *adapter = nullptr;

    if (kind == SWMMModelLayer::kKindNode) {
        const int idx = swmm_node_index(eng, utf8.constData());
        if (idx < 0)
            return nullptr;
        int type = 0;
        if (swmm_node_get_type(eng, idx, &type) != 0)
            return nullptr;
        switch (type) {
        case 0:
            adapter = new SWMMJunctionPropertyAdapter(eng, name);
            break;
        case 1:
            adapter = new SWMMOutfallPropertyAdapter(eng, name);
            break;
        case 2:
            adapter = new SWMMStoragePropertyAdapter(eng, name);
            break;
        case 3:
            adapter = new SWMMDividerPropertyAdapter(eng, name);
            break;
        default:
            return nullptr;
        }
        static_cast<SWMMNodePropertyAdapter *>(adapter)->setModelLayer(layer);
    } else if (kind == SWMMModelLayer::kKindLink) {
        const int idx = swmm_link_index(eng, utf8.constData());
        if (idx < 0)
            return nullptr;
        int type = 0;
        if (swmm_link_get_type(eng, idx, &type) != 0)
            return nullptr;
        switch (type) {
        case 0:
            adapter = new SWMMConduitPropertyAdapter(eng, name);
            break;
        case 1:
            adapter = new SWMMPumpPropertyAdapter(eng, name);
            break;
        case 2:
            adapter = new SWMMOrificePropertyAdapter(eng, name);
            break;
        case 3:
            adapter = new SWMMWeirPropertyAdapter(eng, name);
            break;
        case 4:
            adapter = new SWMMOutletPropertyAdapter(eng, name);
            break;
        default:
            return nullptr;
        }
        static_cast<SWMMLinkPropertyAdapter *>(adapter)->setModelLayer(layer);
    } else if (kind == SWMMModelLayer::kKindGage) {
        const int idx = swmm_gage_index(eng, utf8.constData());
        if (idx < 0)
            return nullptr;
        auto *gage = new SWMMRainGagePropertyAdapter(eng, name);
        gage->setModelLayer(layer);
        adapter = gage;
    }

    return adapter;
}

void SetAdapterPropertiesCommand::apply(const QVariantMap &values)
{
    if (values.isEmpty())
        return;
    QObject *adapter = createAdapter(m_layer, m_kind, m_name);
    if (!adapter)
        return; // object vanished (e.g. undone add) — clean no-op

    // With a layer attached, the orifice / weir / outlet setters push their own structure-edit
    // command onto the canvas stack, which must not happen while this command replays.
    const bool link = m_kind == SWMMModelLayer::kKindLink;
    if (link)
        static_cast<SWMMLinkPropertyAdapter *>(adapter)->setModelLayer(nullptr);
    SWMM_Engine eng = m_layer->engine();

    const QMetaObject *mo = adapter->metaObject();
    QVector<std::pair<int, QString>> order;
    order.reserve(values.size());
    for (auto it = values.constBegin(); it != values.constEnd(); ++it)
        order.append({writeRank(mo, it.key()), it.key()});
    std::stable_sort(order.begin(), order.end(),
                     [](const auto &a, const auto &b) { return a.first < b.first; });

    for (const auto &[rank, key] : order) {
        QVariant v = values.value(key);
        if (key == kXsectShapeKey) {
            if (link)
                writeXsectShape(eng, m_name, v.toInt());
            continue;
        }
        if (rank == 0 && v.metaType() != QMetaType::fromType<DataObjectRef>()) {
            // A name from the import: "*" (the ideal pump) and "" clear the reference.
            DataObjectRef ref;
            ref.engine = eng;
            const QString name = v.toString();
            ref.currentName = name == QLatin1String("*") ? QString() : name;
            v = QVariant::fromValue(ref);
        }
        adapter->setProperty(key.toUtf8().constData(), v);
        // The attribute table keeps a weir's shape in step with its type; so does the import.
        if (link && key == QLatin1String("weirType"))
            writeXsectShape(eng, m_name, openswmmvis::weirXsectShape(v.toInt()));
    }

    delete adapter;

    if (m_canvas)
        m_canvas->invalidate(IMapSurface::Scene, QStringLiteral("import-set-attributes"));
}

QVariantMap SetAdapterPropertiesCommand::readValues(SWMMModelLayer *layer, quint8 kind,
                                                    const QString &name, const QVariantMap &keys)
{
    QVariantMap old;
    QObject *adapter = createAdapter(layer, kind, name);
    if (!adapter)
        return old;
    for (auto it = keys.constBegin(); it != keys.constEnd(); ++it) {
        if (it.key() == kXsectShapeKey) {
            if (kind == SWMMModelLayer::kKindLink)
                old.insert(it.key(), readXsectShape(layer->engine(), name));
            continue;
        }
        old.insert(it.key(), adapter->property(it.key().toUtf8().constData()));
    }
    delete adapter;
    return old;
}

void SetAdapterPropertiesCommand::redo()
{
    apply(m_newValues);
}
void SetAdapterPropertiesCommand::undo()
{
    apply(m_oldValues);
}

// ===========================================================================
// ImportBatchCommand
// ===========================================================================

ImportBatchCommand::ImportBatchCommand(SWMMModelLayer *layer, IMapSurface *canvas,
                                       const QString &text, QUndoCommand *parent)
    : BulkEditCommand(layer, text, parent), m_model(layer), m_canvas(canvas),
      m_canvasWidget(canvas ? canvas->surfaceWidget() : nullptr)
{
}

void ImportBatchCommand::redo()
{
    if (m_firstRedo) {
        m_firstRedo = false;
        return; // the executor applied every child while building them
    }
    BulkEditCommand::redo();
    announce();
}

void ImportBatchCommand::undo()
{
    BulkEditCommand::undo();
    announce();
}

void ImportBatchCommand::announce()
{
    if (m_model)
        m_model->markEdited();
    if (m_canvas && m_canvasWidget)
        m_canvas->invalidate(IMapSurface::Scene | IMapSurface::Overlay,
                             QStringLiteral("feature-import"));
}

// ===========================================================================
// SetLinkVerticesCommand
// ===========================================================================

SetLinkVerticesCommand::SetLinkVerticesCommand(SWMMModelLayer *layer, QString linkName,
                                               QVector<QPointF> oldInterior,
                                               QVector<QPointF> newInterior, IMapSurface *canvas,
                                               QUndoCommand *parent)
    : MapCommand(QObject::tr("Set Link Vertices \"%1\"").arg(linkName), canvas, parent),
      m_layer(layer), m_name(std::move(linkName)), m_oldInterior(std::move(oldInterior)),
      m_newInterior(std::move(newInterior))
{
}

void SetLinkVerticesCommand::apply(const QVector<QPointF> &interior)
{
    if (!m_layer)
        return;
    // Resolve by name on every apply — indices shift when other
    // commands add/remove links around this one.
    const int idx = m_layer->linkIndex(m_name);
    if (idx < 0)
        return; // link vanished (undone add) — clean no-op
    m_layer->applyLinkInteriorVertices(idx, interior);
}

void SetLinkVerticesCommand::redo()
{
    apply(m_newInterior);
}
void SetLinkVerticesCommand::undo()
{
    apply(m_oldInterior);
}
