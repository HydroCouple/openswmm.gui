/**
 * @file      groundwaterfeaturespage.cpp
 * @brief     Wells, edge boundaries, node beds and conduit links of the Groundwater dock.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/panels/groundwaterfeaturespage.h"

#include "core/crsreproject.h"
#include "assignment/groundwatertransportassignment.h"
#include "core/unitsystem.h"
#include "layers/speciesattributes.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "map/mapundostack.h"
#include "map/tools/maptool.h"
#include "map/spatialreferencesystem.h"
#include "mesh/meshobjectref.h"
#include "mesh/meshcellgeom.h"
#include "selection/selectionmanager.h"
#include "ui/dialogs/mesh2daquifermodel.h"
#include "ui/dialogs/mesh2dgwsourcemodel.h"
#include "ui/dialogs/mesh2dsectionrowmodel.h"
#include "ui/panels/groundwaterpanelwidgets.h"
#include "ui/panels/groundwaterundo.h"
#include "ui/theme/themehelpers.h"
#include "ui/widgets/overlaychrome.h"

#include <ogr_spatialref.h>

#include <QAbstractTableModel>
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>

namespace openswmmvis::ui
{
using OpenSWMMVis::Species::speciesDisplayLabel;
namespace
{
using Section = Mesh2DSectionRowModel::Section;

/*! One click on the map, in scene coordinates with the size of a pixel there; Esc ends it. */
class PlaceTool final : public OpenSWMMVisMapTool
{
public:
    PlaceTool(IMapSurface *canvas, std::function<void(const QPointF &, double)> clicked,
              std::function<void()> cancelled, QObject *parent)
        : OpenSWMMVisMapTool(QStringLiteral("PlaceGroundwaterFeature"), canvas, parent),
          m_clicked(std::move(clicked)), m_cancelled(std::move(cancelled))
    {
    }
    [[nodiscard]] QCursor cursor() const override { return Qt::CrossCursor; }
    void mousePressEvent(QMouseEvent *event) override
    {
        m_armed = event->button() == Qt::LeftButton;
    }
    // On release, so that the tool this one gives the map back to never sees half a click.
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (!std::exchange(m_armed, false) || event->button() != Qt::LeftButton || !canvas())
            return;
        double x = 0, y = 0, x2 = 0, y2 = 0;
        canvas()->toMapCoords(event->pos().x(), event->pos().y(), x, y);
        canvas()->toMapCoords(event->pos().x() + 10, event->pos().y() + 10, x2, y2);
        m_clicked(QPointF(x, -y), std::max(std::abs(x2 - x), std::abs(y2 - y)) / 10);
    }
    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() == Qt::Key_Escape)
            m_cancelled();
    }

private:
    std::function<void(const QPointF &, double)> m_clicked;
    std::function<void()> m_cancelled;
    bool m_armed = false;
};

/*! What the mockup draws, names and says for each kind. */
struct KindLook {
    const char *glyph, *shape, *arrows;
};
constexpr KindLook kLooks[4] = {
    {gwglyph::kWell, "M176 16h20v98h-20z",
     "M186 104V26M178 34l8-8 8 8M128 96h38M158 89l8 7-8 7M244 96h-38M214 89l-8 7 8 7"},
    {gwglyph::kEdge, "M0 22h26v110h-26z",
     "M36 90h52M80 82l8 8-8 8M88 112H36M44 104l-8 8 8 8"},
    {gwglyph::kBed, "M156 14h60v56h-60zM148 70h76v12h-76z",
     "M186 94v20M179 101l7-7 7 7M179 107l7 7 7-7"},
    {gwglyph::kLink, "M60 50 312 36v22L60 72z",
     "M120 82v20M113 95l7 7 7-7M186 100V80M179 87l7-7 7 7M252 76v20M245 89l7 7 7-7"},
};
constexpr char kWellIn[] =
    "M186 26v74M178 92l8 8 8-8M168 96h-38M138 89l-8 7 8 7M204 96h38M234 89l8 7-8 7";

} // namespace

GroundwaterFeaturesPage::GroundwaterFeaturesPage(QWidget *parent) : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);
    auto *kinds = new QGridLayout;
    kinds->setSpacing(6);
    m_kinds = new QButtonGroup(this);
    const QString names[4] = {tr("Wells"), tr("Edge boundaries"), tr("Node beds"),
                              tr("Conduit links")};
    for (int k = 0; k < 4; ++k) {
        auto *button = new PanelButton(PanelButton::Kind, names[k]);
        button->setObjectName(QStringLiteral("gwFeatureKind_%1").arg(k));
        button->setGlyph(kLooks[k].glyph);
        button->setChecked(k == 0);
        m_kinds->addButton(button, k);
        kinds->addWidget(button, k / 2, k % 2);
    }
    layout->addLayout(kinds);

    m_place = new QPushButton;
    m_place->setObjectName("gwFeaturePlace");
    m_place->setProperty("chromePrimary", true);
    m_place->setAutoDefault(false);
    m_place->setIconSize(kButtonIcon);
    layout->addWidget(m_place);

    m_list = new PanelRowList(2);
    m_list->setObjectName("gwFeatureList");
    m_list->setAccessibleName(tr("Groundwater features"));
    layout->addWidget(m_list);

    m_detail = new QWidget;
    auto *detail = new QVBoxLayout(m_detail);
    detail->setContentsMargins(0, 0, 0, 0);
    detail->setSpacing(9);
    layout->addWidget(m_detail);
    detail->addWidget(ruleLine());
    auto *head = new QHBoxLayout;
    m_title = headingLabel("gwFeatureTitle");
    m_delete = new QPushButton(tr("&Delete"));
    m_delete->setObjectName("gwFeatureDelete");
    m_delete->setAutoDefault(false);
    head->addWidget(m_title, 1);
    head->addWidget(m_delete);
    detail->addLayout(head);
    m_drawing = new FeatureDrawing;
    m_drawing->setObjectName("gwFeatureDrawing");
    detail->addWidget(m_drawing);
    m_fields = new FieldGrid(2, 8);
    detail->addWidget(m_fields);
    m_exchange = new QCheckBox(tr("E&xchange water with the aquifer"));
    m_exchange->setObjectName("gwFeatureExchange");
    detail->addWidget(m_exchange);
    m_note = new QLabel;
    m_note->setObjectName("gwFeatureNote");
    m_note->setWordWrap(true);
    theme::applyHintRole(m_note);
    detail->addWidget(m_note);

    // What the tables also hold stays one step away.
    m_more = new PanelButton(PanelButton::Disclosure, tr("More settings"));
    m_more->setObjectName("gwFeatureMore");
    layout->addWidget(m_more);
    m_moreBody = new QWidget;
    auto *more = new QVBoxLayout(m_moreBody);
    more->setContentsMargins(0, 0, 0, 0);
    more->setSpacing(8);
    m_moreFields = new FieldGrid(2, 8);
    more->addWidget(m_moreFields);
    auto *tables = new QPushButton(strokeIcon(gwglyph::kTable), tr("Edit as &Table"));
    tables->setObjectName("gwFeatureTables");
    tables->setIconSize(kButtonIcon);
    tables->setAutoDefault(false);
    auto *tableRow = new QHBoxLayout;
    tableRow->addWidget(tables);
    tableRow->addStretch(1);
    more->addLayout(tableRow);
    m_moreBody->hide();
    layout->addWidget(m_moreBody);

    connect(m_kinds, &QButtonGroup::idClicked, this, [this] {
        endPlacing();
        refresh(m_lock);
    });
    connect(m_list, &QTreeWidget::currentItemChanged, this, [this] {
        if (!m_syncing) {
            syncFields();
            syncActions();
            emit mapChanged();
        }
    });
    connect(m_place, &QPushButton::clicked, this, &GroundwaterFeaturesPage::addFromMap);
    connect(m_delete, &QPushButton::clicked, this, [this] { removeRow(currentRow()); });
    connect(m_exchange, &QCheckBox::clicked, this, [this](bool on) {
        setValue(currentRow(), kind() == NodeBeds ? int(Mesh2DAquiferNodeModel::ColExchange) : 3,
                 int(on ? Qt::Checked : Qt::Unchecked));
    });
    connect(m_more, &QAbstractButton::toggled, m_moreBody, &QWidget::setVisible);
    connect(tables, &QPushButton::clicked, this, &GroundwaterFeaturesPage::tablesRequested);
}

