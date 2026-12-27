/**
 * @file      swmm2dmeshstylepanel.cpp
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Row tree and display tabs for SWMM2DMeshLayer, in the 2D results idiom.
 *
 *         Pattern (same as Swmm2DResultsStylePanel): each control is
 *         initialized from the style bag BEFORE its change-signal is
 *         connected, so construction never fires spurious writes;
 *         afterwards every edit applies live and every control follows its
 *         model, so edits made elsewhere (the layer tree, Cancel, undo)
 *         show here.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/swmm2dmeshstylepanel.h"

#include "layers/swmm2dmeshlayer.h"
#include "mesh/meshbctype.h"
#include "render/isublayerhost.h"
#include "render/meshattributes.h"
#include "render/sublayers/contourbandsublayer.h"
#include "render/sublayers/coupledcellsublayer.h"
#include "render/sublayers/couplednodesublayer.h"
#include "render/sublayers/groundwatermarkersublayer.h"
#include "render/sublayers/isolinesublayer.h"
#include "render/sublayers/meshbcsublayer.h"
#include "render/sublayers/meshedgesublayer.h"
#include "render/sublayers/meshfillsublayer.h"
#include "render/sublayers/meshnodesublayer.h"
#include "ui/dialogs/editors/classificationbindings.h"
#include "ui/dialogs/sublayertabhelpers.h"
#include "ui/widgets/classificationeditor.h"
#include "ui/widgets/colorbutton.h"
#include "ui/widgets/dashstylecombo.h"
#include "ui/widgets/meshcategoryclasseditor.h"
#include "ui/widgets/sunpositionthumb.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QScrollArea>
#include <QSet>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardItemModel>
#include <QTabWidget>
#include <QTimer>
#include <QTreeView>
#include <QVBoxLayout>

#include <cmath>
#include <functional>

namespace openswmmvis::ui
{

namespace
{

using OpenSWMM::Render::AttributeColoredStyle;
using OpenSWMM::Render::ClassificationScheme;
using OpenSWMM::Render::ContourBandStyle;
using OpenSWMM::Render::CoupledNodeStyle;
using OpenSWMM::Render::GroundwaterMarkerStyle;
using OpenSWMM::Render::ISublayer;
using OpenSWMM::Render::ISublayerHost;
using OpenSWMM::Render::IsolineStyle;
using OpenSWMM::Render::MeshAttribute;
using OpenSWMM::Render::MeshBcStyle;
using OpenSWMM::Render::MeshDomain;
using OpenSWMM::Render::MeshEdgeStyle;
using OpenSWMM::Render::MeshEdgeSublayer;
using OpenSWMM::Render::MeshFillStyle;
using OpenSWMM::Render::MeshFillSublayer;
using OpenSWMM::Render::MeshNodeStyle;
using OpenSWMM::Render::MeshNodeSublayer;
using OpenSWMM::Render::SublayerStyle;

constexpr int kIdRole = Qt::UserRole;       ///< item id: a sublayer id, an offer id or kDisplayId
constexpr int kKindRole = Qt::UserRole + 1; ///< ItemKind
/** What a row-tree item edits. An Offer is a catalog attribute without a row yet: checking it
 *  adds the row. Display is the layer's own page (sun lighting, zoom thresholds). */
enum class ItemKind { Heading, Row, Offer, Pass, Display };
const QString kOfferPrefix = QStringLiteral("offer:");
const QString kDisplayId = QStringLiteral("mesh.display");
const QString kLayerRoutingId = QStringLiteral("mesh.layer"); ///< the layer's style subject
const QString kLegacyBandsId = QStringLiteral("mesh.contourBands");
const QString kLegacyIsolinesId = QStringLiteral("mesh.isolines");

// The headings of SWMM2DMeshLayer::sublayerGroups(), by index (paint top-down).
constexpr int kVertexGroup = 0;
constexpr int kEdgeGroup = 1;
constexpr int kCellGroup = 2;

MeshDomain domainOf(int group)
{
    return group == kCellGroup   ? MeshDomain::Cell
           : group == kEdgeGroup ? MeshDomain::Edge
                                 : MeshDomain::Vertex;
}

/** @return The attribute key a row colors by (empty for a uniform edge / vertex row). */
QByteArray rowKey(const ISublayer *sub)
{
    if (auto *cell = qobject_cast<const MeshFillSublayer *>(sub))
        return cell->fillStyle()->colorByAttributeKey();
    if (auto *edge = qobject_cast<const MeshEdgeSublayer *>(sub))
        return edge->edgeStyle()->colorByAttributeKey();
    if (auto *vertex = qobject_cast<const MeshNodeSublayer *>(sub))
        return vertex->nodeStyle()->colorByAttributeKey();
    return {};
}

/** @return The catalog label of an attribute of @p domain; the key when unknown; "Uniform
 *  color" for an empty key. */
QString attributeLabel(MeshDomain domain, const QByteArray &key)
{
    if (key.isEmpty())
        return QObject::tr("Uniform color");
    const MeshAttribute *a = OpenSWMM::Render::meshAttribute(domain, key);
    return a ? a->label : QString::fromUtf8(key);
}

QString offerId(int group, const QByteArray &key)
{
    return kOfferPrefix + QString::number(group) + QLatin1Char(':') + QString::fromUtf8(key);
}

/**
 * @return Index of the tree item whose id is @p id, searching every level; invalid when absent.
 */
QModelIndex findItem(const QStandardItemModel *model, const QString &id)
{
    if (id.isEmpty() || model->rowCount() == 0)
        return {};
    const auto hits =
        model->match(model->index(0, 0), kIdRole, id, 1, Qt::MatchExactly | Qt::MatchRecursive);
    return hits.isEmpty() ? QModelIndex() : hits.first();
}

/**
 * @brief Bind a combo of attribute keys (item data: the key as text, empty for none) to a key
 * property shown as text. @return @p combo.
 */
template <class S, class Get, class Set>
QComboBox *bindKeyCombo(QComboBox *combo, S *style, Get get, Set set)
{
    QPointer<S> p = style;
    const auto show = [combo](const QString &key) {
        const int at = combo->findData(key);
        if (at >= 0 && at != combo->currentIndex()) {
            const QSignalBlocker block(combo);
            combo->setCurrentIndex(at);
        }
    };
    show(std::invoke(get, style));
    QObject::connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), combo,
                     [p, set, combo](int i) {
                         if (p && i >= 0)
                             std::invoke(set, p.data(), combo->itemData(i).toString());
                     });
    QObject::connect(style, &SublayerStyle::styleChanged, combo, [p, get, show] {
        if (p)
            show(std::invoke(get, p.data()));
    });
    return combo;
}

/** @brief A combo of the NUMERIC attributes of @p domain behind a "None" entry. */
QComboBox *numericAttributeCombo(QWidget *owner, MeshDomain domain)
{
    auto *combo = new QComboBox(owner);
    combo->addItem(QObject::tr("None"), QString());
    for (const MeshAttribute &a : OpenSWMM::Render::meshAttributes(domain))
        if (a.kind == MeshAttribute::Kind::Numeric)
            combo->addItem(a.label, QString::fromUtf8(a.key));
    combo->setMinimumWidth(kComboMinWidthPx);
    return combo;
}

/**
 * @brief The classification editor of an attribute-colored style: edits its scheme, previewing
 * @p samples over @p range.
 * @return New parent-owned editor owning its binding.
 */
ClassificationEditor *makeClassEditor(AttributeColoredStyle *style,
                                      SublayerSchemeBinding::SampleProvider samples,
                                      SublayerSchemeBinding::RangeProvider range, bool continuous,
                                      QWidget *parent)
{
    QPointer<AttributeColoredStyle> p = style;
    auto *binding = new SublayerSchemeBinding(
        [p] { return p ? p->scheme() : ClassificationScheme(); },
        [p](const ClassificationScheme &s) {
            if (p)
                p->setScheme(s);
        },
        std::move(samples), std::move(range), continuous, /*supportsRangeModes=*/false);
    return new ClassificationEditor(binding, /*ownBinding=*/true, parent);
}

} // namespace

