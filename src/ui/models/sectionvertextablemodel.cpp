/**
 * @file      sectionvertextablemodel.cpp
 * @brief     One row per boundary vertex of a SectionGeometryProvider.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/models/sectionvertextablemodel.h"

#include "sectiongeometry/sectiongeometryprovider.h"
#include "sectiongeometry/sectiongeometryundocommands.h"

#include <QUndoStack>

#include <cmath>

namespace openswmmvis::ui
{

namespace sg = openswmmvis::sectiongeometry;
using sg::SectionGeometryProvider;

SectionVertexTableModel::SectionVertexTableModel(QObject *parent) : QAbstractTableModel(parent) {}

SectionVertexTableModel::~SectionVertexTableModel() = default;

void SectionVertexTableModel::setProvider(SectionGeometryProvider *p)
{
    if (m_provider.data() == p)
        return;
    beginResetModel();
    if (m_provider)
        m_provider->disconnect(this);
    m_provider = p;
    if (m_provider) {
        connect(m_provider, &SectionGeometryProvider::verticesChanged, this,
                &SectionVertexTableModel::onVerticesChanged_);
        connect(m_provider, &SectionGeometryProvider::verticesInserted, this,
                &SectionVertexTableModel::onVerticesInserted_);
        connect(m_provider, &SectionGeometryProvider::verticesRemoved, this,
                &SectionVertexTableModel::onVerticesRemoved_);
    }
    endResetModel();
}

SectionGeometryProvider *SectionVertexTableModel::provider() const noexcept
{
    return m_provider.data();
}

void SectionVertexTableModel::setUndoStack(QUndoStack *stack)
{
    m_undo = stack;
}

void SectionVertexTableModel::setUnitsSuffix(const QString &suffix)
{
    if (m_unitsSuffix == suffix)
        return;
    m_unitsSuffix = suffix;
    emit headerDataChanged(Qt::Horizontal, 0, ColumnCount - 1);
}

int SectionVertexTableModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() || !m_provider ? 0 : m_provider->vertexCount();
}

int SectionVertexTableModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant SectionVertexTableModel::data(const QModelIndex &index, int role) const
{
    if (!m_provider || !index.isValid())
        return {};
    const int row = index.row(), n = m_provider->vertexCount();
    if (row < 0 || row >= n || index.column() < 0 || index.column() >= ColumnCount)
        return {};
    if (role == Qt::TextAlignmentRole)
        return int(Qt::AlignRight | Qt::AlignVCenter);
    if (role != Qt::DisplayRole && role != Qt::EditRole)
        return {};
    const sg::SectionVertex &a = m_provider->vertexAt(row);
    const sg::SectionVertex &b = m_provider->vertexAt((row + 1) % n);
    switch (index.column()) {
    case X:
        return a.x;
    case Y:
        return a.y;
    case Bulge:
        return a.bulge;
    case ArcRadius: {
        const double r = sg::arcRadius(a, b);
        return std::isfinite(r) ? QVariant(r) : QVariant(); // a straight segment has none
    }
    case SegmentLength:
        return sg::segmentLength(a, b);
    default:
        return {};
    }
}

QVariant SectionVertexTableModel::headerData(int section, Qt::Orientation orientation,
                                             int role) const
{
    if (role != Qt::DisplayRole)
        return {};
    if (orientation == Qt::Vertical)
        return section + 1;
    const QString unit =
        m_unitsSuffix.isEmpty() ? QString() : QStringLiteral(" %1").arg(m_unitsSuffix);
    switch (section) {
    case X:
        return tr("X%1").arg(unit);
    case Y:
        return tr("Y%1").arg(unit);
    case Bulge:
        return tr("Bulge");
    case ArcRadius:
        return tr("Arc radius%1").arg(unit);
    case SegmentLength:
        return tr("Segment length%1").arg(unit);
    default:
        return {};
    }
}

Qt::ItemFlags SectionVertexTableModel::flags(const QModelIndex &index) const
{
    if (!m_provider || !index.isValid())
        return Qt::NoItemFlags;
    const Qt::ItemFlags base = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
    return index.column() == SegmentLength ? base : base | Qt::ItemIsEditable;
}

bool SectionVertexTableModel::setData(const QModelIndex &index, const QVariant &value, int role)
{
    if (!m_provider || !index.isValid() || role != Qt::EditRole)
        return false;
    const int row = index.row();
    if (row < 0 || row >= m_provider->vertexCount())
        return false;
    bool ok = false;
    const double v = value.toDouble(&ok);
    if (!ok)
        return false;
    const sg::SectionVertex cur = m_provider->vertexAt(row);
    SectionGeometryProvider *p = m_provider.data();

    switch (index.column()) {
    case X:
    case Y: {
        const double x = index.column() == X
        ? v : cur.x;
        const double y = index.column() == Y ? v : cur.y;
        if (x == cur.x && y == cur.y)
            return true;
        return m_undo ? push_(new sg::MoveVertexCommand(p, row, cur.x, cur.y, x, y))
                      : p->setVertexAt(row, x, y);
    }
    case Bulge:
        if (v == cur.bulge)
            return true;
        return m_undo ? push_(new sg::SetBulgeCommand(p, row, v)) : p->setBulgeAt(row, v);
    case ArcRadius:
        return m_undo ? push_(new sg::SetArcRadiusCommand(p, row, v)) : p->setArcRadiusAt(row, v);
    default:
        return false;
    }
}

bool SectionVertexTableModel::push_(QUndoCommand *cmd)
{
    const int before = m_undo->index();
    m_undo->push(cmd); // a command the provider refused is obsolete and dropped
    return m_undo->index() > before;
}

void SectionVertexTableModel::refreshPreviousRow_(int row)
{
    const int n = rowCount();
    if (n <= 0)
        return;
    const int prev = (row - 1 + n) % n;
    emit dataChanged(index(prev, ArcRadius), index(prev, SegmentLength),
                     {Qt::DisplayRole, Qt::EditRole});
}

void SectionVertexTableModel::onVerticesChanged_(int first, int count)
{
    if (count <= 0)
        return;
    emit dataChanged(index(first, 0), index(first + count - 1, ColumnCount - 1),
                     {Qt::DisplayRole, Qt::EditRole});
    refreshPreviousRow_(first);
}

void SectionVertexTableModel::onVerticesInserted_(int at, int count)
{
    beginInsertRows({}, at, at + count - 1);
    endInsertRows();
    refreshPreviousRow_(at);
}

void SectionVertexTableModel::onVerticesRemoved_(int at, int count)
{
    beginRemoveRows({}, at, at + count - 1);
    endRemoveRows();
    if (rowCount() > 0)
        refreshPreviousRow_(at % rowCount());
}

} // namespace openswmmvis::ui