GroundwaterFeaturesPage::~GroundwaterFeaturesPage()
{
    endPlacing();
}

void GroundwaterFeaturesPage::setContext(SWMMModelLayer *model, MapCanvas *canvas,
                                         SWMM2DMeshLayer *mesh, SelectionManager *selection,
                                         UnitSystem *units)
{
    if (canvas != m_canvas || mesh != m_mesh)
        endPlacing();
    m_model = model;
    m_canvas = canvas;
    m_mesh = mesh;
    m_selection = selection;
    m_units = units;
}

GroundwaterFeaturesPage::Kind GroundwaterFeaturesPage::kind() const
{
    return Kind(m_kinds->checkedId());
}

void GroundwaterFeaturesPage::setKind(Kind kind)
{
    if (kind == this->kind())
        return;
    endPlacing();
    m_kinds->button(kind)->setChecked(true);
    refresh(m_lock);
}

void GroundwaterFeaturesPage::focusEdges(const QList<QPair<int, int>> &edges)
{
    setKind(EdgeBoundaries);
    const auto model = m_shown.model;
    const auto number = [&](int row, int column) { return model->index(row, column).data().toInt(); };
    for (int r = 0; model && r < model->rowCount(); ++r) // the table counts cells from 1
        if (edges.contains({number(r, Mesh2DAquiferBoundaryModel::Cell) - 1,
                            number(r, Mesh2DAquiferBoundaryModel::Edge)}))
            return setCurrentRow(r);
}

int GroundwaterFeaturesPage::currentRow() const
{
    const int item = m_list->currentItem() ? m_list->indexOfTopLevelItem(m_list->currentItem()) : -1;
    return item >= 0 && item < m_items.size() ? m_items[item].rows.front() : -1;
}

void GroundwaterFeaturesPage::setCurrentRow(int row)
{
    for (int i = 0; i < m_items.size(); ++i)
        if (m_items[i].rows.contains(row))
            m_list->setCurrentItem(m_list->topLevelItem(i));
}

/*! The feature that \p row is part of: its own row, or the whole edge group. */
GroundwaterFeaturesPage::Item GroundwaterFeaturesPage::itemWith(int row) const
{
    for (const Item &item : m_items)
        if (item.rows.contains(row))
            return item;
    return {{row}, {}, {}};
}

GroundwaterFeaturesPage::Draft GroundwaterFeaturesPage::load(Kind kind) const
{
    Draft draft;
    SWMM_Engine engine = m_model ? m_model->engine() : nullptr;
    if (!engine) {
        draft.error = tr("No model is open.");
        return draft;
    }
    const QString length = m_units ? m_units->lengthLabel() : QStringLiteral("m");
    const bool si = length == QLatin1String("m");
    const auto bind = [&draft, engine](auto model) {
        draft.model = model;
        // The baseline stays at the state before the edit, so restore() is its undo.
        draft.commit = [model, engine] { return model->commit(engine, false); };
        draft.restore = [model, engine] { return model->restoreLoaded(engine); };
    };
    switch (kind) {
    case Wells: {
        auto model = std::make_shared<Mesh2DGwSourceModel>();
        draft.error = model->load(engine);
        QStringList tags;
        if (m_mesh)
            for (const auto &cell : m_mesh->mesh().triangles)
                if (!cell.tag.isEmpty() && !tags.contains(cell.tag))
                    tags << cell.tag;
        model->setTagChoices(tags);
        bind(model);
        break;
    }
    case EdgeBoundaries: {
        auto model = std::make_shared<Mesh2DAquiferBoundaryModel>();
        draft.error = model->load(engine);
        bind(model);
        break;
    }
    case NodeBeds: {
        auto model = std::make_shared<Mesh2DAquiferNodeModel>();
        model->setUnitLabels(length, si ? QStringLiteral("mm/hr") : QStringLiteral("in/hr"),
                             si ? QStringLiteral("m²") : QStringLiteral("ft²"));
        model->load(engine);
        bind(model);
        break;
    }
    case ConduitLinks: {
        auto model = std::make_shared<Mesh2DSectionRowModel>(Section::AquiferLinks);
        model->setProjectUnits(si);
        draft.error = model->load(engine);
        bind(model);
        break;
    }
    }
    return draft;
}

bool GroundwaterFeaturesPage::edit(Kind kind, const QString &text, int selectRow,
                                   const std::function<QString(QAbstractTableModel &)> &change)
{
    Draft draft = load(kind);
    QString error = !m_lock.isEmpty() ? m_lock : !m_mesh ? tr("No 2D mesh is active.") : draft.error;
    if (error.isEmpty())
        error = change(*draft.model);
    if (error.isEmpty())
        error = draft.commit();
    if (!error.isEmpty()) {
        refresh(m_lock); // the fields go back to the stored values
        emit message(error, true);
        return false;
    }
    const int last = draft.model->rowCount() - 1;
    if (m_canvas && m_canvas->undoStack())
        m_canvas->undoStack()->push(
            new GroundwaterUndo(m_model, m_mesh, text, draft.commit, draft.restore));
    m_mesh->refreshGroundwaterMarkers();
    m_model->markEdited();
    m_kinds->button(kind)->setChecked(true);
    refresh(m_lock);
    setCurrentRow(std::clamp(selectRow < 0 ? last : selectRow, 0, std::max(0, last)));
    emit message({}, false);
    return true;
}

