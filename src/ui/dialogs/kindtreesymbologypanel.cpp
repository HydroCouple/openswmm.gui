/**
 * @file      kindtreesymbologypanel.cpp
 * @brief     multi-kind layers (Slice X.5).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/kindtreesymbologypanel.h"

#include "layers/openswmmvislayer.h"
#include "layers/swmmelementsymboladapter.h" // virtual-junctions subject row
#include "layers/swmmmodellayer.h"
#include "layers/swmmresultslayer.h"
#include "render/iattributeprovider.h" // L-1 — label field hints
#include "render/ifeaturerenderer.h"
#include "render/rulelist.h"
#include "render/sublayers/feature/featuresublayer.h"      // L-1 — per-sublayer labels
#include "render/sublayers/feature/featuresublayerstyle.h" // L-1
#include "render/sublayers/pipefullnesssublayer.h"         // 2026-12-09 — the fill's page
#include "render/sublayers/surchargesublayer.h"            // R40b — the cone's page
#include "ui/dialogs/irendererpanel.h"
#include "ui/dialogs/istyleeditorwidget.h" // StyleEditorRegistry
#include "ui/dialogs/editors/flowarroweditor.h"
#include "ui/dialogs/editors/sizechanneleditor.h"
#include "ui/dialogs/sublayertabhelpers.h" // R40b — the cone's editors
#include "ui/dialogs/symbologytab.h"
#include "ui/uiscrollhelpers.h"
#include "ui/widgets/labelconfigeditor.h"

#include <QComboBox>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPixmap>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardItem>
#include <QStandardItemModel>
#include <QTabWidget>
#include <QTreeView>
#include <QVBoxLayout>

#include <algorithm>

namespace openswmmvis::ui
{

namespace
{

constexpr int kCategoryRole = Qt::UserRole + 1;
constexpr int kRoutingRole = Qt::UserRole + 2;

/**
 * @brief Map exact built-in renderer IDs to one-letter tree badges.
 * @param[in] id Case-sensitive single, graduated, categorized or rulebased identifier.
 * @return S, G, C or R respectively; empty for any other ID.
 */
QString badgeForRendererId(const QString &id)
{
    if (id == QLatin1String("single"))
        return QStringLiteral("S");
    if (id == QLatin1String("graduated"))
        return QStringLiteral("G");
    if (id == QLatin1String("categorized"))
        return QStringLiteral("C");
    if (id == QLatin1String("rulebased"))
        return QStringLiteral("R");
    return QString();
}

// L-1 — per-sublayer Labels editor for a results FeatureSublayerStyle. The
// label is an expression template ("{name}: {depth} m"); {token}s resolve to
// the element name / its current value for that result field. Edits write
// the style's LabelConfig (which fires the sublayer's invalidate → repaint →
// refreshLabels). `host` supplies the available field tokens for the hint.
//
// LAYER_STYLING_LABELING_PLAN_2026-08-16 — now hosts the full-fidelity
// LabelConfigEditor (font / halo / placement / scale window / background /
// priority) instead of the old 3-field subset.
/**
 * @brief Create a live label-configuration group with optional host attribute hints.
 * @param[in,out] style Required borrowed style, dereferenced immediately and captured by callbacks;
 * must outlive the group.
 * @param[in] host Nullable borrowed attribute provider, queried only during construction.
 * @param[in] cat Category for available-field hints.
 * @param[in] parent Optional Qt owner for the new group.
 * @return Newly allocated parent-owned group; edits call setLabelConfig directly and follow normal
 * style notifications.
 */
QWidget *makeSublayerLabelBox(OpenSWMM::Render::FeatureSublayerStyle *style, OpenSWMMVisLayer *host,
                              OpenSWMMVis::SwmmCategory cat, QWidget *parent)
{
    auto *box = new QGroupBox(QObject::tr("Labels"), parent);
    auto *lay = new QVBoxLayout(box);

    auto *editor = new openswmmvis::ui::LabelConfigEditor(box);
    editor->setConfig(style->labelConfig());

    if (auto *prov = dynamic_cast<OpenSWMM::Render::IAttributeProvider *>(host))
        editor->setAvailableFields(prov->availableAttributes(cat));

    lay->addWidget(editor);
    QObject::connect(
        editor, &openswmmvis::ui::LabelConfigEditor::configChanged, box,
        [style](const OpenSWMM::Render::LabelConfig &cfg) { style->setLabelConfig(cfg); });
    return box;
}

} // namespace

// ---------------------------------------------------------------------------

