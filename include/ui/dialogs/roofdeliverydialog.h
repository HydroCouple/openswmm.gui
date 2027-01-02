/**
 * @file      roofdeliverydialog.h
 * @brief     Deliver subcatchments' runoff to 2D mesh cells: automatically, to the cells around each
 *            building, or for one subcatchment to chosen cells. Shows where each roof's runoff would
 *            land, or why it cannot, before anything changes. Apply is one undo step.
 *
 * Modeless, so cells can be picked on the map while it is open. It writes through the attribute
 * table's checked edit, like every other outlet editor.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_UI_DIALOGS_ROOFDELIVERYDIALOG_H
#define OPENSWMMVIS_UI_DIALOGS_ROOFDELIVERYDIALOG_H

#include "layers/roofdelivery.h"

#include <QDialog>
#include <QPointer>

class QLabel;
class QPushButton;
class QRadioButton;
class QTableWidget;
class SelectionManager;
class SWMM2DMeshLayer;
class SWMMModelLayer;

namespace openswmmvis::ui
{

class RoofDeliveryDialog : public QDialog
{
    Q_OBJECT
public:
    /*! @param names     The subcatchments to set.
     *  @param mesh      The model's mesh; null leaves nothing to apply, with the reason shown.
     *  @param selection The project's selection, for picking and showing cells; may be null. */
    RoofDeliveryDialog(SWMMModelLayer *model, SWMM2DMeshLayer *mesh, SelectionManager *selection,
                       const QStringList &names, QWidget *parent = nullptr);

    /*! Choose the cells of a single subcatchment, shared equally. */
    void setChosenCells(const QVector<int> &cells);
    /*! The chosen cells and shares as typed. */
    [[nodiscard]] QVector<QPair<int, double>> chosenCells() const;
    /*! Names of the subcatchments Apply would change. */
    [[nodiscard]] QStringList readyNames() const;
    /*! Write the outlets as one undo step. */
    bool apply(QString *error);

private:
    void refresh();
    void fillCells(const QVector<QPair<int, double>> &rows);
    void setShares(const QVector<double> &weights);
    void selectOnMap(bool zoom);

    QPointer<SWMMModelLayer> m_model;
    QPointer<SWMM2DMeshLayer> m_mesh;
    QPointer<SelectionManager> m_selection;
    QStringList m_names;
    QStringList m_problems; ///< Per name: why it cannot be applied, or empty.
    QVector<roof::Receiving> m_automatic;
    QString m_lengthUnit;
    bool m_filling = false;

    QTableWidget *m_roofs = nullptr;
    QRadioButton *m_auto = nullptr;
    QRadioButton *m_chosen = nullptr;
    QWidget *m_cellPanel = nullptr;
    QTableWidget *m_cells = nullptr;
    QLabel *m_total = nullptr;
    QLabel *m_summary = nullptr;
    QPushButton *m_pick = nullptr;
    QPushButton *m_apply = nullptr;
};

} // namespace openswmmvis::ui

#endif // OPENSWMMVIS_UI_DIALOGS_ROOFDELIVERYDIALOG_H