Swmm2DMeshStylePanel::Swmm2DMeshStylePanel(SWMM2DMeshLayer *layer, QWidget *parent)
    : QWidget(parent), m_layer(layer)
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(4, 4, 4, 4);

    if (!m_layer)
        return;

    // The row tree (left) beside the selected item's page (right), as the
    // results panel.
    auto *splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setChildrenCollapsible(false);
    root->addWidget(splitter, 1);
    auto *left = new QWidget(splitter);
    auto *leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    m_model = new QStandardItemModel(this);
    m_tree = new QTreeView(left);
    m_tree->setObjectName("meshRowList");
    m_tree->setAccessibleName(tr("Mesh rows"));
    m_tree->setHeaderHidden(true);
    m_tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_tree->setSelectionMode(QAbstractItemView::SingleSelection);
    m_tree->setModel(m_model);
    m_tree->setMinimumWidth(180);
    // Every catalog attribute is listed with a check box: checking one draws it beside the
    // others (its row is created then); unchecking a row hides it and keeps its style.
    m_filter = new QLineEdit(left);
    m_filter->setObjectName("meshRowFilter");
    m_filter->setPlaceholderText(tr("Filter attributes"));
    m_filter->setAccessibleName(tr("Filter mesh attributes"));
    m_filter->setClearButtonEnabled(true);
    leftLayout->addWidget(m_filter);
    leftLayout->addWidget(m_tree, 1);
    connect(m_filter, &QLineEdit::textChanged, this, [this] { applyRowFilter(); });
    auto *buttons = new QHBoxLayout;
    m_remove = new QPushButton(tr("&Remove"), left);
    m_remove->setObjectName("meshRowRemove");
    m_remove->setToolTip(
        tr("Delete this row and its style; the attribute stays listed unchecked."));
    buttons->addWidget(m_remove);
    buttons->addStretch();
    leftLayout->addLayout(buttons);
    m_detailHost = new QWidget(splitter);
    new QVBoxLayout(m_detailHost);
    m_detailHost->layout()->setContentsMargins(0, 0, 0, 0);
    splitter->addWidget(left);
    splitter->addWidget(m_detailHost);
    splitter->setStretchFactor(1, 1);

    connect(
        m_tree->selectionModel(), &QItemSelectionModel::currentChanged, this,
        [this](const QModelIndex &current, const QModelIndex &previous) {
            if (m_suppressEdits)
                return;
            // A heading edits nothing: step onto the item next to it, up when the
            // arrow key came from below, otherwise down (a click selects the group's
            // first item). Queued, so the view finishes its click or key first.
            if (current.data(kKindRole).toInt() == int(ItemKind::Heading)) {
                const bool up = previous.isValid() && m_tree->indexBelow(current) == previous;
                QModelIndex target = up ? m_tree->indexAbove(current) : m_tree->indexBelow(current);
                while (target.isValid() && target.data(kKindRole).toInt() == int(ItemKind::Heading))
                    target = up ? m_tree->indexAbove(target) : m_tree->indexBelow(target);
                if (!target.isValid())
                    target = previous;
                QMetaObject::invokeMethod(
                    this,
                    [this, target = QPersistentModelIndex(target)] {
                        if (target.isValid() && m_tree)
                            m_tree->setCurrentIndex(target);
                    },
                    Qt::QueuedConnection);
                return;
            }
            rebuildPageIfStale();
        });
    connect(m_model, &QStandardItemModel::itemChanged, this, [this](QStandardItem *item) {
        if (m_suppressEdits || !m_layer || !item->isCheckable())
            return;
        if (item->data(kKindRole).toInt() == int(ItemKind::Offer)) {
            if (item->checkState() != Qt::Checked)
                return;
            // Adding the row rebuilds this model: not from inside its own signal.
            const QString spec = item->data(kIdRole).toString().mid(kOfferPrefix.size());
            const int colon = spec.indexOf(QLatin1Char(':'));
            const int group = spec.left(colon).toInt();
            const QByteArray key = spec.mid(colon + 1).toUtf8();
            QMetaObject::invokeMethod(
                this, [this, group, key] { addRow(group, key); }, Qt::QueuedConnection);
            return;
        }
        auto *sub = ISublayerHost::findSublayer(*m_layer, item->data(kIdRole).toString());
        const bool on = item->checkState() == Qt::Checked;
        if (sub && sub->isVisible() != on)
            sub->setVisible(on);
    });
    connect(m_remove, &QPushButton::clicked, this, [this] {
        const QModelIndex current = m_tree->currentIndex();
        if (!m_layer || current.data(kKindRole).toInt() != int(ItemKind::Row))
            return;
        // The neighbor takes the selection: the next item of the group, else the previous one.
        QModelIndex next = current.siblingAtRow(current.row() + 1);
        if (!next.isValid())
            next = current.siblingAtRow(current.row() - 1);
        m_pendingId = next.data(kIdRole).toString();
        m_layer->removeMeshSublayer(current.data(kIdRole).toString());
        m_pendingId.clear();
    });
    connect(m_layer, &SWMM2DMeshLayer::meshSublayersChanged, this,
            &Swmm2DMeshStylePanel::refreshRows);
    connect(m_layer, &SWMM2DMeshLayer::childrenChanged, this, &Swmm2DMeshStylePanel::refreshRows);
    refreshRows();

    connect(m_layer, &QObject::destroyed, this, [this] {
        m_layer.clear();
        m_suppressEdits = true;
        setEnabled(false);
        disconnect(m_tree->selectionModel(), nullptr, this, nullptr);
        disconnect(m_model, nullptr, this, nullptr);
        delete m_rowBindings;
        m_rowBindings = nullptr;
        // Silence pending editor callbacks without disconnecting Qt's
        // internal destroyed/model bookkeeping. destroyed() is emitted
        // even while signals are blocked, so deferred deletion stays safe.
        detachPage(true);
        m_tree->setEnabled(false);
        m_filter->setEnabled(false);
        m_remove->setEnabled(false);
    });
}

bool Swmm2DMeshStylePanel::focusSublayer(const QString &id)
{
    if (!m_layer || !m_tree)
        return false;
    QString item = id, tab;
    if (id == kLayerRoutingId) {
        item = kDisplayId;
    } else if (id == kLegacyBandsId || id == kLegacyIsolinesId) {
        // The legacy band / isoline rows are displays of the first cell row (its embedded
        // styles), edited on its tabs.
        if (auto *fill = m_layer->meshFillSublayer()) {
            item = fill->id();
            tab = id == kLegacyBandsId ? QStringLiteral("meshFilledContoursTab")
                                       : QStringLiteral("meshContourLinesTab");
        }
    }
    if (!selectItem(item))
        return false;
    if (!tab.isEmpty())
        selectTab(tab);
    m_tree->setFocus();
    return true;
}

void Swmm2DMeshStylePanel::refreshRows()
{
    if (!m_layer || !m_tree || deferWhileModal())
        return;
    // The tree lists the rows in paint order and every attribute without one: rebuilt when a
    // row comes, goes, moves or changes key.
    QStringList listed;
    for (auto *sub : m_layer->sublayers())
        if (sub)
            listed << sub->id() + QLatin1Char('@') + QString::number(m_layer->sublayerGroup(sub)) +
                          QLatin1Char('=') + QString::fromUtf8(rowKey(sub));
    if (const QString signature = listed.join(QLatin1Char('\n')); signature != m_treeSignature) {
        m_treeSignature = signature;
        rebuildTree();
    }
    rebuildPageIfStale();
}

bool Swmm2DMeshStylePanel::deferWhileModal()
{
    auto *modal = QApplication::activeModalWidget();
    if (!modal || modal == window())
        return false;
    // A picker opened from the page (color, ramp) runs its own event loop:
    // replacing the page under it would delete widgets it still uses. Look
    // again once it has closed.
    if (!m_retryPending) {
        m_retryPending = true;
        QTimer::singleShot(250, this, [this] {
            m_retryPending = false;
            refreshRows();
        });
    }
    return true;
}

void Swmm2DMeshStylePanel::addRow(int group, const QByteArray &key)
{
    if (!m_layer)
        return;
    ISublayer *sub = nullptr;
    switch (group) {
    case kCellGroup:
        sub = m_layer->addCellSublayer(key);
        break;
    case kEdgeGroup:
        sub = m_layer->addEdgeSublayer(key);
        break;
    case kVertexGroup:
        sub = m_layer->addVertexSublayer(key);
        break;
    default:
        break;
    }
    if (!sub)
        return;
    m_lastTab.clear(); // a new row opens on its first tab
    refreshRows();
    selectItem(sub->id());
}

void Swmm2DMeshStylePanel::applyRowFilter()
{
    if (!m_tree || !m_filter)
        return;
    const QString text = m_filter->text().trimmed();
    // Hide attributes that do not match and headings left without a visible item. The
    // layer-wide items are not attributes: never filtered away.
    const std::function<bool(QStandardItem *)> apply = [&](QStandardItem *parent) {
        bool any = false;
        for (int r = 0; r < parent->rowCount(); ++r) {
            auto *child = parent->child(r);
            bool show;
            if (child->data(kKindRole).toInt() == int(ItemKind::Heading))
                show = child->data(kIdRole).toString() == QLatin1String("layer") || apply(child);
            else
                show = text.isEmpty() || child->text().contains(text, Qt::CaseInsensitive) ||
                       child->toolTip().contains(text, Qt::CaseInsensitive);
            m_tree->setRowHidden(r, parent->index(), !show);
            any |= show;
        }
        return any;
    };
    apply(m_model->invisibleRootItem());
}

