/**
 * @file      meshattributeassigndialog.cpp
 * @brief     Assign per-cell 2D mesh parameters from a GIS source: a raster band or a vector
 *            layer's attribute field, mapped onto the mesh cells in one undoable step.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/meshattributeassigndialog.h"

#include "layers/gisrasterlayer.h"
#include "layers/gisvectorlayer.h"
#include "layers/swmm2dmeshlayer.h"
#include "map/imapsurface.h"
#include "map/mapundostack.h"
#include "map/meshcommands.h"
#include "map/spatialreferencesystem.h"
#include "mesh/dtmsampler.h"
#include "mesh/meshcellgeom.h"
#include "mesh/meshcellstats.h"
#include "mesh/meshcellparams.h"
#include "mesh/meshobjectref.h"
#include "selection/selectionmanager.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

#include <gdal_priv.h>
#include <ogr_geometry.h>
#include <ogr_spatialref.h>
#include <ogrsf_frmts.h>

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include "ui/util/fileopendialog.h"
#include "ui/util/tableclipboard.h"
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QProgressBar>
#include <QPromise>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QStyledItemDelegate>
#include <QStyleOptionViewItem>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

namespace openswmmvis::ui
{

namespace
{

constexpr int kFootprintStride = 4;

// ---------------------------------------------------------------------------
// Lookup-table editor column layout
// ---------------------------------------------------------------------------

constexpr int kColKey1 = 0;
constexpr int kColKey2 = 1;
constexpr int kColMethod = 2;
constexpr int kColP0 = 3;
constexpr int kColDest = 8;
constexpr int kLookupCols = 9;

/*! Item-data role on a parameter cell: the name its row's method gives the slot. */
constexpr int kParamHintRole = Qt::UserRole;
/*! Item-data role on a key cell: true when the source does not carry this key. */
constexpr int kKeyUnknownRole = Qt::UserRole + 1;

/*! Pages of the source stack, in insertion order. */
constexpr int kPageRaster = 0;
constexpr int kPageVector = 1;

/**
 * @brief Paint a parameter cell's method-specific name while the cell is empty.
 * @details The column header names the parameter only while every row uses the same
 * method; in a mixed table each empty cell says what its own row expects, and the editor
 * opens with the same placeholder.
 */
class LookupParamDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        QStyledItemDelegate::paint(painter, option, index);
        if (!index.data(Qt::DisplayRole).toString().isEmpty() ||
            !(index.flags() & Qt::ItemIsEnabled))
            return;
        const QString hint = index.data(kParamHintRole).toString();
        if (hint.isEmpty())
            return;
        QStyleOptionViewItem opt = option;
        initStyleOption(&opt, index);
        const QRect rect = opt.rect.adjusted(4, 0, -4, 0);
        painter->save();
        painter->setPen(opt.palette.color(QPalette::PlaceholderText));
        painter->drawText(rect, Qt::AlignLeft | Qt::AlignVCenter,
                          opt.fontMetrics.elidedText(hint, Qt::ElideRight, rect.width()));
        painter->restore();
    }

    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &option,
                          const QModelIndex &index) const override
    {
        QWidget *editor = QStyledItemDelegate::createEditor(parent, option, index);
        if (auto *line = qobject_cast<QLineEdit *>(editor))
            line->setPlaceholderText(index.data(kParamHintRole).toString());
        return editor;
    }
};

/**
 * @brief Key cells pick from the values the source carries.
 * @details While the source's key values are known (and not truncated) the editor is a
 * combobox over them, spelled exactly as the sampling worker spells the key; otherwise the
 * cell is typed. A key the source does not carry is painted with a warning mark.
 */
class LookupKeyDelegate : public QStyledItemDelegate
{
public:
    using Provider = std::function<const openswmmvis::assignment::KeyValues *(int column)>;

    LookupKeyDelegate(Provider provider, QObject *parent)
        : QStyledItemDelegate(parent), m_provider(std::move(provider))
    {
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        if (!index.data(kKeyUnknownRole).toBool()) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }
        QStyleOptionViewItem opt = option;
        initStyleOption(&opt, index);
        opt.text = QStringLiteral("\u26A0 ") + opt.text;
        opt.palette.setColor(QPalette::Text, ThemeManager::instance()->colors().warning);
        opt.palette.setColor(QPalette::HighlightedText, ThemeManager::instance()->colors().warning);
        QStyledItemDelegate::paint(painter, opt, index);
    }

    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &option,
                          const QModelIndex &index) const override
    {
        const auto *values = m_provider ? m_provider(index.column()) : nullptr;
        if (!values || values->values.isEmpty())
            return QStyledItemDelegate::createEditor(parent, option, index);
        auto *combo = new QComboBox(parent);
        combo->setObjectName(QStringLiteral("meshAssignKeyEditor"));
        // The cell's own key, when the source lacks it, stays choosable: opening the editor
        // must not silently change the row.
        const QString current = index.data(Qt::DisplayRole).toString().trimmed();
        if (!current.isEmpty() && !values->values.contains(current, Qt::CaseInsensitive))
            combo->addItem(QStringLiteral("\u26A0 ") + current, current);
        for (const QString &v : values->values) {
            const QString label = values->labels.value(v);
            combo->addItem(label.isEmpty() ? v : QStringLiteral("%1 \u2014 %2").arg(v, label), v);
        }
        return combo;
    }

    void setEditorData(QWidget *editor, const QModelIndex &index) const override
    {
        auto *combo = qobject_cast<QComboBox *>(editor);
        if (!combo) {
            QStyledItemDelegate::setEditorData(editor, index);
            return;
        }
        const QString current = index.data(Qt::DisplayRole).toString().trimmed();
        for (int i = 0; i < combo->count(); ++i)
            if (combo->itemData(i).toString().compare(current, Qt::CaseInsensitive) == 0) {
                combo->setCurrentIndex(i);
                return;
            }
        combo->setCurrentIndex(0);
    }

    void setModelData(QWidget *editor, QAbstractItemModel *model,
                      const QModelIndex &index) const override
    {
        auto *combo = qobject_cast<QComboBox *>(editor);
        if (!combo) {
            QStyledItemDelegate::setModelData(editor, model, index);
            return;
        }
        model->setData(index, combo->currentData().toString(), Qt::EditRole);
    }

private:
    Provider m_provider;
};

/*! Break a long column label at the space nearest its middle, so five named
 *  parameter columns fit beside Key, Method and Destination without a scroll
 *  bar; the full label stays in the header tooltip. */
QString wrapHeaderLabel(const QString &label)
{
    if (label.size() <= 14)
        return label;
    const qsizetype mid = label.size() / 2;
    qsizetype best = -1;
    for (qsizetype i = label.indexOf(QLatin1Char(' ')); i >= 0;
         i = label.indexOf(QLatin1Char(' '), i + 1))
        if (best < 0 || std::abs(i - mid) < std::abs(best - mid))
            best = i;
    if (best <= 0)
        return label;
    return label.left(best) + QLatin1Char('\n') + label.mid(best + 1);
}

/*! A scroll area that asks for its content's full size: QScrollArea caps its own hint at about
 *  24 lines, which would make the settings pane scroll in a dialog with room to spare. */
class FitScrollArea : public QScrollArea
{
public:
    using QScrollArea::QScrollArea;
    QSize sizeHint() const override
    {
        if (!widget())
            return QScrollArea::sizeHint();
        const int f = 2 * frameWidth();
        return widget()->sizeHint() + QSize(f, f);
    }
};

/*! Extra height the table panel gets the first time it appears (about eight rows). */
constexpr int kTablePanelExtra = 160;

/*! Let a stack take the height of its current page only: QStackedWidget
 *  otherwise reserves the tallest page's height for every page, which leaves
 *  the one-parameter page floating in the lookup table's empty space. */
void fitStackToCurrentPage(QStackedWidget *stack)
{
    for (int i = 0; i < stack->count(); ++i) {
        QWidget *page = stack->widget(i);
        const QSizePolicy::Policy policy =
            page == stack->currentWidget() ? QSizePolicy::Preferred : QSizePolicy::Ignored;
        page->setSizePolicy(policy, policy);
    }
    stack->adjustSize();
}

/*! Method label as the lookup table offers it: None says what it does to a cell. */
QString methodChoiceLabel(mesh::InfilMethod m)
{
    if (m == mesh::InfilMethod::None)
        return QCoreApplication::translate("MeshAttributeAssignDialog", "None (no infiltration)");
    return mesh::infilMethodLabel(m);
}

} // namespace

// ===========================================================================
// Construction / UI
// ===========================================================================

MeshAttributeAssignDialog::MeshAttributeAssignDialog(SWMM2DMeshLayer *meshLayer,
                                                     IMapSurface *canvas,
                                                     SelectionManager *selection,
                                                     Source initialSource,
                                                     const QString &depthUnitLabel, QWidget *parent)
    : QDialog(parent), m_mesh(meshLayer), m_canvas(canvas), m_selection(selection),
      m_depthUnitLabel(depthUnitLabel)
{
    setObjectName(QStringLiteral("MeshAttributeAssignDialog"));
    setWindowTitle(tr("Assign 2D Cell Data"));
    buildUi(initialSource, depthUnitLabel);
    // The engine's cell ownership decides which cells can take infiltration; it is only
    // refreshed on model edits, so a Simulation Options change made since would be stale here.
    if (m_mesh)
        m_mesh->refreshInfiltrationOwnership();
    populateLayerCombos();
    // Shows the mode's page, then gates the value controls and sampling
    // choices on the source and refreshes the buttons.
    onModeChanged();
}

void MeshAttributeAssignDialog::fillParamCombo(QComboBox *combo,
                                               const QString &depthUnitLabel) const
{
    for (const mesh::CellParamSpec &s : mesh::cellParamSpecs()) {
        // The infiltration METHOD is an enumeration, not a number a raster can
        // carry; it is assigned through the classified-lookup mode instead.
        if (s.kind == mesh::CellParamSpec::Kind::Enum)
            continue;
        combo->addItem(mesh::cellParamLabel(s.key, depthUnitLabel), QVariant(s.key));
        const int row = combo->count() - 1;
        combo->setItemData(row, s.tooltip, Qt::ToolTipRole);
        if (!s.enabled) {
            if (auto *model = qobject_cast<QStandardItemModel *>(combo->model()))
                if (QStandardItem *item = model->item(row))
                    item->setFlags(item->flags() & ~Qt::ItemIsEnabled);
        }
    }
}

void MeshAttributeAssignDialog::buildTargetGroup(const QString &depthUnitLabel)
{
    // ---- One parameter ---------------------------------------------------
    m_singlePage = new QWidget(this);
    {
        auto *form = new QFormLayout(m_singlePage);
        form->setContentsMargins(0, 0, 0, 0);
        m_targetCombo = new QComboBox(m_singlePage);
        m_targetCombo->setObjectName(QStringLiteral("meshAssignTarget"));
        fillParamCombo(m_targetCombo, depthUnitLabel);
        connect(m_targetCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
                &MeshAttributeAssignDialog::onTargetChanged);
        form->addRow(tr("Parameter:"), m_targetCombo);

        // The value comes from one raster band or one vector field; only the
        // control for the chosen source is shown (onSourceChanged).
        m_bandSpin = new QSpinBox(m_singlePage);
        m_bandSpin->setObjectName(QStringLiteral("meshAssignBand"));
        m_bandSpin->setRange(1, 512);
        m_bandLbl = new QLabel(tr("From band:"), m_singlePage);
        form->addRow(m_bandLbl, m_bandSpin);

        m_fieldCombo = new QComboBox(m_singlePage);
        m_fieldCombo->setObjectName(QStringLiteral("meshAssignField"));
        m_fieldCombo->setMinimumWidth(220);
        connect(m_fieldCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
                [this](int) { updateButtons(); });
        m_fieldLbl = new QLabel(tr("From field:"), m_singlePage);
        form->addRow(m_fieldLbl, m_fieldCombo);
    }

    // ---- Several parameters ----------------------------------------------
    m_multiPage = new QWidget(this);
    {
        auto *hint = new QVBoxLayout(m_multiPage);
        hint->setContentsMargins(0, 0, 0, 0);
        auto *label = new QLabel(tr("Pick each parameter and the band or field that fills it "
                                    "in the table below."),
                                 m_multiPage);
        label->setWordWrap(true);
        hint->addWidget(label);
    }
    // The table and its buttons live in the dialog's lower, resizable panel (buildUi).
    m_targetTablePage = new QWidget(this);
    {
        auto *v = new QVBoxLayout(m_targetTablePage);
        v->setContentsMargins(0, 0, 0, 0);
        m_targetTable = new QTableWidget(0, 2, m_targetTablePage);
        m_targetTable->setObjectName(QStringLiteral("meshAssignTargetTable"));
        m_targetTable->setHorizontalHeaderLabels({tr("Parameter"), tr("Band")});
        m_targetTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        m_targetTable->verticalHeader()->setVisible(false);
        m_targetTable->setSelectionBehavior(QAbstractItemView::SelectRows);
        m_targetTable->setMinimumHeight(110);
        m_targetTable->setToolTip(
            tr("One row per parameter: pick the mesh parameter and the raster "
               "band (or vector field) that supplies it. All rows are written "
               "as a single undoable assignment."));
        openswmmvis::ui::TableClipboardOptions targetClip;
        targetClip.appendRow = [this] {
            onAddTargetRow();
            return true;
        };
        openswmmvis::ui::TableClipboard::install(m_targetTable, targetClip);
        v->addWidget(m_targetTable, 1);

        auto *row = new QHBoxLayout;
        m_addTargetBtn = new QPushButton(tr("Add"), m_targetTablePage);
        m_addTargetBtn->setObjectName(QStringLiteral("meshAssignAddTarget"));
        m_delTargetBtn = new QPushButton(tr("Remove"), m_targetTablePage);
        m_delTargetBtn->setObjectName(QStringLiteral("meshAssignRemoveTarget"));
        connect(m_addTargetBtn, &QPushButton::clicked, this,
                &MeshAttributeAssignDialog::onAddTargetRow);
        connect(m_delTargetBtn, &QPushButton::clicked, this,
                &MeshAttributeAssignDialog::onRemoveTargetRow);
        row->addWidget(m_addTargetBtn);
        row->addWidget(m_delTargetBtn);
        row->addStretch();
        v->addLayout(row);
    }
}