KindTreeSymbologyPanel::KindTreeSymbologyPanel(OpenSWMMVisLayer *hostLayer, QWidget *parent)
    : QWidget(parent), m_layer(hostLayer)
{
    if (qobject_cast<SWMMResultsLayer *>(hostLayer))
        m_routingPrefix = QStringLiteral("results.");
    else
        m_routingPrefix = QStringLiteral("model.");

    auto *root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // Draggable split between the kind tree (left) and the editor (right)
    // so the user can rebalance the panel.
    auto *splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setChildrenCollapsible(false);

    // ── Left — kind tree ───────────────────────────────────────────────
    m_tree = new QTreeView(splitter);
    m_model = new QStandardItemModel(this);
    m_model->setHorizontalHeaderLabels({tr("Kind"), tr("Renderer")});
    m_tree->setModel(m_model);
    m_tree->setMinimumWidth(180);
    m_tree->setRootIsDecorated(true);
    m_tree->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_tree->setSelectionMode(QAbstractItemView::SingleSelection);
    m_tree->setHeaderHidden(false);
    // Interactive (user-resizable) columns; seed sensible widths.
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Interactive);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::Interactive);
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->resizeSection(0, 180);
    // Wide enough for the header word itself: seeded at 40 the column opened
    // showing "Rende" for every user, every time.
    m_tree->header()->resizeSection(1, 80);
    splitter->addWidget(m_tree);

    // ── Right — per-kind editor stack ──────────────────────────────────
    m_stack = new QStackedWidget(splitter);
    splitter->addWidget(m_stack);

    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 3);
    splitter->setSizes({220, 560});
    root->addWidget(splitter);

    // Connect BEFORE building: buildTree() pre-selects the first kind, and
    // with the connect after it that selection reached no one — the panel
    // opened with Junctions highlighted and the editor pane empty until you
    // clicked a kind yourself. Population itself is safe to hear: buildTree()
    // holds m_suppressEdits for its whole run, which is what onTreeItemChanged
    // checks.
    connect(m_tree->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
            [this](const QModelIndex &, const QModelIndex &) { onTreeSelectionChanged(); });
    connect(m_model, &QStandardItemModel::itemChanged, this,
            &KindTreeSymbologyPanel::onTreeItemChanged);

    buildTree();
}

// ---------------------------------------------------------------------------

QString KindTreeSymbologyPanel::suffixFor(OpenSWMMVis::SwmmCategory cat)
{
    switch (cat) {
    case OpenSWMMVis::CatJunctions:
        return QStringLiteral("junctions");
    case OpenSWMMVis::CatOutfalls:
        return QStringLiteral("outfalls");
    case OpenSWMMVis::CatStorage:
        return QStringLiteral("storage");
    case OpenSWMMVis::CatDividers:
        return QStringLiteral("dividers");
    case OpenSWMMVis::CatConduits:
        return QStringLiteral("conduits");
    case OpenSWMMVis::CatPumps:
        return QStringLiteral("pumps");
    case OpenSWMMVis::CatOrifices:
        return QStringLiteral("orifices");
    case OpenSWMMVis::CatWeirs:
        return QStringLiteral("weirs");
    case OpenSWMMVis::CatOutlets:
        return QStringLiteral("outlets");
    case OpenSWMMVis::CatSubcatchments:
        return QStringLiteral("subcatchments");
    case OpenSWMMVis::CatRainGages:
        return QStringLiteral("raingages");
    default:
        return QString();
    }
}

QString KindTreeSymbologyPanel::routingIdFor(OpenSWMMVis::SwmmCategory cat) const
{
    const QString sfx = suffixFor(cat);
    return sfx.isEmpty() ? QString() : (m_routingPrefix + sfx);
}

QString KindTreeSymbologyPanel::rendererBadgeFor(OpenSWMMVis::SwmmCategory cat) const
{
    using OpenSWMM::Render::IFeatureRenderer;
    IFeatureRenderer *r = nullptr;
    if (auto *m = qobject_cast<SWMMModelLayer *>(m_layer.data()))
        r = m->kindRenderer(cat);
    else if (auto *res = qobject_cast<SWMMResultsLayer *>(m_layer.data()))
        r = res->kindRenderer(cat);
    return r ? badgeForRendererId(r->rendererId()) : QStringLiteral("S");
}

// ---------------------------------------------------------------------------

