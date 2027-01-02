/**
 * @file      scenariochangespanel.h
 * @brief     The Changes tab (screen 01, G7): the current compare as a table, with exports.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * A view of the project's ChangeSetModel: the change-kind filters of the map's chips hide rows
 * here too, and a row's object is the selected one everywhere (map, details panel, table).
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef SCENARIOCHANGESPANEL_H
#define SCENARIOCHANGESPANEL_H

#include <QPointer>
#include <QWidget>

class QLabel;
class QTableView;
class QToolButton;

namespace openswmmvis::history
{
class ChangeSetModel;
}

namespace openswmmvis::ui
{

class ScenarioChangesPanel : public QWidget
{
    Q_OBJECT

public:
    explicit ScenarioChangesPanel(QWidget *parent = nullptr);

    /// Show @p model (the service's), or nothing for nullptr.
    void setModel(history::ChangeSetModel *model);
    history::ChangeSetModel *model() const { return mModel; }

    QTableView *view() const { return mView; }
    QLabel *rowCountLabel() const { return mRowCount; }
    QToolButton *exportCsvButton() const { return mExportCsv; }
    QToolButton *exportMarkdownButton() const { return mExportMarkdown; }

    /// Write @p model's shown rows to @p path as CSV, or Markdown when @p markdown; false with
    /// @p error when the file cannot be written.
    static bool exportTo(const history::ChangeSetModel &model, const QString &path, bool markdown,
                         QString *error = nullptr);

signals:
    /// A row was chosen: its object is now the selected one.
    void objectActivated(const QString &kind, const QString &id);

private:
    void onRowsChanged();
    void onSelectedObjectChanged();
    void onClicked(int row);
    void exportAs(bool markdown);
    void applyTheme();

    QPointer<history::ChangeSetModel> mModel;
    QTableView *mView = nullptr;
    QLabel *mRowCount = nullptr;
    QToolButton *mExportCsv = nullptr;
    QToolButton *mExportMarkdown = nullptr;
    QString mLastDir;
};

} // namespace openswmmvis::ui

#endif // SCENARIOCHANGESPANEL_H