void MeshAttributeAssignDialog::buildLookupGroup()
{
    m_lookupPage = new QWidget(this);
    auto *v = new QVBoxLayout(m_lookupPage);
    v->setContentsMargins(0, 0, 0, 0);

    auto *keys = new QFormLayout;
    auto *k1Row = new QHBoxLayout;
    m_key1Combo = new QComboBox(m_lookupPage);
    m_key1Combo->setObjectName(QStringLiteral("meshAssignKey1Field"));
    connect(m_key1Combo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
        requestKeyValues();
        updateButtons();
    });
    m_key1BandSpin = new QSpinBox(m_lookupPage);
    m_key1BandSpin->setObjectName(QStringLiteral("meshAssignKey1Band"));
    m_key1BandSpin->setRange(1, 512);
    connect(m_key1BandSpin, qOverload<int>(&QSpinBox::valueChanged), this,
            &MeshAttributeAssignDialog::requestKeyValues);
    k1Row->addWidget(m_key1Combo, 1);
    k1Row->addWidget(m_key1BandSpin);
    m_key1Label = new QLabel(tr("Key field:"), m_lookupPage);
    keys->addRow(m_key1Label, k1Row);

    m_twoKeyCheck = new QCheckBox(tr("Second key"), m_lookupPage);
    m_twoKeyCheck->setToolTip(tr("Key rows by two fields or bands together, e.g. Curve Number "
                                 "by land use × hydrologic soil group."));
    m_twoKeyCheck->setObjectName(QStringLiteral("meshAssignTwoKey"));
    connect(m_twoKeyCheck, &QCheckBox::toggled, this, &MeshAttributeAssignDialog::onTwoKeyToggled);
    keys->addRow(QString(), m_twoKeyCheck);

    auto *k2Row = new QHBoxLayout;
    m_key2Combo = new QComboBox(m_lookupPage);
    m_key2Combo->setObjectName(QStringLiteral("meshAssignKey2Field"));
    connect(m_key2Combo, qOverload<int>(&QComboBox::currentIndexChanged), this,
            &MeshAttributeAssignDialog::requestKeyValues);
    m_key2BandSpin = new QSpinBox(m_lookupPage);
    m_key2BandSpin->setObjectName(QStringLiteral("meshAssignKey2Band"));
    m_key2BandSpin->setRange(1, 512);
    m_key2BandSpin->setValue(2);
    connect(m_key2BandSpin, qOverload<int>(&QSpinBox::valueChanged), this,
            &MeshAttributeAssignDialog::requestKeyValues);
    k2Row->addWidget(m_key2Combo, 1);
    k2Row->addWidget(m_key2BandSpin);
    m_key2Label = new QLabel(tr("Second key field:"), m_lookupPage);
    keys->addRow(m_key2Label, k2Row);
    // What the key combos offer: read from the source in the background.
    m_keyValuesLbl = new QLabel(m_lookupPage);
    m_keyValuesLbl->setObjectName(QStringLiteral("meshAssignKeyValues"));
    m_keyValuesLbl->setWordWrap(true);
    keys->addRow(QString(), m_keyValuesLbl);
    v->addLayout(keys);
    m_keyRefresh = new QTimer(this);
    m_keyRefresh->setSingleShot(true);
    m_keyRefresh->setInterval(0);
    connect(m_keyRefresh, &QTimer::timeout, this, &MeshAttributeAssignDialog::startKeyValues);

    // The table and its buttons live in the dialog's lower, resizable panel (buildUi).
    m_lookupTablePage = new QWidget(this);
    auto *tv = new QVBoxLayout(m_lookupTablePage);
    tv->setContentsMargins(0, 0, 0, 0);
    m_lookupTable = new QTableWidget(0, kLookupCols, m_lookupTablePage);
    m_lookupTable->setObjectName(QStringLiteral("meshAssignLookupTable"));
    // Parameter headers are placeholders: refreshLookupHeaders() names them
    // after the methods in use.
    m_lookupTable->setHorizontalHeaderLabels(
        {tr("Key"), tr("Key 2"), tr("Method"), tr("Parameter 1"), tr("Parameter 2"),
         tr("Parameter 3"), tr("Parameter 4"), tr("Parameter 5"), tr("Destination")});
    m_lookupTable->setItemDelegate(new LookupParamDelegate(m_lookupTable));
    auto *keyDelegate = new LookupKeyDelegate(
        [this](int column) { return keyValuesFor(column == kColKey2 ? 1 : 0); }, m_lookupTable);
    m_lookupTable->setItemDelegateForColumn(kColKey1, keyDelegate);
    m_lookupTable->setItemDelegateForColumn(kColKey2, keyDelegate);
    connect(m_lookupTable, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *item) {
        if (!m_markingKeys && item && (item->column() == kColKey1 || item->column() == kColKey2))
            markUnknownKeys();
    });
    m_lookupTable->verticalHeader()->setVisible(false);
    m_lookupTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_lookupTable->setMinimumHeight(110);
    m_lookupTable->setToolTip(
        tr("Each row maps a key value to a complete infiltration row: method, its "
           "parameters (project units, exactly as in [INFILTRATION]) and destination. "
           "Parameter columns are named after the method once every row uses the same "
           "one. The first row decides what cells with an unlisted key receive: nothing "
           "(left unchanged), no infiltration (None), or a method."));
    openswmmvis::ui::TableClipboardOptions lookupClip;
    lookupClip.appendRow = [this] {
        onAddLookupRow();
        return true;
    };
    openswmmvis::ui::TableClipboard::install(m_lookupTable, lookupClip);
    tv->addWidget(m_lookupTable, 1);

    auto *row = new QHBoxLayout;
    auto *addBtn = new QPushButton(tr("Add Row"), m_lookupTablePage);
    addBtn->setObjectName(QStringLiteral("meshAssignLookupAdd"));
    m_fillBtn = new QPushButton(tr("Add Rows for Every Value"), m_lookupTablePage);
    m_fillBtn->setObjectName(QStringLiteral("meshAssignLookupFill"));
    m_fillBtn->setToolTip(tr("One row per value the source carries that the table does not "
                             "list yet; each takes the previous row's method."));
    m_fillBtn->hide();
    connect(m_fillBtn, &QPushButton::clicked, this, &MeshAttributeAssignDialog::onFillLookupRows);
    auto *delBtn = new QPushButton(tr("Remove Row"), m_lookupTablePage);
    delBtn->setObjectName(QStringLiteral("meshAssignLookupRemove"));
    auto *loadBtn = new QPushButton(tr("Load CSV…"), m_lookupTablePage);
    loadBtn->setObjectName(QStringLiteral("meshAssignLookupLoad"));
    auto *saveBtn = new QPushButton(tr("Save CSV…"), m_lookupTablePage);
    saveBtn->setObjectName(QStringLiteral("meshAssignLookupSave"));
    loadBtn->setToolTip(tr("Load an agency standard lookup table."));
    connect(addBtn, &QPushButton::clicked, this, &MeshAttributeAssignDialog::onAddLookupRow);
    connect(delBtn, &QPushButton::clicked, this, &MeshAttributeAssignDialog::onRemoveLookupRow);
    connect(loadBtn, &QPushButton::clicked, this, &MeshAttributeAssignDialog::onLoadLookupCsv);
    connect(saveBtn, &QPushButton::clicked, this, &MeshAttributeAssignDialog::onSaveLookupCsv);
    row->addWidget(addBtn);
    row->addWidget(m_fillBtn);
    row->addWidget(delBtn);
    row->addStretch();
    row->addWidget(loadBtn);
    row->addWidget(saveBtn);
    tv->addLayout(row);

    // Seed with the unmatched-keys row (row 0) and one empty class row so the
    // table is never empty.
    mesh::InfilLookupTable seed;
    seed.entries.append(mesh::InfilLookupEntry{});
    applyLookupTable(seed);
}