bool GroundwaterFeaturesPage::addWell(const QPointF &point)
{
    return edit(Wells, tr("Add groundwater well"), -1, [point](QAbstractTableModel &table) {
        auto &model = static_cast<Mesh2DGwSourceModel &>(table);
        const int row = model.appendSource();
        const auto set = [&](int column, const QVariant &value) {
            return model.setData(model.index(row, column), value);
        };
        const QStringList scopes = model.index(row, Mesh2DGwSourceModel::ColScope)
                                       .data(Mesh2DGwSourceModel::ChoicesRole)
                                       .toStringList();
        const bool placed = !scopes.isEmpty() && // XY is the last scope the table offers
                            set(Mesh2DGwSourceModel::ColScope, scopes.last()) &&
                            set(Mesh2DGwSourceModel::ColX, QString::number(point.x(), 'g', 12)) &&
                            set(Mesh2DGwSourceModel::ColY, QString::number(point.y(), 'g', 12));
        return placed ? QString() : tr("The well could not be placed there.");
    });
}

bool GroundwaterFeaturesPage::addBoundaries(const QList<QPair<int, int>> &edges)
{
    if (!m_model || !m_model->engine())
        return false;
    const auto judged = Mesh2DAquiferBoundaryModel::eligibility(m_model->engine(), edges);
    if (judged.eligible.isEmpty()) {
        QStringList reasons;
        if (judged.interior)
            reasons << tr("%1 interior").arg(judged.interior);
        if (judged.uncovered)
            reasons << tr("%1 not under an active aquifer row").arg(judged.uncovered);
        if (judged.invalid)
            reasons << tr("%1 not in this mesh").arg(judged.invalid);
        emit message(!judged.error.isEmpty() ? judged.error
                     : reasons.isEmpty()
                         ? tr("Select outer mesh edges on the map first.")
                         : tr("None of the selected edges can take a boundary: %1.")
                               .arg(reasons.join(QStringLiteral(", "))),
                     true);
        return false;
    }
    return edit(EdgeBoundaries, tr("Add groundwater boundaries"), -1,
                [&judged](QAbstractTableModel &table) {
                    auto &model = static_cast<Mesh2DAquiferBoundaryModel &>(table);
                    QList<Mesh2DAquiferBoundaryModel::Row> rows;
                    for (const auto &[cell, edge] : judged.eligible) {
                        bool present = false; // an edge that has a water row keeps it
                        for (int r = 0; r < model.rowCount(); ++r) {
                            const auto at = [&](int column) {
                                return model.index(r, column).data(Qt::EditRole);
                            };
                            present |= at(Mesh2DAquiferBoundaryModel::Cell).toInt() == cell + 1 &&
                                       at(Mesh2DAquiferBoundaryModel::Edge).toInt() == edge &&
                                       at(Mesh2DAquiferBoundaryModel::Species).toString().isEmpty();
                        }
                        if (!present) {
                            Mesh2DAquiferBoundaryModel::Row row;
                            row.cell = cell;
                            row.edge = edge;
                            rows << row;
                        }
                    }
                    if (rows.isEmpty())
                        return tr("The selected edges already have a boundary.");
                    model.stageEdges(rows);
                    return QString();
                });
}

bool GroundwaterFeaturesPage::addNodeBed(const QString &node)
{
    return edit(NodeBeds, tr("Add aquifer bed at node %1").arg(node), -1,
                [node](QAbstractTableModel &table) {
                    auto &model = static_cast<Mesh2DAquiferNodeModel &>(table);
                    if (model.bedRow(node) >= 0)
                        return tr("Node %1 already has a bed.").arg(node);
                    model.appendRow(node, -1); // -1: the engine finds the cell under the node
                    return QString();
                });
}

bool GroundwaterFeaturesPage::addConduitLinks(const QStringList &conduits)
{
    if (conduits.isEmpty()) {
        emit message(tr("Select conduits on the map first."), true);
        return false;
    }
    return edit(ConduitLinks, tr("Add conduit links"), -1, [conduits](QAbstractTableModel &table) {
        auto &model = static_cast<Mesh2DSectionRowModel &>(table);
        QList<Mesh2DSectionRowModel::Row> rows = model.loadedRows();
        const auto before = rows.size();
        for (const QString &conduit : conduits) {
            const bool present = std::any_of(rows.cbegin(), rows.cend(), [&](const auto &row) {
                return row.name.compare(conduit, Qt::CaseInsensitive) == 0;
            });
            if (present || !model.names().contains(conduit, Qt::CaseInsensitive))
                continue;
            Mesh2DSectionRowModel::Row row;
            row.name = conduit;
            row.values = {0.0, 0.0, 1.0}; // what the table starts a row from
            rows << row;
        }
        if (rows.size() == before)
            return tr("The selected links already have a row, or are not conduits.");
        model.setStagedRows(rows);
        return QString();
    });
}

namespace
{
using Boundary = Mesh2DAquiferBoundaryModel;

Boundary::Row boundaryRow(const QAbstractTableModel &model, int row)
{
    const auto at = [&](int column) { return model.index(row, column).data(Qt::EditRole); };
    Boundary::Row out;
    out.cell = at(Boundary::Cell).toInt() - 1;
    out.edge = at(Boundary::Edge).toInt();
    out.species = at(Boundary::Species).toString();
    out.kind = at(Boundary::Kind).toString();
    out.value = at(Boundary::Value).toDouble();
    out.series = at(Boundary::Series).toString();
    return out;
}

/*! Water may enter through an edge with a head, an inflow or a series, and then the engine needs
 *  a concentration for each species: add 0 where there is none. The field shows it. */
void addMissingConcentrations(Boundary &model, const QVector<int> &rows, const QStringList &species)
{
    QList<Boundary::Row> missing;
    for (int row : rows) {
        const Boundary::Row water = boundaryRow(model, row);
        if (water.kind != "HEAD" && !(water.value > 0) && water.series.isEmpty())
            continue;
        for (const QString &name : species) {
            bool present = false;
            for (int r = 0; r < model.rowCount(); ++r) {
                const Boundary::Row other = boundaryRow(model, r);
                present |= other.cell == water.cell && other.edge == water.edge &&
                           other.species == name && (other.kind == "CONC" || other.kind == "TS");
            }
            if (!present) {
                Boundary::Row conc = water;
                conc.species = name;
                conc.kind = "CONC";
                conc.value = 0;
                conc.series.clear();
                missing << conc;
            }
        }
    }
    model.stageEdges(missing);
}
} // namespace

