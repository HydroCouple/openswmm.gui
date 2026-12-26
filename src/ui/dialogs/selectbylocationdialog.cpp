/**
 * @file      selectbylocationdialog.cpp
 * @brief     The Select by Location dialog.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/dialogs/selectbylocationdialog.h"

#include "layers/gisvectorlayer.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmmmodellayer.h"
#include "map/imapsurface.h"
#include "map/mapsurfacenotifier.h"
#include "map/spatialreferencesystem.h"
#include "mesh/meshobjectref.h"
#include "selection/selectionmanager.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QProgressBar>
#include <QPushButton>
#include <QShowEvent>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

namespace openswmmvis::ui
{

namespace
{

constexpr int kKindRole = Qt::UserRole;        ///< int(TargetKind) / int(SourceKind)
constexpr int kLayerIdRole = Qt::UserRole + 1; ///< layerId

using Kind = selection::SelectByLocationQuery::TargetKind;
using SourceKind = selection::SelectByLocationQuery::SourceKind;
using Predicate = selection::SelectByLocationQuery::Predicate;

QString kindLabel(Kind kind)
{
    switch (kind) {
    case Kind::Nodes:
        return SelectByLocationDialog::tr("nodes");
    case Kind::Links:
        return SelectByLocationDialog::tr("links");
    case Kind::Subcatchments:
        return SelectByLocationDialog::tr("subcatchments");
    case Kind::RainGages:
        return SelectByLocationDialog::tr("rain gages");
    case Kind::MeshCells:
        return SelectByLocationDialog::tr("mesh cells");
    case Kind::MeshVertices:
        return SelectByLocationDialog::tr("mesh vertices");
    case Kind::MeshEdges:
        return SelectByLocationDialog::tr("mesh edges");
    case Kind::Features:
        return SelectByLocationDialog::tr("features");
    }
    return {};
}

} // namespace

SelectByLocationDialog::SelectByLocationDialog(IMapSurface *canvas, SelectionManager *selection,
                                               SWMMModelLayer *model, QWidget *parent)
    : QDialog(parent), m_canvas(canvas), m_selection(selection), m_model(model)
{
    setObjectName(QStringLiteral("selectByLocationDialog"));
    setWindowTitle(tr("Select by Location"));
    setAttribute(Qt::WA_DeleteOnClose);
    buildUi();
    refreshLayers();
    if (m_canvas) {
        connect(m_canvas->notifier(), &MapSurfaceNotifier::layerAdded, this,
                [this](OpenSWMMVisLayer *) { refreshLayers(); });
        connect(m_canvas->notifier(), &MapSurfaceNotifier::layerRemoved, this,
                [this](OpenSWMMVisLayer *) { refreshLayers(); });
    }
    if (m_selection)
        connect(m_selection, &SelectionManager::selectionChanged, this,
                [this](const QSet<SWMMObjectRef> &, const QSet<SWMMObjectRef> &,
                       const QSet<SWMMObjectRef> &) { updateSelectedCount(); });
}

SelectByLocationDialog::~SelectByLocationDialog()
{
    if (m_cancel)
        m_cancel->store(true);
}

void SelectByLocationDialog::buildUi()
{
    auto *outer = new QVBoxLayout(this);

    // ---- 1. Targets ------------------------------------------------------
    auto *targetGroup = new QGroupBox(tr("Select objects from"), this);
    targetGroup->setObjectName(QStringLiteral("selectByLocationTargetGroup"));
    auto *targetLayout = new QVBoxLayout(targetGroup);
    m_targets = new QListWidget(targetGroup);
    m_targets->setObjectName(QStringLiteral("selectByLocationTargets"));
    m_targets->setAccessibleName(tr("Objects to select"));
    m_targets->setToolTip(tr("Check every kind of object the query may select."));
    m_targets->setSelectionMode(QAbstractItemView::NoSelection);
    connect(m_targets, &QListWidget::itemChanged, this,
            [this](QListWidgetItem *) { updateControls(); });
    targetLayout->addWidget(m_targets);
    outer->addWidget(targetGroup);

    // ---- 2. Relation -----------------------------------------------------
    auto *relationGroup = new QGroupBox(tr("Where the objects"), this);
    auto *relationForm = new QFormLayout(relationGroup);
    m_predicate = new QComboBox(relationGroup);
    m_predicate->setObjectName(QStringLiteral("selectByLocationPredicate"));
    m_predicate->setAccessibleName(tr("Spatial relation"));
    m_predicate->addItem(tr("intersect a source feature"), int(Predicate::Intersects));
    m_predicate->addItem(tr("are within a source feature"), int(Predicate::Within));
    m_predicate->addItem(tr("have their centroid in a source feature"),
                         int(Predicate::CentroidWithin));
    m_predicate->addItem(tr("contain a source feature"), int(Predicate::Contains));
    m_predicate->addItem(tr("are within a distance of a source feature"),
                         int(Predicate::WithinDistance));
    m_predicate->setToolTip(tr("An object is selected when any source feature satisfies the "
                               "relation. Within: the object lies entirely inside the feature; "
                               "contain: the feature lies entirely inside the object."));
    auto *relationLabel = new QLabel(tr("Relation:"), relationGroup);
    relationLabel->setBuddy(m_predicate);
    relationForm->addRow(relationLabel, m_predicate);
    connect(m_predicate, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int) { updateControls(); });

    m_distanceRow = new QWidget(relationGroup);
    auto *distanceLayout = new QHBoxLayout(m_distanceRow);
    distanceLayout->setContentsMargins(0, 0, 0, 0);
    m_distance = new QDoubleSpinBox(m_distanceRow);
    m_distance->setObjectName(QStringLiteral("selectByLocationDistance"));
    m_distance->setAccessibleName(tr("Distance"));
    m_distance->setDecimals(3);
    m_distance->setRange(0.0, 1.0e9);
    m_distance->setValue(10.0);
    m_distanceUnit = new QLabel(m_distanceRow);
    m_distanceUnit->setObjectName(QStringLiteral("selectByLocationDistanceUnit"));
    distanceLayout->addWidget(m_distance, 1);
    distanceLayout->addWidget(m_distanceUnit);
    auto *distanceLabel = new QLabel(tr("Distance:"), relationGroup);
    distanceLabel->setBuddy(m_distance);
    relationForm->addRow(distanceLabel, m_distanceRow);
    outer->addWidget(relationGroup);

    // ---- 3. Source -------------------------------------------------------
    auto *sourceGroup = new QGroupBox(tr("Compared to the features from"), this);
    auto *sourceForm = new QFormLayout(sourceGroup);
    m_source = new QComboBox(sourceGroup);
    m_source->setObjectName(QStringLiteral("selectByLocationSource"));
    m_source->setAccessibleName(tr("Source layer"));
    connect(m_source, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int) { updateControls(); });
    auto *sourceLabel = new QLabel(tr("Layer:"), sourceGroup);
    sourceLabel->setBuddy(m_source);
    sourceForm->addRow(sourceLabel, m_source);

    m_sourceKindsRow = new QWidget(sourceGroup);
    auto *kindsLayout = new QHBoxLayout(m_sourceKindsRow);
    kindsLayout->setContentsMargins(0, 0, 0, 0);
    const auto kindCheck = [this, kindsLayout](const QString &name, const QString &text) {
        auto *box = new QCheckBox(text, m_sourceKindsRow);
        box->setObjectName(name);
        box->setChecked(true);
        connect(box, &QCheckBox::toggled, this, [this](bool) { updateControls(); });
        kindsLayout->addWidget(box);
        return box;
    };
    m_srcNodes = kindCheck(QStringLiteral("selectByLocationSrcNodes"), tr("Nodes"));
    m_srcLinks = kindCheck(QStringLiteral("selectByLocationSrcLinks"), tr("Links"));
    m_srcSubcatchments =
        kindCheck(QStringLiteral("selectByLocationSrcSubcatchments"), tr("Subcatchments"));
    m_srcGages = kindCheck(QStringLiteral("selectByLocationSrcGages"), tr("Rain gages"));
    kindsLayout->addStretch();
    sourceForm->addRow(QString(), m_sourceKindsRow);

    m_selectedOnly = new QCheckBox(tr("Selected features only"), sourceGroup);
    m_selectedOnly->setObjectName(QStringLiteral("selectByLocationSelectedOnly"));
    connect(m_selectedOnly, &QCheckBox::toggled, this, [this](bool) { updateControls(); });
    sourceForm->addRow(QString(), m_selectedOnly);
    outer->addWidget(sourceGroup);

    // ---- 4. Mode ---------------------------------------------------------
    auto *modeGroup = new QGroupBox(tr("Modify current selection by"), this);
    auto *modeForm = new QFormLayout(modeGroup);
    m_mode = new QComboBox(modeGroup);
    m_mode->setObjectName(QStringLiteral("selectByLocationMode"));
    m_mode->setAccessibleName(tr("Selection mode"));
    m_mode->addItem(tr("creating a new selection"), int(SelectionManager::Replace));
    m_mode->addItem(tr("adding to the current selection"), int(SelectionManager::Add));
    m_mode->addItem(tr("removing from the current selection"), int(SelectionManager::Subtract));
    m_mode->addItem(tr("selecting within the current selection"), int(SelectionManager::Intersect));
    auto *modeLabel = new QLabel(tr("Mode:"), modeGroup);
    modeLabel->setBuddy(m_mode);
    modeForm->addRow(modeLabel, m_mode);
    outer->addWidget(modeGroup);

    // ---- Status and buttons ---------------------------------------------
    m_status = new QLabel(tr("Check what to select, choose the relation and the source, then "
                             "Run."),
                          this);
    m_status->setObjectName(QStringLiteral("selectByLocationStatus"));
    m_status->setWordWrap(true);
    outer->addWidget(m_status);
    m_progress = new QProgressBar(this);
    m_progress->setObjectName(QStringLiteral("selectByLocationProgress"));
    m_progress->setRange(0, 0);
    m_progress->hide();
    outer->addWidget(m_progress);

    auto *buttons = new QDialogButtonBox(this);
    m_runBtn = buttons->addButton(tr("Run"), QDialogButtonBox::ActionRole);
    m_runBtn->setObjectName(QStringLiteral("selectByLocationRun"));
    m_runBtn->setDefault(true);
    m_closeBtn = buttons->addButton(QDialogButtonBox::Close);
    m_closeBtn->setObjectName(QStringLiteral("selectByLocationClose"));
    connect(m_runBtn, &QPushButton::clicked, this, &SelectByLocationDialog::run);
    connect(m_closeBtn, &QPushButton::clicked, this, &SelectByLocationDialog::reject);
    outer->addWidget(buttons);
    resize(520, sizeHint().height());
}

void SelectByLocationDialog::refreshLayers()
{
    // Keep what the user already chose where it still exists.
    QSet<QString> checked;
    for (int i = 0; i < m_targets->count(); ++i)
        if (m_targets->item(i)->checkState() == Qt::Checked)
            checked.insert(m_targets->item(i)->data(kKindRole).toString() + QLatin1Char('|') +
                           m_targets->item(i)->data(kLayerIdRole).toString());
    const QString sourceKey = m_source->currentIndex() >= 0
                                  ? m_source->currentData(kKindRole).toString() + QLatin1Char('|') +
                                        m_source->currentData(kLayerIdRole).toString()
                                  : QString();

    const QSignalBlocker blockTargets(m_targets);
    const QSignalBlocker blockSource(m_source);
    m_targets->clear();
    m_source->clear();

    const auto addTarget = [this, &checked](const QString &text, Kind kind,
                                            const QString &layerId) {
        auto *item = new QListWidgetItem(text, m_targets);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        item->setData(kKindRole, int(kind));
        item->setData(kLayerIdRole, layerId);
        const QString key = QString::number(int(kind)) + QLatin1Char('|') + layerId;
        item->setCheckState(checked.contains(key) ? Qt::Checked : Qt::Unchecked);
    };
    const auto addSource = [this](const QString &text, SourceKind kind, const QString &layerId) {
        m_source->addItem(text);
        const int row = m_source->count() - 1;
        m_source->setItemData(row, int(kind), kKindRole);
        m_source->setItemData(row, layerId, kLayerIdRole);
    };

    if (m_model) {
        addTarget(tr("Nodes"), Kind::Nodes, QString());
        addTarget(tr("Links"), Kind::Links, QString());
        addTarget(tr("Subcatchments"), Kind::Subcatchments, QString());
        addTarget(tr("Rain gages"), Kind::RainGages, QString());
        addSource(tr("Model objects"), SourceKind::ModelObjects, QString());
    }
    if (m_canvas) {
        for (OpenSWMMVisLayer *layer : m_canvas->layers()) {
            if (auto *mesh = qobject_cast<SWMM2DMeshLayer *>(layer)) {
                addTarget(tr("%1: cells").arg(mesh->name()), Kind::MeshCells, mesh->layerId());
                addTarget(tr("%1: vertices").arg(mesh->name()), Kind::MeshVertices,
                          mesh->layerId());
                addTarget(tr("%1: edges").arg(mesh->name()), Kind::MeshEdges, mesh->layerId());
                addSource(tr("%1: cells").arg(mesh->name()), SourceKind::MeshCells,
                          mesh->layerId());
            } else if (auto *vector = qobject_cast<GISVectorLayer *>(layer)) {
                addTarget(tr("%1 (features)").arg(vector->name()), Kind::Features,
                          vector->layerId());
                addSource(vector->name(), SourceKind::FeatureLayer, vector->layerId());
            }
        }
    }
    for (int i = 0; i < m_source->count(); ++i) {
        const QString key = m_source->itemData(i, kKindRole).toString() + QLatin1Char('|') +
                            m_source->itemData(i, kLayerIdRole).toString();
        if (key == sourceKey)
            m_source->setCurrentIndex(i);
    }
    if (m_source->currentIndex() < 0 && m_source->count() > 0)
        m_source->setCurrentIndex(0);
    updateControls();
}

selection::SelectByLocationQuery SelectByLocationDialog::query() const
{
    Query q;
    for (int i = 0; i < m_targets->count(); ++i) {
        const QListWidgetItem *item = m_targets->item(i);
        if (item->checkState() != Qt::Checked)
            continue;
        Query::Target t;
        t.kind = Kind(item->data(kKindRole).toInt());
        t.layerId = item->data(kLayerIdRole).toString();
        q.targets.append(t);
    }
    q.predicate = Predicate(m_predicate->currentData().toInt());
    q.distance = m_distance->value();
    if (m_source->currentIndex() >= 0) {
        q.sourceKind = SourceKind(m_source->currentData(kKindRole).toInt());
        q.sourceLayerId = m_source->currentData(kLayerIdRole).toString();
    }
    q.sourceModelKinds = (m_srcNodes->isChecked() ? SWMMModelLayer::kKindNode : 0) |
                         (m_srcLinks->isChecked() ? SWMMModelLayer::kKindLink : 0) |
                         (m_srcSubcatchments->isChecked() ? SWMMModelLayer::kKindCatch : 0) |
                         (m_srcGages->isChecked() ? SWMMModelLayer::kKindGage : 0);
    q.selectedOnly = m_selectedOnly->isChecked();
    q.mode = SelectionManager::Mode(m_mode->currentData().toInt());
    return q;
}

bool SelectByLocationDialog::isRunning() const
{
    return m_watcher && m_watcher->isRunning();
}

void SelectByLocationDialog::updateControls()
{
    const Query q = query();
    m_distanceRow->setVisible(q.predicate == Predicate::WithinDistance);
    if (const SpatialReferenceSystem *srs = m_canvas ? m_canvas->canvasSRS() : nullptr)
        m_distanceUnit->setText(srs->isGeographic() ? tr("degrees") : srs->linearUnitsName());
    else
        m_distanceUnit->setText(tr("map units"));
    m_sourceKindsRow->setVisible(q.sourceKind == SourceKind::ModelObjects && m_source->count() > 0);
    updateSelectedCount();
    const bool sourceOk = m_source->currentIndex() >= 0 &&
                          (q.sourceKind != SourceKind::ModelObjects || q.sourceModelKinds != 0);
    m_runBtn->setEnabled(!isRunning() && !q.targets.isEmpty() && sourceOk);
}

void SelectByLocationDialog::updateSelectedCount()
{
    int count = 0;
    const Query q = query();
    if (m_source->currentIndex() >= 0 && m_canvas) {
        switch (q.sourceKind) {
        case SourceKind::FeatureLayer:
            for (OpenSWMMVisLayer *layer : m_canvas->layers())
                if (auto *vector = qobject_cast<GISVectorLayer *>(layer);
                    vector && vector->layerId() == q.sourceLayerId)
                    count = int(vector->selectedFeatureIds().size());
            break;
        case SourceKind::ModelObjects:
            if (m_model)
                for (const SWMMModelLayer::SelectedElement &e : m_model->selectedElements())
                    if (e.kinds & q.sourceModelKinds)
                        ++count;
            break;
        case SourceKind::MeshCells:
            if (m_selection) {
                QString wantKey;
                for (OpenSWMMVisLayer *layer : m_canvas->layers())
                    if (auto *mesh = qobject_cast<SWMM2DMeshLayer *>(layer);
                        mesh && mesh->layerId() == q.sourceLayerId)
                        wantKey = mesh::MeshObjectRef::layerKey(mesh->sourcePath());
                for (const SWMMObjectRef &ref : m_selection->selection()) {
                    QString key;
                    int tri = -1;
                    if (ref.objectType == SWMMObjectRef::MeshCell &&
                        mesh::MeshObjectRef::parseCell(ref, &key, &tri) && key == wantKey)
                        ++count;
                }
            }
            break;
        }
    }
    m_selectedOnly->setText(tr("Selected features only (%n selected)", nullptr, count));
}

void SelectByLocationDialog::run()
{
    if (isRunning() || !m_canvas || !m_selection)
        return;
    const Query q = query();
    if (q.targets.isEmpty()) {
        m_status->setText(tr("Check at least one kind of object to select."));
        return;
    }
    // The layers are read here, on the GUI thread; the tests run on a worker.
    const selection::SelectByLocationSnapshot snap =
        selection::SelectByLocationEngine::snapshot(q, m_canvas, m_selection);
    if (snap.sources.isEmpty()) {
        m_status->setText(q.selectedOnly
                              ? tr("The source has no selected features to compare with.")
                              : tr("The source has no features to compare with."));
        return;
    }
    m_cancel = std::make_shared<std::atomic<bool>>(false);
    auto cancel = m_cancel;
    m_watcher = new QFutureWatcher<Result>(this);
    connect(m_watcher, &QFutureWatcher<Result>::finished, this,
            &SelectByLocationDialog::onRunFinished);
    m_progress->show();
    m_status->setText(
        tr("Comparing %n object(s) with %1 source feature(s)…", nullptr, int(snap.targets.size()))
            .arg(snap.sources.size()));
    m_runBtn->setEnabled(false);
    m_watcher->setFuture(QtConcurrent::run([snap, cancel] {
        return selection::SelectByLocationEngine::run(
            snap, [cancel](int, int) { return !cancel->load(); });
    }));
}

void SelectByLocationDialog::onRunFinished()
{
    QFutureWatcher<Result> *watcher = m_watcher;
    m_watcher = nullptr;
    m_progress->hide();
    if (!watcher)
        return;
    const Result result = watcher->result();
    watcher->deleteLater();
    const Query q = query();
    if (result.cancelled) {
        m_status->setText(tr("Canceled; the selection was not changed."));
        updateControls();
        return;
    }
    if (m_selection)
        m_selection->select(result.refs, q.mode);
    QStringList parts;
    for (auto it = result.countByKind.cbegin(); it != result.countByKind.cend(); ++it)
        parts << tr("%1 %2").arg(it.value()).arg(kindLabel(Kind(it.key())));
    parts.sort();
    QString text = parts.isEmpty()
                       ? tr("No object satisfies the relation.")
                       : tr("Selected %n object(s) (%1).", nullptr, int(result.refs.size()))
                             .arg(parts.join(QStringLiteral(", ")));
    if (!result.notes.isEmpty())
        text += QLatin1Char(' ') + result.notes.join(QLatin1Char(' '));
    m_status->setText(text);
    updateControls();
}

void SelectByLocationDialog::showEvent(QShowEvent *event)
{
    refreshLayers();
    QDialog::showEvent(event);
}

void SelectByLocationDialog::reject()
{
    if (isRunning()) {
        if (m_cancel)
            m_cancel->store(true);
        m_status->setText(tr("Canceling…"));
        return;
    }
    QDialog::reject();
}

} // namespace openswmmvis::ui
