#ifndef WELCOMEPAGE_H
#define WELCOMEPAGE_H

/**
 * @file      welcomepage.h
 * @brief     The Welcome tab's page (interface modernization V6, design spec section 5).
 *
 * A view: it shows what it is given — the recent files, the discovered examples, the Learn
 * links and the start-up preference — and reports what the user asked for through signals.
 * `SWMMVis` stays the controller: it feeds the page from `mRecentFiles` and
 * `project::examples::discoverExamples` and connects the signals to its existing handlers
 * (`onNewProject`, `onOpenProject`, `onClearRecentFiles`, `openExampleCopy`).
 *
 * Layout: a content column at most 1240 wide with 36 / 40 padding; a header with the
 * application mark, the heading "Open-Source Stormwater Management Model", a subtitle and the
 * start-up check box; then two columns (2 : 3). Left: two action cards (New Project filled with
 * the accent, Open outlined) and recent files as 44 px rows in one outlined card with a quiet
 * Clear button. Right: the Learn links on top (so a long recent list does not push them down),
 * then the examples under collapsible category headers, each an outlined card. Colors are read
 * from the theme tokens when painted, so the page follows the Appearance switch without a hook.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "project/examplesseeder.h"

#include <QList>
#include <QStringList>
#include <QUrl>
#include <QVector>
#include <QWidget>

class QCheckBox;
class QVBoxLayout;

namespace openswmmvis::ui
{

class WelcomePage : public QWidget
{
    Q_OBJECT

public:
    /*! One Learn link: the text shown and the address it opens. */
    struct Link {
        QString text;
        QUrl url;
    };

    /*! Build the page with empty lists; the owner fills it with the setters.
     * @param[in] parent Owning widget, normally the Welcome tab's `welcomeWidget`. */
    explicit WelcomePage(QWidget *parent = nullptr);

    /*! Show the start-up preference without reporting it back.
     * @param[in] on Whether the Welcome tab opens at start-up. */
    void setShowOnStartup(bool on);

    /*! Replace the recent-file rows; the Clear button is enabled only when there are rows.
     * @param[in] paths Absolute paths, most recent first. A row shows the file name, its folder
     *   and the file's modification date (blank when the file is missing). */
    void setRecentFiles(const QStringList &paths);

    /*! Replace the example cards. Examples are grouped by category under collapsible headers:
     *  the uncategorized group ("Getting Started") leads and starts open, named categories follow
     *  alphabetically and start closed; within a group, the given order is kept.
     * @param[in] examples Discovered examples. */
    void setExamples(const QVector<openswmmvis::project::examples::ExampleInfo> &examples);

    /*! Replace the Learn links.
     * @param[in] links Text and address of each link, in display order. */
    void setLearnLinks(const QList<Link> &links);

signals:
    /*! The New Project card was activated. */
    void newProjectRequested();
    /*! The Open card was activated. */
    void openRequested();
    /*! A recent-file row was activated. @param path The row's absolute path. */
    void recentFileRequested(const QString &path);
    /*! Clear Recent Files was activated. */
    void clearRecentFilesRequested();
    /*! An example card was activated. @param info The example the card shows. */
    void exampleRequested(const openswmmvis::project::examples::ExampleInfo &info);
    /*! A Learn link was activated. @param url The link's address. */
    void linkRequested(const QUrl &url);
    /*! The user changed the start-up check box. @param on Its new state. */
    void showOnStartupToggled(bool on);

private:
    QCheckBox *mShowOnStartup = nullptr;
    QWidget *mRecentCard = nullptr;
    QVBoxLayout *mRecentRows = nullptr;
    QWidget *mClearRecent = nullptr;
    QVBoxLayout *mExamples = nullptr;
    QWidget *mLinks = nullptr;
};

} // namespace openswmmvis::ui

#endif // WELCOMEPAGE_H