void KindTreeSymbologyPanel::buildTree()
{
    m_suppressEdits = true;
    m_model->setRowCount(0);

    /**
     * @brief Read the initial kind checkbox. Argument `cat`: model category. Returns: model check
     * state is not Unchecked, or true for non-model/null layers (results are initially shown
     * checked).
     */
    auto kindVisible = [this](OpenSWMMVis::SwmmCategory cat) -> bool {
        if (auto *m = qobject_cast<SWMMModelLayer *>(m_layer.data()))
            return m->categoryCheckState(cat) != Qt::Unchecked;
        return true; // result-layer kinds default visible
    };

    /**
     * @brief Append a kind and renderer badge to the tree. Argument `parent`: required model-owned
     * item receiving new row ownership. Argument `cat`: supported category stored with its routing
     * ID. Argument `label`: noneditable display caption. Returns: no value; writes only model rows
     * under surrounding suppression.
     */
    auto addKindRow = [&](QStandardItem *parent, OpenSWMMVis::SwmmCategory cat,
                          const QString &label) {
        auto *nameItem = new QStandardItem(label);
        nameItem->setData(int(cat), kCategoryRole);
        nameItem->setData(routingIdFor(cat), kRoutingRole);
        nameItem->setCheckable(true);
        nameItem->setCheckState(kindVisible(cat) ? Qt::Checked : Qt::Unchecked);
        nameItem->setEditable(false);

        auto *badgeItem = new QStandardItem(rendererBadgeFor(cat));
        badgeItem->setEditable(false);
        badgeItem->setTextAlignment(Qt::AlignCenter);

        parent->appendRow({nameItem, badgeItem});
    };

    /**
     * @brief Append an unselectable bold group with kind children. Argument `label`: group caption.
     * Argument `cats`: supported categories in display order. Argument `labels`: corresponding
     * captions, with at least as many entries as cats (iterators are unchecked). Returns: no value;
     * the model owns all allocated items.
     */
    auto addGroup = [&](const QString &label,
                        const std::initializer_list<OpenSWMMVis::SwmmCategory> &cats,
                        const std::initializer_list<QString> &labels) {
        auto *group = new QStandardItem(label);
        QFont f = group->font();
        f.setBold(true);
        group->setFont(f);
        group->setEditable(false);
        group->setSelectable(false);
        auto *spacer = new QStandardItem;
        spacer->setEditable(false);
        spacer->setSelectable(false);
        m_model->appendRow({group, spacer});

        auto labelIt = labels.begin();
        for (auto cat : cats) {
            addKindRow(group, cat, *labelIt);
            ++labelIt;
        }
    };

    addGroup(tr("Nodes"),
             {OpenSWMMVis::CatJunctions, OpenSWMMVis::CatOutfalls, OpenSWMMVis::CatStorage,
              OpenSWMMVis::CatDividers},
             {tr("Junctions"), tr("Outfalls"), tr("Storage"), tr("Dividers")});

    // Virtual junctions — model layers only. They share CatJunctions (D-G1:
    // no persisted 5th category) but carry their own SWMMElementSymbol, so
    // the row has NO category role — just the subject routing id, which
    // mounts the SwmmElementSymbolEditor for the layer's persistent adapter.
    // Inlet junctions and the dashed inlet-connector overlay ride the same
    // category-less pattern: their own SWMMElementSymbol, no SwmmCategory.
    if (qobject_cast<SWMMModelLayer *>(m_layer.data())) {
        // Append under the "Nodes" group added just above (row 0).
        if (QStandardItem *nodesGroup = m_model->item(0, 0)) {
            const struct {
                const char *label;
                const char *routing;
            } kSubjectRows[] = {
                {QT_TR_NOOP("Virtual junctions"), "model.virtualjunctions"},
                {QT_TR_NOOP("Inlet junctions"), "model.inletjunctions"},
                {QT_TR_NOOP("Inlet connectors"), "model.inletconnectors"},
            };
            for (const auto &r : kSubjectRows) {
                auto *nameItem = new QStandardItem(tr(r.label));
                nameItem->setData(QString::fromLatin1(r.routing), kRoutingRole);
                nameItem->setEditable(false);
                // Not checkable — these follow the Junctions kind's
                // visibility (same category bucket).
                auto *badgeItem = new QStandardItem(QString());
                badgeItem->setEditable(false);
                nodesGroup->appendRow({nameItem, badgeItem});
            }
        }
    }

    addGroup(tr("Links"),
             {OpenSWMMVis::CatConduits, OpenSWMMVis::CatPumps, OpenSWMMVis::CatOrifices,
              OpenSWMMVis::CatWeirs, OpenSWMMVis::CatOutlets},
             {tr("Conduits"), tr("Pumps"), tr("Orifices"), tr("Weirs"), tr("Outlets")});

    // Subcatchments + Rain gages — top-level rows (no group bold).
    addKindRow(m_model->invisibleRootItem(), OpenSWMMVis::CatSubcatchments, tr("Subcatchments"));
    addKindRow(m_model->invisibleRootItem(), OpenSWMMVis::CatRainGages, tr("Rain gages"));

    // 3D globe viewer R40b: the results layer's 3D-only rows, last: "Pipe fullness (3D)"
    // (2026-12-09), then "Surcharge (3D)"; their pages style what the 3D view draws of them.
    // Category-less: the row's id routes it.
    if (auto *res = qobject_cast<SWMMResultsLayer *>(m_layer.data())) {
        for (OpenSWMM::Render::ISublayer *row :
             {static_cast<OpenSWMM::Render::ISublayer *>(res->pipeFullnessSublayer()),
              static_cast<OpenSWMM::Render::ISublayer *>(res->surchargeSublayer())}) {
            if (!row)
                continue;
            auto *nameItem = new QStandardItem(row->displayName());
            nameItem->setData(row->id(), kRoutingRole);
            nameItem->setEditable(false);
            auto *badgeItem = new QStandardItem(QString());
            badgeItem->setEditable(false);
            m_model->appendRow({nameItem, badgeItem});
        }
    }

    m_tree->expandAll();
    m_suppressEdits = false;

    // Pre-select the first selectable kind (Junctions row under Nodes group).
    if (m_model->rowCount() > 0) {
        const QModelIndex group = m_model->index(0, 0);
        const QModelIndex first = m_model->index(0, 0, group);
        if (first.isValid())
            m_tree->setCurrentIndex(first);
    }
}

