/**
 * @file      rainfall2dtags.cpp
 * @brief     Staged [2D_RAINFALL] rows and their editor (engine issue 411).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/simoptions/rainfall2dtags.h"

#include "ui/dialogs/mesh2dsectionroweditor.h"
#include "ui/dialogs/mesh2dsectionrowmodel.h"
#include "ui/theme/themehelpers.h"
#include "ui/util/tableclipboard.h"

#include <openswmm/engine/openswmm_2d.h>
#include <openswmm/engine/openswmm_gages.h>

#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QTableView>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace openswmmvis::ui
{

static_assert(Rainfall2DTagModel::ChoicesRole == Mesh2DSectionRowModel::ChoicesRole,
              "Mesh2DChoiceDelegate reads Mesh2DSectionRowModel::ChoicesRole");

Rainfall2DTagModel::Rainfall2DTagModel(QObject *parent) : QAbstractTableModel(parent) {}

void Rainfall2DTagModel::load(SWMM_Engine engine)
{
    beginResetModel();
    m_rows.clear();
    m_gages.clear();
    m_meshTags = meshCellTags(engine);
    for (int g = 0; engine && g < swmm_gage_count(engine); ++g)
        m_gages << QString::fromUtf8(swmm_gage_id(engine, g));
    int count = 0;
    if (engine)
        swmm_2d_rainfall_tags_count(engine, &count);
    for (int r = 0; r < count; ++r) {
        char tag[256]{};
        int gage = -1;
        double factor = 1.0;
        if (swmm_2d_rainfall_tags_get_tag(engine, r, tag, sizeof tag) == SWMM_OK &&
            swmm_2d_rainfall_tags_get(engine, r, &gage, &factor) == SWMM_OK)
            m_rows.append({QString::fromUtf8(tag), m_gages.value(gage), factor});
    }
    m_loaded = m_rows;
    endResetModel();
}

QStringList Rainfall2DTagModel::unusedTags() const
{
    QStringList unused;
    for (const Row &r : m_rows)
        if (!m_meshTags.contains(r.tag))
            unused << r.tag;
    return unused;
}

void Rainfall2DTagModel::addRow()
{
    Row row{QString(), m_gages.value(0), 1.0};
    for (const QString &tag : m_meshTags) {
        const bool taken = std::any_of(m_rows.cbegin(), m_rows.cend(),
                                       [&](const Row &r) { return r.tag == tag; });
        if (!taken) {
            row.tag = tag;
            break;
        }
    }
    const int at = int(m_rows.size());
    beginInsertRows({}, at, at);
    m_rows.append(row);
    endInsertRows();
}

void Rainfall2DTagModel::setRows(const QList<Row> &rows)
{
    beginResetModel();
    m_rows = rows;
    endResetModel();
}

void Rainfall2DTagModel::removeRowAt(int row)
{
    if (row < 0 || row >= m_rows.size())
        return;
    beginRemoveRows({}, row, row);
    m_rows.removeAt(row);
    endRemoveRows();
}

QString Rainfall2DTagModel::validateCommit() const
{
    if (!isDirty())
        return {};
    static const QRegularExpression notOneToken(QStringLiteral("[\\s;\"]|^\\["));
    QSet<QString> seen;
    for (int i = 0; i < m_rows.size(); ++i) {
        const Row &r = m_rows[i];
        if (r.tag.isEmpty() || r.tag.contains(notOneToken))
            return tr("Rainfall by region, row %1: enter a region tag without spaces.").arg(i + 1);
        if (!m_gages.contains(r.gage))
            return tr("Rainfall by region, row %1: '%2' is not a rain gage of the model.")
                .arg(i + 1)
                .arg(r.gage);
        if (!std::isfinite(r.factor) || r.factor < 0.0)
            return tr("Rainfall by region, row %1: the factor must be a number that is not "
                      "negative.")
                .arg(i + 1);
        if (seen.contains(r.tag))
            return tr("Rainfall by region, row %1: '%2' already has a row.").arg(i + 1).arg(r.tag);
        seen.insert(r.tag);
    }
    return {};
}

QString Rainfall2DTagModel::commit(SWMM_Engine engine)
{
    if (!isDirty())
        return {};
    const auto replace = [&](const QList<Row> &old, const QList<Row> &rows) {
        for (const Row &r : old) {
            const int rc = swmm_2d_rainfall_tags_remove(engine, r.tag.toUtf8().constData());
            if (rc != SWMM_OK)
                return tr("the rainfall row of '%1' (error %2)").arg(r.tag).arg(rc);
        }
        for (const Row &r : rows) {
            const int rc = swmm_2d_rainfall_tags_set(
                engine, r.tag.toUtf8().constData(),
                swmm_gage_index(engine, r.gage.toUtf8().constData()), r.factor);
            if (rc != SWMM_OK)
                return tr("the rainfall row of '%1' (error %2)").arg(r.tag).arg(rc);
        }
        return QString();
    };
    const QString error = replace(m_loaded, m_rows);
    if (!error.isEmpty())
        replace(m_rows, m_loaded);
    return error;
}

int Rainfall2DTagModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_rows.size());
}

int Rainfall2DTagModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant Rainfall2DTagModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_rows.size())
        return {};
    const Row &r = m_rows[index.row()];
    if (role == ChoicesRole)
        return index.column() == TagColumn    ? QVariant(m_meshTags)
               : index.column() == GageColumn ? QVariant(m_gages)
                                              : QVariant();
    if (role != Qt::DisplayRole && role != Qt::EditRole)
        return {};
    switch (index.column()) {
    case TagColumn: return r.tag;
    case GageColumn: return r.gage;
    default: return QLocale::c().toString(r.factor, 'g', QLocale::FloatingPointShortest);
    }
}

bool Rainfall2DTagModel::setData(const QModelIndex &index, const QVariant &value, int role)
{
    if (role != Qt::EditRole || !index.isValid() || index.row() >= m_rows.size())
        return false;
    Row &r = m_rows[index.row()];
    const QString text = value.toString().trimmed();
    if (index.column() == TagColumn) {
        r.tag = text;
    } else if (index.column() == GageColumn) {
        r.gage = text;
    } else {
        bool ok = false;
        const double factor = value.typeId() == QMetaType::Double ? value.toDouble(&ok)
                                                                  : QLocale::c().toDouble(text, &ok);
        if (!ok)
            return false;
        r.factor = factor;
    }
    emit dataChanged(index, index);
    return true;
}

Qt::ItemFlags Rainfall2DTagModel::flags(const QModelIndex &index) const
{
    return index.isValid() ? Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsEditable
                           : Qt::NoItemFlags;
}

QVariant Rainfall2DTagModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return QAbstractTableModel::headerData(section, orientation, role);
    switch (section) {
    case TagColumn: return tr("Region tag");
    case GageColumn: return tr("Rain gage");
    case FactorColumn: return tr("Factor");
    default: return {};
    }
}

Rainfall2DTagDialog::Rainfall2DTagDialog(Rainfall2DTagModel *model, QWidget *parent)
    : QDialog(parent), m_model(model), m_before(model->rows()), m_view(new QTableView(this))
{
    setObjectName(QStringLiteral("Rainfall2DTagDialog"));
    setWindowTitle(tr("Rainfall by Region"));
    resize(480, 340);
    auto *layout = new QVBoxLayout(this);
    auto *hint = new QLabel(tr("Cells with a listed region tag take that gage's rainfall times the "
                               "factor. All other cells follow the rainfall mode."),
                            this);
    hint->setWordWrap(true);
    theme::applyHintRole(hint);
    layout->addWidget(hint);

    m_view->setObjectName(QStringLiteral("rainfall2DTagsTable"));
    m_view->setModel(model);
    m_view->setItemDelegate(new Mesh2DChoiceDelegate(m_view));
    m_view->setAccessibleName(tr("Rainfall by region"));
    m_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_view->verticalHeader()->setVisible(false);
    m_view->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    TableClipboard::install(m_view);
    layout->addWidget(m_view, 1);

    auto *buttons = new QHBoxLayout;
    auto *add = new QPushButton(tr("Add"), this);
    add->setObjectName(QStringLiteral("rainfall2DTagsAdd"));
    add->setAutoDefault(false);
    add->setEnabled(!model->gages().isEmpty());
    if (model->gages().isEmpty())
        add->setToolTip(tr("Add a rain gage to the model first."));
    auto *remove = new QPushButton(tr("Remove"), this);
    remove->setObjectName(QStringLiteral("rainfall2DTagsRemove"));
    remove->setAutoDefault(false);
    connect(add, &QPushButton::clicked, this, [this] {
        m_model->addRow();
        m_view->setCurrentIndex(m_model->index(m_model->rowCount() - 1, 0));
    });
    connect(remove, &QPushButton::clicked, this,
            [this] { m_model->removeRowAt(m_view->currentIndex().row()); });
    buttons->addWidget(add);
    buttons->addWidget(remove);
    buttons->addStretch();
    layout->addLayout(buttons);

    auto *box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(box, &QDialogButtonBox::accepted, this, &Rainfall2DTagDialog::accept);
    connect(box, &QDialogButtonBox::rejected, this, &Rainfall2DTagDialog::reject);
    layout->addWidget(box);
}

void Rainfall2DTagDialog::accept()
{
    const QString problem = m_model->validateCommit();
    if (!problem.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), problem);
        return;
    }
    QDialog::accept();
}

void Rainfall2DTagDialog::reject()
{
    m_model->setRows(m_before);
    QDialog::reject();
}

} // namespace openswmmvis::ui
