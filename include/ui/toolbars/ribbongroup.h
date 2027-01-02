#ifndef RIBBONGROUP_H
#define RIBBONGROUP_H

/**
 * @file      ribbongroup.h
 * @brief     UI redesign iteration 2 (R2) — one captioned ribbon group: a content row of action
 *            buttons (or embedded widgets) over a small centered caption, closed off by a thin
 *            separator line, ArcGIS-Pro style.
 *
 * UI redesign iteration 2 (R2) — one captioned ribbon group: a content
 * row of action buttons (or embedded widgets) over a small centered
 * caption, closed off by a thin separator line, ArcGIS-Pro style. Lives
 * INSIDE the existing per-tab QToolBars via QToolBar::addWidget, so the
 * tabbed controller, saveState and the overflow chevron keep working.
 *
 * Two display modes (see RibbonMode; interface modernization V3, no
 * icon-only state): Full (every command labeled — text under 26 px icons on
 * large faces, 18 px icons beside the label in stack rows) and Collapsed
 * (folded into one large face showing the group icon, the caption and a
 * chevron, whose menu lists every command). Groups hosting member widgets
 * (combos, sliders…), single-command groups and groups whose fold priority
 * is Never stay open, so the solver treats them as rigid.
 *
 * Styling is palette roles only (caption = QPalette::Mid, the hint
 * token; separator = QPalette::Dark, the border token) — theme-live
 * with zero stylesheets.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <QHash>
#include <QIcon>
#include <QList>
#include <QSet>
#include <QString>
#include <QWidget>

#include "ribbonlayoutsolver.h"

class QAction;
class QBoxLayout;
class QFrame;
class QHBoxLayout;
class QLabel;
class QToolButton;

namespace openswmmvis::ui
{

class RibbonSplitButton;

/// Fixed height of the ribbon content + caption row (design spec: a 72 px
/// content row for a 26 px icon over TWO wrapped label lines, plus the group
/// caption — see the kShortLabels '\n' wrapping in swmmvisactions.cpp).
inline constexpr int kRibbonRowHeight = 96;
/// Icon edge on a large face (and on the folded group face).
inline constexpr int kRibbonIconFull = 26;
/// Narrowest large face, so short labels ("New", "Open") keep an even pitch.
inline constexpr int kRibbonFaceMinWidth = 50;
/// Icon edge of a stacked (small icon + label) row.
inline constexpr int kRibbonIconStack = 18;
/// Fixed height of one stacked row; two rows, 4 px apart, fill the content row.
inline constexpr int kRibbonStackRowHeight = 34;
/// Most rows one stack column holds.
inline constexpr int kRibbonStackRows = 2;

class RibbonGroup : public QWidget
{
    Q_OBJECT

public:
    /**
     * @param[in] caption Immutable copied visible caption, also sanitized to ASCII alphanumeric
     *   objectName suffix.
     * @param[in] parent Optional QWidget owner, caller owns parentless group until hosted.
     * @brief Build fixed 96 logical-pixel caption/content/separator group and hidden owned
     *   collapsed menu button.
     * @note GUI-thread only. Action pointers are borrowed, buttons/layout/menu widget children
     *   owned. Palette roles supply theme colors; no engine/model binding. Full mode initially,
     *   fixed horizontal size until positive-stretch widget added.
     */
    explicit RibbonGroup(const QString &caption, QWidget *parent = nullptr);
    /** @brief Disconnect action callbacks before QWidget destroys group-owned action children. */
    ~RibbonGroup() override;

    /**
     * @return Copied original caption, including mnemonic markers; no later setter.
     */
    QString caption() const { return mCaption; }

    /*! Add one action button. \a shortLabel overrides the button-face
     *  text (stored as the action's iconText — Qt's native short-label
     *  channel, so menus keep the full text) when the menu text is too
     *  long for a ribbon face.
     * @param[in] action Required borrowed QAction; must stay live while group/menu/buttons use it.
     * @param[in] shortLabel Nonempty overrides action iconText globally (affects other action
     *   presentations); empty retains.
     * @return Borrowed newly group-owned button bound to action.
     * @note Adds action to ordered collapsed menu/list and seeds collapsed icon from first nonnull
     *   icon; invalidates width cache and reapplies current visual mode. Does not trigger action,
     *   transfer QAction ownership or deduplicate repeated registration.
     */
    QToolButton *addAction(QAction *action, const QString &shortLabel = QString());

    /*! Add a last-used split button for a family of related actions
     *  (persisted per \a familyId — see RibbonSplitButton).
     * @param[in] familyId Settings identity passed to new split button; unique family IDs expected.
     * @param[in] members Borrowed nonnull live actions; empty list permitted but creates unbound
     *   face. Null members unsafe in group icon access.
     * @return Borrowed group-owned split button. All members are also added directly to group
     *   collapsed menu/list in supplied order.
     * @note Creates settings-restored face, invalidates widths/reapplies mode. Actions remain
     *   externally owned; toggles/triggers can later persist face selection.
     */
    RibbonSplitButton *addFamily(const QString &familyId, const QList<QAction *> &members);

    /*! Add one column of up to two small icon + label rows (an ArcGIS-style
     *  stack). Every row is its own button bound to its action, so checked
     *  state, shortcuts, tooltips and tool sync behave exactly like a large
     *  face; it is not a dropdown.
     * @param[in] actions Borrowed live actions, one to kRibbonStackRows; extra entries are
     *   ignored. The face text is the action's iconText, so callers keep it on one line.
     * @param[in] into Optional layout of a widget the caller hosts in this group (addWidget,
     *   addLabeledWidget): the rows go there, side by side for a horizontal layout, instead of
     *   into a new column — for example a row of commands under a picker.
     * @return Borrowed row buttons in order, each with the dynamic property ribbonStackRow=true.
     *   Without @p into the column widget is named "ribbonStackColumn". Actions join the
     *   collapsed menu in order.
     * @note Full mode shows 18 px icons beside labels; Collapsed folds the column into the group
     *   popup like any other face.
     */
    QList<QToolButton *> addStack(const QList<QAction *> &actions, QBoxLayout *into = nullptr);

    /*! Adopt a member widget under a small hint-colored label, the pair centered in the content
     *  row (design spec: a single picker sits under a small hint label). Marks the group
     *  non-collapsible like addWidget.
     * @param[in] hint Copied label text, without a trailing colon.
     * @param[in] widget Live widget adopted with the label into one group-owned container.
     * @return Borrowed label.
     */
    QLabel *addLabeledWidget(const QString &hint, QWidget *widget);

    /*! Adopt a member widget (combo, slider…). Marks the group
     *  non-collapsible.
     * @param[in] widget Live widget adopted into group content layout/Qt parent ownership.
     * @param[in] stretch Layout stretch; positive makes group horizontally expanding, zero
     *   preserves fixed policy.
     * @note Permanently marks noncollapsible, clears width cache. Does not reapply current mode or
     *   explicitly updateGeometry here. The group watches the widget: when a child of it changes
     *   size hint (a combo sizing to a file name) the group calls refreshWidth itself; callers
     *   still call refreshWidth for changes deeper down. Existing collapsed mode can persist
     *   visually until later setMode/apply call. No signal.
     */
    void addWidget(QWidget *widget, int stretch = 0);

    /*! The button hosting \a action (plain button or split-button face/
     *  member) — for attaching menus, for example the Plot-Profile dropdown.
     * @param[in] action Borrowed identity to locate; null not specially rejected.
     * @return First matching default-action or split-family button, else null. Borrowed pointer; no
     *   ownership or trigger. Null can match unbound split face, so caller normally supplies
     *   nonnull action.
     */
    QToolButton *buttonForAction(const QAction *action) const;

    /*! Where this group stands in the fold order (owner decision D3): First folds before Early,
     *  Early before Normal; Never keeps the group open at any width.
     * @param[in] priority Stored fold priority; the default is Normal.
     * @note Reported through groupWidths(); a group already folded opens again when the priority
     *   becomes Never. No relayout of the host bar is requested.
     */
    void setFoldPriority(RibbonFoldPriority priority);

    /*! Lets a group that hosts widgets fold anyway, to a face that lists only its actions (Terrain
     *  › 3D Display: its spin box and slider are also in the 3D view's terrain popover). Call it
     *  after the widgets are added: addWidget marks the group rigid again.
     * @note Clears the width cache. Folding still needs two or more actions and a priority other
     *   than Never. No relayout of the host bar is requested.
     */
    void foldToActions();

    /*! The icon of the folded face. Unset, the folded face shows its first command's icon; set,
     *  it shows this one whatever its commands' icons become (Home's folded Import group draws
     *  the import glyph, as in the design mock).
     * @param[in] icon Folded-face icon; a null icon brings back the first command's icon.
     */
    void setGroupIcon(const QIcon &icon);

    /**
     * @param[in] mode Requested Full/Collapsed mode; invalid enum not rejected.
     * @note Collapsed coerced to Full for groups that cannot fold (widget hosts, <= 1 actions,
     *   fold priority Never). Equality after normalization no-op; otherwise stores/applies visual
     *   mode and invalidates layout hints. No modeChanged signal/settings writes.
     */
    void setMode(RibbonMode mode);
    /**
     * @return Stored normalized mode, distinct from temporary mode used during width measurement.
     */
    RibbonMode mode() const { return mMode; }

    /*! Measured row width under \a m (cached until the group's contents
     *  or font change; groups that cannot fold report one width for every
     *  mode).
     * @param[in] m Requested display mode; a group that cannot fold measures Full.
     * @return Cached measured logical-pixel width, including child minimum widths,
     *   captions/margins/separator/spacing.
     * @note Const API temporarily changes child visibility/button styles through applyMode to
     *   measure hints, then restores stored mode and fills mutable cache; GUI-thread only, not a
     *   pure/thread-safe getter. Hidden child widgets still counted. Width invalidated on
     *   content/font/style helpers and on size-hint changes inside hosted widgets, not every
     *   external QAction/icon change; caller refreshWidth when necessary.
     */
    int widthForMode(RibbonMode m) const;

    /*! Both widths, collapsibility and fold priority, ready for the solver.
     * @return Full/Collapsed measured widths, collapsible=true only for an action-only group with
     *   > 1 registered actions whose fold priority is not Never, and the fold priority. Getter
     *   performs temporary visual-mode measurement/cache writes; no ownership transfer.
     */
    RibbonGroupWidths groupWidths() const;

    /*! Drop the cached widths and announce the new hint — call after a
     *  hosted widget's contents change size contextually (for example the mesh
     *  editing clusters showing/hiding with the selection).
     * @note Clear width cache and call updateGeometry so host can resolve contextual size changes.
     *   No immediate solve, mode change or action trigger; hidden Qt widget geometry notification
     *   may need host explicit layout.
     */
    void refreshWidth()
    {
        invalidateWidthCache();
        updateGeometry();
    }

    /**
     * @return Internal no-widget flag; can be true for a singleton or Never group even though
     *   groupWidths/setMode keep those open. No effective-mode query.
     */
    bool isCollapsible() const { return mCollapsible; }

    /*! Actions surfaced in the collapsed popup (creation order).
     * @return Copied registration-order borrowed action list, including all family
     *   members/duplicates. Caller does not own actions through this copy; no deletion guards.
     */
    QList<QAction *> groupActions() const { return mActions; }

    /*! Authoritative hints from the direct child measurement
     *  (widthForMode) instead of the nested-layout totals: the cache
     *  chain between the buttons and this widget breaks when a host
     *  toolbar hides the group (hidden widgets can't push
     *  updateGeometry), which would leave the host judging the group by
     *  a stale mode's width forever.
     * @return Current measured mode width and 96 logical-pixel height. Calls widthForMode and can
     *   mutate child modes/caches temporarily.
     */
    QSize sizeHint() const override;
    /**
     * @return Same as sizeHint; compactor controls width through modes rather than arbitrary
     *   shrink. GUI-thread measurement side effects apply.
     */
    QSize minimumSizeHint() const override;