bool GroundwaterFeaturesPage::setValue(int row, int column, const QVariant &value)
{
    const QVector<int> rows = itemWith(row).rows;
    const QString name = m_kinds->button(kind())->text().toLower();
    return edit(kind(), tr("Edit %1").arg(name), row, [=, this](QAbstractTableModel &model) {
        if (qobject_cast<Mesh2DAquiferNodeModel *>(&model) &&
            column == Mesh2DAquiferNodeModel::ColKc && value.toDouble() > 0 &&
            model.index(row, Mesh2DAquiferNodeModel::ColDc).data(Qt::EditRole).toDouble() <= 0)
            return tr("Enter the bed thickness first. A bed with a conductivity needs one.");
        for (int r : rows) {
            const QModelIndex index = model.index(r, column);
            const int role = model.flags(index) & Qt::ItemIsUserCheckable ? Qt::CheckStateRole
                                                                          : Qt::EditRole;
            // The boundary table also answers false to a value it already has.
            if (!model.setData(index, value, role) && index.data(role) != value &&
                index.data().toString() != value.toString())
                return tr("\"%1\" is not a value this field takes. The value was not changed.")
                    .arg(value.toString());
        }
        if (auto *boundaries = qobject_cast<Boundary *>(&model))
            addMissingConcentrations(*boundaries, rows, Boundary::inflowSpecies(m_model->engine()));
        return QString();
    });
}

bool GroundwaterFeaturesPage::setConcentration(int row, const QString &species, double value)
{
    const QVector<int> rows = itemWith(row).rows;
    return edit(kind(), tr("Edit concentration of %1").arg(speciesDisplayLabel(species)), row,
                [=](QAbstractTableModel &model) {
                    if (auto *wells = qobject_cast<Mesh2DGwSourceModel *>(&model)) {
                        auto terms = wells->terms(row);
                        terms.removeIf([&](const auto &term) {
                            return term.species == species && term.kind == "CONC";
                        });
                        if (std::isfinite(value))
                            terms.append({species, QStringLiteral("CONC"), {}, value});
                        wells->setTerms(row, terms);
                        return QString();
                    }
                    auto *boundaries = qobject_cast<Boundary *>(&model);
                    if (!boundaries)
                        return tr("This feature has no concentration.");
                    QList<Boundary::Row> terms;
                    for (int r : rows) {
                        Boundary::Row term = boundaryRow(model, r);
                        term.species = species;
                        term.kind = "CONC";
                        term.value = std::isfinite(value) ? value : 0;
                        term.series.clear();
                        terms << term;
                    }
                    boundaries->stageEdges(terms);
                    return QString();
                });
}

bool GroundwaterFeaturesPage::removeRow(int row)
{
    if (row < 0)
        return false;
    const QVector<int> rows = itemWith(row).rows;
    const QString name = m_kinds->button(kind())->text().toLower();
    return edit(kind(), tr("Delete %1").arg(name), row, [=](QAbstractTableModel &model) {
        auto *boundaries = qobject_cast<Boundary *>(&model);
        if (!boundaries)
            return model.removeRows(row, 1) ? QString() : tr("This row could not be deleted.");
        // The water rows go with the species rows of the same edges.
        QSet<QPair<int, int>> edges;
        for (int r : rows) {
            const Boundary::Row water = boundaryRow(model, r);
            edges.insert({water.cell, water.edge});
        }
        for (int r = model.rowCount() - 1; r >= 0; --r) {
            const Boundary::Row other = boundaryRow(model, r);
            if (edges.contains({other.cell, other.edge}))
                boundaries->remove(r);
        }
        return QString();
    });
}

void GroundwaterFeaturesPage::refresh(const QString &lockReason)
{
    m_lock = lockReason;
    const int row = currentRow();
    Draft drafts[4];
    for (int k = 0; k < 4; ++k) {
        drafts[k] = load(Kind(k));
        const bool ready = drafts[k].model && drafts[k].error.isEmpty();
        const QVector<Item> items = ready ? itemsOf(Kind(k), *drafts[k].model) : QVector<Item>();
        static_cast<PanelButton *>(m_kinds->button(k))->setDetail(locale().toString(items.size()));
        if (k == kind()) {
            m_shown = drafts[k];
            m_items = items;
        }
    }
    if (const auto wells = std::dynamic_pointer_cast<Mesh2DGwSourceModel>(drafts[Wells].model)) {
        m_series = wells->seriesChoices().mid(1); // without "(none)"
        m_species = wells->speciesChoices();
    }
    syncMarks(drafts);
    syncList();
    setCurrentRow(std::clamp(row, 0, std::max(0, m_shown.model ? m_shown.model->rowCount() - 1 : 0)));
    if (currentRow() < 0 && !m_items.isEmpty())
        m_list->setCurrentItem(m_list->topLevelItem(0));
    syncFields();
    syncActions();
    emit mapChanged();
}

QVector<GroundwaterFeaturesPage::Item>
GroundwaterFeaturesPage::itemsOf(Kind kind, const QAbstractTableModel &model) const
{
    if (kind == EdgeBoundaries)
        return edgeGroups(model);
    const bool si = !m_units || m_units->lengthLabel() == QLatin1String("m");
    const QString rate = si ? QStringLiteral("mm/hr") : QStringLiteral("in/hr");
    QVector<Item> items;
    for (int r = 0; r < model.rowCount(); ++r) {
        const auto at = [&](int column, int role = Qt::EditRole) {
            return model.index(r, column).data(role);
        };
        Item item{{r}, at(0).toString(), {}};
        if (kind == Wells) {
            const QString series = at(Mesh2DGwSourceModel::ColFlowSeries, Qt::DisplayRole).toString();
            item.summary = !series.isEmpty()
                               ? series
                               : tr("%1 m³/s").arg(at(Mesh2DGwSourceModel::ColFlow).toString());
        } else {
            const bool bed = kind == NodeBeds;
            const bool exchange =
                at(bed ? int(Mesh2DAquiferNodeModel::ColExchange) : 3, Qt::CheckStateRole).toInt() ==
                Qt::Checked;
            const double kc = at(bed ? int(Mesh2DAquiferNodeModel::ColKc) : 1).toDouble();
            item.summary = !exchange ? tr("No exchange")
                           : kc > 0  ? tr("Bed %1 %2").arg(locale().toString(kc, 'g', 6), rate)
                           : bed     ? tr("No bed")
                                     : tr("Conduit's seepage rate");
        }
        items << item;
    }
    return items;
}

