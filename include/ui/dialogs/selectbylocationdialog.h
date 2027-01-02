/**
 * @file      selectbylocationdialog.h
 * @brief     The Select by Location dialog: choose objects of some layers by their spatial
 *            relation to the features of another.
 *
 * Modeless and reusable: Run applies the query to the project's SelectionManager with the
 * chosen mode and the dialog stays open for the next one. The target and source lists follow
 * the map's layers. The geometry work is SelectByLocationEngine's; this is the view.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_UI_DIALOGS_SELECTBYLOCATIONDIALOG_H
#define OPENSWMMVIS_UI_DIALOGS_SELECTBYLOCATIONDIALOG_H

#include "selection/selectbylocation.h"

#include <QDialog>
#include <QFutureWatcher>
#include <QPointer>

#include <atomic>
#include <memory>
#include "map/imapsurface.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QListWidget;
class QProgressBar;
class QPushButton;
class SelectionManager;
class SWMMModelLayer;

namespace openswmmvis::ui
{

class SelectByLocationDialog : public QDialog
{
    Q_OBJECT

public:
    using Query = selection::SelectByLocationQuery;
    using Result = selection::SelectByLocationResult;

    /*!
     * @param canvas The project's map; its layers fill the lists. Held by QPointer.
     * @param selection The project's selection bus the result goes to. Held by QPointer.
     * @param model The project's model layer, or null; it adds the 1D kinds. Held by QPointer.
     */
    SelectByLocationDialog(IMapSurface *canvas, SelectionManager *selection, SWMMModelLayer *model,
                           QWidget *parent = nullptr);
    ~SelectByLocationDialog() override;

    /*! @brief Rebuild the target list and the source combo from the map's layers, keeping the
     *  checks and choice that still apply. */
    void refreshLayers();
    /*! @return The query the controls describe. */
    [[nodiscard]] Query query() const;
    [[nodiscard]] bool isRunning() const;

public slots:
    /*! @brief Run the query and put its result on the selection bus. */
    void run();

protected:
    void showEvent(QShowEvent *event) override;
    void reject() override;

private:
    void buildUi();
    void updateControls();
    void updateSelectedCount();
    void onRunFinished();

    MapSurfacePointer m_canvas;
    QPointer<SelectionManager> m_selection;
    QPointer<SWMMModelLayer> m_model;

    QListWidget *m_targets = nullptr;
    QComboBox *m_predicate = nullptr;
    QWidget *m_distanceRow = nullptr;
    QDoubleSpinBox *m_distance = nullptr;
    QLabel *m_distanceUnit = nullptr;
    QComboBox *m_source = nullptr;
    QWidget *m_sourceKindsRow = nullptr;
    QCheckBox *m_srcNodes = nullptr;
    QCheckBox *m_srcLinks = nullptr;
    QCheckBox *m_srcSubcatchments = nullptr;
    QCheckBox *m_srcGages = nullptr;
    QCheckBox *m_selectedOnly = nullptr;
    QComboBox *m_mode = nullptr;
    QPushButton *m_runBtn = nullptr;
    QPushButton *m_closeBtn = nullptr;
    QProgressBar *m_progress = nullptr;
    QLabel *m_status = nullptr;

    QFutureWatcher<Result> *m_watcher = nullptr;
    std::shared_ptr<std::atomic<bool>> m_cancel;
};

} // namespace openswmmvis::ui

#endif // OPENSWMMVIS_UI_DIALOGS_SELECTBYLOCATIONDIALOG_H
