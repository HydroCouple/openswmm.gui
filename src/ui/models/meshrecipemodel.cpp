#include "ui/models/meshrecipemodel.h"

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QJsonObject>

#include <cmath>

const QString MeshRecipeModel::kSubcatchments = QStringLiteral("subcatchments");

MeshRecipeModel::MeshRecipeModel(QObject *parent) : QAbstractTableModel(parent) {}

QVector<MeshRecipeModel::Use> MeshRecipeModel::choices(const Row &row)
{
    if (row.sourceId == kSubcatchments)
        return {Use::NotUsed, Use::MeshArea};
    switch (row.geometry) {
    case Geometry::Polygon:
        return {Use::NotUsed, Use::MeshArea, Use::SizeZone, Use::Region, Use::Building};
    case Geometry::Line:
        return {Use::NotUsed, Use::BreakLine, Use::River};
    case Geometry::Point:
        return {Use::NotUsed, Use::FixedPoint};
    case Geometry::Unknown:
        break;
    }
    // A layer whose geometry type is not declared is offered everywhere, as the earlier
    // pickers did.
    return {Use::NotUsed,   Use::MeshArea, Use::SizeZone,  Use::Region,
            Use::BreakLine, Use::River,    Use::FixedPoint, Use::Building};
}

QString MeshRecipeModel::useLabel(Use use)
{
    switch (use) {
    case Use::NotUsed:
        return tr("Not used");
    case Use::MeshArea:
        return tr("Mesh area");
    case Use::SizeZone:
        return tr("Size zone");
    case Use::Region:
        return tr("Region");
    case Use::BreakLine:
        return tr("Break line");
    case Use::River:
        return tr("River or channel");
    case Use::FixedPoint:
        return tr("Fixed point");
    case Use::Building:
        return tr("Building (hole)");
    }
    return {};
}

QString MeshRecipeModel::useToken(Use use)
{
    switch (use) {
    case Use::NotUsed:
        return QStringLiteral("none");
    case Use::MeshArea:
        return QStringLiteral("mesh_area");
    case Use::SizeZone:
        return QStringLiteral("size_zone");
    case Use::Region:
        return QStringLiteral("region");
    case Use::BreakLine:
        return QStringLiteral("break_line");
    case Use::River:
        return QStringLiteral("river");
    case Use::FixedPoint:
        return QStringLiteral("fixed_point");
    case Use::Building:
        return QStringLiteral("building");
    }
    return {};
}

MeshRecipeModel::Use MeshRecipeModel::useFromToken(const QString &token)
{
    for (Use use : {Use::MeshArea, Use::SizeZone, Use::Region, Use::BreakLine, Use::River,
                    Use::FixedPoint, Use::Building})
        if (useToken(use) == token)
            return use;
    return Use::NotUsed;
}

void MeshRecipeModel::setRows(const QVector<Row> &rows)
{
    beginResetModel();
    m_rows = rows;
    endResetModel();
}

int MeshRecipeModel::rowOf(const QString &sourceId) const
{
    for (int i = 0; i < m_rows.size(); ++i)
        if (m_rows[i].sourceId == sourceId)
            return i;
    return -1;
}

void MeshRecipeModel::rowChanged(int row)
{
    emit dataChanged(index(row, 0), index(row, ColumnCount - 1));
}

bool MeshRecipeModel::setUse(int row, Use use)
{
    if (row < 0 || row >= m_rows.size() || !choices(m_rows[row]).contains(use))
        return false;
    if (m_rows[row].use == use)
        return true;
    if (use == Use::MeshArea)
        for (int i = 0; i < m_rows.size(); ++i)
            if (i != row && m_rows[i].use == Use::MeshArea) {
                m_rows[i].use = Use::NotUsed;
                rowChanged(i);
            }
    m_rows[row].use = use;
    rowChanged(row);
    return true;
}

bool MeshRecipeModel::setSizeM(int row, double sizeM)
{
    if (row < 0 || row >= m_rows.size() || !std::isfinite(sizeM) || sizeM < 0)
        return false;
    m_rows[row].sizeM = sizeM;
    rowChanged(row);
    return true;
}

bool MeshRecipeModel::setUseZ(int row, bool useZ)
{
    if (row < 0 || row >= m_rows.size() || (useZ && !m_rows[row].is3D))
        return false;
    m_rows[row].useZ = useZ;
    rowChanged(row);
    return true;
}

void MeshRecipeModel::setDisplayUnit(double unitsPerMetre, const QString &label)
{
    m_unitsPerMetre = unitsPerMetre;
    m_unitLabel = label;
    if (!m_rows.isEmpty())
        emit dataChanged(index(0, SizeColumn), index(m_rows.size() - 1, SizeColumn));
}

void MeshRecipeModel::clearUses()
{
    for (Row &row : m_rows) {
        row.use = Use::NotUsed;
        row.sizeM = 0;
        row.useZ = false;
    }
    if (!m_rows.isEmpty())
        emit dataChanged(index(0, 0), index(m_rows.size() - 1, ColumnCount - 1));
}

