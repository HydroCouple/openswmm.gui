/**
 * @file      playbackstrip.h
 * @brief     The results playback strip under the map (replaces the Animation ribbon tab).
 *
 * One 44 px row in the HydroCouple Composer time-bar style, placed where Composer puts it: in the
 * central area directly under the map, above the bottom panels. 28 px icon buttons that stay
 * muted until hovered, toggles tinted while on, then the timeline and its fields. It shows while
 * the active map has a results layer and the user has not turned it off (View > Playback
 * Controls); that choice is saved. The main window fills it with its own actions and widgets.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_UI_WIDGETS_PLAYBACKSTRIP_H
#define OPENSWMMVIS_UI_WIDGETS_PLAYBACKSTRIP_H

#include <QIcon>
#include <QPointer>
#include <QToolBar>

#include <functional>

class QAction;
class QCheckBox;
class QLabel;
class QToolButton;

namespace openswmmvis::ui
{

class PlaybackStrip : public QToolBar
{
    Q_OBJECT

public:
    static constexpr int kHeight = 44;     ///< The strip's height.
    static constexpr int kButtonSize = 28; ///< Every icon button and toggle is this square.
    static constexpr int kIconSize = 18;   ///< Glyph size inside a button.

    explicit PlaybackStrip(QWidget *parent = nullptr);

    /*!
     * @brief Add an icon button for @p action.
     * @param primary Draw the glyph in the text color rather than muted (Play).
     * @param checkedIcon Shown instead of the action's icon while it is checked (Play shows Pause
     *        while playing); its tooltip then reads @p checkedText.
     */
    QToolButton *addButton(QAction *action, bool primary = false, const QIcon &checkedIcon = {},
                           const QString &checkedText = {});

    /*!
     * @brief Add the one transport button: @p play's face, and @p pauseIcon / @p pauseText while
     * setAdvancing(true). A click runs @p press, which decides between Play and Pause from the
     * controller's state; the button never toggles @p play itself.
     */
    QToolButton *addTransportButton(QAction *play, const QIcon &pauseIcon, const QString &pauseText,
                                    std::function<void()> press);

    /*! @brief Whether frames are advancing (timed playback or a live run being followed): the
     *  transport button then shows Pause. */
    void setAdvancing(bool advancing);

    /*!
     * @brief Add an icon toggle. It is a QCheckBox to code and assistive technology: @p text is its
     * name (read aloud and the tooltip's first line), @p icon what it shows.
     */
    QCheckBox *addToggle(const QString &objectName, const QString &text, const QIcon &icon);

    /*! @brief Add a muted caption, with @p icon before it when given. */
    QLabel *addCaption(const QString &text, const QIcon &icon = {});

    /*! @brief Whether the active map has results to play (set by the main window). */
    bool resultsAvailable() const { return mResultsAvailable; }
    void setResultsAvailable(bool available);

    /*! @brief The user's choice to show the strip when there are results; saved across sessions. */
    bool isWanted() const { return mWanted; }
    void setWanted(bool wanted);

    /*! @brief Re-apply shown = available AND wanted (after QMainWindow::restoreState). */
    void refresh();

signals:
    void wantedChanged(bool wanted);

private:
    void applyTheme();

    bool mResultsAvailable = false;
    bool mWanted = true;
    QPointer<QToolButton> mTransport;
};

} // namespace openswmmvis::ui

#endif // OPENSWMMVIS_UI_WIDGETS_PLAYBACKSTRIP_H