/*! Water rows on edges that touch, with equal values and concentrations, are one feature. */
QVector<GroundwaterFeaturesPage::Item>
GroundwaterFeaturesPage::edgeGroups(const QAbstractTableModel &model) const
{
    QVector<int> rows;
    QHash<QPair<int, int>, QStringList> chemistry;
    QVector<Boundary::Row> water;
    for (int r = 0; r < model.rowCount(); ++r) {
        const Boundary::Row row = boundaryRow(model, r);
        if (row.species.isEmpty()) {
            rows << r;
            water << row;
        } else {
            chemistry[{row.cell, row.edge}]
                << row.species + '|' + row.kind + '|' + QString::number(row.value, 'g', 17) + '|' +
                       row.series;
        }
    }
    QVector<int> parent(rows.size());
    std::iota(parent.begin(), parent.end(), 0);
    const auto root = [&parent](int i) {
        while (parent[i] != i)
            i = parent[i] = parent[parent[i]];
        return i;
    };
    QHash<QPair<int, QString>, int> touching; // a vertex and the values of an edge there
    for (int i = 0; i < rows.size() && m_mesh; ++i) {
        const Boundary::Row &row = water[i];
        QStringList terms = chemistry.value({row.cell, row.edge});
        terms.sort();
        const QString values = row.kind + '|' + QString::number(row.value, 'g', 17) + '|' +
                               row.series + '|' + terms.join(';');
        if (row.cell < 0 || row.cell >= m_mesh->mesh().triangles.size())
            continue;
        int ends[2] = {-1, -1};
        mesh::edgeEndpoints(m_mesh->mesh().triangles[row.cell], row.edge, ends[0], ends[1]);
        for (int vertex : ends) {
            const auto found = touching.constFind({vertex, values});
            if (vertex >= 0 && found != touching.cend())
                parent[root(i)] = root(found.value());
            else
                touching.insert({vertex, values}, i);
        }
    }
    QVector<Item> items;
    QHash<int, int> itemOf;
    for (int i = 0; i < rows.size(); ++i) {
        const int group = root(i);
        if (!itemOf.contains(group)) {
            itemOf.insert(group, int(items.size()));
            const QString value = locale().toString(water[i].value, 'g', 6);
            items << Item{{},
                          tr("Edge group %1").arg(items.size() + 1),
                          !water[i].series.isEmpty() ? water[i].series
                          : water[i].kind == "HEAD"
                              ? tr("Head %1 %2").arg(value, m_units ? m_units->lengthLabel()
                                                                    : QStringLiteral("m"))
                              : tr("Flow %1 m³/s").arg(value)};
        }
        items[itemOf.value(group)].rows << rows[i];
    }
    return items;
}

/*! Where the features stand, reprojected from the project's coordinates to the map's. */
void GroundwaterFeaturesPage::syncMarks(const Draft (&drafts)[4])
{
    m_marks.clear();
    m_lines.clear();
    if (!m_mesh)
        return;
    using MarkerKind = OpenSWMMVis::Groundwater::GroundwaterMapMarker::Kind;
    const auto rowNamed = [](const Draft &draft, const QString &name) {
        for (int r = 0; draft.model && r < draft.model->rowCount(); ++r)
            if (draft.model->index(r, 0).data(Qt::EditRole).toString() == name)
                return r;
        return -1;
    };
    for (const auto &marker : m_mesh->groundwaterSceneMarkers()) {
        const Kind kind = marker.kind == MarkerKind::Source ? Wells : NodeBeds;
        if (const int row = rowNamed(drafts[kind], marker.name); row >= 0)
            m_marks << Mark{kind, row, marker.pt, marker.name};
    }
    const SpatialReferenceSystem *map = m_canvas ? m_canvas->canvasSRS() : nullptr;
    const auto onMap = [map](const SpatialReferenceSystem *from, QPointF p) {
        double x = p.x(), y = p.y();
        if (map && from && map->ogrSpatialReference() && from->ogrSpatialReference() &&
            !from->ogrSpatialReference()->IsSame(map->ogrSpatialReference())) {
            static thread_local std::unique_ptr<OGRCoordinateTransformation> transform;
            transform.reset(OGRCreateCoordinateTransformation(from->ogrSpatialReference(),
                                                              map->ogrSpatialReference()));
            if (transform)
                CRSReproject::transformPointsInPlace(transform.get(), &x, &y, 1);
        }
        return QPointF(x, -y);
    };
    if (drafts[EdgeBoundaries].model && drafts[EdgeBoundaries].error.isEmpty()) {
        const auto &model = *drafts[EdgeBoundaries].model;
        for (const Item &item : edgeGroups(model)) {
            const auto before = m_lines.size();
            for (int r : item.rows) {
                const Boundary::Row row = boundaryRow(model, r);
                const QLineF line = m_mesh->edgeSceneLine(row.cell, row.edge);
                if (!line.isNull())
                    m_lines << line;
            }
            if (m_lines.size() > before)
                m_marks << Mark{EdgeBoundaries, item.rows.front(),
                                m_lines[(before + m_lines.size()) / 2].center(), item.name};
        }
    }
    const auto &links = drafts[ConduitLinks].model;
    for (int r = 0; links && m_model && r < links->rowCount(); ++r) {
        const QString name = links->index(r, 0).data(Qt::EditRole).toString();
        const int index = m_model->linkIndex(name);
        const QVector<QPointF> line =
            index < 0 ? QVector<QPointF>() : m_model->cachedLinkPolyline(index);
        double length = 0, along = 0;
        for (int i = 1; i < line.size(); ++i)
            length += QLineF(line[i - 1], line[i]).length();
        for (int i = 1; i < line.size(); ++i) {
            const QLineF part(line[i - 1], line[i]);
            if (part.length() > 0 && along + part.length() >= length / 2) {
                const QPointF middle = part.pointAt((length / 2 - along) / part.length());
                m_marks << Mark{ConduitLinks, r, onMap(m_model->srs(), middle), name};
                break;
            }
            along += part.length();
        }
    }
}

void GroundwaterFeaturesPage::syncList()
{
    const QSignalBlocker block(m_list);
    m_syncing = true;
    m_list->clear();
    for (const Item &item : std::as_const(m_items))
        new QTreeWidgetItem(m_list, {item.name, item.summary});
    m_list->fitRows();
    m_list->setVisible(!m_items.isEmpty());
    m_syncing = false;
}

/*! The number of the cell a well or node stands in, from its place on the map. */
QString GroundwaterFeaturesPage::cellText(const QString &name) const
{
    for (const Mark &mark : m_marks)
        if (mark.kind == kind() && mark.name == name)
            if (const int cell = m_mesh->pickCellAt(mark.scene); cell >= 0)
                return QString::number(cell + 1);
    return tr("Not on the mesh");
}