void Swmm2DMeshStylePanel::rebuildTree()
{
    const QString selected = currentItemId();
    const QScopedValueRollback suppress(m_suppressEdits, true);
    delete m_rowBindings;
    m_rowBindings = new QObject(this);
    m_model->clear();
    /** @brief Append a heading item. Argument `text`: caption. Returns: the new top-level item. */
    const auto heading = [this](const QString &text) {
        auto *item = new QStandardItem(text);
        item->setData(int(ItemKind::Heading), kKindRole);
        item->setFlags(Qt::ItemIsEnabled);
        QFont font = item->font();
        font.setBold(true);
        item->setFont(font);
        m_model->appendRow(item);
        return item;
    };
    /**
     * @brief Append a checkable item under `parent` for `sub` that follows its name and
     * visibility. Argument `kind`: Row for cell / edge / vertex rows, Pass for the fixed ones.
     */
    const auto addItem = [this](QStandardItem *parent, ISublayer *sub, ItemKind kind) {
        auto *item = new QStandardItem(sub->displayName());
        item->setData(sub->id(), kIdRole);
        item->setData(int(kind), kKindRole);
        if (const QByteArray key = rowKey(sub); !key.isEmpty())
            item->setToolTip(QString::fromUtf8(key));
        item->setCheckable(true);
        item->setCheckState(sub->isVisible() ? Qt::Checked : Qt::Unchecked);
        parent->appendRow(item);
        const QPersistentModelIndex index(item->index());
        connect(sub, &ISublayer::invalidated, m_rowBindings, [this, sub, index] {
            auto *it = index.isValid() ? m_model->itemFromIndex(index) : nullptr;
            if (!it)
                return;
            const QScopedValueRollback guard(m_suppressEdits, true);
            if (const QString name = sub->displayName(); it->text() != name)
                it->setText(name);
            const auto state = sub->isVisible() ? Qt::Checked : Qt::Unchecked;
            if (it->checkState() != state)
                it->setCheckState(state);
            rebuildPageIfStale();
        });
    };
    // One heading per kind, in the order of the Layers panel (paint top-down). Each lists its
    // rows (top of the paint stack first), then, unchecked, every catalog attribute without a
    // row: checking one adds it to what is drawn. Edges and vertices also offer a uniform row.
    const QStringList groups = m_layer->sublayerGroups();
    const auto subs = m_layer->sublayers();
    QVector<QVector<ISublayer *>> rows(groups.size());
    QVector<QSet<QByteArray>> shown(groups.size());
    for (int i = int(subs.size()) - 1; i >= 0; --i) {
        auto *sub = subs[i];
        const int group = sub ? m_layer->sublayerGroup(sub) : -1;
        if (group < 0 || group >= groups.size())
            continue;
        rows[group].append(sub);
        shown[group].insert(rowKey(sub));
    }
    for (int group = 0; group < groups.size(); ++group) {
        auto *groupItem = heading(groups[group]);
        for (auto *sub : rows[group])
            addItem(groupItem, sub, ItemKind::Row);
        const MeshDomain domain = domainOf(group);
        const auto offer = [&](const QByteArray &key, const QString &label, const QString &tip) {
            auto *item = new QStandardItem(label);
            item->setData(offerId(group, key), kIdRole);
            item->setData(int(ItemKind::Offer), kKindRole);
            item->setToolTip(tip);
            item->setCheckable(true);
            item->setCheckState(Qt::Unchecked);
            item->setForeground(m_tree->palette().brush(QPalette::Disabled, QPalette::Text));
            groupItem->appendRow(item);
        };
        if (domain != MeshDomain::Cell && !shown[group].contains(QByteArray()))
            offer({}, tr("Uniform color"),
                  domain == MeshDomain::Edge
                      ? tr("Check to draw every edge in one color (the wireframe)")
                      : tr("Check to draw every vertex in one color"));
        for (const MeshAttribute &a : OpenSWMM::Render::meshAttributes(domain)) {
            if (shown[group].contains(a.key))
                continue;
            QString tip = tr("%1 — check to draw this attribute").arg(QString::fromUtf8(a.key));
            if (!a.tooltip.isEmpty())
                tip += QLatin1Char('\n') + a.tooltip;
            if (!a.live)
                tip += QLatin1Char('\n') + tr("No data yet: the engine does not write this "
                                              "parameter. Elements paint with the no-data color.");
            offer(a.key, a.label, tip);
        }
    }
    // Layer-wide items: the display page, then the fixed sublayers (top of the paint stack
    // first).
    auto *layerGroup = heading(tr("Layer"));
    layerGroup->setData(QStringLiteral("layer"), kIdRole); // not an attribute: never filtered
    auto *display = new QStandardItem(tr("Display"));
    display->setData(kDisplayId, kIdRole);
    display->setData(int(ItemKind::Display), kKindRole);
    layerGroup->appendRow(display);
    for (int i = int(subs.size()) - 1; i >= 0; --i)
        if (subs[i] && m_layer->sublayerGroup(subs[i]) < 0)
            addItem(layerGroup, subs[i], ItemKind::Pass);
    m_tree->expandAll();
    // Keep the selection; else the pending neighbor; else the first cell row (the bed, most
    // often edited); else the first row; else the first offer; else Display.
    QModelIndex index = findItem(m_model, selected);
    if (!index.isValid())
        index = findItem(m_model, m_pendingId);
    if (!index.isValid() && !rows[kCellGroup].isEmpty())
        index = findItem(m_model, rows[kCellGroup].first()->id());
    if (!index.isValid()) {
        const auto drawn = m_model->match(m_model->index(0, 0), kKindRole, int(ItemKind::Row), 1,
                                          Qt::MatchExactly | Qt::MatchRecursive);
        if (!drawn.isEmpty())
            index = drawn.first();
        else if (const auto offered =
                     m_model->match(m_model->index(0, 0), kKindRole, int(ItemKind::Offer), 1,
                                    Qt::MatchExactly | Qt::MatchRecursive);
                 !offered.isEmpty())
            index = offered.first();
    }
    if (!index.isValid())
        index = display->index();
    m_tree->setCurrentIndex(index);
    applyRowFilter();
}

QString Swmm2DMeshStylePanel::pageSignature() const
{
    const QString id = currentItemId();
    if (!m_layer)
        return id;
    auto *sub = ISublayerHost::findSublayer(*m_layer, id);
    return sub ? id + QLatin1Char('|') + QString::fromUtf8(rowKey(sub)) : id;
}

bool Swmm2DMeshStylePanel::rebuildPageIfStale()
{
    if (deferWhileModal())
        return false;
    const QString signature = pageSignature();
    if (signature == m_pageSignature)
        return false;
    m_pageSignature = signature;
    rebuildDetails();
    return true;
}

QString Swmm2DMeshStylePanel::currentItemId() const
{
    return m_tree ? m_tree->currentIndex().data(kIdRole).toString() : QString();
}

bool Swmm2DMeshStylePanel::selectItem(const QString &id)
{
    const QModelIndex index = findItem(m_model, id);
    if (!index.isValid())
        return false;
    m_tree->setCurrentIndex(index);
    rebuildPageIfStale();
    return true;
}

void Swmm2DMeshStylePanel::selectTab(const QString &page)
{
    auto *tabs = m_detailHost->findChild<QTabWidget *>(QStringLiteral("meshRowDisplayTabs"));
    if (!tabs)
        return;
    for (int i = 0; i < tabs->count(); ++i)
        if (tabs->widget(i)->objectName() == page)
            tabs->setCurrentIndex(i);
}

void Swmm2DMeshStylePanel::detachPage(bool silence)
{
    if (!m_detailHost)
        return;
    auto *layout = m_detailHost->layout();
    while (auto *item = layout->takeAt(0)) {
        if (auto *w = item->widget()) {
            w->setEnabled(false);
            if (silence)
                for (auto *object : w->findChildren<QObject *>())
                    object->blockSignals(true);
            w->hide();
            w->setParent(nullptr);
            w->deleteLater();
        }
        delete item;
    }
}

void Swmm2DMeshStylePanel::rebuildDetails()
{
    // A change can arrive inside a child signal callback. Remove old controls
    // from discovery/focus immediately, but defer their destruction safely.
    detachPage(false);
    if (!m_layer || !m_detailHost)
        return;
    const QModelIndex current = m_tree->currentIndex();
    const auto kind = ItemKind(current.data(kKindRole).toInt());
    const QString id = current.data(kIdRole).toString();
    m_remove->setEnabled(kind == ItemKind::Row);
    auto *host = m_detailHost->layout();
    if (kind == ItemKind::Display) {
        host->addWidget(wrapScroll(buildDisplayPage(m_detailHost), m_detailHost));
        return;
    }
    if (kind == ItemKind::Pass) {
        QWidget *page = nullptr;
        if (auto *bc = m_layer->meshBcSublayer(); bc && id == bc->id())
            page = buildBcTab(m_detailHost);
        else if (auto *nodes = m_layer->coupledNodeSublayer(); nodes && id == nodes->id())
            page = buildCoupledNodeTab(m_detailHost);
        else if (auto *cells = m_layer->coupledCellSublayer(); cells && id == cells->id())
            page = buildCoupledCellTab(m_detailHost, cells);
        else if (auto *roofs = m_layer->roofCellSublayer(); roofs && id == roofs->id())
            page = buildCoupledCellTab(m_detailHost, roofs);
        else if (auto *gw = m_layer->groundwaterMarkerSublayer(); gw && id == gw->id())
            page = buildGroundwaterMarkerTab(m_detailHost);
        if (page)
            host->addWidget(wrapScroll(page, m_detailHost));
        return;
    }
    if (kind == ItemKind::Offer) {
        // An attribute not drawn yet: its name and how to add it; editors come with its row.
        auto *page = new QWidget(m_detailHost);
        auto *form = new QVBoxLayout(page);
        auto *name = new QLabel(current.data(Qt::DisplayRole).toString(), page);
        name->setObjectName("meshRowOfferName");
        name->setWordWrap(true);
        QFont font = name->font();
        font.setBold(true);
        name->setFont(font);
        form->addWidget(name);
        auto *hint = new QLabel(tr("Check the box to draw this attribute. It is drawn beside the "
                                   "rows already shown and gets its own style."),
                                page);
        hint->setObjectName("meshRowOfferHint");
        hint->setWordWrap(true);
        form->addWidget(hint);
        form->addStretch();
        host->addWidget(page);
        return;
    }
    auto *row = ISublayerHost::findSublayer(*m_layer, id);
    if (kind != ItemKind::Row || !row)
        return;
    auto *page = new QWidget(m_detailHost);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(buildRowHeader(row, page));
    auto *tabs = new QTabWidget(page);
    tabs->setObjectName("meshRowDisplayTabs");
    tabs->setDocumentMode(true);
    layout->addWidget(tabs, 1);
    host->addWidget(page);
    if (auto *cell = qobject_cast<MeshFillSublayer *>(row))
        buildCellTabs(cell, tabs);
    else if (auto *edge = qobject_cast<MeshEdgeSublayer *>(row))
        buildEdgeTabs(edge, tabs);
    else if (auto *vertex = qobject_cast<MeshNodeSublayer *>(row))
        buildVertexTabs(vertex, tabs);
    // The last shown display stays in front across rows and rebuilds.
    for (int i = 0; i < tabs->count(); ++i)
        if (tabs->widget(i)->objectName() == m_lastTab)
            tabs->setCurrentIndex(i);
    connect(tabs, &QTabWidget::currentChanged, page, [this, tabs](int i) {
        if (i >= 0)
            m_lastTab = tabs->widget(i)->objectName();
    });
}