void KindTreeSymbologyPanel::onTreeSelectionChanged()
{
    const QModelIndex idx = m_tree->currentIndex();
    if (!idx.isValid())
        return;
    // Roles live on column 0 only — normalize so clicking the badge column
    // still resolves the row's category/routing id.
    const QModelIndex idx0 = idx.sibling(idx.row(), 0);
    const QVariant catVar = m_model->data(idx0, kCategoryRole);
    if (!catVar.isValid()) {
        // Category-less subject row (virtual junctions / inlet junctions /
        // inlet connectors) — mount its symbol editor directly.
        const QString routing = m_model->data(idx0, kRoutingRole).toString();
        if (routing == QLatin1String("model.virtualjunctions") ||
            routing == QLatin1String("model.inletjunctions") ||
            routing == QLatin1String("model.inletconnectors"))
            mountSubjectEditor(routing);
        else if (auto *res = qobject_cast<SWMMResultsLayer *>(m_layer.data());
                 res && res->surchargeSublayer() && routing == res->surchargeSublayer()->id())
            mountSurchargeEditor();
        else if (res && res->pipeFullnessSublayer() && routing == res->pipeFullnessSublayer()->id())
            mountPipeFullnessEditor();
        return;
    }
    mountEditorForCategory(static_cast<OpenSWMMVis::SwmmCategory>(catVar.toInt()));
}

void KindTreeSymbologyPanel::mountSubjectEditor(const QString &routingId)
{
    auto *swmm = qobject_cast<SWMMModelLayer *>(m_layer.data());
    if (!swmm)
        return;
    auto *adapter = swmm->elementSymbolAdapter(routingId);
    if (!adapter)
        return;

    // Tear down previous editor (same policy as mountEditorForCategory).
    while (m_stack->count() > 0) {
        QWidget *w = m_stack->widget(0);
        m_stack->removeWidget(w);
        w->deleteLater();
    }

    QWidget *editor = StyleEditorRegistry::instance().createEditorFor(adapter, m_stack);
    if (!editor)
        editor = new QLabel(tr("No editor registered for \"%1\".").arg(routingId), m_stack);
    auto *scroll = new QScrollArea(m_stack);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(editor);
    m_stack->addWidget(scroll);
    m_stack->setCurrentWidget(scroll);
}