void MeshAttributeAssignDialog::buildUi(Source initialSource, const QString &depthUnitLabel)
{
    auto *outer = new QVBoxLayout(this);

    // Two resizable panels: the settings on top, in two columns (Source and Assign; Sampling,
    // Write as and Apply to), and below them the mode's table, which takes the extra height.
    // Dragging the divider up lets the settings scroll so the table can grow; both splitters
    // are named, so the dialog remembers their sizes (DialogLayoutWatcher).
    m_splitter = new QSplitter(Qt::Vertical, this);
    m_splitter->setObjectName(QStringLiteral("meshAssignSplitter"));
    m_splitter->setChildrenCollapsible(false);
    m_settingsScroll = new FitScrollArea(m_splitter);
    m_settingsScroll->setObjectName(QStringLiteral("meshAssignSettingsScroll"));
    m_settingsScroll->setFrameShape(QFrame::NoFrame);
    m_settingsScroll->setWidgetResizable(true);
    m_settingsScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_settingsContent = new QWidget(m_settingsScroll);
    auto *columnsLayout = new QHBoxLayout(m_settingsContent);
    columnsLayout->setContentsMargins(0, 0, 0, 0);
    m_columns = new QSplitter(Qt::Horizontal, m_settingsContent);
    m_columns->setObjectName(QStringLiteral("meshAssignColumns"));
    m_columns->setChildrenCollapsible(false);
    columnsLayout->addWidget(m_columns);
    auto *leftColumn = new QWidget(m_columns);
    auto *left = new QVBoxLayout(leftColumn);
    left->setContentsMargins(0, 0, 0, 0);
    auto *rightColumn = new QWidget(m_columns);
    auto *right = new QVBoxLayout(rightColumn);
    right->setContentsMargins(0, 0, 0, 0);
    m_columns->addWidget(leftColumn);
    m_columns->addWidget(rightColumn);
    m_columns->setStretchFactor(0, 3);
    m_columns->setStretchFactor(1, 2);

    // ---- 1. Source -------------------------------------------------------
    auto *srcGroup = new QGroupBox(tr("Source"), this);
    srcGroup->setObjectName(QStringLiteral("meshAssignSourceGroup"));
    {
        auto *v = new QVBoxLayout(srcGroup);
        auto *kind = new QHBoxLayout;
        m_srcRaster = new QRadioButton(tr("Raster"), srcGroup);
        m_srcRaster->setObjectName(QStringLiteral("meshAssignSourceRaster"));
        m_srcVector = new QRadioButton(tr("Vector layer"), srcGroup);
        m_srcVector->setObjectName(QStringLiteral("meshAssignSourceVector"));
        auto *srcButtons = new QButtonGroup(srcGroup);
        srcButtons->addButton(m_srcRaster);
        srcButtons->addButton(m_srcVector);
        kind->addWidget(m_srcRaster);
        kind->addWidget(m_srcVector);
        kind->addStretch();
        v->addLayout(kind);

        // One page per source kind; the other is hidden rather than grayed. Unnamed on
        // purpose: it follows the source radios, so the dialog must not restore its page.
        // Maximum height: a stack otherwise counts as vertically expanding and would stretch
        // its group when the settings pane has room to spare.
        m_sourceStack = new QStackedWidget(srcGroup);
        m_sourceStack->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
        {
            auto *page = new QWidget(m_sourceStack);
            auto *form = new QFormLayout(page);
            form->setContentsMargins(0, 0, 0, 0);
            auto *rasterRow = new QHBoxLayout;
            m_rasterCombo = new QComboBox(page);
            m_rasterCombo->setObjectName(QStringLiteral("meshAssignRasterCombo"));
            m_rasterCombo->setMinimumWidth(220);
            connect(m_rasterCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
                    [this](int) {
                        requestKeyValues();
                        updateButtons();
                    });
            m_browseBtn = new QPushButton(tr("Browse…"), page);
            m_browseBtn->setObjectName(QStringLiteral("meshAssignBrowse"));
            connect(m_browseBtn, &QPushButton::clicked, this,
                    &MeshAttributeAssignDialog::onBrowseRaster);
            rasterRow->addWidget(m_rasterCombo, 1);
            rasterRow->addWidget(m_browseBtn);
            form->addRow(tr("Raster:"), rasterRow);
            m_sourceStack->addWidget(page); // kPageRaster
        }
        {
            auto *page = new QWidget(m_sourceStack);
            auto *form = new QFormLayout(page);
            form->setContentsMargins(0, 0, 0, 0);
            m_vectorCombo = new QComboBox(page);
            m_vectorCombo->setObjectName(QStringLiteral("meshAssignVectorCombo"));
            m_vectorCombo->setMinimumWidth(220);
            connect(m_vectorCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
                    [this](int) {
                        refreshVectorFields();
                        requestKeyValues();
                        updateButtons();
                    });
            form->addRow(tr("Layer:"), m_vectorCombo);

            m_selectedOnly = new QCheckBox(tr("Use selected features only"), page);
            m_selectedOnly->setObjectName(QStringLiteral("meshAssignSelectedOnly"));
            connect(m_selectedOnly, &QCheckBox::toggled, this,
                    &MeshAttributeAssignDialog::requestKeyValues);
            form->addRow(QString(), m_selectedOnly);
            m_sourceStack->addWidget(page); // kPageVector
        }
        v->addWidget(m_sourceStack);
    }
    left->addWidget(srcGroup);

    // ---- 2. What to assign -----------------------------------------------
    auto *assignGroup = new QGroupBox(tr("Assign"), this);
    assignGroup->setObjectName(QStringLiteral("meshAssignAssignGroup"));
    {
        auto *v = new QVBoxLayout(assignGroup);
        auto *modeForm = new QFormLayout;
        m_modeCombo = new QComboBox(assignGroup);
        m_modeCombo->setObjectName(QStringLiteral("meshAssignMode"));
        m_modeCombo->addItem(tr("One parameter"), int(Mode::SingleNumeric));
        m_modeCombo->setItemData(0, tr("One raster band or vector field fills one cell parameter."),
                                 Qt::ToolTipRole);
        m_modeCombo->addItem(tr("Several parameters"), int(Mode::MultiNumeric));
        m_modeCombo->setItemData(1,
                                 tr("One band or field per parameter (Horton's f0, fmin and "
                                    "decay together), written as a single undo step."),
                                 Qt::ToolTipRole);
        m_modeCombo->addItem(tr("Infiltration by class (lookup table)"),
                             int(Mode::ClassifiedInfil));
        m_modeCombo->setItemData(2,
                                 tr("A class key (land use, hydrologic soil group) picks a "
                                    "whole infiltration row from a lookup table. A single "
                                    "number cannot carry a method and its parameters."),
                                 Qt::ToolTipRole);
        m_modeCombo->setToolTip(tr("What the source fills: one parameter, several, or a "
                                   "complete infiltration row per class."));
        connect(m_modeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
                &MeshAttributeAssignDialog::onModeChanged);
        modeForm->addRow(tr("Mode:"), m_modeCombo);
        v->addLayout(modeForm);

        buildTargetGroup(depthUnitLabel);
        buildLookupGroup();
        // Unnamed on purpose: the page follows the mode combo, never a remembered index.
        m_assignStack = new QStackedWidget(assignGroup);
        m_assignStack->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
        m_assignStack->addWidget(m_singlePage);
        m_assignStack->addWidget(m_multiPage);
        m_assignStack->addWidget(m_lookupPage);
        v->addWidget(m_assignStack);

        // Raster value conversion — numeric modes only. Class keys are matched
        // verbatim and vector fields are already in project units.
        m_rasterValuesRow = new QWidget(assignGroup);
        m_rasterValuesRow->setObjectName(QStringLiteral("meshAssignRasterValues"));
        auto *conv = new QHBoxLayout(m_rasterValuesRow);
        conv->setContentsMargins(0, 0, 0, 0);
        m_scaleSpin = new QDoubleSpinBox(m_rasterValuesRow);
        m_scaleSpin->setObjectName(QStringLiteral("meshAssignScale"));
        m_scaleSpin->setRange(-1e6, 1e6);
        m_scaleSpin->setDecimals(6);
        m_scaleSpin->setValue(1.0);
        m_scaleSpin->setToolTip(tr("Sampled value is multiplied by this before assignment "
                                   "(e.g. 0.01 for a depth raster stored in centimeters)."));
        m_offsetSpin = new QDoubleSpinBox(m_rasterValuesRow);
        m_offsetSpin->setObjectName(QStringLiteral("meshAssignOffset"));
        m_offsetSpin->setRange(-1e6, 1e6);
        m_offsetSpin->setDecimals(6);
        m_offsetSpin->setValue(0.0);
        m_offsetSpin->setToolTip(tr("Added after scaling."));
        conv->addWidget(new QLabel(tr("Raster values:"), m_rasterValuesRow));
        conv->addSpacing(8);
        conv->addWidget(new QLabel(tr("Scale"), m_rasterValuesRow));
        conv->addWidget(m_scaleSpin);
        conv->addSpacing(12);
        conv->addWidget(new QLabel(tr("Offset"), m_rasterValuesRow));
        conv->addWidget(m_offsetSpin);
        conv->addStretch();
        v->addWidget(m_rasterValuesRow);
    }
    left->addWidget(assignGroup);
    left->addStretch();

    // ---- 3. Sampling -----------------------------------------------------
    auto *samplingGroup = new QGroupBox(tr("Sampling"), this);
    samplingGroup->setObjectName(QStringLiteral("meshAssignSamplingGroup"));
    {
        auto *form = new QFormLayout(samplingGroup);
        m_samplingCombo = new QComboBox(samplingGroup);
        m_samplingCombo->setObjectName(QStringLiteral("meshAssignSampling"));
        const struct {
            Sampling s;
            QString label;
            QString hint;
        } choices[] = {
            {Sampling::Centroid, tr("Cell centroid (point sample)"),
             tr("One point sample per cell — fastest, and what earlier versions did.")},
            {Sampling::OverlayAuto, tr("Overlay — automatic (by source type)"),
             tr("Reads the whole cell footprint: majority for a categorical band or field, "
                "area-weighted mean for a continuous one. Reports what it chose.")},
            {Sampling::AreaWeightedMean, tr("Overlay — area-weighted mean"),
             tr("Whole footprint, mean weighted by covered area. Continuous values only.")},
            {Sampling::Majority, tr("Overlay — majority (largest share)"),
             tr("Whole footprint, the class covering the largest share wins. For "
                "categorical values.")},
            {Sampling::NaturalNeighbour, tr("Natural neighbor"),
             tr("For scattered point layers (soil samples, borehole logs) rather than "
                "coverages. Needs a vector source and a numeric parameter.")},
        };
        for (const auto &c : choices) {
            m_samplingCombo->addItem(c.label, int(c.s));
            m_samplingCombo->setItemData(m_samplingCombo->count() - 1, c.hint, Qt::ToolTipRole);
        }
        m_samplingCombo->setToolTip(tr("How each cell's value is read from the source. "
                                       "Choices the current source or mode cannot use are "
                                       "disabled."));
        connect(m_samplingCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
                &MeshAttributeAssignDialog::onSamplingChanged);
        form->addRow(tr("Method:"), m_samplingCombo);

        m_nnVariantCombo = new QComboBox(samplingGroup);
        m_nnVariantCombo->setObjectName(QStringLiteral("meshAssignNnVariant"));
        m_nnVariantCombo->addItem(tr("Sibson (area-stealing)"), 0);
        m_nnVariantCombo->addItem(tr("Laplace (edge-ratio)"), 1);
        m_nnVariantCombo->setToolTip(
            tr("Sibson: smooth area-based natural-neighbor coordinates.\n"
               "Laplace: faster non-Sibsonian edge/distance ratio.\n"
               "Both are undefined outside the seed convex hull; cells out there "
               "are left unchanged."));
        m_nnVariantLbl = new QLabel(tr("NN variant:"), samplingGroup);
        form->addRow(m_nnVariantLbl, m_nnVariantCombo);
    }
    right->addWidget(samplingGroup);

    // ---- 4. Write target (classified only) -------------------------------
    m_writeGroup = new QGroupBox(tr("Write as"), this);
    m_writeGroup->setObjectName(QStringLiteral("meshAssignWriteGroup"));
    {
        auto *v = new QVBoxLayout(m_writeGroup);
        m_writeOverrides = new QRadioButton(tr("Per-cell overrides"), m_writeGroup);
        m_writeOverrides->setObjectName(QStringLiteral("meshAssignWriteOverrides"));
        m_writeDefaults = new QRadioButton(tr("Region defaults (by tag)"), m_writeGroup);
        m_writeDefaults->setObjectName(QStringLiteral("meshAssignWriteDefaults"));
        auto *grp = new QButtonGroup(m_writeGroup);
        grp->addButton(m_writeOverrides);
        grp->addButton(m_writeDefaults);
        m_writeOverrides->setChecked(true);
        m_writeOverrides->setToolTip(
            tr("One [2D_INFILTRATION] row per cell. Correct when the source "
               "has no correspondence with the mesh's region tags."));
        m_writeDefaults->setToolTip(
            tr("One [2D_INFILTRATION_DEFAULTS] row per source key that names "
               "an existing region tag ([2D_TRIANGLES] TAG). Every cell in "
               "the region picks the row up by inheritance, so the "
               "assignment stays editable as regions afterwards instead of "
               "being frozen into N per-cell rows (engine D-I3). Source keys "
               "matching no region tag are reported and skipped."));
        v->addWidget(m_writeOverrides);
        v->addWidget(m_writeDefaults);

        m_keepInherited = new QCheckBox(
            tr("Leave cells that already inherit these values unchanged"), m_writeGroup);
        m_keepInherited->setObjectName(QStringLiteral("meshAssignKeepInherited"));
        m_keepInherited->setChecked(true);
        m_keepInherited->setToolTip(
            tr("Preserves tag inheritance (engine D-I3): a cell whose region "
               "default already resolves to the row being assigned keeps "
               "tracking its region instead of being frozen into a per-cell "
               "copy, so a later region-level edit still reaches it."));
        v->addWidget(m_keepInherited);

        // Region-defaults writing never materializes an override, so the
        // "leave inheriting cells alone" guard has nothing to guard.
        connect(m_writeDefaults, &QRadioButton::toggled, m_keepInherited,
                [this](bool on) { m_keepInherited->setEnabled(!on); });
    }
    right->addWidget(m_writeGroup);

    // ---- 5. Scope --------------------------------------------------------
    {
        auto *scopeGroup = new QGroupBox(tr("Apply to"), this);
        scopeGroup->setObjectName(QStringLiteral("meshAssignScopeGroup"));
        auto *column = new QVBoxLayout(scopeGroup);
        auto *row = new QHBoxLayout();
        column->addLayout(row);
        m_scopeAll = new QRadioButton(tr("All cells"), scopeGroup);
        m_scopeAll->setObjectName(QStringLiteral("meshAssignScopeAll"));
        m_scopeSelected = new QRadioButton(tr("Selected cells"), scopeGroup);
        m_scopeSelected->setObjectName(QStringLiteral("meshAssignScopeSelected"));
        auto *grp = new QButtonGroup(scopeGroup);
        grp->addButton(m_scopeAll);
        grp->addButton(m_scopeSelected);
        row->addWidget(m_scopeAll);
        row->addWidget(m_scopeSelected);
        row->addStretch();
        m_scopeAll->setChecked(true);
        // "Selected cells" is only meaningful with a live cell selection —
        // count it directly (scopeTriangles() answers for the current radio,
        // which is not set yet).
        int nSelected = 0;
        if (m_selection) {
            for (const SWMMObjectRef &ref : m_selection->selection())
                if (ref.objectType == SWMMObjectRef::MeshCell)
                    ++nSelected;
        }
        m_scopeSelected->setEnabled(nSelected > 0);
        m_scopeSelected->setText(tr("Selected cells (%1)").arg(nSelected));
        // What the engine's cell ownership means for this scope (refreshOwnershipNote).
        m_ownershipNote = new QLabel(scopeGroup);
        m_ownershipNote->setObjectName(QStringLiteral("meshAssignOwnershipNote"));
        m_ownershipNote->setWordWrap(true);
        m_ownershipNote->hide();
        column->addWidget(m_ownershipNote);
        connect(m_scopeAll, &QRadioButton::toggled, this,
                &MeshAttributeAssignDialog::refreshOwnershipNote);
        connect(m_scopeSelected, &QRadioButton::toggled, this,
                &MeshAttributeAssignDialog::refreshOwnershipNote);
        right->addWidget(scopeGroup);
        right->addStretch();
    }
    m_settingsScroll->setWidget(m_settingsContent);

    // ---- 6. The mode's table (lower panel) -------------------------------
    m_tableGroup = new QGroupBox(tr("Lookup table"), m_splitter);
    m_tableGroup->setObjectName(QStringLiteral("meshAssignTableGroup"));
    {
        auto *v = new QVBoxLayout(m_tableGroup);
        m_tableStack = new QStackedWidget(m_tableGroup);
        m_tableStack->addWidget(m_targetTablePage);
        m_tableStack->addWidget(m_lookupTablePage);
        v->addWidget(m_tableStack);
    }
    m_splitter->addWidget(m_settingsScroll);
    m_splitter->addWidget(m_tableGroup);
    m_splitter->setStretchFactor(0, 0);
    m_splitter->setStretchFactor(1, 1);
    outer->addWidget(m_splitter, 1);
    m_splitFit = new QTimer(this);
    m_splitFit->setSingleShot(true);
    m_splitFit->setInterval(0);
    connect(m_splitFit, &QTimer::timeout, this, &MeshAttributeAssignDialog::splitSettingsAndTable);

    m_statusLbl = new QLabel(tr("Choose a source and what to assign, then Preview."), this);
    m_statusLbl->setObjectName(QStringLiteral("meshAssignStatus"));
    m_statusLbl->setWordWrap(true);
    outer->addWidget(m_statusLbl);

    m_progress = new QProgressBar(this);
    m_progress->setVisible(false);
    outer->addWidget(m_progress);

    auto *buttons = new QDialogButtonBox(this);
    m_previewBtn = buttons->addButton(tr("Preview"), QDialogButtonBox::ActionRole);
    m_previewBtn->setObjectName(QStringLiteral("meshAssignPreview"));
    m_applyBtn = buttons->addButton(tr("Apply"), QDialogButtonBox::AcceptRole);
    m_applyBtn->setObjectName(QStringLiteral("meshAssignApply"));
    m_closeBtn = buttons->addButton(QDialogButtonBox::Close);
    m_closeBtn->setObjectName(QStringLiteral("meshAssignClose"));
    connect(m_previewBtn, &QPushButton::clicked, this, &MeshAttributeAssignDialog::onPreview);
    connect(m_applyBtn, &QPushButton::clicked, this, &MeshAttributeAssignDialog::onApply);
    connect(buttons, &QDialogButtonBox::rejected, this,
            &MeshAttributeAssignDialog::onCancelOrClose);
    outer->addWidget(buttons);

    m_srcRaster->setChecked(initialSource == Source::Raster);
    m_srcVector->setChecked(initialSource == Source::Vector);
    // Wired last: every control the slot touches exists now.
    connect(m_srcRaster, &QRadioButton::toggled, this, &MeshAttributeAssignDialog::onSourceChanged);
    m_uiReady = true;
    // Never narrower than the two columns: the settings scroll vertically, not sideways.
    m_settingsScroll->setMinimumWidth(m_settingsContent->minimumSizeHint().width());
    resize(960, sizeHint().height());
}