QWidget *Swmm2DMeshStylePanel::buildRowHeader(ISublayer *row, QWidget *parent)
{
    auto *header = new QWidget(parent);
    auto *form = new QFormLayout(header);
    // The attribute this row draws. A row never changes attribute: other attributes are
    // checked in the list.
    auto *field =
        new QLabel(attributeLabel(domainOf(m_layer->sublayerGroup(row)), rowKey(row)), header);
    field->setObjectName("meshRowField");
    field->setWordWrap(true);
    field->setTextInteractionFlags(Qt::TextSelectableByMouse);
    QFont bold = field->font();
    bold.setBold(true);
    field->setFont(bold);
    form->addRow(field);
    auto *line = new QHBoxLayout;
    auto *show = bindVisible(new QCheckBox(tr("Show"), header), row);
    show->setObjectName("meshRowVisible");
    show->setAccessibleName(tr("Show mesh row"));
    line->addWidget(show);
    auto *opacity = new QDoubleSpinBox(header);
    opacity->setObjectName("meshRowOpacity");
    opacity->setAccessibleName(tr("Row opacity"));
    opacity->setRange(0, 100);
    opacity->setSuffix(tr(" %"));
    bindOpacity(opacity, row, 100);
    auto *opacityLabel = new QLabel(tr("&Opacity:"), header);
    opacityLabel->setBuddy(opacity);
    line->addSpacing(12);
    line->addWidget(opacityLabel);
    line->addWidget(opacity);
    line->addStretch();
    form->addRow(line);
    return header;
}

void Swmm2DMeshStylePanel::buildCellTabs(MeshFillSublayer *row, QTabWidget *tabs)
{
    QPointer<SWMM2DMeshLayer> layer = m_layer;
    auto *style = row->fillStyle();
    QPointer<MeshFillStyle> guarded = style;
    const QByteArray key = style->colorByAttributeKey();
    const bool byElevation = style->colorsByElevation();
    const bool categorical = style->colorsByCategory();
    // The row's data for the classification editors: per cell (the fill, flat bands), per cell
    // corner (smooth bands, contour lines: cell values averaged onto the vertices), or the bed
    // elevation per vertex.
    const SublayerSchemeBinding::SampleProvider cellSamples = [layer, key, byElevation] {
        if (!layer)
            return QVector<double>();
        return byElevation ? layer->elevationSamples() : layer->cellAttributeSamples(key);
    };
    const SublayerSchemeBinding::SampleProvider cornerSamples = [layer, key, byElevation] {
        if (!layer)
            return QVector<double>();
        return byElevation ? layer->elevationSamples() : layer->cellAttributeCornerSamples(key);
    };
    const SublayerSchemeBinding::RangeProvider range = [layer, key, byElevation] {
        if (!layer)
            return qMakePair(0.0, 0.0);
        if (byElevation)
            return qMakePair(layer->zMin(), layer->zMax());
        double lo = 0.0, hi = 0.0;
        return layer->cellAttributeRange(key, &lo, &hi) ? qMakePair(lo, hi) : qMakePair(0.0, 0.0);
    };

    // ── Fill: the cell fill ──────────────────────────────────────────────────
    auto *fill = new QWidget(tabs);
    auto *fillLayout = new QVBoxLayout(fill);
    auto *fillForm = new QFormLayout;
    fillLayout->addLayout(fillForm);
    auto *noData = bindColor(new ColorButton(fill), style, &MeshFillStyle::noDataColor,
                             &MeshFillStyle::setNoDataColor);
    noData->setObjectName("meshFillNoDataColor");
    noData->setAccessibleName(tr("No-data color"));
    noData->setToolTip(tr("Color for cells whose attribute is unset (no data)."));
    fillForm->addRow(tr("No-data color:"), noData);
    auto *strength =
        bindDouble(makeDSpin(fill, 0.0, 1.0, 0.05, 2, style->hillshadeStrength()), style,
                   &MeshFillStyle::hillshadeStrength, &MeshFillStyle::setHillshadeStrength);
    strength->setObjectName("meshFillHillshadeStrength");
    strength->setAccessibleName(tr("Hillshade strength"));
    strength->setToolTip(tr("How strongly the sun lighting (Layer ▸ Display) shades this fill; "
                            "0 = flat colors."));
    fillForm->addRow(tr("Hillshade stren&gth:"), strength);
    if (categorical) {
        auto *catEditor = new MeshCategoryClassEditor(row, style, &row->legendInputs(), fill);
        catEditor->setObjectName("meshFillCategoryEditor");
        fillLayout->addWidget(catEditor);
    } else {
        auto *fillEditor = makeClassEditor(style, cellSamples, range, /*continuous=*/true, fill);
        fillEditor->setObjectName("meshFillClassEditor");
        fillEditor->setOutsideRangeControlsVisible(true); // both fill renderers draw them
        fillLayout->addWidget(fillEditor);
    }
    fillLayout->addStretch();
    addDisplayTab(tabs, fill, "meshFillTab", tr("Fill"), tr("Show fill"), "meshFillShow", style,
                  &MeshFillStyle::fill, &MeshFillStyle::setFill, row);

    // ── Filled contours ──────────────────────────────────────────────────────
    auto *bands = new QWidget(tabs);
    auto *bandsLayout = new QVBoxLayout(bands);
    ContourBandStyle *band = style->bandStyle();
    QPointer<ContourBandStyle> guardedBand = band;
    if (!categorical) {
        // Bands classify the field into bands of their own; the Fill tab's classes color each
        // cell by its value. Bands are always classes.
        auto *bandEditor = new ClassificationEditor(
            new SublayerSchemeBinding(
                [guardedBand] {
                    auto scheme = guardedBand ? guardedBand->scheme() : ClassificationScheme();
                    scheme.setMode(ClassificationScheme::ClassMode::Classified);
                    return scheme;
                },
                [guardedBand](const ClassificationScheme &s) {
                    if (guardedBand)
                        guardedBand->setScheme(s);
                },
                [guardedBand, cellSamples, cornerSamples] {
                    return guardedBand && !guardedBand->smoothBands() ? cellSamples()
                                                                      : cornerSamples();
                },
                range, /*supportsContinuousMode=*/false, /*supportsRangeModes=*/false),
            /*ownBinding=*/true, bands);
        bandEditor->setObjectName("meshBandClassEditor");
        bandEditor->setOutsideRangeControlsVisible(true); // both band renderers draw them
        bandsLayout->addWidget(bandEditor);
        auto *smooth =
            bindCheck(new QCheckBox(tr("Interpolate band boundaries (marching triangles)"), bands),
                      band, &ContourBandStyle::smoothBands, &ContourBandStyle::setSmoothBands);
        smooth->setObjectName("meshBandSmooth");
        smooth->setAccessibleName(tr("Interpolate band boundaries"));
        smooth->setToolTip(tr("On: class boundaries are interpolated through cells (marching "
                              "triangles). Off: each cell is filled flat with its band color."));
        bandsLayout->addWidget(smooth);
    }
    bandsLayout->addStretch();
    addDisplayTab(tabs, bands, "meshFilledContoursTab", tr("Filled contours"),
                  tr("Show filled contours"), "meshFilledContoursShow", style,
                  &MeshFillStyle::filledContours, &MeshFillStyle::setFilledContours, row);
    const int bandsTab = tabs->count() - 1;

    // ── Contour lines ────────────────────────────────────────────────────────
    auto *lines = new QWidget(tabs);
    auto *linesLayout = new QVBoxLayout(lines);
    IsolineStyle *line = style->isolineStyle();
    QPointer<IsolineStyle> guardedLine = line;
    if (!categorical) {
        auto *levels = new QFormLayout;
        linesLayout->addLayout(levels);
        addIsolineLevelRows(levels, lines, line);
        auto *hint = new QLabel(tr("Level count: the classes below set the lines (lines = classes "
                                   "− 1). Fixed interval: lines at base + k × interval. The range "
                                   "applies to both; the line color is set below."),
                                lines);
        hint->setWordWrap(true);
        linesLayout->addWidget(hint);
        // The only editor of the contour scheme: method, classes, range and breaks. Lines use
        // the classes, not a continuous ramp: always classified.
        auto *contourEditor = new ClassificationEditor(
            new SublayerSchemeBinding(
                [guardedLine] {
                    auto scheme = guardedLine ? guardedLine->scheme() : ClassificationScheme();
                    scheme.setMode(ClassificationScheme::ClassMode::Classified);
                    return scheme;
                },
                [guardedLine](const ClassificationScheme &s) {
                    if (!guardedLine)
                        return;
                    auto scheme = s;
                    scheme.setMode(ClassificationScheme::ClassMode::Classified);
                    guardedLine->setScheme(scheme);
                },
                cornerSamples, range, /*supportsContinuousMode=*/false,
                /*supportsRangeModes=*/false),
            /*ownBinding=*/true, lines);
        contourEditor->setMaximumClassCount(256);
        contourEditor->setObjectName("meshContourClassEditor");
        linesLayout->addWidget(contourEditor);
        auto *stroke = new QFormLayout;
        linesLayout->addLayout(stroke);
        addIsolineLineRows(stroke, lines, line);
        addIsolineLabelRows(stroke, lines, line, tr("Label contours"), QString());
    }
    linesLayout->addStretch();
    addDisplayTab(tabs, lines, "meshContourLinesTab", tr("Contour lines"), tr("Show contour lines"),
                  "meshContourLinesShow", style, &MeshFillStyle::isolines,
                  &MeshFillStyle::setIsolines, row);
    const int linesTab = tabs->count() - 1;
    if (categorical) {
        const QString why = tr("A categorical attribute cannot be contoured.");
        for (int i : {bandsTab, linesTab}) {
            tabs->setTabEnabled(i, false);
            tabs->setTabToolTip(i, why);
        }
    }

    // ── Labels: the value at the cell center ─────────────────────────────────
    auto *labels = new QWidget(tabs);
    auto *labelsLayout = new QVBoxLayout(labels);
    auto *labelForm = new QFormLayout;
    labelsLayout->addLayout(labelForm);
    auto *decimals = bindInt(makeSpin(labels, 0, 6, style->labelDecimals()), style,
                             &MeshFillStyle::labelDecimals, &MeshFillStyle::setLabelDecimals);
    decimals->setObjectName("meshFillLabelDecimals");
    decimals->setAccessibleName(tr("Label decimals"));
    labelForm->addRow(tr("&Decimals:"), decimals);
    auto *fontPt = bindInt(makeSpin(labels, 6, 24, style->labelFontPt()), style,
                           &MeshFillStyle::labelFontPt, &MeshFillStyle::setLabelFontPt);
    fontPt->setObjectName("meshFillLabelFontPt");
    fontPt->setAccessibleName(tr("Label font size"));
    fontPt->setSuffix(tr(" pt"));
    labelForm->addRow(tr("&Font size:"), fontPt);
    auto *labelColor = bindColor(new ColorButton(labels), style, &MeshFillStyle::labelColor,
                                 &MeshFillStyle::setLabelColor);
    labelColor->setObjectName("meshFillLabelColor");
    labelColor->setAccessibleName(tr("Label color"));
    labelForm->addRow(tr("Colo&r:"), labelColor);
    auto *halo = bindCheck(new QCheckBox(tr("&Halo"), labels), style, &MeshFillStyle::labelHalo,
                           &MeshFillStyle::setLabelHalo);
    halo->setObjectName("meshFillLabelHalo");
    halo->setAccessibleName(tr("Label halo"));
    halo->setToolTip(tr("Light outline behind the text so it stays readable on any fill."));
    labelForm->addRow(QString(), halo);
    auto *labelsHint = new QLabel(tr("The attribute's value (or category name) at the center of "
                                     "every cell large enough to hold it; hidden when zoomed far "
                                     "out."),
                                  labels);
    labelsHint->setWordWrap(true);
    labelsLayout->addWidget(labelsHint);
    labelsLayout->addStretch();
    addDisplayTab(tabs, labels, "meshLabelsTab", tr("Labels"), tr("Show cell value labels"),
                  "meshFillShowLabels", style, &MeshFillStyle::showLabels,
                  &MeshFillStyle::setShowLabels, row);
    const auto applyLabelsEnabled = [guarded, decimals, fontPt, labelColor, halo] {
        const bool on = guarded && guarded->showLabels();
        decimals->setEnabled(on);
        fontPt->setEnabled(on);
        labelColor->setEnabled(on);
        halo->setEnabled(on);
    };
    applyLabelsEnabled();
    connect(style, &SublayerStyle::styleChanged, labels, applyLabelsEnabled);
}