void MeshRecipeModel::applyRoleDefaults()
{
    clearUses();
    bool haveArea = false;
    for (int i = 0; i < m_rows.size(); ++i) {
        const Row &row = m_rows[i];
        Use use = Use::NotUsed;
        switch (row.role) {
        case FeatureLayerRole::DomainBoundary:
            use = haveArea ? Use::NotUsed : Use::MeshArea;
            break;
        case FeatureLayerRole::Region:
            use = Use::Region;
            break;
        case FeatureLayerRole::SizeZone:
            use = Use::SizeZone;
            break;
        case FeatureLayerRole::Breakline:
            use = row.geometry == Geometry::Point ? Use::FixedPoint : Use::BreakLine;
            break;
        case FeatureLayerRole::Corridor:
            use = Use::River;
            break;
        default:
            break;
        }
        if (use != Use::NotUsed && setUse(i, use))
            haveArea |= use == Use::MeshArea;
    }
}

QJsonArray MeshRecipeModel::toJson() const
{
    QJsonArray out;
    for (const Row &row : m_rows) {
        if (row.use == Use::NotUsed && !row.useZ)
            continue;
        QJsonObject o{{QStringLiteral("source"), row.sourceId},
                      {QStringLiteral("use"), useToken(row.use)}};
        if (row.use == Use::SizeZone && row.sizeM > 0)
            o[QStringLiteral("maxSizeM")] = row.sizeM;
        if (row.useZ)
            o[QStringLiteral("useZ")] = true;
        out.append(o);
    }
    return out;
}

void MeshRecipeModel::applyJson(const QJsonArray &rows)
{
    clearUses();
    for (const auto &value : rows) {
        const QJsonObject o = value.toObject();
        const int row = rowOf(o.value(QStringLiteral("source")).toString());
        if (row < 0)
            continue; // The layer is no longer in the project.
        setUse(row, useFromToken(o.value(QStringLiteral("use")).toString()));
        setSizeM(row, o.value(QStringLiteral("maxSizeM")).toDouble());
        setUseZ(row, o.value(QStringLiteral("useZ")).toBool());
    }
}

int MeshRecipeModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_rows.size());
}

int MeshRecipeModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant MeshRecipeModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_rows.size())
        return {};
    const Row &row = m_rows[index.row()];
    if (role == UseRole)
        return int(row.use);
    if (role == ChoicesRole) {
        QVariantList list;
        for (Use use : choices(row))
            list.append(int(use));
        return list;
    }
    if (role == UnitRole)
        return m_unitLabel;
    switch (index.column()) {
    case LayerColumn:
        if (role == Qt::DisplayRole)
            return row.label;
        if (role == Qt::ToolTipRole) {
            static const char *const kinds[] = {QT_TR_NOOP("Layer"), QT_TR_NOOP("Point layer"),
                                                QT_TR_NOOP("Line layer"),
                                                QT_TR_NOOP("Polygon layer")};
            QString tip = row.sourceId == kSubcatchments ? tr("SWMM subcatchment polygons")
                                                         : tr(kinds[int(row.geometry)]);
            if (row.role != FeatureLayerRole::General)
                tip += tr(" · role: %1").arg(featureLayerRoleLabel(row.role));
            return tip;
        }
        break;
    case UseColumn:
        if (role == Qt::DisplayRole)
            return useLabel(row.use);
        if (role == Qt::EditRole)
            return int(row.use);
        if (role == Qt::ToolTipRole)
            switch (row.use) {
            case Use::MeshArea:
                return tr("The mesh covers these polygons; their interior rings are left unmeshed.");
            case Use::SizeZone:
                return tr("No cell touching a polygon is larger than its size.");
            case Use::Region:
                return tr("Polygon outlines become cell edges and tag the cells inside; a "
                          "four-sided polygon is filled with aligned quads. Size, cells and tag "
                          "come from each feature's h, cells and tag fields.");
            case Use::BreakLine:
                return tr("Every line becomes a chain of cell edges.");
            case Use::River:
                return tr("Selected lines become rows of quads; set them up below the table.");
            case Use::FixedPoint:
                return tr("Every point becomes a mesh vertex.");
            case Use::Building:
                return tr("The mesh leaves these polygons out, so water flows around them. A "
                          "roof subcatchment drawn in one can deliver its runoff to the cells "
                          "around it.");
            case Use::NotUsed:
                break;
            }
        break;
    case SizeColumn:
        if (row.use == Use::SizeZone) {
            if (role == Qt::DisplayRole)
                return row.sizeM > 0
                           ? QStringLiteral("%1 %2")
                                 .arg(QString::number(row.sizeM * m_unitsPerMetre, 'g', 6),
                                      m_unitLabel)
                           : tr("from max_size");
            if (role == Qt::EditRole)
                return row.sizeM * m_unitsPerMetre;
            if (role == Qt::ToolTipRole)
                return tr("Largest cell size in every polygon of the layer. Leave it at "
                          "\"from max_size\" to read each polygon's max_size field (or h or "
                          "quad_spacing) in map units.");
        } else if (row.use == Use::Region && role == Qt::DisplayRole) {
            return tr("from h");
        }
        break;
    case ZColumn:
        if (row.is3D && role == Qt::CheckStateRole)
            return row.useZ ? Qt::Checked : Qt::Unchecked;
        if (role == Qt::ToolTipRole)
            return row.is3D ? tr("Use each feature's Z as the vertex elevation (taken as-is in "
                                 "mesh vertical units). Features without Z use the terrain.")
                            : QString();
        break;
    default:
        break;
    }
    return {};
}