void MeshAttributeAssignDialog::populateLayerCombos()
{
    if (!m_canvas)
        return;
    for (OpenSWMMVisLayer *l : m_canvas->layers()) {
        if (auto *r = qobject_cast<GISRasterLayer *>(l))
            m_rasterCombo->addItem(r->name(),
                                   QVariant::fromValue<quintptr>(reinterpret_cast<quintptr>(r)));
        else if (auto *v = qobject_cast<GISVectorLayer *>(l))
            m_vectorCombo->addItem(v->name(),
                                   QVariant::fromValue<quintptr>(reinterpret_cast<quintptr>(v)));
    }
    refreshVectorFields();
}

void MeshAttributeAssignDialog::refreshVectorFields()
{
    // Reachable from m_vectorCombo's currentIndexChanged while buildUi() is
    // still creating the controls this fills.
    if (!m_uiReady)
        return;
    const QString prevField = m_fieldCombo->currentText();
    const QString prevKey1 = m_key1Combo->currentText();
    const QString prevKey2 = m_key2Combo->currentText();
    m_fieldCombo->clear();
    m_key1Combo->clear();
    m_key2Combo->clear();
    if (!m_vectorCombo || m_vectorCombo->currentIndex() < 0)
        return;
    auto *v = reinterpret_cast<GISVectorLayer *>(m_vectorCombo->currentData().value<quintptr>());
    if (!v)
        return;
    const QStringList fields = v->fieldNames();
    m_fieldCombo->addItems(fields);
    m_key1Combo->addItems(fields);
    m_key2Combo->addItems(fields);
    auto restore = [](QComboBox *c, const QString &prev) {
        const int i = c->findText(prev);
        if (i >= 0)
            c->setCurrentIndex(i);
    };
    restore(m_fieldCombo, prevField);
    restore(m_key1Combo, prevKey1);
    restore(m_key2Combo, prevKey2);

    // Re-key the multi-target rows against the new field list.
    for (int row = 0; row < m_targetTable->rowCount(); ++row)
        if (auto *cb = qobject_cast<QComboBox *>(m_targetTable->cellWidget(row, 1))) {
            const QString prev = cb->currentText();
            cb->clear();
            cb->addItems(fields);
            restore(cb, prev);
        }
}

// ===========================================================================
// Mode / source / sampling wiring
// ===========================================================================

MeshAttributeAssignDialog::Mode MeshAttributeAssignDialog::currentMode() const
{
    return Mode(m_modeCombo->currentData().toInt());
}

MeshAttributeAssignDialog::Sampling MeshAttributeAssignDialog::currentSampling() const
{
    return Sampling(m_samplingCombo->currentData().toInt());
}

void MeshAttributeAssignDialog::onModeChanged()
{
    const Mode m = currentMode();
    m_assignStack->setCurrentWidget(m == Mode::SingleNumeric  ? m_singlePage
                                    : m == Mode::MultiNumeric ? m_multiPage
                                                              : m_lookupPage);
    fitStackToCurrentPage(m_assignStack);
    m_writeGroup->setVisible(m == Mode::ClassifiedInfil);
    // One parameter has no table; the other modes show theirs in the lower panel.
    m_tableGroup->setVisible(m != Mode::SingleNumeric);
    if (m == Mode::MultiNumeric) {
        m_tableStack->setCurrentWidget(m_targetTablePage);
        m_tableGroup->setTitle(tr("Parameters to fill"));
    } else if (m == Mode::ClassifiedInfil) {
        m_tableStack->setCurrentWidget(m_lookupTablePage);
        m_tableGroup->setTitle(tr("Lookup table"));
    }

    if (m == Mode::MultiNumeric && m_targetTable->rowCount() == 0)
        onAddTargetRow();

    // The band / field / scale controls and the sampling choices are gated on
    // the source as well as the mode.
    onSourceChanged();
}

void MeshAttributeAssignDialog::refreshSamplingChoices()
{
    auto *model = qobject_cast<QStandardItemModel *>(m_samplingCombo->model());
    if (!model)
        return;
    const bool classified = currentMode() == Mode::ClassifiedInfil;
    const bool raster = m_srcRaster->isChecked();
    // Natural neighbor interpolates a continuous surface from scattered
    // points: it needs a vector source and a numeric target. An area-weighted
    // mean of a class code is meaningless.
    const struct {
        Sampling sampling;
        bool allowed;
    } rules[] = {
        {Sampling::NaturalNeighbour, !classified && !raster},
        {Sampling::AreaWeightedMean, !classified},
    };
    for (const auto &rule : rules) {
        const int row = m_samplingCombo->findData(int(rule.sampling));
        if (QStandardItem *item = row >= 0 ? model->item(row) : nullptr)
            item->setFlags(rule.allowed ? (item->flags() | Qt::ItemIsEnabled)
                                        : (item->flags() & ~Qt::ItemIsEnabled));
        if (!rule.allowed && currentSampling() == rule.sampling)
            m_samplingCombo->setCurrentIndex(m_samplingCombo->findData(int(Sampling::Centroid)));
    }
    onSamplingChanged();
}

void MeshAttributeAssignDialog::onSamplingChanged()
{
    const bool nn = currentSampling() == Sampling::NaturalNeighbour;
    m_nnVariantCombo->setVisible(nn);
    m_nnVariantLbl->setVisible(nn);
    fitHeightToContents();
    updateButtons();
}

void MeshAttributeAssignDialog::onSourceChanged()
{
    if (!m_uiReady)
        return;
    requestKeyValues(); // the key combos follow the source (and the mode, which lands here)
    const bool raster = m_srcRaster->isChecked();
    const Mode mode = currentMode();
    const bool numeric = mode != Mode::ClassifiedInfil;
    m_sourceStack->setCurrentIndex(raster ? kPageRaster : kPageVector);
    fitStackToCurrentPage(m_sourceStack);

    // One parameter: the value comes from a band or from a field.
    m_bandLbl->setVisible(raster);
    m_bandSpin->setVisible(raster);
    m_fieldLbl->setVisible(!raster);
    m_fieldCombo->setVisible(!raster);
    // Scale / offset convert raster numbers; class keys are matched verbatim.
    m_rasterValuesRow->setVisible(raster && numeric);

    // The classified key comes from a field for vectors and from a band for
    // rasters — show only the control that applies.
    m_key1Combo->setVisible(!raster);
    m_key2Combo->setVisible(!raster);
    m_key1BandSpin->setVisible(raster);
    m_key2BandSpin->setVisible(raster);
    m_key1Label->setText(raster ? tr("Key band:") : tr("Key field:"));
    m_key2Label->setText(raster ? tr("Second key band:") : tr("Second key field:"));

    // Several parameters: each row pairs its parameter with a band (raster)
    // or a field (vector), so the second column's editor changes with the
    // source.
    if (QTableWidgetItem *header = m_targetTable->horizontalHeaderItem(1))
        header->setText(raster ? tr("Band") : tr("Field"));
    for (int row = 0; row < m_targetTable->rowCount(); ++row)
        setTargetRowSourceWidget(row);

    refreshSamplingChoices(); // ends in onSamplingChanged() → fitHeightToContents()
}

void MeshAttributeAssignDialog::fitHeightToContents()
{
    if (!m_uiReady)
        return;
    // Pages and rows were just shown or hidden, often while the dialog itself
    // is still hidden. A hidden widget does not report such a change upward
    // (updateGeometry() is a no-op on it), so the stacks and every top-level
    // section refresh their cached hints by hand; otherwise the dialog keeps
    // the tallest page's height as its minimum and the sections stretch into
    // the leftover space.
    // Refresh every cached hint from the stacks up to the dialog, innermost first: the layout
    // items cache their widgets' hints, and nothing else clears them while the dialog is hidden.
    for (QStackedWidget *stack : {m_sourceStack, m_assignStack, m_tableStack}) {
        for (int i = 0; i < stack->count(); ++i) {
            if (QLayout *pageLayout = stack->widget(i)->layout())
                pageLayout->invalidate();
            stack->widget(i)->updateGeometry();
        }
        stack->updateGeometry();
    }
    for (QGroupBox *section : findChildren<QGroupBox *>())
        section->updateGeometry();
    for (int i = 0; i < m_columns->count(); ++i) {
        m_columns->widget(i)->layout()->invalidate();
        m_columns->widget(i)->updateGeometry();
    }
    for (QWidget *w :
         {static_cast<QWidget *>(m_columns), m_settingsContent,
          static_cast<QWidget *>(m_settingsScroll), static_cast<QWidget *>(m_splitter)})
        w->updateGeometry();
    m_settingsContent->layout()->invalidate();
    m_settingsContent->layout()->activate();
    layout()->invalidate();
    layout()->activate();

    // Without a table the dialog is just its settings (the width the user chose is kept).
    if (!m_tableGroup->isVisibleTo(this)) {
        m_tableWasShown = false;
        resize(width(), sizeHint().height());
        return;
    }
    // The table appeared: give it room once; afterwards the user's height is kept.
    if (!m_tableWasShown) {
        m_tableWasShown = true;
        resize(width(), std::max(height(), sizeHint().height() + kTablePanelExtra));
        layout()->invalidate();
        layout()->activate();
    }
    splitSettingsAndTable();
    // A visible window may only take its new size after this returns; split again then.
    m_splitFit->start();
}