void Swmm2DMeshStylePanel::buildEdgeTabs(MeshEdgeSublayer *row, QTabWidget *tabs)
{
    QPointer<SWMM2DMeshLayer> layer = m_layer;
    auto *style = row->edgeStyle();
    QPointer<MeshEdgeStyle> guarded = style;
    const QByteArray key = style->colorByAttributeKey();
    const bool keyed = style->colorsByAttribute();

    // ── Symbology ────────────────────────────────────────────────────────────
    auto *page = new QWidget(tabs);
    auto *lay = new QVBoxLayout(page);
    auto *symBox = new QGroupBox(
        keyed ? tr("Color by %1").arg(attributeLabel(MeshDomain::Edge, key)) : tr("Symbology"),
        page);
    auto *symForm = new QFormLayout(symBox);
    if (keyed) {
        auto *noData = bindColor(new ColorButton(symBox), style, &MeshEdgeStyle::noDataColor,
                                 &MeshEdgeStyle::setNoDataColor);
        noData->setObjectName("meshEdgeNoDataColor");
        noData->setAccessibleName(tr("No-data color"));
        noData->setToolTip(tr("Color for edges whose attribute is unset (no data)."));
        symForm->addRow(tr("No-data color:"), noData);
    } else {
        auto *color = bindColor(new ColorButton(symBox), style, &MeshEdgeStyle::color,
                                &MeshEdgeStyle::setColor);
        color->setObjectName("meshEdgeColor");
        color->setAccessibleName(tr("Edge color"));
        symForm->addRow(tr("Color:"), color);
    }
    auto *width = bindDouble(makeDSpin(symBox, 0.1, 20.0, 0.05, 2, style->lineWidthPx(), tr(" px")),
                             style, &MeshEdgeStyle::lineWidthPx, &MeshEdgeStyle::setLineWidthPx);
    width->setObjectName("meshEdgeWidth");
    width->setAccessibleName(tr("Edge width"));
    width->setToolTip(tr("Width of every edge, and of edges without a width attribute value."));
    symForm->addRow(tr("Width:"), width);
    auto *dash = bindDash(new DashStyleCombo(symBox), style, &MeshEdgeStyle::dashPattern,
                          &MeshEdgeStyle::setDashPattern);
    dash->setObjectName("meshEdgeDash");
    dash->setMinimumWidth(kComboMinWidthPx);
    dash->setAccessibleName(tr("Edge stroke style"));
    symForm->addRow(tr("Stro&ke style:"), dash);
    lay->addWidget(symBox);
    if (keyed) {
        if (style->colorsByCategory()) {
            auto *catEditor = new MeshCategoryClassEditor(row, style, &row->legendInputs(), page);
            catEditor->setObjectName("meshEdgeCategoryEditor");
            lay->addWidget(catEditor);
        } else {
            auto *editor = makeClassEditor(
                style,
                [layer, key] {
                    return layer ? layer->edgeAttributeSamples(key) : QVector<double>();
                },
                [layer, key] {
                    double lo = 0.0, hi = 0.0;
                    return layer && layer->edgeAttributeRange(key, &lo, &hi) ? qMakePair(lo, hi)
                                                                             : qMakePair(0.0, 0.0);
                },
                /*continuous=*/true, page);
            editor->setObjectName("meshEdgeClassEditor");
            editor->setOutsideRangeControlsVisible(true);
            lay->addWidget(editor);
        }
    }
    // Width by a numeric edge attribute, between the thinnest and the widest width.
    auto *widthBox = new QGroupBox(tr("Width by attribute"), page);
    auto *widthForm = new QFormLayout(widthBox);
    auto *widthBy =
        bindKeyCombo(numericAttributeCombo(widthBox, MeshDomain::Edge), style,
                     &MeshEdgeStyle::widthByAttribute, &MeshEdgeStyle::setWidthByAttribute);
    widthBy->setObjectName("meshEdgeWidthBy");
    widthBy->setAccessibleName(tr("Width by attribute"));
    widthForm->addRow(tr("&Attribute:"), widthBy);
    auto *widthMin =
        bindDouble(makeDSpin(widthBox, 0.1, 20.0, 0.25, 2, style->widthMinPx(), tr(" px")), style,
                   &MeshEdgeStyle::widthMinPx, &MeshEdgeStyle::setWidthMinPx);
    widthMin->setObjectName("meshEdgeWidthMin");
    widthMin->setAccessibleName(tr("Thinnest edge width"));
    widthForm->addRow(tr("Thinnest:"), widthMin);
    auto *widthMax =
        bindDouble(makeDSpin(widthBox, 0.1, 20.0, 0.25, 2, style->widthMaxPx(), tr(" px")), style,
                   &MeshEdgeStyle::widthMaxPx, &MeshEdgeStyle::setWidthMaxPx);
    widthMax->setObjectName("meshEdgeWidthMax");
    widthMax->setAccessibleName(tr("Widest edge width"));
    widthForm->addRow(tr("Widest:"), widthMax);
    lay->addWidget(widthBox);
    const auto applyWidthBy = [guarded, widthMin, widthMax] {
        const bool on = guarded && !guarded->widthByAttributeKey().isEmpty();
        widthMin->setEnabled(on);
        widthMax->setEnabled(on);
    };
    applyWidthBy();
    connect(style, &SublayerStyle::styleChanged, widthBox, applyWidthBy);
    if (!keyed) {
        auto *note = new QLabel(tr("While Boundary Conditions is shown, edges on the mesh "
                                   "boundary take its colors (walls its Wall color); every other "
                                   "edge uses these colors."),
                                page);
        note->setWordWrap(true);
        lay->addWidget(note);
    }
    lay->addStretch();
    auto *scroll = wrapScroll(page, tabs);
    scroll->setObjectName("meshEdgeSymbologyTab");
    tabs->addTab(scroll, tr("Symbology"));

    // ── Slope emphasis: the uniform row's legacy look ─────────────────────────
    if (!keyed) {
        auto *slope = new QWidget(tabs);
        auto *slopeLayout = new QVBoxLayout(slope);
        auto *slopeForm = new QFormLayout;
        slopeLayout->addLayout(slopeForm);
        auto *useSlope =
            bindCheck(new QCheckBox(tr("Widen steep edges"), slope), style,
                      &MeshEdgeStyle::useSlopeDrivenWidth, &MeshEdgeStyle::setUseSlopeDrivenWidth);
        useSlope->setObjectName("meshEdgeUseSlope");
        useSlope->setAccessibleName(useSlope->text());
        slopeForm->addRow(QString(), useSlope);
        auto *slopeBreak =
            bindDouble(makeDSpin(slope, 0.0, 1.0, 0.05, 2, style->slopeBreak()), style,
                       &MeshEdgeStyle::slopeBreak, &MeshEdgeStyle::setSlopeBreak);
        slopeBreak->setObjectName("meshEdgeSlopeBreak");
        slopeBreak->setAccessibleName(tr("Slope break"));
        slopeBreak->setToolTip(tr("Fraction of the maximum slope above which edges use the wide "
                                  "width/color."));
        slopeForm->addRow(tr("Slope brea&k:"), slopeBreak);
        auto *wideWidth =
            bindDouble(makeDSpin(slope, 0.1, 20.0, 0.05, 2, style->wideWidthPx(), tr(" px")), style,
                       &MeshEdgeStyle::wideWidthPx, &MeshEdgeStyle::setWideWidthPx);
        wideWidth->setObjectName("meshEdgeWideWidth");
        wideWidth->setAccessibleName(tr("Wide edge width"));
        slopeForm->addRow(tr("Wide width:"), wideWidth);
        auto *wideColor = bindColor(new ColorButton(slope), style, &MeshEdgeStyle::wideColor,
                                    &MeshEdgeStyle::setWideColor);
        wideColor->setObjectName("meshEdgeWideColor");
        wideColor->setAccessibleName(tr("Wide edge color"));
        slopeForm->addRow(tr("Wide color:"), wideColor);
        auto *note = new QLabel(tr("Slope emphasis applies while Width by attribute is None; a "
                                   "width attribute draws every edge at its own width instead."),
                                slope);
        note->setWordWrap(true);
        slopeLayout->addWidget(note);
        slopeLayout->addStretch();
        auto *slopeScroll = wrapScroll(slope, tabs);
        slopeScroll->setObjectName("meshEdgeSlopeTab");
        tabs->addTab(slopeScroll, tr("Slope emphasis"));
    }
}

