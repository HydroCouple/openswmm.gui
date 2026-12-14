/**
 * @file      sectionvertextablemodel.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Issue #15 — QAbstractTableModel over one SectionGeometryProvider.
 *
 * One row per vertex. Columns: X, Y, Bulge, Arc radius and Segment length of the element leaving
 * the vertex (the last row's element closes the boundary). Arc radius is empty for a straight
 * segment and editable: typing one sets the bulge. Segment length is read-only.
 *
 * With an undo stack set, each edit is pushed as one command; without one, edits go straight to
 * the provider (as TransectStationTableModel does). The provider's mutationRejected() says why an
 * edit was refused. Moving a vertex also changes the previous row's derived columns, so that row
 * is refreshed too.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_UI_MODELS_SECTIONVERTEXTABLEMODEL_H
#define OPENSWMMVIS_UI_MODELS_SECTIONVERTEXTABLEMODEL_H

#include <QAbstractTableModel>
#include <QPointer>

class QUndoCommand;
class QUndoStack;

namespace openswmmvis::sectiongeometry
{
class SectionGeometryProvider;
}

namespace openswmmvis::ui
{

class SectionVertexTableModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    enum Column { X = 0, Y, Bulge, ArcRadius, SegmentLength, ColumnCount };

    explicit SectionVertexTableModel(QObject *parent = nullptr);
    ~SectionVertexTableModel() override;

    /** @brief Show \p p (borrowed; null shows nothing). Resets the model. */
    void setProvider(openswmmvis::sectiongeometry::SectionGeometryProvider *p);
    openswmmvis::sectiongeometry::SectionGeometryProvider *provider() const noexcept;
    /** @brief Push edits on \p stack (borrowed; null edits the provider directly). */
    void setUndoStack(QUndoStack *stack);
    /** @brief Unit text for the length headers, e.g. "(m)"; empty for none. */
    void setUnitsSuffix(const QString &suffix);
    QString unitsSuffix() const noexcept { return m_unitsSuffix; }

    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation,
                        int role = Qt::DisplayRole) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    bool setData(const QModelIndex &index, const QVariant &value, int role = Qt::EditRole) override;

private:
    void onVerticesChanged_(int first, int count);
    void onVerticesInserted_(int at, int count);
    void onVerticesRemoved_(int at, int count);
    /*! Refresh the derived columns of the row before \p row (the element ending at \p row). */
    void refreshPreviousRow_(int row);
    /*! Push \p cmd; true when the stack kept it (the provider accepted the edit). */
    bool push_(QUndoCommand *cmd);

    QPointer<openswmmvis::sectiongeometry::SectionGeometryProvider> m_provider;
    QPointer<QUndoStack> m_undo;
    QString m_unitsSuffix;
};

} // namespace openswmmvis::ui

#endif // OPENSWMMVIS_UI_MODELS_SECTIONVERTEXTABLEMODEL_H