void MeshAttributeAssignDialog::splitSettingsAndTable()
{
    if (!m_uiReady || !m_tableGroup->isVisibleTo(this))
        return;
    // The settings pane shows all of its content and the table takes the rest; a drag of the
    // divider holds until the settings change shape again.
    const int total = std::max(1, m_splitter->height() - m_splitter->handleWidth());
    const int tableMin = m_tableGroup->minimumSizeHint().height();
    // Measured at the pane's actual width: wrapped labels report a taller hint than they need.
    const int width = m_settingsScroll->viewport()->width();
    const int need = (m_settingsContent->hasHeightForWidth() && width > 0
                          ? m_settingsContent->heightForWidth(width)
                          : m_settingsContent->sizeHint().height()) +
                     2 * m_settingsScroll->frameWidth();
    const int settings = std::min(need, std::max(0, total - tableMin));
    m_splitter->setSizes({settings, total - settings});
}

void MeshAttributeAssignDialog::onTargetChanged()
{
    updateButtons();
}

void MeshAttributeAssignDialog::onBrowseRaster()
{
    const QString path = openswmmvis::ui::FileOpenDialog::getOpenFileName(
        QStringLiteral("raster"), this, tr("Select Raster"), QString(),
        tr("Raster files (*.tif *.tiff *.asc *.img *.vrt *.nc);;All files (*)"));
    if (path.isEmpty())
        return;
    m_browsedRasterPath = path;
    m_rasterCombo->addItem(QFileInfo(path).fileName(), QVariant(path));
    m_rasterCombo->setCurrentIndex(m_rasterCombo->count() - 1);
    updateButtons();
}

void MeshAttributeAssignDialog::updateButtons()
{
    // The lookup-table editor is seeded during buildUi(), before the button
    // box exists; it re-enters here through onAddLookupRow().
    if (!m_uiReady)
        return;
    if (m_watcher && m_watcher->isRunning())
        return;

    const Mode mode = currentMode();
    const bool raster = m_srcRaster->isChecked();
    bool targetOk = false;
    if (mode == Mode::SingleNumeric) {
        const QByteArray key = m_targetCombo->currentData().toByteArray();
        const mesh::CellParamSpec *spec = mesh::cellParamSpec(key);
        targetOk = spec && spec->enabled;
        if (spec && !spec->enabled)
            m_statusLbl->setText(spec->tooltip);
    } else if (mode == Mode::MultiNumeric) {
        targetOk = !collectTargetKeys().isEmpty();
    } else {
        // A table assigns something when it has a class row or when its
        // unmatched-keys row assigns (possibly an explicit None).
        targetOk = (m_lookupTable->rowCount() > 1 || fallbackApplies()) &&
                   (raster || m_key1Combo->currentIndex() >= 0);
    }

    const bool srcOk = raster
                           ? m_rasterCombo->currentIndex() >= 0
                           : (m_vectorCombo->currentIndex() >= 0 &&
                              (mode != Mode::SingleNumeric || m_fieldCombo->currentIndex() >= 0));
    const bool ok = m_mesh && targetOk && srcOk;
    m_previewBtn->setEnabled(ok);
    m_applyBtn->setEnabled(ok);
    refreshOwnershipNote();
}

// ===========================================================================
// Multi-target table
// ===========================================================================

void MeshAttributeAssignDialog::setTargetRowSourceWidget(int row)
{
    if (row < 0 || row >= m_targetTable->rowCount())
        return;
    if (m_srcRaster->isChecked()) {
        auto *band = new QSpinBox(m_targetTable);
        band->setRange(1, 512);
        band->setValue(row + 1);
        m_targetTable->setCellWidget(row, 1, band);
    } else {
        auto *field = new QComboBox(m_targetTable);
        if (auto *v =
                reinterpret_cast<GISVectorLayer *>(m_vectorCombo->currentData().value<quintptr>()))
            field->addItems(v->fieldNames());
        m_targetTable->setCellWidget(row, 1, field);
    }
}

void MeshAttributeAssignDialog::onAddTargetRow()
{
    const int row = m_targetTable->rowCount();
    m_targetTable->insertRow(row);

    auto *param = new QComboBox(m_targetTable);
    fillParamCombo(param, m_depthUnitLabel);
    connect(param, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int) { updateButtons(); });
    m_targetTable->setCellWidget(row, 0, param);

    setTargetRowSourceWidget(row);
    updateButtons();
}

void MeshAttributeAssignDialog::onRemoveTargetRow()
{
    const int row = m_targetTable->currentRow();
    if (row < 0)
        return;
    m_targetTable->removeRow(row);
    updateButtons();
}

QVector<QByteArray> MeshAttributeAssignDialog::collectTargetKeys() const
{
    QVector<QByteArray> keys;
    for (int row = 0; row < m_targetTable->rowCount(); ++row) {
        auto *param = qobject_cast<QComboBox *>(m_targetTable->cellWidget(row, 0));
        if (!param)
            continue;
        const QByteArray key = param->currentData().toByteArray();
        const mesh::CellParamSpec *spec = mesh::cellParamSpec(key);
        if (!spec || !spec->enabled)
            continue;
        keys.append(key);
    }
    return keys;
}

// ===========================================================================
// Lookup-table editor
// ===========================================================================

void MeshAttributeAssignDialog::rebuildLookupColumns()
{
    const bool two = m_twoKeyCheck->isChecked();
    m_lookupTable->setColumnHidden(kColKey2, !two);
    m_key2Combo->setEnabled(two);
    m_key2BandSpin->setEnabled(two);
    m_key2Label->setEnabled(two);
}

const MeshAttributeAssignDialog::KeyValues *
MeshAttributeAssignDialog::keyValuesFor(int column) const
{
    if (column < 0 || column > 1 || m_keyState[column] != KeyState::Ready ||
        m_keyValues[column].truncated || !m_keyValues[column].error.isEmpty())
        return nullptr;
    return &m_keyValues[column];
}

void MeshAttributeAssignDialog::requestKeyValues()
{
    if (!m_uiReady || !m_keyRefresh)
        return;
    m_keyRefresh->start(); // coalesces the bursts a source change produces
}

void MeshAttributeAssignDialog::startKeyValues()
{
    for (int column = 0; column < 2; ++column) {
        if (m_keyWatcher[column]) {
            m_keyWatcher[column]->cancel();
            m_keyWatcher[column]->disconnect(this);
            m_keyWatcher[column]->deleteLater();
            m_keyWatcher[column] = nullptr;
        }
        m_keyState[column] = KeyState::Idle;
        m_keyValues[column] = KeyValues();
    }
    const bool classified = currentMode() == Mode::ClassifiedInfil;
    Job job;
    QString err;
    const bool sourceOk = classified && collectSourceJob(&job, &err);
    if (sourceOk) {
        const bool raster = job.source == Source::Raster;
        for (int column = 0; column < (m_twoKeyCheck->isChecked() ? 2 : 1); ++column) {
            QFuture<KeyValues> future;
            if (raster) {
                const int band = column == 0 ? m_key1BandSpin->value() : m_key2BandSpin->value();
                future = QtConcurrent::run(assignment::runListRasterKeys, job.rasterPath, band,
                                           assignment::kKeyValueCap);
            } else {
                const QString field =
                    column == 0 ? m_key1Combo->currentText() : m_key2Combo->currentText();
                if (field.isEmpty())
                    continue;
                future = QtConcurrent::run(assignment::runListVectorKeys, job, field,
                                           assignment::kKeyValueCap);
            }
            m_keyState[column] = KeyState::Loading;
            auto *watcher = new QFutureWatcher<KeyValues>(this);
            m_keyWatcher[column] = watcher;
            connect(watcher, &QFutureWatcher<KeyValues>::finished, this,
                    [this, column] { onKeyValuesReady(column); });
            watcher->setFuture(future);
        }
    }
    markUnknownKeys();
    refreshKeyValuesLabel();
}

void MeshAttributeAssignDialog::onKeyValuesReady(int column)
{
    QFutureWatcher<KeyValues> *watcher = m_keyWatcher[column];
    if (!watcher || watcher->isCanceled())
        return;
    m_keyValues[column] = watcher->result();
    m_keyState[column] = KeyState::Ready;
    watcher->deleteLater();
    m_keyWatcher[column] = nullptr;
    markUnknownKeys();
    refreshKeyValuesLabel();
}

void MeshAttributeAssignDialog::refreshKeyValuesLabel()
{
    if (!m_keyValuesLbl || !m_fillBtn)
        return;
    QString text;
    const KeyValues &k1 = m_keyValues[0];
    switch (m_keyState[0]) {
    case KeyState::Idle:
        break;
    case KeyState::Loading:
        text = tr("Reading key values from the source…");
        break;
    case KeyState::Ready:
        if (!k1.error.isEmpty())
            text = k1.error;
        else if (k1.truncated)
            text =
                tr("More than %1 distinct values — keys are typed.").arg(assignment::kKeyValueCap);
        else
            text = tr("%n distinct key value(s) in the source.", nullptr, int(k1.values.size()));
        break;
    }
    m_keyValuesLbl->setText(text);
    const bool show = !text.isEmpty();
    if (show != m_keyValuesLbl->isVisibleTo(this)) {
        m_keyValuesLbl->setVisible(show);
        fitHeightToContents(); // the settings pane grows or shrinks by the line
    }
    const KeyValues *ready = keyValuesFor(0);
    m_fillBtn->setVisible(ready && !ready->values.isEmpty());
}

void MeshAttributeAssignDialog::markUnknownKeys()
{
    if (!m_lookupTable)
        return;
    m_markingKeys = true;
    const QSignalBlocker block(m_lookupTable);
    for (int row = 1; row < m_lookupTable->rowCount(); ++row) {
        for (int col : {kColKey1, kColKey2}) {
            QTableWidgetItem *item = m_lookupTable->item(row, col);
            if (!item)
                continue;
            const KeyValues *values = keyValuesFor(col == kColKey2 ? 1 : 0);
            const QString key = item->text().trimmed();
            const bool unknown = values && !key.isEmpty() &&
                                 (col == kColKey1 || m_twoKeyCheck->isChecked()) &&
                                 !values->values.contains(key, Qt::CaseInsensitive);
            item->setData(kKeyUnknownRole, unknown);
            item->setToolTip(unknown ? tr("Not present in the source: no cell will match this row.")
                                     : QString());
        }
    }
    m_markingKeys = false;
    m_lookupTable->viewport()->update();
}

QString MeshAttributeAssignDialog::firstUnusedKey() const
{
    const KeyValues *values = keyValuesFor(0);
    if (!values)
        return {};
    QSet<QString> used;
    for (int row = 1; row < m_lookupTable->rowCount(); ++row)
        if (QTableWidgetItem *item = m_lookupTable->item(row, kColKey1))
            used.insert(item->text().trimmed().toLower());
    for (const QString &v : values->values)
        if (!used.contains(v.toLower()))
            return v;
    return {};
}

void MeshAttributeAssignDialog::onFillLookupRows()
{
    const KeyValues *values = keyValuesFor(0);
    if (!values)
        return;
    // An empty seed row takes the first value instead of leaving a blank row behind.
    for (int row = 1; row < m_lookupTable->rowCount(); ++row)
        if (QTableWidgetItem *item = m_lookupTable->item(row, kColKey1);
            item && item->text().trimmed().isEmpty())
            item->setText(firstUnusedKey());
    int added = 0;
    while (!firstUnusedKey().isEmpty()) {
        onAddLookupRow(); // the new row's key defaults to the first unused value
        ++added;
    }
    m_statusLbl->setText(tr("Added %n row(s) for the source's values.", nullptr, added));
}

void MeshAttributeAssignDialog::onTwoKeyToggled()
{
    rebuildLookupColumns();
    requestKeyValues();
    updateButtons();
}

mesh::InfilMethod MeshAttributeAssignDialog::lookupRowMethod(int row, bool *unchanged) const
{
    auto *combo = qobject_cast<QComboBox *>(m_lookupTable->cellWidget(row, kColMethod));
    const QVariant data = combo ? combo->currentData() : QVariant();
    if (unchanged)
        *unchanged = !data.isValid();
    return data.isValid() ? mesh::InfilMethod(data.toInt()) : mesh::InfilMethod::None;
}

bool MeshAttributeAssignDialog::fallbackApplies() const
{
    bool unchanged = true;
    if (m_lookupTable->rowCount() > 0)
        static_cast<void>(lookupRowMethod(0, &unchanged));
    return !unchanged;
}