void Swmm2DMeshStylePanel::buildVertexTabs(MeshNodeSublayer *row, QTabWidget *tabs)
{
    QPointer<SWMM2DMeshLayer> layer = m_layer;
    auto *style = row->nodeStyle();
    QPointer<MeshNodeStyle> guarded = style;
    const QByteArray key = style->colorByAttributeKey();
    const bool keyed = style->colorsByAttribute();

    auto *page = new QWidget(tabs);
    auto *lay = new QVBoxLayout(page);
    auto *symBox = new QGroupBox(
        keyed ? tr("Color by %1").arg(attributeLabel(MeshDomain::Vertex, key)) : tr("Symbology"),
        page);
    auto *symForm = new QFormLayout(symBox);
    if (keyed) {
        auto *noData = bindColor(new ColorButton(symBox), style, &MeshNodeStyle::noDataColor,
                                 &MeshNodeStyle::setNoDataColor);
        noData->setObjectName("meshVertexNoDataColor");
        noData->setAccessibleName(tr("No-data color"));
        noData->setToolTip(tr("Color for vertices whose attribute is unset (no data)."));
        symForm->addRow(tr("No-data color:"), noData);
    } else {
        auto *color = bindColor(new ColorButton(symBox), style, &MeshNodeStyle::color,
                                &MeshNodeStyle::setColor);
        color->setObjectName("meshVertexColor");
        color->setAccessibleName(tr("Marker color"));
        symForm->addRow(tr("Color:"), color);
    }
    auto *size = bindDouble(makeDSpin(symBox, 0.5, 20.0, 0.5, 1, style->markerSizePx(), tr(" px")),
                            style, &MeshNodeStyle::markerSizePx, &MeshNodeStyle::setMarkerSizePx);
    size->setObjectName("meshVertexSize");
    size->setAccessibleName(tr("Marker size"));
    size->setToolTip(tr("Size of every marker, and of vertices without a size attribute value."));
    symForm->addRow(tr("Marker size:"), size);
    auto *shape = new QComboBox(symBox);
    shape->addItem(tr("Circle"), int(MeshNodeStyle::Circle));
    shape->addItem(tr("Square"), int(MeshNodeStyle::Square));
    shape->addItem(tr("Triangle"), int(MeshNodeStyle::Triangle));
    shape->addItem(tr("Diamond"), int(MeshNodeStyle::Diamond));
    shape->setMinimumWidth(kComboMinWidthPx);
    bindCombo(shape, style, &MeshNodeStyle::shape, &MeshNodeStyle::setShape);
    shape->setObjectName("meshVertexShape");
    shape->setAccessibleName(tr("Marker shape"));
    symForm->addRow(tr("S&hape:"), shape);
    auto *outlineColor = bindColor(new ColorButton(symBox), style, &MeshNodeStyle::outlineColor,
                                   &MeshNodeStyle::setOutlineColor);
    outlineColor->setObjectName("meshVertexOutlineColor");
    outlineColor->setAccessibleName(tr("Outline color"));
    symForm->addRow(tr("Outline color:"), outlineColor);
    auto *outlineWidth =
        bindDouble(makeDSpin(symBox, 0.0, 5.0, 0.25, 2, style->outlineWidthPx(), tr(" px")), style,
                   &MeshNodeStyle::outlineWidthPx, &MeshNodeStyle::setOutlineWidthPx);
    outlineWidth->setObjectName("meshVertexOutlineWidth");
    outlineWidth->setAccessibleName(tr("Outline width"));
    symForm->addRow(tr("Outline width:"), outlineWidth);
    lay->addWidget(symBox);
    if (keyed) {
        if (style->colorsByCategory()) {
            auto *catEditor = new MeshCategoryClassEditor(row, style, &row->legendInputs(), page);
            catEditor->setObjectName("meshVertexCategoryEditor");
            lay->addWidget(catEditor);
        } else {
            auto *editor = makeClassEditor(
                style,
                [layer, key] {
                    return layer ? layer->vertexAttributeSamples(key) : QVector<double>();
                },
                [layer, key] {
                    double lo = 0.0, hi = 0.0;
                    return layer && layer->vertexAttributeRange(key, &lo, &hi)
                               ? qMakePair(lo, hi)
                               : qMakePair(0.0, 0.0);
                },
                /*continuous=*/true, page);
            editor->setObjectName("meshVertexClassEditor");
            editor->setOutsideRangeControlsVisible(true);
            lay->addWidget(editor);
        }
    }
    // Size by a numeric vertex attribute, between the smallest and the largest marker.
    auto *sizeBox = new QGroupBox(tr("Size by attribute"), page);
    auto *sizeForm = new QFormLayout(sizeBox);
    auto *sizeBy =
        bindKeyCombo(numericAttributeCombo(sizeBox, MeshDomain::Vertex), style,
                     &MeshNodeStyle::sizeByAttribute, &MeshNodeStyle::setSizeByAttribute);
    sizeBy->setObjectName("meshVertexSizeBy");
    sizeBy->setAccessibleName(tr("Size by attribute"));
    sizeForm->addRow(tr("&Attribute:"), sizeBy);
    auto *sizeMin = bindDouble(makeDSpin(sizeBox, 0.5, 50.0, 0.5, 1, style->sizeMinPx(), tr(" px")),
                               style, &MeshNodeStyle::sizeMinPx, &MeshNodeStyle::setSizeMinPx);
    sizeMin->setObjectName("meshVertexSizeMin");
    sizeMin->setAccessibleName(tr("Smallest marker"));
    sizeForm->addRow(tr("Smallest:"), sizeMin);
    auto *sizeMax = bindDouble(makeDSpin(sizeBox, 0.5, 50.0, 0.5, 1, style->sizeMaxPx(), tr(" px")),
                               style, &MeshNodeStyle::sizeMaxPx, &MeshNodeStyle::setSizeMaxPx);
    sizeMax->setObjectName("meshVertexSizeMax");
    sizeMax->setAccessibleName(tr("Largest marker"));
    sizeForm->addRow(tr("Largest:"), sizeMax);
    lay->addWidget(sizeBox);
    const auto applySizeBy = [guarded, sizeMin, sizeMax] {
        const bool on = guarded && !guarded->sizeByAttributeKey().isEmpty();
        sizeMin->setEnabled(on);
        sizeMax->setEnabled(on);
    };
    applySizeBy();
    connect(style, &SublayerStyle::styleChanged, sizeBox, applySizeBy);
    lay->addStretch();
    auto *scroll = wrapScroll(page, tabs);
    scroll->setObjectName("meshVertexSymbologyTab");
    tabs->addTab(scroll, tr("Symbology"));
}