bool MeshRecipeModel::setData(const QModelIndex &index, const QVariant &value, int role)
{
    if (!index.isValid() || index.row() >= m_rows.size())
        return false;
    switch (index.column()) {
    case UseColumn:
        return role == Qt::EditRole && setUse(index.row(), Use(value.toInt()));
    case SizeColumn:
        return role == Qt::EditRole && m_rows[index.row()].use == Use::SizeZone &&
               m_unitsPerMetre > 0 && setSizeM(index.row(), value.toDouble() / m_unitsPerMetre);
    case ZColumn:
        return role == Qt::CheckStateRole &&
               setUseZ(index.row(), value.toInt() == Qt::Checked);
    default:
        return false;
    }
}

Qt::ItemFlags MeshRecipeModel::flags(const QModelIndex &index) const
{
    if (!index.isValid() || index.row() >= m_rows.size())
        return Qt::NoItemFlags;
    const Row &row = m_rows[index.row()];
    Qt::ItemFlags f = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
    switch (index.column()) {
    case UseColumn:
        if (choices(row).size() > 1)
            f |= Qt::ItemIsEditable;
        break;
    case SizeColumn:
        if (row.use == Use::SizeZone)
            f |= Qt::ItemIsEditable;
        break;
    case ZColumn:
        if (!row.is3D)
            break;
        f |= Qt::ItemIsUserCheckable;
        if (row.use != Use::BreakLine && row.use != Use::FixedPoint)
            f &= ~Qt::ItemIsEnabled; // Kept, but read only for break lines and fixed points.
        break;
    default:
        break;
    }
    return f;
}

QVariant MeshRecipeModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return {};
    switch (section) {
    case LayerColumn:
        return tr("Layer");
    case UseColumn:
        return tr("Use as");
    case SizeColumn:
        return tr("Largest cell");
    case ZColumn:
        return tr("Use Z");
    default:
        return {};
    }
}

QWidget *MeshRecipeDelegate::createEditor(QWidget *parent, const QStyleOptionViewItem &option,
                                          const QModelIndex &index) const
{
    if (index.column() == MeshRecipeModel::UseColumn) {
        auto *combo = new QComboBox(parent);
        for (const QVariant &use : index.data(MeshRecipeModel::ChoicesRole).toList())
            combo->addItem(MeshRecipeModel::useLabel(MeshRecipeModel::Use(use.toInt())), use);
        // A choice applies at once rather than when the editor loses focus.
        connect(combo, &QComboBox::activated, this, [this, combo] {
            auto *self = const_cast<MeshRecipeDelegate *>(this);
            emit self->commitData(combo);
            emit self->closeEditor(combo);
        });
        return combo;
    }
    if (index.column() == MeshRecipeModel::SizeColumn) {
        auto *spin = new QDoubleSpinBox(parent);
        spin->setRange(0, 1e6);
        spin->setDecimals(3);
        spin->setSpecialValueText(tr("from max_size"));
        spin->setSuffix(QLatin1Char(' ') + index.data(MeshRecipeModel::UnitRole).toString());
        return spin;
    }
    return QStyledItemDelegate::createEditor(parent, option, index);
}

void MeshRecipeDelegate::setEditorData(QWidget *editor, const QModelIndex &index) const
{
    if (auto *combo = qobject_cast<QComboBox *>(editor))
        combo->setCurrentIndex(combo->findData(index.data(MeshRecipeModel::UseRole)));
    else if (auto *spin = qobject_cast<QDoubleSpinBox *>(editor))
        spin->setValue(index.data(Qt::EditRole).toDouble());
    else
        QStyledItemDelegate::setEditorData(editor, index);
}

void MeshRecipeDelegate::setModelData(QWidget *editor, QAbstractItemModel *model,
                                      const QModelIndex &index) const
{
    if (auto *combo = qobject_cast<QComboBox *>(editor))
        model->setData(index, combo->currentData(), Qt::EditRole);
    else if (auto *spin = qobject_cast<QDoubleSpinBox *>(editor))
        model->setData(index, spin->value(), Qt::EditRole);
    else
        QStyledItemDelegate::setModelData(editor, model, index);
}