void MeshAttributeAssignDialog::refreshLookupHeaders()
{
    // Which methods carry parameters right now? None and "leave unchanged"
    // rows have nothing to name.
    QSet<int> methods;
    for (int row = 0; row < m_lookupTable->rowCount(); ++row) {
        bool unchanged = false;
        const mesh::InfilMethod m = lookupRowMethod(row, &unchanged);
        if (!unchanged && m != mesh::InfilMethod::None)
            methods.insert(int(m));
    }
    const bool uniform = methods.size() == 1;
    const auto only = uniform ? mesh::InfilMethod(*methods.cbegin()) : mesh::InfilMethod::None;

    for (int slot = 0; slot < mesh::kInfilMaxParams; ++slot) {
        const int col = kColP0 + slot;
        bool used = false;
        QStringList meanings;
        for (int m : std::as_const(methods)) {
            const auto method = mesh::InfilMethod(m);
            if (!mesh::infilUsesParam(method, slot))
                continue;
            used = true;
            meanings << QStringLiteral("%1: %2").arg(mesh::infilMethodLabel(method),
                                                     mesh::infilParamLabel(method, slot));
        }
        QTableWidgetItem *header = m_lookupTable->horizontalHeaderItem(col);
        if (!header)
            continue;
        if (uniform) {
            // Every row reads this column the same way: say so in the header.
            const QString label = mesh::infilParamLabel(only, slot);
            header->setText(wrapHeaderLabel(label));
            header->setToolTip(label.isEmpty()
                                   ? QString()
                                   : tr("%1 — in project units, as in [INFILTRATION].").arg(label));
        } else {
            // Methods differ: the header stays ordinal, the tooltip lists what
            // each method reads here and every empty cell hints at its own.
            header->setText(tr("Parameter %1").arg(slot + 1));
            header->setToolTip(meanings.join(QLatin1Char('\n')));
        }
        m_lookupTable->setColumnHidden(col, !used);
    }
    // Named columns take the width they need; Destination absorbs the rest.
    m_lookupTable->horizontalHeader()->resizeSections(QHeaderView::ResizeToContents);
    m_lookupTable->horizontalHeader()->setStretchLastSection(true);
}

void MeshAttributeAssignDialog::maskLookupRow(int row)
{
    bool unchanged = false;
    const mesh::InfilMethod method = lookupRowMethod(row, &unchanged);
    for (int slot = 0; slot < mesh::kInfilMaxParams; ++slot) {
        QTableWidgetItem *item = m_lookupTable->item(row, kColP0 + slot);
        if (!item)
            continue;
        const bool used = !unchanged && mesh::infilUsesParam(method, slot);
        if (used) {
            const QString label = mesh::infilParamLabel(method, slot);
            item->setFlags(item->flags() | Qt::ItemIsEnabled | Qt::ItemIsEditable);
            item->setToolTip(label);
            item->setData(kParamHintRole, label);
            if (item->text() == QStringLiteral("—"))
                item->setText(QString());
        } else {
            item->setFlags(item->flags() & ~(Qt::ItemIsEnabled | Qt::ItemIsEditable));
            item->setText(QStringLiteral("—"));
            item->setToolTip(QString());
            item->setData(kParamHintRole, QVariant());
        }
    }
    // A None row routes no water and an unchanged row writes nothing, so the
    // destination has no say.
    if (auto *dest = qobject_cast<QComboBox *>(m_lookupTable->cellWidget(row, kColDest)))
        dest->setEnabled(!unchanged && method != mesh::InfilMethod::None);
    refreshLookupHeaders();
}

void MeshAttributeAssignDialog::onAddLookupRow()
{
    const int row = m_lookupTable->rowCount();
    m_lookupTable->insertRow(row);
    const bool fallback = row == 0;

    for (int col : {kColKey1, kColKey2}) {
        // A class row starts on a key the table does not list yet (Key 2: the first value).
        QString text;
        if (!fallback) {
            if (col == kColKey1)
                text = firstUnusedKey();
            else if (const KeyValues *values = keyValuesFor(1); values && !values->values.isEmpty())
                text = values->values.first();
        }
        auto *item = new QTableWidgetItem(fallback ? tr("(unmatched keys)") : text);
        if (fallback)
            item->setFlags(item->flags() & ~Qt::ItemIsEditable);
        m_lookupTable->setItem(row, col, item);
    }
    if (fallback)
        m_lookupTable->item(row, kColKey1)
            ->setToolTip(tr("Every key the table does not list. Its method decides whether "
                            "those cells are left unchanged, switched to no infiltration, "
                            "or assigned a method."));

    auto *method = new QComboBox(m_lookupTable);
    if (fallback) {
        // Invalid item data = "write nothing to these cells".
        method->addItem(tr("Leave unchanged"), QVariant());
        method->setItemData(0,
                            tr("Cells whose key the table does not list keep their "
                               "current infiltration."),
                            Qt::ToolTipRole);
    }
    for (int m = int(mesh::InfilMethod::None); m <= int(mesh::InfilMethod::Constant); ++m) {
        method->addItem(methodChoiceLabel(mesh::InfilMethod(m)), m);
        if (m == int(mesh::InfilMethod::None))
            method->setItemData(method->count() - 1,
                                tr("Switches infiltration off for these cells: an explicit "
                                   "NONE row that also stops tag inheritance."),
                                Qt::ToolTipRole);
    }
    method->setToolTip(fallback ? tr("What cells with an unlisted key receive.")
                                : tr("Infiltration method assigned to cells carrying this key."));
    // A new class row starts with the previous row's method — tables are
    // usually uniform, and the parameter columns are already named for it.
    if (!fallback) {
        bool unchanged = false;
        const mesh::InfilMethod prev = lookupRowMethod(row - 1, &unchanged);
        if (!unchanged)
            method->setCurrentIndex(method->findData(int(prev)));
    }
    // Look the row up through the widget rather than capturing the index —
    // removing a row above this one would make a captured index point at the
    // wrong row's parameter cells.
    connect(method, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, method](int) {
        for (int rr = 0; rr < m_lookupTable->rowCount(); ++rr)
            if (m_lookupTable->cellWidget(rr, kColMethod) == method) {
                maskLookupRow(rr);
                updateButtons();
                return;
            }
    });
    m_lookupTable->setCellWidget(row, kColMethod, method);

    for (int slot = 0; slot < mesh::kInfilMaxParams; ++slot)
        m_lookupTable->setItem(row, kColP0 + slot, new QTableWidgetItem(QString()));

    auto *dest = new QComboBox(m_lookupTable);
    // Every destination is routed by the engine now; AQUIFER_2D additionally
    // needs a [2D_AQUIFER] in the model, and the engine says so by name at
    // resolve. The entries carry their hint instead of being disabled.
    for (int d = int(mesh::InfilDest::Lost); d <= int(mesh::InfilDest::Aquifer2D); ++d) {
        dest->addItem(mesh::infilDestLabel(mesh::InfilDest(d)), d);
        dest->setItemData(dest->count() - 1, mesh::infilDestHint(mesh::InfilDest(d)),
                          Qt::ToolTipRole);
    }
    m_lookupTable->setCellWidget(row, kColDest, dest);

    maskLookupRow(row);
    updateButtons();
}

void MeshAttributeAssignDialog::onRemoveLookupRow()
{
    const int row = m_lookupTable->currentRow();
    if (row <= 0)
        return; // row 0 is the unmatched-keys row and always exists
    m_lookupTable->removeRow(row);
    refreshLookupHeaders();
    updateButtons();
}

bool MeshAttributeAssignDialog::lookupParamsNumeric(QString *err) const
{
    for (int row = 0; row < m_lookupTable->rowCount(); ++row) {
        bool unchanged = false;
        const mesh::InfilMethod method = lookupRowMethod(row, &unchanged);
        if (unchanged)
            continue;
        for (int slot = 0; slot < mesh::kInfilMaxParams; ++slot) {
            if (!mesh::infilUsesParam(method, slot))
                continue;
            QTableWidgetItem *item = m_lookupTable->item(row, kColP0 + slot);
            const QString text = item ? item->text().trimmed() : QString();
            if (text.isEmpty())
                continue; // unset: the writer emits "-"
            bool ok = false;
            text.toDouble(&ok);
            if (!ok) {
                const QTableWidgetItem *key = m_lookupTable->item(row, kColKey1);
                *err = tr("Lookup row %1 (%2), %3: \"%4\" is not a number.")
                           .arg(row + 1)
                           .arg(key ? key->text() : QString(), mesh::infilParamLabel(method, slot),
                                text);
                return false;
            }
        }
    }
    return true;
}

mesh::InfilLookupTable MeshAttributeAssignDialog::collectLookupTable() const
{
    mesh::InfilLookupTable t;
    t.twoKey = m_twoKeyCheck->isChecked();
    t.key1Label = m_srcRaster->isChecked() ? tr("Band %1").arg(m_key1BandSpin->value())
                                           : m_key1Combo->currentText();
    if (t.twoKey)
        t.key2Label = m_srcRaster->isChecked() ? tr("Band %1").arg(m_key2BandSpin->value())
                                               : m_key2Combo->currentText();
    t.applyFallback = fallbackApplies();

    auto readRow = [this](int row) {
        mesh::InfilRow r;
        r.method = lookupRowMethod(row, nullptr);
        for (int slot = 0; slot < mesh::kInfilMaxParams; ++slot) {
            if (!mesh::infilUsesParam(r.method, slot))
                continue;
            if (QTableWidgetItem *item = m_lookupTable->item(row, kColP0 + slot)) {
                bool ok = false;
                const double v = item->text().trimmed().toDouble(&ok);
                if (ok)
                    r.p[slot] = v;
            }
        }
        if (auto *cb = qobject_cast<QComboBox *>(m_lookupTable->cellWidget(row, kColDest)))
            r.dest = mesh::InfilDest(cb->currentData().toInt());
        if (r.isNone())
            r.dest = mesh::InfilDest::Lost; // routes nothing: keep the row canonical
        return r;
    };

    for (int row = 0; row < m_lookupTable->rowCount(); ++row) {
        if (row == 0) {
            if (t.applyFallback)
                t.fallback = readRow(0);
            continue;
        }
        mesh::InfilLookupEntry e;
        if (QTableWidgetItem *item = m_lookupTable->item(row, kColKey1))
            e.key1 = item->text().trimmed();
        if (t.twoKey)
            if (QTableWidgetItem *item = m_lookupTable->item(row, kColKey2))
                e.key2 = item->text().trimmed();
        e.row = readRow(row);
        if (e.key1.isEmpty())
            continue;
        t.entries.append(e);
    }
    return t;
}

void MeshAttributeAssignDialog::applyLookupTable(const mesh::InfilLookupTable &t)
{
    m_lookupTable->setRowCount(0);
    m_twoKeyCheck->setChecked(t.twoKey);
    rebuildLookupColumns();

    auto writeRow = [this](int row, const mesh::InfilRow &r, bool assigns) {
        if (auto *cb = qobject_cast<QComboBox *>(m_lookupTable->cellWidget(row, kColMethod))) {
            // Row 0's first entry is "Leave unchanged" (invalid data); every
            // method entry carries its enum value.
            const int idx = assigns ? cb->findData(int(r.method)) : 0;
            cb->setCurrentIndex(std::max(0, idx));
        }
        for (int slot = 0; slot < mesh::kInfilMaxParams; ++slot)
            if (QTableWidgetItem *item = m_lookupTable->item(row, kColP0 + slot))
                item->setText(std::isfinite(r.p[slot]) ? QString::number(r.p[slot]) : QString());
        if (auto *cb = qobject_cast<QComboBox *>(m_lookupTable->cellWidget(row, kColDest)))
            cb->setCurrentIndex(std::max(0, cb->findData(int(r.dest))));
        maskLookupRow(row);
    };

    onAddLookupRow(); // row 0 — unmatched keys
    writeRow(0, t.fallback, t.applyFallback);
    for (const mesh::InfilLookupEntry &e : t.entries) {
        const int row = m_lookupTable->rowCount();
        onAddLookupRow();
        if (QTableWidgetItem *item = m_lookupTable->item(row, kColKey1))
            item->setText(e.key1);
        if (QTableWidgetItem *item = m_lookupTable->item(row, kColKey2))
            item->setText(e.key2);
        writeRow(row, e.row, true);
    }
    markUnknownKeys();
    updateButtons();
}

void MeshAttributeAssignDialog::onLoadLookupCsv()
{
    const QString path = openswmmvis::ui::FileOpenDialog::getOpenFileName(
        QStringLiteral("infiltration-lookup"), this, tr("Load Infiltration Lookup Table"),
        QString(), tr("CSV files (*.csv);;All files (*)"));
    if (path.isEmpty())
        return;
    mesh::InfilLookupTable t;
    QString err;
    if (!mesh::loadLookupTableCsv(&t, path, &err)) {
        m_statusLbl->setText(tr("Could not load %1: %2").arg(QFileInfo(path).fileName(), err));
        return;
    }
    applyLookupTable(t);
    QString text = tr("Loaded %n lookup row(s) from %1.", nullptr, int(t.entries.size()))
                       .arg(QFileInfo(path).fileName());
    if (const KeyValues *values = keyValuesFor(0)) {
        int unknown = 0;
        for (const mesh::InfilLookupEntry &e : t.entries)
            if (!values->values.contains(e.key1, Qt::CaseInsensitive))
                ++unknown;
        if (unknown) {
            text += QLatin1Char(' ');
            text += tr("%1 of %2 loaded keys are not present in the source.")
                        .arg(unknown)
                        .arg(t.entries.size());
        }
    }
    m_statusLbl->setText(text);
}