void KindTreeSymbologyPanel::mountSurchargeEditor()
{
    using OpenSWMM::Render::SurchargeStyle;
    auto *res = qobject_cast<SWMMResultsLayer *>(m_layer.data());
    auto *row = res ? res->surchargeSublayer() : nullptr;
    SurchargeStyle *st = row ? row->surchargeStyle() : nullptr;
    if (!st)
        return;

    // Tear down previous editor (same policy as mountEditorForCategory).
    while (m_stack->count() > 0) {
        QWidget *w = m_stack->widget(0);
        m_stack->removeWidget(w);
        w->deleteLater();
    }

    auto *page = new QWidget(m_stack);
    page->setObjectName(QStringLiteral("surchargeConePage"));
    auto *lay = new QVBoxLayout(page);
    lay->addWidget(passHeader(page, row, tr("Show the surcharge cones in the 3D view")));

    // The cone: its color and its size on the screen; the bounds are the style's own.
    auto *coneBox = new QGroupBox(tr("Cone"), page);
    auto *coneForm = new QFormLayout(coneBox);
    auto *color =
        bindColor(new ColorButton(coneBox), st, &SurchargeStyle::color, &SurchargeStyle::setColor);
    color->setObjectName(QStringLiteral("surchargeConeColor"));
    coneForm->addRow(tr("&Color:"), color);
    auto *base =
        bindDouble(makeDSpin(coneBox, SurchargeStyle::kMinSize, SurchargeStyle::kMaxBaseSize, 1.0,
                             1, st->baseSize(), tr(" px")),
                   st, &SurchargeStyle::baseSize, &SurchargeStyle::setBaseSize);
    base->setObjectName(QStringLiteral("surchargeConeBase"));
    base->setToolTip(tr("The base's width on the screen, at any distance."));
    coneForm->addRow(tr("&Base:"), base);
    auto *height =
        bindDouble(makeDSpin(coneBox, SurchargeStyle::kMinSize, SurchargeStyle::kMaxHeight, 1.0, 1,
                             st->height(), tr(" px")),
                   st, &SurchargeStyle::height, &SurchargeStyle::setHeight);
    height->setObjectName(QStringLiteral("surchargeConeHeight"));
    height->setToolTip(tr("The cone's height on the screen, at any distance."));
    coneForm->addRow(tr("&Height:"), height);
    lay->addWidget(coneBox);

    // Which nodes carry one at the results' step.
    auto *ruleBox = new QGroupBox(tr("Rule"), page);
    auto *ruleForm = new QFormLayout(ruleBox);
    auto *rule = new QComboBox(ruleBox);
    rule->setObjectName(QStringLiteral("surchargeConeRule"));
    rule->addItem(tr("Surcharged (head at or over the rim)"), int(SurchargeStyle::Surcharged));
    rule->addItem(tr("Flooding (water leaving the node)"), int(SurchargeStyle::Flooding));
    rule->setMinimumWidth(kComboMinWidthPx);
    rule->setToolTip(tr("Surcharged follows the profile plot's flooding glyph: the head at or over "
                        "the node's invert plus its max depth plus its surcharge depth (outfalls "
                        "never). Flooding marks the nodes whose overflow is over zero."));
    bindCombo(rule, st, &SurchargeStyle::rule, &SurchargeStyle::setRule);
    ruleForm->addRow(tr("&Mark nodes:"), rule);
    lay->addWidget(ruleBox);
    lay->addStretch();

    auto *scroll = wrapScroll(page, m_stack);
    m_stack->addWidget(scroll);
    m_stack->setCurrentWidget(scroll);
}

