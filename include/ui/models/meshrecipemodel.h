#ifndef OPENSWMMVIS_MESHRECIPEMODEL_H
#define OPENSWMMVIS_MESHRECIPEMODEL_H

#include "feature/featureroles.h"

#include <QAbstractTableModel>
#include <QJsonArray>
#include <QStyledItemDelegate>
#include <QVector>

/**
 * @brief The layers that shape a mesh: one row per vector layer, plus the SWMM subcatchments,
 * saying what each is used as, a size zone's largest cell and whether a 3D layer's Z is read.
 *
 * Views of the same rows: the mesh dialog's layers table, the saved mesh options
 * (toJson()/applyJson()) and MeshGenerationDialog::collectInputs(), which reads them on the GUI
 * thread. Sizes are kept in metres and shown in the display unit set by setDisplayUnit().
 * (MESH_SIZE_ZONES_RIVER_QUADS_AND_DIALOG_REDESIGN_PLAN_2026-12-20 section E, phase 4.)
 */
class MeshRecipeModel : public QAbstractTableModel
{
    Q_OBJECT
public:
    enum class Geometry { Unknown, Point, Line, Polygon };
    /// What a row is used as. Region is the earlier region layer: tags, a size from each
    /// feature's h, and quads in four-sided polygons. Building cuts its polygons out of the mesh.
    enum class Use { NotUsed, MeshArea, SizeZone, Region, BreakLine, River, FixedPoint, Building };
    enum Column { LayerColumn, UseColumn, SizeColumn, ZColumn, ColumnCount };
    static constexpr int UseRole = Qt::UserRole + 1;     ///< int(Use) of the row.
    static constexpr int ChoicesRole = Qt::UserRole + 2; ///< QVariantList of int(Use) offered.
    static constexpr int UnitRole = Qt::UserRole + 3;    ///< Display unit label (Size column).
    /// Source id of the SWMM subcatchments row.
    static const QString kSubcatchments;

    struct Row {
        QString sourceId; ///< Layer id, or kSubcatchments.
        QString label;    ///< Shown in the Layer column.
        Geometry geometry = Geometry::Unknown;
        bool is3D = false;
        FeatureLayerRole role = FeatureLayerRole::General;
        Use use = Use::NotUsed;
        double sizeM = 0; ///< Size zone's largest cell (m); 0 reads each feature's max_size.
        bool useZ = false;
    };

    explicit MeshRecipeModel(QObject *parent = nullptr);

    /** @brief The uses @p row may take, Not used first. */
    static QVector<Use> choices(const Row &row);
    static QString useLabel(Use use);
    /** @brief Token stored in the mesh options; useFromToken() maps unknown text to NotUsed. */
    static QString useToken(Use use);
    static Use useFromToken(const QString &token);

    /** @brief Replace every row (a model reset). */
    void setRows(const QVector<Row> &rows);
    const QVector<Row> &rows() const { return m_rows; }
    /** @brief Index of the row for @p sourceId, or -1. */
    int rowOf(const QString &sourceId) const;
    /** @brief Set a row's use; only one row can be the mesh area, so a second one clears the
     * first. Returns false for a use the row does not offer. */
    bool setUse(int row, Use use);
    /** @brief Set a size zone's largest cell in metres (0 = from each feature). */
    bool setSizeM(int row, double sizeM);
    /** @brief Read the layer's Z (3D layers only). */
    bool setUseZ(int row, bool useZ);
    /** @brief Unit the Size column shows: @p unitsPerMetre display units per metre. */
    void setDisplayUnit(double unitsPerMetre, const QString &label);

    /** @brief Every row Not used, no sizes, no Z. */
    void clearUses();
    /** @brief A new recipe: each layer's feature role chooses its use (first domain layer is
     * the mesh area). */
    void applyRoleDefaults();
    /** @brief Rows that are used, or read Z: [{source, use, maxSizeM?, useZ?}]. */
    QJsonArray toJson() const;
    /** @brief Restore toJson() output; rows it does not list are Not used. */
    void applyJson(const QJsonArray &rows);

    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    bool setData(const QModelIndex &index, const QVariant &value, int role = Qt::EditRole) override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    QVariant headerData(int section, Qt::Orientation orientation,
                        int role = Qt::DisplayRole) const override;

private:
    void rowChanged(int row);

    QVector<Row> m_rows;
    double m_unitsPerMetre = 1.0;
    QString m_unitLabel = QStringLiteral("m");
};

/**
 * @brief Editors for the layers table: a list of the row's uses, and a size box whose zero
 * reads "from max_size".
 */
class MeshRecipeDelegate : public QStyledItemDelegate
{
    Q_OBJECT
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &option,
                          const QModelIndex &index) const override;
    void setEditorData(QWidget *editor, const QModelIndex &index) const override;
    void setModelData(QWidget *editor, QAbstractItemModel *model,
                      const QModelIndex &index) const override;
};

#endif