// ─── Layer display: sun lighting + zoom thresholds ──────────────────────────

QWidget *Swmm2DMeshStylePanel::buildDisplayPage(QWidget *parent)
{
    auto *page = new QWidget(parent);
    page->setObjectName("meshDisplayPage");
    auto *lay = new QVBoxLayout(page);
    auto *L = m_layer.data();

    // The sun parameters live on the LAYER's Q_PROPERTYs (the renderer reads them there; each
    // cell row's hillshadeStrength scales them) — snapshot/undo coverage comes from the
    // "mesh.layer" style subject.
    auto *hsBox = new QGroupBox(tr("Hillshade (sun lighting)"), page);
    auto *hsLay = new QHBoxLayout(hsBox);
    auto *hsForm = new QFormLayout;

    auto *sunThumb = new SunPositionThumb(hsBox);
    sunThumb->setAzimuth(L->hillshadeAzimuth());
    sunThumb->setAltitude(L->hillshadeAltitude());

    auto *azRow = new QWidget(hsBox);
    auto *azLay = new QHBoxLayout(azRow);
    azLay->setContentsMargins(0, 0, 0, 0);
    auto *azimuth = makeDSpin(azRow, 0.0, 360.0, 5.0, 1, L->hillshadeAzimuth(), tr("°"));
    azimuth->setObjectName("meshSunAzimuth");
    azimuth->setAccessibleName(tr("Sun azimuth"));
    azimuth->setWrapping(true);
    auto *azSlider = new QSlider(Qt::Horizontal, azRow);
    azSlider->setRange(0, 360);
    azSlider->setValue(int(std::lround(L->hillshadeAzimuth())));
    azLay->addWidget(azSlider, 1);
    azLay->addWidget(azimuth);
    hsForm->addRow(tr("A&zimuth (light from):"), azRow);

    auto *altRow = new QWidget(hsBox);
    auto *altLay = new QHBoxLayout(altRow);
    altLay->setContentsMargins(0, 0, 0, 0);
    auto *altitude = makeDSpin(altRow, 0.0, 90.0, 5.0, 1, L->hillshadeAltitude(), tr("°"));
    altitude->setObjectName("meshSunAltitude");
    altitude->setAccessibleName(tr("Sun altitude"));
    auto *altSlider = new QSlider(Qt::Horizontal, altRow);
    altSlider->setRange(0, 90);
    altSlider->setValue(int(std::lround(L->hillshadeAltitude())));
    altLay->addWidget(altSlider, 1);
    altLay->addWidget(altitude);
    hsForm->addRow(tr("A&ltitude (sun angle):"), altRow);

    auto *zExag = makeDSpin(hsBox, 0.1, 100.0, 0.5, 2, L->hillshadeZExag(), tr(" ×"));
    zExag->setObjectName("meshSunZExag");
    zExag->setAccessibleName(tr("Vertical exaggeration"));
    hsForm->addRow(tr("&Vertical exaggeration:"), zExag);

    auto *minLit = makeDSpin(hsBox, 0.0, 1.0, 0.05, 2, L->hillshadeMinLit());
    minLit->setObjectName("meshSunMinLit");
    minLit->setAccessibleName(tr("Shadow floor"));
    minLit->setToolTip(tr("Minimum lit value so deep shadows don't go fully black."));
    hsForm->addRow(tr("Sha&dow floor:"), minLit);

    hsLay->addLayout(hsForm, 2);
    hsLay->addWidget(sunThumb, 1);
    lay->addWidget(hsBox);

    const auto pushAz = [L, azSlider, sunThumb](double v) {
        L->setHillshadeAzimuth(v);
        QSignalBlocker bs(azSlider);
        azSlider->setValue(int(std::lround(v)));
        sunThumb->setAzimuth(v);
    };
    connect(azimuth, qOverload<double>(&QDoubleSpinBox::valueChanged), this, pushAz);
    connect(azSlider, &QSlider::valueChanged, this, [azimuth, pushAz](int v) {
        QSignalBlocker bs(azimuth);
        azimuth->setValue(double(v));
        pushAz(double(v));
    });
    const auto pushAlt = [L, altSlider, sunThumb](double v) {
        L->setHillshadeAltitude(v);
        QSignalBlocker bs(altSlider);
        altSlider->setValue(int(std::lround(v)));
        sunThumb->setAltitude(v);
    };
    connect(altitude, qOverload<double>(&QDoubleSpinBox::valueChanged), this, pushAlt);
    connect(altSlider, &QSlider::valueChanged, this, [altitude, pushAlt](int v) {
        QSignalBlocker bs(altitude);
        altitude->setValue(double(v));
        pushAlt(double(v));
    });
    connect(zExag, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
            [L](double v) { L->setHillshadeZExag(v); });
    connect(minLit, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
            [L](double v) { L->setHillshadeMinLit(v); });

    auto *zoomBox = new QGroupBox(tr("Zoom thresholds"), page);
    auto *zoomForm = new QFormLayout(zoomBox);
    auto *edgeZoom = makeDSpin(zoomBox, 0.0, 40.0, 0.5, 1, L->edgeZoomMinCellPx(), tr(" px/cell"));
    edgeZoom->setObjectName("meshEdgeZoom");
    edgeZoom->setAccessibleName(tr("Show edges at"));
    edgeZoom->setToolTip(tr("Show the edge rows once mesh cells project at least this many "
                            "pixels across. 0 = always show when enabled."));
    zoomForm->addRow(tr("S&how edges at:"), edgeZoom);
    auto *vertexZoom =
        makeDSpin(zoomBox, 0.0, 40.0, 0.5, 1, L->vertexZoomMinCellPx(), tr(" px/cell"));
    vertexZoom->setObjectName("meshVertexZoom");
    vertexZoom->setAccessibleName(tr("Show vertices at"));
    vertexZoom->setToolTip(tr("Show the vertex rows and the coupled markers once mesh cells "
                              "project at least this many pixels across. 0 = always show when "
                              "enabled."));
    zoomForm->addRow(tr("Sh&ow vertices at:"), vertexZoom);
    lay->addWidget(zoomBox);
    connect(edgeZoom, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
            [L](double v) { L->setEdgeZoomMinCellPx(v); });
    connect(vertexZoom, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
            [L](double v) { L->setVertexZoomMinCellPx(v); });

    auto *note = new QLabel(tr("Sun lighting shades every cell row by its own Hillshade strength "
                               "(Fill tab). The boundary ring stays visible at every zoom level."),
                            page);
    note->setWordWrap(true);
    lay->addWidget(note);
    lay->addStretch();
    return page;
}

// ─── Boundary conditions ────────────────────────────────────────────────────

QWidget *Swmm2DMeshStylePanel::buildBcTab(QWidget *parent)
{
    auto *page = new QWidget(parent);
    auto *lay = new QVBoxLayout(page);

    auto *sub = m_layer->meshBcSublayer();
    MeshBcStyle *st = sub ? sub->bcStyle() : nullptr;

    lay->addWidget(passHeader(page, sub, tr("Show boundary-condition indicators")));

    if (st && sub) {
        auto *grid = new QGroupBox(tr("Per-type styling"), page);
        auto *gl = new QGridLayout(grid);
        gl->addWidget(new QLabel(tr("Type"), grid), 0, 0);
        gl->addWidget(new QLabel(tr("Color"), grid), 0, 1);
        gl->addWidget(new QLabel(tr("Width"), grid), 0, 2);

        const QSet<int> present = sub->bcTypesPresent();
        for (int t = 0; t < MeshBcStyle::kBcTypeCount; ++t) {
            const int row = t + 1;

            QString label = mesh::MeshBCTypes::label(mesh::MeshBCTypes::Type(t));
            if (t == 0)
                label = tr("%1 (boundary edges)").arg(label);
            auto *vis = new QCheckBox(label, grid);
            vis->setChecked(st->bcTypeVisible(t));
            if (t == 0)
                vis->setToolTip(tr("Draws wall edges on the mesh boundary in the Wall color "
                                   "while this sublayer is shown; interior edges keep the "
                                   "edge rows' colors."));
            // Types not present in the mesh stay editable but are grayed so
            // the user can see which rows currently draw nothing.
            if (!present.contains(t))
                vis->setText(vis->text() + tr(" (none in mesh)"));
            gl->addWidget(vis, row, 0);

            auto *color = new ColorButton(grid);
            color->setAccessibleName(tr("%1 boundary color").arg(label));
            color->setShowAlpha(true);
            color->setColor(st->bcColorForType(t));
            gl->addWidget(color, row, 1);

            QDoubleSpinBox *width = nullptr;
            if (t > 0) {
                width = makeDSpin(grid, 0.1, 20.0, 0.2, 2, st->bcWidthForType(t), tr(" px"));
                gl->addWidget(width, row, 2);
            } else {
                // Wall edges ARE the wireframe — width comes from the first edge row.
                gl->addWidget(new QLabel(tr("(wireframe width)"), grid), row, 2);
            }

            // setCustomized: a direct panel edit locks this layer's BC style
            // against live re-seeding from the Preferences defaults.
            connect(vis, &QCheckBox::toggled, this, [st, t](bool on) {
                st->setCustomized(true);
                st->setBcTypeVisible(t, on);
            });
            connect(color, &ColorButton::colorChanged, this, [st, t](const QColor &c) {
                st->setCustomized(true);
                st->setBcColor(t, c);
            });
            if (width)
                connect(width, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
                        [st, t](double v) {
                            st->setCustomized(true);
                            st->setBcWidth(t, v);
                        });
        }
        gl->setColumnStretch(0, 1);
        lay->addWidget(grid);

        auto *note = new QLabel(tr("The boundary ring stays visible at every zoom level; the "
                                   "interior wireframe follows the edge zoom threshold (Layer ▸ "
                                   "Display)."),
                                page);
        note->setWordWrap(true);
        lay->addWidget(note);
    }
    lay->addStretch();
    return page;
}