void KindTreeSymbologyPanel::mountPipeFullnessEditor()
{
    using OpenSWMM::Render::PipeFullnessStyle;
    auto *res = qobject_cast<SWMMResultsLayer *>(m_layer.data());
    auto *row = res ? res->pipeFullnessSublayer() : nullptr;
    PipeFullnessStyle *st = row ? row->fullnessStyle() : nullptr;
    if (!st)
        return;

    // Tear down previous editor (same policy as mountEditorForCategory).
    while (m_stack->count() > 0) {
        QWidget *w = m_stack->widget(0);
        m_stack->removeWidget(w);
        w->deleteLater();
    }

    auto *page = new QWidget(m_stack);
    page->setObjectName(QStringLiteral("pipeFullnessPage"));
    auto *lay = new QVBoxLayout(page);
    lay->addWidget(passHeader(page, row, tr("Show how full each pipe is in the 3D view")));
    auto *note = new QLabel(tr("Pipes fill only when the network stands at its inverts: on the "
                               "View tab, set Network to At invert elevations (either one)."),
                            page);
    note->setObjectName(QStringLiteral("pipeFullnessNote"));
    note->setWordWrap(true);
    lay->addWidget(note);

    // The water and the pipe's wall around it; the bounds are the style's own.
    auto *fillBox = new QGroupBox(tr("Fill"), page);
    auto *fillForm = new QFormLayout(fillBox);
    auto *fill = bindColor(new ColorButton(fillBox), st, &PipeFullnessStyle::fillColor,
                           &PipeFullnessStyle::setFillColor);
    fill->setObjectName(QStringLiteral("pipeFullnessFillColor"));
    fillForm->addRow(tr("&Water color:"), fill);
    auto *wall =
        bindDouble(makeDSpin(fillBox, PipeFullnessStyle::kMinWallOpacity, 1.0, 0.05, 2,
                             st->wallOpacity(), QString()),
                   st, &PipeFullnessStyle::wallOpacity, &PipeFullnessStyle::setWallOpacity);
    wall->setObjectName(QStringLiteral("pipeFullnessWallOpacity"));
    wall->setToolTip(tr("How much of the pipe's own color its wall keeps around the water."));
    fillForm->addRow(tr("Wall &opacity:"), wall);
    // PF9 (owner 2026-12-09): the water solid or hatched with one of Qt's brush patterns, its
    // lines in their own color over the water's; each swatch is Qt's own pattern.
    auto *fillBrush = new QComboBox(fillBox);
    fillBrush->setObjectName(QStringLiteral("pipeFullnessFillBrush"));
    fillBrush->setMinimumWidth(kComboMinWidthPx);
    fillBrush->setIconSize(QSize(32, 16));
    const std::pair<Qt::BrushStyle, QString> brushes[] = {
        {Qt::SolidPattern, tr("Solid")},
        {Qt::Dense1Pattern, tr("Dense 1")},
        {Qt::Dense2Pattern, tr("Dense 2")},
        {Qt::Dense3Pattern, tr("Dense 3")},
        {Qt::Dense4Pattern, tr("Dense 4")},
        {Qt::Dense5Pattern, tr("Dense 5")},
        {Qt::Dense6Pattern, tr("Dense 6")},
        {Qt::Dense7Pattern, tr("Dense 7")},
        {Qt::HorPattern, tr("Horizontal")},
        {Qt::VerPattern, tr("Vertical")},
        {Qt::CrossPattern, tr("Cross")},
        {Qt::BDiagPattern, tr("Backward diagonal")},
        {Qt::FDiagPattern, tr("Forward diagonal")},
        {Qt::DiagCrossPattern, tr("Diagonal cross")}};
    for (const auto &[brush, label] : brushes) {
        QPixmap swatch(32, 16);
        swatch.fill(Qt::white);
        QPainter painter(&swatch);
        painter.fillRect(swatch.rect(), QBrush(QColor(40, 40, 40), brush));
        painter.end();
        fillBrush->addItem(QIcon(swatch), label, int(brush));
    }
    bindCombo(fillBrush, st, &PipeFullnessStyle::fillBrushStyle,
              &PipeFullnessStyle::setFillBrushStyle);
    fillForm->addRow(tr("&Fill style:"), fillBrush);
    auto *hatch = bindColor(new ColorButton(fillBox), st, &PipeFullnessStyle::hatchColor,
                            &PipeFullnessStyle::setHatchColor);
    hatch->setObjectName(QStringLiteral("pipeFullnessHatchColor"));
    hatch->setToolTip(tr("The pattern's lines, drawn over the water's color."));
    fillForm->addRow(tr("&Hatch color:"), hatch);
    const auto enableHatch = [style = QPointer<PipeFullnessStyle>(st), hatch] {
        hatch->setEnabled(style && style->fillBrushStyle() != Qt::SolidPattern);
    };
    enableHatch();
    connect(st, &OpenSWMM::Render::SublayerStyle::styleChanged, page, enableHatch);
    lay->addWidget(fillBox);

    // The hydraulic grade line where it rises over the crown, dashed as the Profile Plot's.
    auto *hglBox = new QGroupBox(tr("Hydraulic grade line"), page);
    auto *hglForm = new QFormLayout(hglBox);
    auto *showHgl =
        bindCheck(new QCheckBox(tr("Dashed line where the head is over the crown"), hglBox), st,
                  &PipeFullnessStyle::showHgl, &PipeFullnessStyle::setShowHgl);
    showHgl->setObjectName(QStringLiteral("pipeFullnessShowHgl"));
    hglForm->addRow(QString(), showHgl);
    auto *hglColor = bindColor(new ColorButton(hglBox), st, &PipeFullnessStyle::hglColor,
                               &PipeFullnessStyle::setHglColor);
    hglColor->setObjectName(QStringLiteral("pipeFullnessHglColor"));
    hglForm->addRow(tr("Co&lor:"), hglColor);
    auto *hglWidth =
        bindDouble(makeDSpin(hglBox, PipeFullnessStyle::kMinHglWidth,
                             PipeFullnessStyle::kMaxHglWidth, 0.5, 1, st->hglWidth(), tr(" px")),
                   st, &PipeFullnessStyle::hglWidth, &PipeFullnessStyle::setHglWidth);
    hglWidth->setObjectName(QStringLiteral("pipeFullnessHglWidth"));
    hglForm->addRow(tr("&Width:"), hglWidth);
    // Owner 2026-12-09: the full stroke, as Qt draws it; PF9: or a custom pattern.
    auto *hglStroke = new DashStyleCombo(hglBox);
    hglStroke->addCustomItem();
    bindDash(hglStroke, st, &PipeFullnessStyle::hglPenStyle, &PipeFullnessStyle::setHglPenStyle);
    hglStroke->setObjectName(QStringLiteral("pipeFullnessHglStroke"));
    hglStroke->setMinimumWidth(kComboMinWidthPx);
    hglForm->addRow(tr("St&roke style:"), hglStroke);
    auto *hglPattern = bindDashList(new QLineEdit(hglBox), st, &PipeFullnessStyle::hglCustomDash,
                                    &PipeFullnessStyle::setHglCustomDash);
    hglPattern->setObjectName(QStringLiteral("pipeFullnessHglDashPattern"));
    hglForm->addRow(tr("Dash &pattern:"), hglPattern);
    auto *hglScale = bindDouble(
        makeDSpin(hglBox, PipeFullnessStyle::kMinHglDashScale, PipeFullnessStyle::kMaxHglDashScale,
                  0.25, 2, st->hglDashScale(), tr(" x width")),
        st, &PipeFullnessStyle::hglDashScale, &PipeFullnessStyle::setHglDashScale);
    hglScale->setObjectName(QStringLiteral("pipeFullnessHglDashScale"));
    hglScale->setToolTip(tr("The dash pattern's length: Qt's pattern in line widths, times this."));
    hglForm->addRow(tr("Dash &scale:"), hglScale);
    auto *hglCap = new QComboBox(hglBox);
    hglCap->addItem(tr("Flat"), int(Qt::FlatCap));
    hglCap->addItem(tr("Square"), int(Qt::SquareCap));
    hglCap->addItem(tr("Round"), int(Qt::RoundCap));
    hglCap->setObjectName(QStringLiteral("pipeFullnessHglCap"));
    hglCap->setMinimumWidth(kComboMinWidthPx);
    hglCap->setToolTip(tr("Each dash's ends: flat, or half a width past it, square or round."));
    bindCombo(hglCap, st, &PipeFullnessStyle::hglCapStyle, &PipeFullnessStyle::setHglCapStyle);
    hglForm->addRow(tr("&Caps:"), hglCap);
    // The line's rows apply while it shows, the scale and the caps to a dashed stroke (PF9: a
    // custom one too), the pattern to a custom stroke; they follow the style (bindCheck's box
    // follows it with its signals blocked).
    const auto enableHgl = [style = QPointer<PipeFullnessStyle>(st), hglColor, hglWidth, hglStroke,
                            hglPattern, hglScale, hglCap] {
        const bool on = style && style->showHgl();
        const bool dashed =
            on && style->hglPenStyle() != Qt::SolidLine && style->hglPenStyle() != Qt::NoPen;
        hglColor->setEnabled(on);
        hglWidth->setEnabled(on);
        hglStroke->setEnabled(on);
        hglPattern->setEnabled(on && style->hglPenStyle() == Qt::CustomDashLine);
        hglScale->setEnabled(dashed);
        hglCap->setEnabled(dashed);
    };
    enableHgl();
    connect(st, &OpenSWMM::Render::SublayerStyle::styleChanged, page, enableHgl);
    lay->addWidget(hglBox);
    lay->addStretch();

    auto *scroll = wrapScroll(page, m_stack);
    m_stack->addWidget(scroll);
    m_stack->setCurrentWidget(scroll);
}