void MeshAttributeAssignDialog::onSaveLookupCsv()
{
    const QString path =
        QFileDialog::getSaveFileName(this, tr("Save Infiltration Lookup Table"), QString(),
                                     tr("CSV files (*.csv);;All files (*)"));
    if (path.isEmpty())
        return;
    const mesh::InfilLookupTable t = collectLookupTable();
    QString err;
    if (!mesh::saveLookupTableCsv(t, path, &err)) {
        m_statusLbl->setText(tr("Could not save %1: %2").arg(QFileInfo(path).fileName(), err));
        return;
    }
    m_statusLbl->setText(tr("Saved %n lookup row(s) to %1.", nullptr, int(t.entries.size()))
                             .arg(QFileInfo(path).fileName()));
}

// ===========================================================================
// Scope / job collection
// ===========================================================================

bool MeshAttributeAssignDialog::targetsInfiltration() const
{
    switch (currentMode()) {
    case Mode::ClassifiedInfil:
        return true;
    case Mode::SingleNumeric:
        return m_targetCombo->currentData().toByteArray().startsWith("infil.");
    case Mode::MultiNumeric:
        for (const QByteArray &key : collectTargetKeys())
            if (key.startsWith("infil."))
                return true;
        return false;
    }
    return false;
}

int MeshAttributeAssignDialog::aquiferOwnedCount(const QVector<int> &triangles) const
{
    int n = 0;
    if (m_mesh)
        for (int t : triangles)
            if (!m_mesh->surfaceInfiltrationEditable(t))
                ++n;
    return n;
}

void MeshAttributeAssignDialog::refreshOwnershipNote()
{
    if (!m_ownershipNote || !m_uiReady)
        return;
    QString text;
    if (m_mesh && targetsInfiltration()) {
        const QVector<int> scope = scopeTriangles();
        const int aquifer = aquiferOwnedCount(scope);
        int off = 0;
        for (int t : scope)
            if (m_mesh->surfaceInfiltrationOff(t))
                ++off;
        if (aquifer)
            text = tr("%1 of %2 cells in scope are aquifer-owned and will be skipped.")
                       .arg(aquifer)
                       .arg(scope.size());
        if (off) {
            if (!text.isEmpty())
                text += QLatin1Char(' ');
            text += tr("Infiltration is Off in Simulation Options ▸ 2D: rows are written and "
                       "kept, not used until it is On or Automatic.");
        }
    }
    const bool show = !text.isEmpty();
    m_ownershipNote->setText(text);
    if (show != m_ownershipNote->isVisibleTo(this)) {
        m_ownershipNote->setVisible(show);
        fitHeightToContents();
    }
}

QVector<int> MeshAttributeAssignDialog::scopeTriangles() const
{
    QVector<int> out;
    if (!m_mesh)
        return out;
    const int nt = m_mesh->mesh().triangles.size();

    const bool selectedOnly = m_scopeSelected && m_scopeSelected->isChecked();
    if (!selectedOnly) {
        out.reserve(nt);
        for (int i = 0; i < nt; ++i)
            out.append(i);
        return out;
    }
    if (!m_selection)
        return out;
    const QString wantKey = mesh::MeshObjectRef::layerKey(m_mesh->sourcePath());
    for (const SWMMObjectRef &ref : m_selection->selection()) {
        if (ref.objectType != SWMMObjectRef::MeshCell)
            continue;
        QString lk;
        int tri = -1;
        if (!mesh::MeshObjectRef::parseCell(ref, &lk, &tri))
            continue;
        if (lk != wantKey)
            continue;
        if (tri >= 0 && tri < nt)
            out.append(tri);
    }
    return out;
}

QVector<QPointF> MeshAttributeAssignDialog::centroidsFor(const QVector<int> &tris) const
{
    QVector<QPointF> out;
    if (!m_mesh)
        return out;
    const mesh::MeshResult &m = m_mesh->mesh();
    out.reserve(tris.size());
    for (int t : tris)
        out.append(mesh::cellCentroid(m, t)); // area centroid (cellGeom)
    return out;
}

bool MeshAttributeAssignDialog::collectSourceJob(Job *job, QString *err) const
{
    job->source = m_srcRaster->isChecked() ? Source::Raster : Source::Vector;
    if (job->source == Source::Raster) {
        const QVariant data = m_rasterCombo->currentData();
        if (data.typeId() == QMetaType::QString) {
            job->rasterPath = data.toString();
        } else if (auto *layer = reinterpret_cast<GISRasterLayer *>(data.value<quintptr>())) {
            job->rasterPath = layer->filePath();
        }
        if (job->rasterPath.isEmpty()) {
            *err = tr("The selected raster has no readable file path.");
            return false;
        }
        return true;
    }
    auto *vec = reinterpret_cast<GISVectorLayer *>(m_vectorCombo->currentData().value<quintptr>());
    if (!vec) {
        *err = tr("Select a vector layer to read the field from.");
        return false;
    }
    job->vectorPath = vec->filePath();
    job->vectorLayerName = vec->ogrLayerName();
    job->vectorFilterExpr = vec->filterExpression();
    if (job->vectorPath.isEmpty()) {
        *err = tr("The selected vector layer has no readable file path.");
        return false;
    }
    job->filterBySelection = m_selectedOnly->isChecked();
    if (job->filterBySelection)
        job->selectedIds = vec->selectedFeatureIds();
    return true;
}

bool MeshAttributeAssignDialog::collectJob(Job *job, QString *err) const
{
    if (!m_mesh) {
        *err = tr("No mesh layer.");
        return false;
    }

    job->mode = currentMode();
    job->source = m_srcRaster->isChecked() ? Source::Raster : Source::Vector;
    job->sampling = currentSampling();

    job->triangles = scopeTriangles();
    if (job->triangles.isEmpty()) {
        *err = tr("No cells are in scope.");
        return false;
    }
    job->centroids = centroidsFor(job->triangles);

    // Cell footprints are only needed by the overlay modes; a million-cell
    // mesh is 48 MB of vertices, so do not copy them otherwise.
    if (job->sampling == Sampling::OverlayAuto || job->sampling == Sampling::AreaWeightedMean ||
        job->sampling == Sampling::Majority) {
        const mesh::MeshResult &m = m_mesh->mesh();
        job->triVerts.reserve(job->triangles.size() * kFootprintStride);
        for (int t : std::as_const(job->triangles)) {
            const mesh::MeshTriangle &tri = m.triangles[t];
            job->triVerts.append(m.vertices[tri.v0].xy);
            job->triVerts.append(m.vertices[tri.v1].xy);
            job->triVerts.append(m.vertices[tri.v2].xy);
            // Slot 3: the quad's fourth corner, or the first corner again
            // for a triangle (kFootprintStride).
            job->triVerts.append(tri.isQuad() ? m.vertices[tri.v3].xy : m.vertices[tri.v0].xy);
        }
    }

    if (SpatialReferenceSystem *srs = m_mesh->srs())
        job->meshCrsWkt = srs->toWkt();

    // ---- Targets ---------------------------------------------------------
    if (job->mode == Mode::SingleNumeric) {
        job->targetKeys.append(m_targetCombo->currentData().toByteArray());
    } else if (job->mode == Mode::MultiNumeric) {
        job->targetKeys = collectTargetKeys();
        if (job->targetKeys.isEmpty()) {
            *err = tr("Add at least one target parameter.");
            return false;
        }
    }
    for (const QByteArray &key : std::as_const(job->targetKeys)) {
        const mesh::CellParamSpec *spec = mesh::cellParamSpec(key);
        job->targetMin.append(spec ? spec->min : -std::numeric_limits<double>::max());
        job->targetMax.append(spec ? spec->max : std::numeric_limits<double>::max());
    }

    // ---- Source ----------------------------------------------------------
    if (!collectSourceJob(job, err))
        return false;
    if (job->source == Source::Raster) {
        job->scale = m_scaleSpin->value();
        job->offset = m_offsetSpin->value();
        if (job->mode == Mode::SingleNumeric) {
            job->bands.append(m_bandSpin->value());
        } else if (job->mode == Mode::MultiNumeric) {
            for (int row = 0; row < m_targetTable->rowCount(); ++row) {
                auto *param = qobject_cast<QComboBox *>(m_targetTable->cellWidget(row, 0));
                const mesh::CellParamSpec *spec =
                    param ? mesh::cellParamSpec(param->currentData().toByteArray()) : nullptr;
                if (!spec || !spec->enabled)
                    continue;
                auto *band = qobject_cast<QSpinBox *>(m_targetTable->cellWidget(row, 1));
                job->bands.append(band ? band->value() : 1);
            }
        } else {
            job->keyBand1 = m_key1BandSpin->value();
            job->keyBand2 = m_twoKeyCheck->isChecked() ? m_key2BandSpin->value() : 0;
        }
    } else {
        if (job->mode == Mode::SingleNumeric) {
            job->fields << m_fieldCombo->currentText();
            if (job->fields.first().isEmpty()) {
                *err = tr("Select the attribute field to assign.");
                return false;
            }
        } else if (job->mode == Mode::MultiNumeric) {
            for (int row = 0; row < m_targetTable->rowCount(); ++row) {
                auto *param = qobject_cast<QComboBox *>(m_targetTable->cellWidget(row, 0));
                const mesh::CellParamSpec *spec =
                    param ? mesh::cellParamSpec(param->currentData().toByteArray()) : nullptr;
                if (!spec || !spec->enabled)
                    continue;
                auto *field = qobject_cast<QComboBox *>(m_targetTable->cellWidget(row, 1));
                job->fields << (field ? field->currentText() : QString());
            }
            if (job->fields.contains(QString())) {
                *err = tr("Every target row needs a source field.");
                return false;
            }
        } else {
            job->keyField1 = m_key1Combo->currentText();
            if (job->keyField1.isEmpty()) {
                *err = tr("Select the field that carries the classification key.");
                return false;
            }
            if (m_twoKeyCheck->isChecked()) {
                job->keyField2 = m_key2Combo->currentText();
                if (job->keyField2.isEmpty()) {
                    *err = tr("Select the second classification key field.");
                    return false;
                }
            }
        }
    }

    if (job->mode == Mode::ClassifiedInfil) {
        if (!lookupParamsNumeric(err))
            return false;
        job->table = collectLookupTable();
        if (job->table.entries.isEmpty() && !job->table.applyFallback) {
            *err = tr("The lookup table has no class rows and leaves unmatched keys "
                      "unchanged, so nothing would be assigned. Add a row, choose what "
                      "unmatched keys receive, or load a CSV.");
            return false;
        }
    }

    job->nnVariant = m_nnVariantCombo->currentIndex() == 1
                         ? mesh::NaturalNeighbourInterpolator::Variant::Laplace
                         : mesh::NaturalNeighbourInterpolator::Variant::Sibson;
    return true;
}

// ===========================================================================
// Running
// ===========================================================================

void MeshAttributeAssignDialog::setRunning(bool running)
{
    m_progress->setVisible(running);
    m_previewBtn->setEnabled(!running);
    m_applyBtn->setEnabled(!running);
    m_modeCombo->setEnabled(!running);
    m_closeBtn->setText(running ? tr("Stop") : tr("Close"));
    if (!running)
        updateButtons();
}

void MeshAttributeAssignDialog::startSampling(bool apply)
{
    if (m_watcher && m_watcher->isRunning())
        return;

    Job job;
    QString err;
    if (!collectJob(&job, &err)) {
        m_statusLbl->setText(err);
        return;
    }
    if (apply && targetsInfiltration() && !job.triangles.isEmpty() &&
        aquiferOwnedCount(job.triangles) == job.triangles.size()) {
        m_statusLbl->setText(tr("Nothing to assign: every cell in scope is aquifer-owned."));
        return;
    }
    m_runJob = job;
    m_applyPending = apply;

    m_progress->setRange(0, std::max(1, int(job.triangles.size())));
    m_progress->setValue(0);
    m_statusLbl->setText(apply ? tr("Sampling %n cell(s)…", nullptr, int(job.triangles.size()))
                               : tr("Previewing %n cell(s)…", nullptr, int(job.triangles.size())));
    setRunning(true);

    m_watcher = new QFutureWatcher<SampleResult>(this);
    connect(m_watcher, &QFutureWatcher<SampleResult>::progressValueChanged, m_progress,
            &QProgressBar::setValue);
    connect(m_watcher, &QFutureWatcher<SampleResult>::finished, this,
            &MeshAttributeAssignDialog::onSampleFinished);
    m_watcher->setFuture(QtConcurrent::run(assignment::runMeshAssignmentSampling, std::move(job)));
}