/*! The chosen feature: its drawing and the mockup's fields; the table's other columns go below. */
void GroundwaterFeaturesPage::syncFields()
{
    const int row = currentRow();
    const auto model = m_shown.model;
    const bool chosen = model && row >= 0 && row < model->rowCount();
    m_detail->setVisible(chosen);
    m_moreFields->setVisible(chosen);
    const Item item = chosen ? itemWith(row) : Item();
    // An edit refreshes the page more than once; equal fields stay, with what is being typed.
    QStringList content{m_lock, QString::number(kind()), item.name, item.summary,
                        m_series.join('|'), m_species.join('|')};
    for (int r : item.rows)
        content << QString::number(r);
    if (chosen) {
        for (int r = kind() == EdgeBoundaries ? 0 : row;
             r < (kind() == EdgeBoundaries ? model->rowCount() : row + 1); ++r)
            for (int c = 0; c < model->columnCount(); ++c)
                content << model->index(r, c).data().toString()
                        << model->index(r, c).data(Qt::CheckStateRole).toString();
    }
    if (content == m_content)
        return;
    m_content = content;
    QWidget *focus = QApplication::focusWidget();
    const QString focused = focus && (m_fields->isAncestorOf(focus) ||
                                      m_moreFields->isAncestorOf(focus))
                                ? focus->objectName()
                                : QString();
    m_fields->clear();
    m_moreFields->clear();
    if (!chosen)
        return;
    const bool editable = m_lock.isEmpty();
    const auto value = [&](int column, int role = Qt::EditRole) {
        return model->index(row, column).data(role);
    };
    const auto place = [&](FieldGrid *grid, const QString &caption, QWidget *field,
                           const QString &name, const QString &tip) {
        field->setObjectName(name);
        field->setAccessibleName(caption);
        field->setToolTip(tip);
        grid->add(caption, field)->setToolTip(tip);
        if (!focused.isEmpty() && name == focused) {
            field->setFocus(Qt::TabFocusReason);
            if (auto *edit = qobject_cast<QLineEdit *>(field))
                edit->selectAll();
        }
    };
    // Queued: the edit rebuilds these fields, which must not delete the one that is signaling.
    const auto later = [this](auto run) {
        QMetaObject::invokeMethod(this, run, Qt::QueuedConnection);
    };
    const auto text = [&](FieldGrid *grid, const QString &caption, const QString &shown,
                          const QString &name, std::function<void(const QString &)> store,
                          const QString &tip = {}) {
        auto *edit = new QLineEdit(shown);
        edit->setFont(overlayFixedFont(12.5));
        edit->setReadOnly(!store || !editable);
        edit->setCursorPosition(0);
        if (store)
            connect(edit, &QLineEdit::editingFinished, this, [edit, store, later] {
                if (edit->isModified()) {
                    edit->setModified(false);
                    later([store, typed = edit->text()] { store(typed); });
                }
            });
        place(grid, caption, edit, name, tip);
        return edit;
    };
    const auto choice = [&](FieldGrid *grid, const QString &caption, const QStringList &shown,
                            int current, const QString &name, std::function<void(int)> store,
                            const QString &tip = {}) {
        auto *combo = new PanelComboBox;
        combo->addItems(shown);
        combo->setCurrentIndex(current);
        combo->setEnabled(editable);
        combo->setMinimumContentsLength(4);
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        connect(combo, &QComboBox::activated, this,
                [store, later](int index) { later([store, index] { store(index); }); });
        place(grid, caption, combo, name, tip);
    };
    const auto column = [this, row](int c) {
        return [this, row, c](const QString &typed) { setValue(row, c, typed); };
    };
    const auto named = [](int c) { return QStringLiteral("gwFeature_%1").arg(c); };
    const auto tipOf = [&](int c) { return value(c, Qt::ToolTipRole).toString(); };
    /*! "Constant value", then the model's series; stored in \p c as a name or blank. */
    const auto valueFrom = [&](int c, const QString &series) {
        QStringList shown{tr("Constant value")};
        for (const QString &name : std::as_const(m_series))
            shown << tr("Time series %1").arg(name);
        choice(m_fields, tr("Value from"), shown, int(m_series.indexOf(series)) + 1, named(c),
               [this, row, c](int index) {
                   setValue(row, c, index > 0 ? m_series.value(index - 1) : QString());
               });
    };
    QHash<QString, QString> units;
    if (kind() == Wells || kind() == EdgeBoundaries)
        for (const auto &species : assignment::groundwaterTransportSpecies(m_model->engine()))
            units.insert(species.id, concentrationUnit(species.id, species.nativeConcUnits));
    const auto concentration = [&](const QString &caption, const QString &species,
                                   const QString &shown, bool fixed) {
        const QString unit = units.value(species);
        auto store = [this, row, species](const QString &typed) {
            bool ok = false;
            const double v = typed.trimmed().toDouble(&ok);
            if (!typed.trimmed().isEmpty() && (!ok || !std::isfinite(v))) {
                m_content.clear();
                syncFields();
                emit message(tr("\"%1\" is not a number. The value was not changed.").arg(typed),
                             true);
                return;
            }
            setConcentration(row, species, ok ? v : std::nan(""));
        };
        const QString name = caption.arg(speciesDisplayLabel(species));
        text(m_fields, unit.isEmpty() ? name : tr("%1 (%2)").arg(name, unit), shown,
             "gwFeatureConc_" + species,
             fixed ? std::function<void(const QString &)>() : std::function(store));
    };

    const KindLook &look = kLooks[kind()];
    const char *arrows = look.arrows;
    const QString length = m_units ? m_units->lengthLabel() : QStringLiteral("m");
    const bool si = length == QLatin1String("m");
    const QString rate = si ? QStringLiteral("mm/hr") : QStringLiteral("in/hr");
    QString note;
    m_title->setText(item.name);
    m_exchange->setVisible(kind() == NodeBeds || kind() == ConduitLinks);
    switch (kind()) {
    case Wells: {
        using Model = Mesh2DGwSourceModel;
        const auto *wells = static_cast<const Model *>(model.get());
        const QString series = value(Model::ColFlowSeries, Qt::DisplayRole).toString();
        const bool injects = value(Model::ColFlow).toDouble() > 0;
        if (injects)
            arrows = kWellIn;
        valueFrom(Model::ColFlowSeries, series);
        const QStringList scopes = value(Model::ColScope, Model::ChoicesRole).toStringList();
        const int scope = int(scopes.indexOf(value(Model::ColScope).toString()));
        text(m_fields, tr("Cell"),
             scope == 0   ? tr("Every cell")
             : scope == 1 ? tr("Tag %1").arg(value(Model::ColTarget).toString())
                          : cellText(item.name),
             "gwFeatureCell", {}, tr("Move the well with the place below, under More settings."));
        text(m_fields, tr("Flow (m³/s, + into aquifer)"),
             series.isEmpty() ? value(Model::ColFlow).toString() : tr("From series"),
             named(Model::ColFlow),
             series.isEmpty() ? std::function<void(const QString &)>(column(Model::ColFlow))
                              : nullptr,
             tipOf(Model::ColFlow));
        bool listed = true; // every term shows as a plain concentration
        const auto terms = wells->terms(row);
        for (const QString &species : std::as_const(m_species)) {
            QString shown;
            bool fixed = false;
            for (const auto &term : terms)
                if (term.species == species && term.kind == "CONC") {
                    fixed = !term.series.isEmpty();
                    shown = fixed ? tr("Series %1").arg(term.series)
                                  : QString::number(term.value, 'g', 10);
                }
            concentration(tr("%1 in the injected water"), species, shown, fixed);
        }
        for (const auto &term : terms)
            listed = listed && term.kind == "CONC" && term.series.isEmpty();
        note = !series.isEmpty() ? tr("A positive flow injects water at the concentrations above. "
                                      "A negative one takes water from the aquifer.")
               : injects         ? tr("Injects water at the concentration above.")
                                 : tr("Takes water at the concentration in the aquifer.");
        text(m_moreFields, tr("Name"), item.name, named(Model::ColName), column(Model::ColName));
        choice(m_moreFields, tr("Placed by"), scopes, scope, named(Model::ColScope),
               [this, row, scopes](int index) {
                   setValue(row, Mesh2DGwSourceModel::ColScope, scopes.value(index));
               },
               tipOf(Model::ColScope));
        if (scope == 1) {
            const QStringList tags = value(Model::ColTarget, Model::ChoicesRole).toStringList();
            choice(m_moreFields, tr("Cell tag"), tags,
                   int(tags.indexOf(value(Model::ColTarget).toString())), named(Model::ColTarget),
                   [this, row, tags](int index) {
                       setValue(row, Mesh2DGwSourceModel::ColTarget, tags.value(index));
                   });
        } else if (scope == 2) {
            text(m_moreFields, tr("Cell number"), value(Model::ColTarget).toString(),
                 named(Model::ColTarget), column(Model::ColTarget), tipOf(Model::ColTarget));
        } else if (wells->isXy(row)) {
            text(m_moreFields, tr("X"), value(Model::ColX).toString(), named(Model::ColX),
                 column(Model::ColX), tipOf(Model::ColX));
            text(m_moreFields, tr("Y"), value(Model::ColY).toString(), named(Model::ColY),
                 column(Model::ColY), tipOf(Model::ColY));
        }
        text(m_moreFields, tr("Flow multiplier"), value(Model::ColScale).toString(),
             named(Model::ColScale), column(Model::ColScale), tipOf(Model::ColScale));
        if (!listed)
            text(m_moreFields, tr("All species terms"), value(Model::ColTerms).toString(),
                 named(Model::ColTerms), {}, tr("Set in the table."));
        break;
    }
    case EdgeBoundaries: {
        const Boundary::Row water = boundaryRow(*model, row);
        const bool head = water.kind == "HEAD";
        choice(m_fields, tr("Boundary"), {tr("Head"), tr("Flow")}, head ? 0 : 1,
               named(Boundary::Kind), [this, row](int index) {
                   setValue(row, Boundary::Kind, index == 0 ? "HEAD" : "FLOW");
               });
        valueFrom(Boundary::Series, water.series);
        text(m_fields, tr("Edges"), QString::number(item.rows.size()), "gwFeatureEdges", {},
             tr("Edges that touch and have equal values. An edit sets all of them."));
        text(m_fields,
             head                      ? tr("Head (%1, elevation)").arg(length)
             : item.rows.size() > 1 ? tr("Flow at each edge (m³/s, + in)")
                                    : tr("Flow (m³/s, + into aquifer)"),
             water.series.isEmpty() ? QString::number(water.value, 'g', 10) : tr("From series"),
             named(Boundary::Value),
             water.series.isEmpty() ? std::function<void(const QString &)>(column(Boundary::Value))
                                    : nullptr);
        for (const QString &species : Boundary::inflowSpecies(m_model->engine())) {
            QString shown;
            bool fixed = false;
            for (int r = 0; r < model->rowCount(); ++r) {
                const Boundary::Row term = boundaryRow(*model, r);
                if (term.cell != water.cell || term.edge != water.edge || term.species != species)
                    continue;
                fixed = fixed || term.kind != "CONC" || !term.series.isEmpty();
                shown = fixed ? tr("%1, in the table").arg(term.kind)
                              : QString::number(term.value, 'g', 10);
            }
            concentration(tr("%1 in water entering"), species, shown, fixed);
        }
        note = tr("Edges without a boundary let no water through.");
        break;
    }
    case NodeBeds: {
        using Model = Mesh2DAquiferNodeModel;
        const bool automatic = !(model->flags(model->index(row, Model::ColKc)) & Qt::ItemIsEditable);
        const auto field = [&](int c, const QString &caption, const QString &shown) {
            text(m_fields, caption, shown, named(c),
                 automatic ? nullptr : std::function<void(const QString &)>(column(c)), tipOf(c));
        };
        text(m_fields, tr("Cell"), cellText(item.name), "gwFeatureCell", {}, tipOf(Model::ColCell));
        field(Model::ColKc, tr("Bed conductivity (%1)").arg(rate), value(Model::ColKc).toString());
        field(Model::ColDc, tr("Bed thickness (%1)").arg(length), value(Model::ColDc).toString());
        field(Model::ColArea, tr("Area (%1, 0 = cell area)").arg(si ? "m²" : "ft²"),
              value(Model::ColArea).toString());
        const bool exchange = value(Model::ColExchange, Qt::CheckStateRole).toInt() == Qt::Checked;
        m_exchange->setChecked(exchange);
        m_exchange->setEnabled(editable && !automatic);
        m_exchange->setToolTip(tipOf(Model::ColExchange));
        note = exchange ? tr("Water moves both ways through the bed, by the difference in head. A "
                             "conductivity of 0 means no bed.")
                        : tr("This node is left out of the aquifer.");
        text(m_moreFields, tr("Receiving cell (or AUTO)"), value(Model::ColCell).toString(),
             named(Model::ColCell),
             automatic ? nullptr : std::function<void(const QString &)>(column(Model::ColCell)),
             tipOf(Model::ColCell));
        if (model->flags(model->index(row, Model::ColBottom)) & Qt::ItemIsEditable)
            choice(m_moreFields, tr("Storage LID bottom drains to"), Model::bottomLabels(),
                   value(Model::ColBottom).toInt(), named(Model::ColBottom),
                   [this, row](int index) { setValue(row, Model::ColBottom, index); });
        break;
    }
    case ConduitLinks: {
        text(m_fields, tr("Bed conductivity (%1)").arg(rate), value(1).toString(), named(1),
             column(1), tipOf(1));
        text(m_fields, tr("Bed thickness (%1)").arg(length), value(2).toString(), named(2),
             column(2), tipOf(2));
        const bool exchange = value(3, Qt::CheckStateRole).toInt() == Qt::Checked;
        m_exchange->setChecked(exchange);
        m_exchange->setEnabled(editable);
        m_exchange->setToolTip(tipOf(3));
        note = exchange ? tr("Used when conduit seepage is two-way in Model Settings.")
                        : tr("Seepage from this conduit leaves the model instead of reaching the "
                             "aquifer.");
        break;
    }
    }
    m_drawing->setPaths(look.shape, arrows, kind() == EdgeBoundaries);
    m_note->setText(note);
}