// ─── Coupled nodes ──────────────────────────────────────────────────────────

QWidget *Swmm2DMeshStylePanel::buildCoupledNodeTab(QWidget *parent)
{
    auto *page = new QWidget(parent);
    auto *lay = new QVBoxLayout(page);

    auto *sub = m_layer->coupledNodeSublayer();
    CoupledNodeStyle *st = sub ? sub->coupledStyle() : nullptr;

    lay->addWidget(passHeader(page, sub, tr("Show SWMM-coupled vertices")));

    if (st) {
        auto *symBox = new QGroupBox(tr("Symbology"), page);
        auto *symForm = new QFormLayout(symBox);

        auto *color = new ColorButton(symBox);
        color->setAccessibleName(tr("Coupled vertex color"));
        color->setShowAlpha(true);
        color->setColor(st->color());
        symForm->addRow(tr("Color:"), color);

        auto *size = makeDSpin(symBox, 0.5, 40.0, 0.5, 1, st->markerSizePx(), tr(" px"));
        size->setAccessibleName(tr("Coupled marker size"));
        symForm->addRow(tr("Marker size:"), size);

        auto *blownColor = new ColorButton(symBox);
        blownColor->setObjectName(QStringLiteral("blownOutColorButton"));
        blownColor->setAccessibleName(tr("Blown-out lid color"));
        blownColor->setShowAlpha(true);
        blownColor->setColor(st->blownOutColor());
        symForm->addRow(tr("Blown-out lid color:"), blownColor);

        auto *blownSize = makeDSpin(symBox, 0.5, 40.0, 0.5, 1, st->blownOutSizePx(), tr(" px"));
        blownSize->setObjectName(QStringLiteral("blownOutSizeSpin"));
        blownSize->setAccessibleName(tr("Blown-out lid marker size"));
        symForm->addRow(tr("Blown-out lid size:"), blownSize);
        lay->addWidget(symBox);

        auto *note = new QLabel(tr("Marks 2D mesh vertices coupled to 1D SWMM nodes "
                                   "([2D_VERTEX_NODE_MAP]). Markers appear at the vertex zoom "
                                   "threshold and take the first vertex row's shape. A node "
                                   "whose sealed lid has blown out (a coupled node with a "
                                   "surcharge depth) is marked at every zoom in the blown-out "
                                   "color, live during a run and from the 2D results file."),
                                page);
        note->setWordWrap(true);
        lay->addWidget(note);

        connect(color, &ColorButton::colorChanged, this,
                [st](const QColor &c) { st->setColor(c); });
        connect(size, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
                [st](double v) { st->setMarkerSizePx(v); });
        connect(blownColor, &ColorButton::colorChanged, this,
                [st](const QColor &c) { st->setBlownOutColor(c); });
        connect(blownSize, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
                [st](double v) { st->setBlownOutSizePx(v); });
    }
    lay->addStretch();
    return page;
}

QWidget *
Swmm2DMeshStylePanel::buildCoupledCellTab(QWidget *parent,
                                          OpenSWMM::Render::CoupledCellSublayer *sub)
{
    auto *page = new QWidget(parent);
    auto *lay = new QVBoxLayout(page);
    const bool roofs = sub == m_layer->roofCellSublayer();
    lay->addWidget(passHeader(page, sub,
                              roofs ? tr("Show cells that receive roof runoff")
                                    : tr("Show cells coupled to 1D nodes")));
    if (auto *st = sub ? sub->coupledStyle() : nullptr) {
        auto *box = new QGroupBox(tr("Symbology"), page);
        auto *form = new QFormLayout(box);
        auto *fill = new ColorButton(box);
        fill->setAccessibleName(tr("Coupled cell fill color"));
        fill->setShowAlpha(true);
        fill->setColor(st->fillColor());
        form->addRow(tr("Fill color:"), fill);
        auto *outline = new ColorButton(box);
        outline->setAccessibleName(tr("Coupled cell outline color"));
        outline->setShowAlpha(true);
        outline->setColor(st->outlineColor());
        form->addRow(tr("Outline color:"), outline);
        auto *width = makeDSpin(box, 0.5, 10.0, 0.5, 1, st->outlineWidthPx(), tr(" px"));
        width->setAccessibleName(tr("Coupled cell outline width"));
        form->addRow(tr("Outline width:"), width);
        connect(fill, &ColorButton::colorChanged, st,
                &OpenSWMM::Render::CoupledCellStyle::setFillColor);
        connect(outline, &ColorButton::colorChanged, st,
                &OpenSWMM::Render::CoupledCellStyle::setOutlineColor);
        connect(width, qOverload<double>(&QDoubleSpinBox::valueChanged), st,
                &OpenSWMM::Render::CoupledCellStyle::setOutlineWidthPx);
        lay->addWidget(box);
    }
    auto *note = new QLabel(roofs ? tr("Highlights the cells that receive runoff straight from "
                                       "subcatchments whose outlet is 2D mesh cells. Select a "
                                       "cell to see their names in Properties.")
                                  : tr("Highlights cells with a direct 1D node coupling. Several nodes "
                               "can share a cell. Select a cell and expand Coupled 1D nodes in "
                               "Properties to inspect them. These footprints remain visible "
                               "when mesh edges and vertices are hidden."),
                            page);
    note->setWordWrap(true);
    lay->addWidget(note);
    lay->addStretch();
    return page;
}

// ─── Groundwater markers (R7) ───────────────────────────────────────────────

QWidget *Swmm2DMeshStylePanel::buildGroundwaterMarkerTab(QWidget *parent)
{
    auto *page = new QWidget(parent);
    auto *lay = new QVBoxLayout(page);

    auto *sub = m_layer->groundwaterMarkerSublayer();
    GroundwaterMarkerStyle *st = sub ? sub->markerStyle() : nullptr;

    lay->addWidget(passHeader(page, sub, tr("Show groundwater markers")));

    if (st) {
        auto *symBox = new QGroupBox(tr("Symbology"), page);
        auto *symForm = new QFormLayout(symBox);
        const auto colorRow = [&](const QString &label, const QColor &value,
                                  void (GroundwaterMarkerStyle::*setter)(const QColor &)) {
            auto *button = new ColorButton(symBox);
            button->setAccessibleName(label);
            button->setShowAlpha(true);
            button->setColor(value);
            symForm->addRow(label, button);
            connect(button, &ColorButton::colorChanged, this,
                    [st, setter](const QColor &c) { (st->*setter)(c); });
        };
        colorRow(tr("Source (square):"), st->sourceColor(),
                 &GroundwaterMarkerStyle::setSourceColor);
        colorRow(tr("Node bed (diamond):"), st->bedColor(), &GroundwaterMarkerStyle::setBedColor);
        colorRow(tr("Node bed, exchange off:"), st->noExchangeColor(),
                 &GroundwaterMarkerStyle::setNoExchangeColor);
        auto *size = makeDSpin(symBox, 2.0, 40.0, 0.5, 1, st->markerSizePx(), tr(" px"));
        size->setAccessibleName(tr("Groundwater marker size"));
        symForm->addRow(tr("Marker size:"), size);
        connect(size, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
                [st](double v) { st->setMarkerSizePx(v); });
        lay->addWidget(symBox);

        auto *note = new QLabel(tr("Marks [GW_SOURCES] rows placed by XY (at their "
                                   "coordinates) or by CELL (at the cell center), and "
                                   "[2D_AQUIFER_NODE] beds at their node; beds authored with "
                                   "EXCHANGE NO use the exchange-off color. Sources scoped to "
                                   "all cells or a tag have no single location and are not "
                                   "drawn."),
                                page);
        note->setWordWrap(true);
        lay->addWidget(note);
    }
    lay->addStretch();
    return page;
}

} // namespace openswmmvis::ui