void MeshAttributeAssignDialog::onPreview()
{
    startSampling(false);
}
void MeshAttributeAssignDialog::onApply()
{
    startSampling(true);
}

void MeshAttributeAssignDialog::onCancelOrClose()
{
    reject();
}

void MeshAttributeAssignDialog::reject()
{
    if (m_watcher && m_watcher->isRunning()) {
        // Nothing has touched the mesh yet — every write happens in
        // onSampleFinished(), after a successful run — so a cancel here
        // leaves the mesh exactly as it was.
        m_watcher->cancel();
        m_closeBtn->setEnabled(false);
        m_statusLbl->setText(tr("Canceling…"));
        return;
    }
    QDialog::reject();
}

void MeshAttributeAssignDialog::onSampleFinished()
{
    auto *watcher = m_watcher;
    m_watcher = nullptr;
    setRunning(false);
    m_closeBtn->setEnabled(true);
    if (!watcher)
        return;

    const bool cancelled = watcher->isCanceled();
    SampleResult r;
    if (!cancelled) {
        try {
            r = watcher->result();
        } catch (const std::exception &e) {
            r.error = tr("Sampling failed: %1").arg(QString::fromUtf8(e.what()));
        } catch (...) {
            r.error = tr("Sampling failed with an unknown error.");
        }
    }
    watcher->deleteLater();

    if (cancelled || r.cancelled) {
        m_statusLbl->setText(tr("Canceled — the mesh was not modified."));
        return;
    }
    if (!r.error.isEmpty()) {
        m_statusLbl->setText(r.error);
        return;
    }
    if (!m_applyPending) {
        m_statusLbl->setText(summarise(r));
        return;
    }
    if (r.triangles.isEmpty()) {
        m_statusLbl->setText(tr("No cell received a value — nothing applied."));
        return;
    }
    applyResult(r);
}

// ===========================================================================
// Reporting / applying
// ===========================================================================

QString MeshAttributeAssignDialog::summarise(const SampleResult &r) const
{
    QStringList skipped;
    if (r.skippedNoData)
        skipped << tr("%1 no data / outside source").arg(r.skippedNoData);
    if (r.skippedNonNumeric)
        skipped << tr("%1 non-numeric").arg(r.skippedNonNumeric);
    if (r.skippedRange)
        skipped << tr("%1 out of range").arg(r.skippedRange);

    QString text =
        skipped.isEmpty()
            ? tr("%1 of %2 cells would receive a value.").arg(r.triangles.size()).arg(r.scanned)
            : tr("%1 of %2 cells would receive a value (skipped: %3).")
                  .arg(r.triangles.size())
                  .arg(r.scanned)
                  .arg(skipped.join(QStringLiteral(", ")));

    if (!r.resolvedSampling.isEmpty()) {
        text += QLatin1Char(' ');
        text += tr("Overlay resolved to %1.").arg(r.resolvedSampling);
    }
    if (r.unmatchedKeys) {
        text += QLatin1Char(' ');
        text += m_runJob.table.applyFallback
                    ? tr("%n cell(s) matched no key and received the unmatched-keys row.", nullptr,
                         r.unmatchedKeys)
                    : tr("%n cell(s) matched no key and were left unchanged.", nullptr,
                         r.unmatchedKeys);
    }
    if (targetsInfiltration()) {
        if (const int aquifer = aquiferOwnedCount(r.triangles)) {
            text += QLatin1Char(' ');
            text += tr("%n cell(s) would be skipped: infiltration is computed by the aquifer "
                       "there.",
                       nullptr, aquifer);
        }
    }

    // Tag correspondence — the signal that this assignment could be expressed
    // as region defaults instead of per-cell rows (GUI plan §3.4 "Write as").
    if (currentMode() == Mode::ClassifiedInfil && m_mesh && !r.keys.isEmpty()) {
        QSet<QString> meshTags;
        for (const mesh::MeshTriangle &t : m_mesh->mesh().triangles)
            if (!t.tag.isEmpty())
                meshTags.insert(t.tag);
        QSet<QString> matching;
        for (const QString &k : r.keys)
            if (meshTags.contains(k))
                matching.insert(k);
        if (!matching.isEmpty()) {
            text += QLatin1Char(' ');
            text += tr("%n source key(s) match region tags.", nullptr, int(matching.size()));
        }
    }
    return text;
}

void MeshAttributeAssignDialog::applyResult(const SampleResult &r)
{
    if (m_runJob.mode == Mode::ClassifiedInfil)
        applyInfilResult(r);
    else
        applyNumericResult(r);
}

void MeshAttributeAssignDialog::applyNumericResult(const SampleResult &r)
{
    if (!m_mesh)
        return; // layer closed while the worker ran
    MapUndoStack *stack = m_canvas ? m_canvas->undoStack() : nullptr;

    // Collect the per-target subsets first: a target with nothing to write
    // must not open an empty macro.
    struct Pending {
        QByteArray key;
        QVector<int> tris;
        QVector<double> vals;
    };
    QVector<Pending> pending;
    int aquiferSkipped = 0;
    for (int k = 0; k < m_runJob.targetKeys.size() && k < r.values.size(); ++k) {
        Pending p;
        p.key = m_runJob.targetKeys[k];
        const bool infil = p.key.startsWith("infil.");
        for (int i = 0; i < r.triangles.size() && i < r.values[k].size(); ++i) {
            if (!std::isfinite(r.values[k][i]))
                continue;
            // Aquifer-owned cells never take infiltration; count them rather than letting
            // the command funnel drop them silently.
            if (infil && !m_mesh->surfaceInfiltrationEditable(r.triangles[i])) {
                ++aquiferSkipped;
                continue;
            }
            p.tris.append(r.triangles[i]);
            p.vals.append(r.values[k][i]);
        }
        if (!p.tris.isEmpty())
            pending.append(p);
    }
    if (pending.isEmpty()) {
        m_statusLbl->setText(aquiferSkipped
                                 ? tr("Nothing applied: infiltration is computed by the aquifer "
                                      "on every cell that received a value.")
                                 : tr("No cell received a value — nothing applied."));
        return;
    }

    const QString macroText =
        tr("Assign %n cell parameter(s) from GIS", nullptr, int(pending.size()));
    const bool macro = stack && pending.size() > 1;
    if (macro)
        stack->beginMacro(macroText);

    int changed = 0;
    for (const Pending &p : std::as_const(pending)) {
        const mesh::CellParamSpec *spec = mesh::cellParamSpec(p.key);
        const QString text = tr("Assign %1 to %n cell(s)", nullptr, int(p.tris.size()))
                                 .arg(spec ? spec->label : QString::fromUtf8(p.key));
        changed += mesh::pushCellParamEdits(m_mesh, p.tris, p.vals, p.key, text, m_canvas);
    }
    if (macro)
        stack->endMacro();

    QString text =
        tr("Applied %n value(s) across %1 cell(s).", nullptr, changed).arg(r.triangles.size());
    if (aquiferSkipped) {
        text += QLatin1Char(' ');
        text += tr("%n value(s) skipped: infiltration is computed by the aquifer there.", nullptr,
                   aquiferSkipped);
    }
    m_statusLbl->setText(text);
}

void MeshAttributeAssignDialog::applyInfilDefaultsResult(const SampleResult &r)
{
    if (!m_mesh)
        return;

    // Region defaults are keyed by the mesh's own [2D_TRIANGLES] TAG values,
    // so only a source key that names an existing tag can be written: a row
    // for an unknown tag would reach no cell, which looks like a successful
    // assignment and is not one. Report and skip those instead.
    QSet<QString> meshTags;
    for (const mesh::MeshTriangle &t : m_mesh->mesh().triangles)
        if (!t.tag.isEmpty())
            meshTags.insert(t.tag);

    QVector<mesh::InfilDefaultRow> rows;
    QSet<QString> seen;
    int unmatchedTags = 0;
    for (int i = 0; i < r.keys.size() && i < r.rows.size(); ++i) {
        const QString &k = r.keys.at(i);
        if (k.isEmpty() || seen.contains(k))
            continue; // one row per key
        seen.insert(k);
        // The row is a pure function of the key (the lookup table), so the
        // first cell carrying a key fixes that key's row for every other.
        if (meshTags.contains(k))
            rows.append(mesh::InfilDefaultRow{k, r.rows.at(i)});
        else
            ++unmatchedTags;
    }

    if (rows.isEmpty()) {
        m_statusLbl->setText(tr("No source key names an existing region tag — nothing applied. "
                                "Tag the cells first, or write per-cell overrides instead."));
        return;
    }

    // One command, one Ctrl+Z, however many tags moved.
    const int changed = mesh::pushInfilDefaultsEdit(m_mesh, rows, m_canvas);
    QString text = tr("Applied %n region default row(s); every cell in those "
                      "regions inherits them.",
                      nullptr, changed);
    if (unmatchedTags) {
        text += QLatin1Char(' ');
        text +=
            tr("%n source key(s) matched no region tag and were skipped.", nullptr, unmatchedTags);
    }
    m_statusLbl->setText(text);
}

void MeshAttributeAssignDialog::applyInfilResult(const SampleResult &r)
{
    if (!m_mesh)
        return;
    // GUI plan §3.4 "Write as" — region defaults keep the assignment editable
    // as regions; per-cell overrides freeze it into N rows.
    if (m_writeDefaults && m_writeDefaults->isChecked()) {
        applyInfilDefaultsResult(r);
        return;
    }
    const mesh::MeshResult &mesh0 = m_mesh->mesh();
    const bool keepInherited = m_keepInherited && m_keepInherited->isChecked();

    // Group the cells by the row they resolved to: pushCellInfilEdit writes
    // ONE row to many cells, and it is the only path that snapshots
    // provenance, so undo can put an inheriting cell back to inheriting.
    QVector<mesh::InfilRow> distinct;
    QVector<QVector<int>> groups;
    int inheritedSkipped = 0;
    int aquiferSkipped = 0;

    for (int i = 0; i < r.triangles.size() && i < r.rows.size(); ++i) {
        const mesh::InfilRow &row = r.rows[i];
        // pushCellInfilEdit would drop these silently; count them here so the status says why.
        if (!m_mesh->surfaceInfiltrationEditable(r.triangles[i])) {
            ++aquiferSkipped;
            continue;
        }
        if (keepInherited) {
            // Engine D-I3: a cell whose region default already resolves to
            // this row keeps tracking its region rather than being frozen
            // into an identical per-cell override.
            const mesh::ResolvedInfil cur = mesh::resolveInfil(mesh0, r.triangles[i]);
            if (cur.isInherited() && cur.row == row) {
                ++inheritedSkipped;
                continue;
            }
        }
        int g = -1;
        for (int d = 0; d < distinct.size(); ++d)
            if (distinct[d] == row) {
                g = d;
                break;
            }
        if (g < 0) {
            distinct.append(row);
            groups.append(QVector<int>());
            g = distinct.size() - 1;
        }
        groups[g].append(r.triangles[i]);
    }

    if (groups.isEmpty()) {
        m_statusLbl->setText(
            aquiferSkipped && !inheritedSkipped
                ? tr("Nothing applied: infiltration is computed by the aquifer on every "
                     "sampled cell.")
                : tr("Every cell already resolves to the assigned infiltration row "
                     "— nothing applied (%n kept inheriting from its region).",
                     nullptr, inheritedSkipped));
        return;
    }

    MapUndoStack *stack = m_canvas ? m_canvas->undoStack() : nullptr;
    const bool macro = stack && groups.size() > 1;
    if (macro)
        stack->beginMacro(
            tr("Assign infiltration to %n cell(s)", nullptr, int(r.triangles.size())));
    int changed = 0;
    for (int g = 0; g < groups.size(); ++g)
        changed += mesh::pushCellInfilEdit(m_mesh, groups[g], distinct[g], m_canvas);
    if (macro)
        stack->endMacro();

    QString text = tr("Applied %n infiltration row(s) as per-cell overrides.", nullptr, changed);
    if (inheritedSkipped) {
        text += QLatin1Char(' ');
        text += tr("%n cell(s) kept inheriting from their region.", nullptr, inheritedSkipped);
    }
    if (aquiferSkipped) {
        text += QLatin1Char(' ');
        text += tr("%n cell(s) skipped: infiltration is computed by the aquifer there.", nullptr,
                   aquiferSkipped);
    }
    m_statusLbl->setText(text);
}

} // namespace openswmmvis::ui