void GroundwaterFeaturesPage::syncSelection()
{
    syncActions();
}

QString GroundwaterFeaturesPage::placingHint() const
{
    if (!m_tool || !m_tool->isActive())
        return {};
    switch (kind()) {
    case Wells:
        return tr("Click the map to place a well");
    case EdgeBoundaries:
        return tr("Click an outside edge of the mesh");
    case NodeBeds:
        return tr("Click a node to give it a bed");
    case ConduitLinks:
        break;
    }
    return tr("Click a conduit");
}

void GroundwaterFeaturesPage::syncActions()
{
    const bool editable = m_lock.isEmpty() && m_mesh && m_model && m_model->engine();
    const bool placing = m_tool && m_tool->isActive();
    const int edges = kind() == EdgeBoundaries ? int(selectedEdges().size()) : 0;
    const int conduits = kind() == ConduitLinks ? int(selectedConduits().size()) : 0;
    m_place->setText(placing    ? tr("Cancel placing")
                     : edges == 1    ? tr("Add to the selected edge")
                     : edges         ? tr("Add to %1 selected edges").arg(edges)
                     : conduits == 1 ? tr("Add the selected conduit")
                     : conduits      ? tr("Add %1 selected conduits").arg(conduits)
                     : kind() == Wells          ? tr("Place a well on the map")
                     : kind() == EdgeBoundaries ? tr("Pick an edge on the map")
                     : kind() == NodeBeds       ? tr("Pick a node on the map")
                                                : tr("Pick a conduit on the map"));
    m_place->setIcon(placing ? QIcon() : strokeIcon(gwglyph::kPlus, true));
    m_place->setEnabled(editable);
    m_delete->setEnabled(editable && currentRow() >= 0);
}

