/**
 * @file      rainfall2dtags.h
 * @brief     Staged [2D_RAINFALL] rows (rain gage and factor per region tag) and their editor,
 *            for the Simulation Options 2D page (engine issue 411).
 * @details   The model follows the protocol of ArdConduitDispersionModel: load, edit,
 *            validateCommit, commit, acceptChanges. ChoicesRole feeds Mesh2DChoiceDelegate.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_UI_DIALOGS_SIMOPTIONS_RAINFALL2DTAGS_H
#define OPENSWMMVIS_UI_DIALOGS_SIMOPTIONS_RAINFALL2DTAGS_H

#include <QAbstractTableModel>
#include <QDialog>
#include <QList>
#include <QString>
#include <QStringList>

#include <openswmm/engine/openswmm_engine.h>

class QTableView;

namespace openswmmvis::ui
{

/*! Staged [2D_RAINFALL] rows. */
class Rainfall2DTagModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    /*! One tag's rain gage, and the dimensionless factor on its rainfall. */
    struct Row {
        QString tag;
        QString gage;
        double factor = 1.0;
        bool operator==(const Row &) const = default;
    };
    enum Column { TagColumn, GageColumn, FactorColumn, ColumnCount };
    static constexpr int ChoicesRole = Qt::UserRole + 1;

    /**
     * @brief Create an empty staged table.
     * @param[in] parent Optional QObject owner.
     */
    explicit Rainfall2DTagModel(QObject *parent = nullptr);

    /** @brief Read the engine's rows, gages and mesh tags; the result is clean (not dirty).
     *  @param[in] engine Borrowed engine; null clears the table. */
    void load(SWMM_Engine engine);

    [[nodiscard]] const QList<Row> &rows() const { return m_rows; }
    [[nodiscard]] bool isDirty() const { return m_rows != m_loaded; }
    [[nodiscard]] QStringList gages() const { return m_gages; }
    /** @return Region tags on the mesh cells. */
    [[nodiscard]] QStringList meshTags() const { return m_meshTags; }
    /** @return Tags of the staged rows that are on no mesh cell; the run stops on these. */
    [[nodiscard]] QStringList unusedTags() const;

    /** @brief Append a row for the first mesh tag without one, with the first gage. */
    void addRow();
    /** @brief Replace the staged rows; the clean state is unchanged. */
    void setRows(const QList<Row> &rows);
    /** @brief Remove one staged row; out of range does nothing. */
    void removeRowAt(int row);

    /** @brief Check the staged rows before applying them. Clean rows pass.
     *  @return Empty when they can be applied, otherwise the first problem, naming its row. */
    [[nodiscard]] QString validateCommit() const;
    /** @brief Replace the engine's rows with the staged rows (nothing when clean).
     *  @return Empty on success, otherwise the refusal; the loaded rows are then put back. */
    QString commit(SWMM_Engine engine);
    /** @brief Mark the staged rows as applied (the new clean state). */
    void acceptChanges() { m_loaded = m_rows; }

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    bool setData(const QModelIndex &index, const QVariant &value, int role) override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

private:
    QList<Row> m_rows;
    QList<Row> m_loaded;
    QStringList m_gages;
    QStringList m_meshTags;
};

/*! Table editor of a Rainfall2DTagModel. OK keeps the edits staged in the model (the options page
 *  applies them); Cancel puts back the rows it opened with. */
class Rainfall2DTagDialog : public QDialog
{
    Q_OBJECT

public:
    /**
     * @brief Edit @p model.
     * @param[in] model Borrowed staged rows; must outlive the dialog.
     * @param[in] parent Optional owner.
     */
    explicit Rainfall2DTagDialog(Rainfall2DTagModel *model, QWidget *parent = nullptr);

    void accept() override;
    void reject() override;

private:
    Rainfall2DTagModel *m_model;
    QList<Rainfall2DTagModel::Row> m_before;
    QTableView *m_view;
};

} // namespace openswmmvis::ui

#endif // OPENSWMMVIS_UI_DIALOGS_SIMOPTIONS_RAINFALL2DTAGS_H