void KindTreeSymbologyPanel::onTreeItemChanged(QStandardItem *item)
{
    if (m_suppressEdits || !item)
        return;
    const QVariant catVar = item->data(kCategoryRole);
    if (!catVar.isValid())
        return;
    // Only the name column carries the check.
    if (item->column() != 0)
        return;

    const auto cat = static_cast<OpenSWMMVis::SwmmCategory>(catVar.toInt());
    const bool visible = item->checkState() == Qt::Checked;
    if (auto *m = qobject_cast<SWMMModelLayer *>(m_layer.data())) {
        if ((m->categoryCheckState(cat) != Qt::Unchecked) != visible)
            m->setCategoryVisible(cat, visible);
    }
    // For result layers, per-kind visibility is honored at the sublayer
    // level — toggling here flips the matching FeatureSublayer.
    if (auto *res = qobject_cast<SWMMResultsLayer *>(m_layer.data())) {
        if (auto *sub = res->featureSublayer(cat))
            sub->setVisible(visible);
    }
}

void KindTreeSymbologyPanel::mountEditorForCategory(OpenSWMMVis::SwmmCategory cat)
{
    // Tear down previous editor.
    while (m_stack->count() > 0) {
        QWidget *w = m_stack->widget(0);
        m_stack->removeWidget(w);
        w->deleteLater();
    }

    RendererPanelContext ctx;
    ctx.hostLayer = m_layer.data();
    ctx.category = cat;

    // Feed the kind's Rule so the Symbology panel mounts the renderer-based
    // archetype editors (PointSymbolStyleEditor et al., bound to the
    // single-source renderer). The RuleList stores one Rule per Category in
    // ordinal order, so at(int(cat)) is the matching rule.
    //
    // EXCEPTION — 1D SWMM **model** layers: do NOT feed the Rule. The
    // archetype/rule editors are incomplete for SWMM kinds (they mis-detect the
    // archetype — a conduit resolves to a Point/Isoline editor — and, crucially,
    // omit the SWMM-specific controls such as the flow-direction-arrow toggle).
    // With ctx.rule unset, SingleSymbolPanel takes the per-kind
    // SwmmElementSymbolAdapter path → SwmmElementSymbolEditor, which carries the
    // full SWMM styling (fill/outline/size, labels, flow arrows). Results layers
    // keep the rule editors, whose archetype mapping is correct for them.
    if (m_layer && !qobject_cast<SWMMModelLayer *>(m_layer.data())) {
        // Read-time sync — the Rule mirror is a clone of the kind renderer
        // and goes stale on in-place mutations (variable retargeting,
        // re-classification, per-frame rebin). Refresh it from the live
        // renderer so the mounted editor shows the CURRENT style, not the
        // state captured when the rule list was first built.
        if (auto *res = qobject_cast<SWMMResultsLayer *>(m_layer.data()))
            res->refreshRuleMirror(cat);
        if (const auto *rl = m_layer->ruleList())
            ctx.rule = rl->at(static_cast<int>(cat));
    }

    auto *tab = new SymbologyTab(ctx, m_stack);

    // L-1 — for results layers, add a per-sublayer Labels editor beside the
    // renderer editor so each kind can be labeled independently with its own
    // expression. 1D model layers don't carry the per-feature result values
    // an expression references, so labels there stay on the layer Labels tab.
    OpenSWMM::Render::FeatureSublayerStyle *fstyle = nullptr;
    if (auto *res = qobject_cast<SWMMResultsLayer *>(m_layer.data()))
        if (auto *sub = res->featureSublayer(cat))
            fstyle = sub->featureStyle();

    if (fstyle) {
        // Results kinds — one tab per concern so the page stops being one
        // long scroll. A tab exists only when it has content for the kind
        // (subcatchments: Color + Labels; junctions: Color + Size + Labels).
        auto *tabs = new QTabWidget(m_stack);
        tabs->setObjectName(QStringLiteral("kindStyleTabs"));
        tabs->setDocumentMode(true);
        tabs->addTab(tab, tr("Color")); // SymbologyTab scrolls its own panel

        /**
         * @brief Wrap a required content widget in a top-aligned page and scroll area. Argument
         * `content`: widget reparented into the page, transferring Qt ownership. Returns: new
         * tabs-owned scroll area; captured tabs must be alive.
         */
        auto topAligned = [tabs](QWidget *content) {
            auto *page = new QWidget(tabs);
            auto *lay = new QVBoxLayout(page);
            content->setParent(page);
            lay->addWidget(content);
            lay->addStretch();
            return OpenSWMM::Ui::wrapInScrollArea(page, tabs);
        };

        QVector<OpenSWMM::Render::AttributeField> fields;
        if (auto *prov = dynamic_cast<OpenSWMM::Render::IAttributeProvider *>(m_layer.data()))
            fields = prov->availableAttributes(cat);
        const bool sizeable =
            (qobject_cast<OpenSWMM::Render::PointFeatureSublayerStyle *>(fstyle) ||
             qobject_cast<OpenSWMM::Render::LineFeatureSublayerStyle *>(fstyle)) &&
            std::any_of(fields.cbegin(), fields.cend(),
                        [](const auto &f) { return f.isDynamic && f.type != QMetaType::QString; });
        if (sizeable)
            tabs->addTab(topAligned(new SizeChannelEditor(fstyle, fields)), tr("Size"));

        auto *arrows = new FlowArrowEditor(m_layer.data(), cat);
        if (arrows->hasChannel())
            tabs->addTab(topAligned(arrows), tr("Arrows"));
        else
            delete arrows;

        tabs->addTab(topAligned(makeSublayerLabelBox(fstyle, m_layer.data(), cat, nullptr)),
                     tr("Labels"));

        // Keep the user on the same tab when flipping between kinds.
        for (int i = 0; i < tabs->count(); ++i)
            if (tabs->tabText(i) == m_lastKindTab)
                tabs->setCurrentIndex(i);
        connect(tabs, &QTabWidget::currentChanged, this,
                [this, tabs](int i) { m_lastKindTab = tabs->tabText(i); });

        m_stack->addWidget(tabs);
        m_stack->setCurrentWidget(tabs);
    } else {
        m_stack->addWidget(tab);
        m_stack->setCurrentWidget(tab);
    }
}

void KindTreeSymbologyPanel::focusKind(const QString &routingId)
{
    if (routingId.isEmpty() || !m_model)
        return;
    // Walk every row at every depth looking for a matching routing id.
    /**
     * @brief Find the first exact routing ID by depth-first row traversal. Argument `parent`:
     * required borrowed model item, starting with invisible root. Returns: true after selecting a
     * match, false after exhausting descendants. Selection triggers normal editor mounting; null
     * children are skipped.
     */
    std::function<bool(QStandardItem *)> walk = [&](QStandardItem *parent) -> bool {
        for (int r = 0; r < parent->rowCount(); ++r) {
            auto *child = parent->child(r, 0);
            if (!child)
                continue;
            if (child->data(kRoutingRole).toString() == routingId) {
                m_tree->setCurrentIndex(m_model->indexFromItem(child));
                return true;
            }
            if (walk(child))
                return true;
        }
        return false;
    };
    walk(m_model->invisibleRootItem());
}

} // namespace openswmmvis::ui