void GroundwaterFeaturesPage::addFromMap()
{
    if (m_tool && m_tool->isActive())
        return endPlacing();
    const auto edges = kind() == EdgeBoundaries ? selectedEdges() : QList<QPair<int, int>>();
    const QStringList conduits = kind() == ConduitLinks ? selectedConduits() : QStringList();
    if (!edges.isEmpty())
        addBoundaries(edges);
    else if (!conduits.isEmpty())
        addConduitLinks(conduits);
    else
        startPlacing();
}

void GroundwaterFeaturesPage::startPlacing()
{
    if (!m_canvas || !m_mesh)
        return;
    if (m_tool)
        m_tool->deleteLater();
    m_tool = new PlaceTool(
        m_canvas, [this](const QPointF &scene, double pixel) { placeAt(scene, pixel); },
        [this] { endPlacing(); }, this);
    // Another tool taking the map ends the placing too; the button and the hint follow.
    connect(m_tool, &OpenSWMMVisMapTool::activeChanged, this, [this] {
        syncActions();
        emit mapChanged();
    });
    m_previousTool = m_canvas->activeTool();
    m_canvas->setActiveTool(m_tool);
}

/*! Add the feature clicked at \p scene; \p pixel is the size of a screen pixel there. */
void GroundwaterFeaturesPage::placeAt(const QPointF &scene, double pixel)
{
    bool added = false;
    if (kind() == Wells) {
        if (m_mesh->pickCellAt(scene) < 0)
            return emit message(tr("Click inside the mesh"), false);
        added = addWell(toProject(scene));
    } else if (kind() == EdgeBoundaries) {
        const int slot = m_mesh->pickEdgeAt(scene.x(), scene.y(), 12, 1 / pixel, true);
        if (slot < 0)
            return emit message(tr("Click an outside edge of the mesh"), false);
        added = addBoundaries({{mesh::slotCell(slot), mesh::slotLocal(slot)}});
    } else {
        const bool node = kind() == NodeBeds;
        const QVariantMap hit = m_model->identifyAt(scene.x(), -scene.y(), nullptr, 8 * pixel);
        const QString name = hit.value(QStringLiteral("elementName")).toString();
        if (hit.value(QStringLiteral("elementType")).toString() !=
                (node ? QStringLiteral("Node") : QStringLiteral("Link")) ||
            name.isEmpty())
            return emit message(node ? tr("Click a node to give it a bed") : tr("Click a conduit"),
                                false);
        added = node ? addNodeBed(name) : addConduitLinks({name});
    }
    if (added)
        endPlacing();
}

void GroundwaterFeaturesPage::endPlacing()
{
    if (m_canvas && m_tool && m_canvas->activeTool() == m_tool)
        m_canvas->setActiveTool(m_previousTool);
}

QList<QPair<int, int>> GroundwaterFeaturesPage::selectedEdges() const
{
    QList<QPair<int, int>> edges;
    if (!m_mesh || !m_selection)
        return edges;
    const QString key = mesh::MeshObjectRef::layerKey(m_mesh->sourcePath());
    for (const auto &ref : m_selection->selection()) {
        QString layer;
        int cell = -1, edge = -1;
        if (mesh::MeshObjectRef::parseEdge(ref, &layer, &cell, &edge) && layer == key)
            edges << qMakePair(cell, edge);
    }
    std::sort(edges.begin(), edges.end());
    return edges;
}

QStringList GroundwaterFeaturesPage::selectedConduits() const
{
    QStringList names;
    if (m_selection)
        for (const auto &ref : m_selection->selection())
            if (ref.objectType == SWMMObjectRef::ObjectType::Link)
                names << ref.name;
    names.sort();
    return names;
}

QPointF GroundwaterFeaturesPage::toProject(const QPointF &scene) const
{
    double x = scene.x(), y = -scene.y();
    const SpatialReferenceSystem *from = m_canvas ? m_canvas->canvasSRS() : nullptr;
    const SpatialReferenceSystem *to = m_mesh ? m_mesh->srs() : nullptr;
    if (from && to && from->ogrSpatialReference() && to->ogrSpatialReference() &&
        !from->ogrSpatialReference()->IsSame(to->ogrSpatialReference())) {
        std::unique_ptr<OGRCoordinateTransformation> transform(OGRCreateCoordinateTransformation(
            from->ogrSpatialReference(), to->ogrSpatialReference()));
        if (transform)
            CRSReproject::transformPointsInPlace(transform.get(), &x, &y, 1);
    }
    return {x, y};
}
} // namespace openswmmvis::ui
