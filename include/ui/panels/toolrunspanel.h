/**
 * @file toolrunspanel.h
 * @brief Shared run history as cards, and a tool's latest run as Results and Messages tabs.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include <QHash>
#include <QPointer>
#include <QUuid>
#include <QWidget>

class QMainWindow;
class QComboBox;
class QLabel;
class QTimer;
class QVBoxLayout;
class QShowEvent;
class QHideEvent;
namespace openswmmvis
{
class ToolRunStore;
class ToolRunCard;
/** @brief MVC projection of the window history. Without a tool, every run is a card ("toolRunCard",
 *  property runId), newest first, under tool and model filters; cards are kept by run ID and
 *  updated in place. With a tool, the tool's latest run is shown as Results and Messages tabs. */
class ToolRunsPanel final : public QWidget
{
    Q_OBJECT
public:
    /** @brief Bind copied session history.
     * @param[in] store Window-owned model.
     * @param[in] pluginId Optional owner filter; the tool and model filters show only without it.
     * @param[in] toolId Optional local tool, paired with pluginId: show only its latest run.
     * @param[in] parent Widget owner. */
    ToolRunsPanel(ToolRunStore *store, const QString &pluginId = {},
                  const QString &toolId = {}, QWidget *parent = nullptr);
protected:
    /** @brief Resume elapsed display while a shown run is active.
     * @param[in] event Native widget exposure. */
    void showEvent(QShowEvent *event) override;
    /** @brief Pause display-only timing while hidden.
     * @param[in] event Native widget concealment. */
    void hideEvent(QHideEvent *event) override;
private:
    void refresh();
    void tick();
    void updateTimer();
    QPointer<ToolRunStore> mStore;
    QString mPluginId;
    QString mToolId;
    QComboBox *mToolFilter = nullptr;
    QComboBox *mProjectFilter = nullptr;
    QVBoxLayout *mCards = nullptr; ///< History: the cards' column, newest first.
    QLabel *mEmpty = nullptr;      ///< History: shown when no run passes the filters.
    QHash<QUuid, ToolRunCard *> mCardsById;
    ToolRunCard *mLatest = nullptr; ///< Tool view: the tool's latest run.
    QTimer *mElapsedTimer =
        nullptr; ///< Updates running cards' elapsed time once a second while visible.
};
/** @brief Create a projection of the unique main-window history.
 * @param[in] window Store owner.
 * @param[in] pluginId Optional owner filter.
 * @param[in] toolId Optional tool: show its latest run.
 * @param[in] parent Widget owner.
 * @return New host-owned widget. */
QWidget *createToolRunsPanel(QMainWindow *window, const QString &pluginId = {},
                            const QString &toolId = {}, QWidget *parent = nullptr);
}