protected:
    /**
     * @param[in] event Required borrowed Qt event.
     * @note FontChange/StyleChange clears width cache, then QWidget base receives every event. Does
     *   not itself solve ribbon or persist style.
     */
    void changeEvent(QEvent *event) override;
    /**
     * @param[in] watched A widget hosted through addWidget.
     * @param[in] event Required borrowed Qt event.
     * @return false: the event continues to the widget.
     * @note A LayoutRequest (a child's size hint changed) calls refreshWidth, so the host bar
     *   measures the group again.
     */
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    /** @brief Track a hosted action's icon/text changes without taking QAction ownership.
     * @param[in] action Required borrowed command, registered once per group. */
    void watchActionPresentation(QAction *action);
    /** @brief Show the group icon, else mirror the first available action icon, and refresh
     *  measured/button presentation. */
    void refreshActionPresentation();
    /**
     * @param[in] mode Temporary/requested visual mode, does not itself assign mMode.
     * @brief Toggle content/collapsed face, set button icons/text styles and invalidate complete
     *   layout chain/updateGeometry.
     * @note Large faces show text under the 26 px icon, stack rows text beside the 18 px icon;
     *   an iconless action shows its text only. No QWidget host ownership, action trigger or
     *   width-cache clear here; widthForMode uses this transiently.
     */
    void applyMode(RibbonMode mode);
    /** @return Whether the group may fold: action-only, more than one command, priority not
     *   Never. */
    bool canFold() const;
    /**
     * @brief Clear measured widths only; no geometry notification, widget mutation or scheduling.
     *   Caller performs needed updateGeometry/apply/solve.
     */
    void invalidateWidthCache() { mWidthCache.clear(); }
    /**
     * @return New group-owned auto-raise text-under-icon 26 pixel button at least
     *   kRibbonFaceMinWidth wide, not yet in content layout or action lists. Borrowed return; no
     *   QAction assigned.
     */
    QToolButton *makeButton();

    QString mCaption;
    RibbonMode mMode = RibbonMode::Full;
    RibbonFoldPriority mFoldPriority = RibbonFoldPriority::Normal;
    QIcon mGroupIcon; ///< folded-face icon set by setGroupIcon(); null = first command's
    bool mCollapsible = true;
    QWidget *mContent = nullptr;
    QHBoxLayout *mContentLayout = nullptr;
    QLabel *mCaptionLabel = nullptr;
    QFrame *mSeparator = nullptr;
    QToolButton *mCollapsedButton = nullptr;
    QList<QAction *> mActions;
    QSet<QAction *> mWatchedActions; ///< Commands with active presentation/lifetime observations.
    QList<QToolButton *> mButtons;
    QSet<QToolButton *> mStackButtons; ///< Rows of stack columns (small icon + label).
    QHash<QWidget *, QList<QToolButton *>> mStackColumns; ///< Column -> its rows, for measuring.
    mutable QHash<int, int> mWidthCache;
};

} // namespace openswmmvis::ui

#endif // RIBBONGROUP_H
