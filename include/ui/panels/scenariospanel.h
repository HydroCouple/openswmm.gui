/**
 * @file      scenariospanel.h
 * @brief     The Scenarios dock: scenario cards and the revision graph of the active project.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * A view of a ScenarioService's models (HydroCouple/openswmm.gui#20, design screen 01). The cards
 * show each scenario's head and latest run; the graph shows revisions newest first, one lane per
 * scenario, with run badges, milestones and the working copy. Clicking a run badge opens the run
 * menu. The panel asks for every action through a signal; the window carries it out.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef SCENARIOSPANEL_H
#define SCENARIOSPANEL_H

#include <QHash>
#include <QPointer>
#include <QVector>
#include <QWidget>

class QComboBox;
class QLabel;
class QListView;
class QMenu;
class QPushButton;
class QStackedWidget;
class QToolButton;

namespace openswmmvis::history
{
class ScenarioService;
}

namespace openswmmvis::ui
{

/// One stroke of the revision graph inside a row: the half above the node, the half below it,
/// or the whole row for an edge passing by.
struct GraphSegment {
    enum Part { Top, Bottom, Through };
    Part part = Through;
    int fromLane = 0; ///< Lane at the row's top edge (Top, Through) or at the node (Bottom).
    int toLane = 0;   ///< Lane at the node (Top) or at the row's bottom edge (Bottom, Through).
    int colorLane = 0;
};

/// The strokes of every shown row of @p rows: each row's lane and its parents' rows. An edge
/// runs down its child's lane to its first parent and down the parent's lane to the others.
/// Rows not in @p shown are skipped, with their edges.
QHash<int, QVector<GraphSegment>> graphSegments(const QVector<int> &lanes,
                                                const QVector<QList<int>> &parents,
                                                const QVector<int> &shown);

class ScenariosPanel : public QWidget
{
    Q_OBJECT

public:
    explicit ScenariosPanel(QWidget *parent = nullptr);
    ~ScenariosPanel() override;

    /// Show @p service's project, or nothing for nullptr.
    void setService(history::ScenarioService *service);
    history::ScenarioService *service() const { return mService; }

    QListView *scenarioView() const { return mScenarioView; }
    QListView *revisionView() const { return mRevisionView; }
    QComboBox *revisionFilter() const { return mFilter; }

    /// The menu of a scenario's card; the caller owns it.
    QMenu *createScenarioMenu(const QString &scenario, QWidget *parent);
    /// The menu of a run badge; the caller owns it.
    QMenu *createRunMenu(const QString &runId, QWidget *parent);
    /// Show only the revisions of @p scenario; empty shows every scenario.
    void setRevisionFilter(const QString &scenario);

signals:
    void newScenarioRequested();
    void commitRequested();
    void switchRequested(const QString &scenario);
    void renameRequested(const QString &scenario);
    void deleteRequested(const QString &scenario);
    /// Make @p scenario follow @p source, or none when it is empty.
    void followRequested(const QString &scenario, const QString &source);
    /// Review… on a scenario that did not follow @p source.
    void reviewFollowRequested(const QString &scenario, const QString &source);
    void plotResultsRequested(const QString &runId);
    void compareWithCurrentRunRequested(const QString &runId);
    void newScenarioFromRunRequested(const QString &runId);
    void controlActionsRequested(const QString &runId);
    /// Open the 2D results @p runId keeps in @p file on the map.
    void show2DResultsRequested(const QString &runId, const QString &file);
    void saveAsGeoPackageRequested();

private:
    void onStateChanged();
    void applyFilter();
    void showRunMenu(const QString &runId, const QPoint &globalPos);

    QPointer<history::ScenarioService> mService;
    QStackedWidget *mPages = nullptr;
    QLabel *mUnavailable = nullptr;
    QPushButton *mSaveAs = nullptr;
    QToolButton *mNew = nullptr;
    QListView *mScenarioView = nullptr;
    QComboBox *mFilter = nullptr;
    QListView *mRevisionView = nullptr;
    QLabel *mEmpty = nullptr;
    class RevisionDelegate *mRevisionDelegate = nullptr;
    QString mFilterScenario;
};

} // namespace openswmmvis::ui

#endif // SCENARIOSPANEL_H
