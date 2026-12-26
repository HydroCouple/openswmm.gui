/**
 * @file      ribbongroup.cpp
 * @brief     UI redesign iteration 2 (R2) — one captioned ribbon group: a content row of action
 *            buttons (or embedded widgets) over a small centered caption, closed off by a thin
 *            separator line, ArcGIS-Pro style.
 *
 * UI redesign iteration 2 (R2) — captioned ribbon group implementation.
 * See ribbongroup.h for the design contract.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/toolbars/ribbongroup.h"

#include <QAction>
#include <QEvent>
#include <QFontMetricsF>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QStyleOptionToolButton>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtMath>

#include <utility>

#include "ui/toolbars/ribbonsplitbutton.h"
#include <QRegularExpression>

namespace openswmmvis::ui
{

namespace
{

/// Face label sizes of the design spec, relative to its 12.5 base: large faces 11.5, stack rows
/// 12, picker hint labels 11, group captions 10.5.
constexpr qreal kFaceFontScale = 11.5 / 12.5;
constexpr qreal kStackFontScale = 12.0 / 12.5;
constexpr qreal kHintFontScale = 11.0 / 12.5;
constexpr qreal kCaptionFontScale = 10.5 / 12.5;

/*! @return @p base scaled by @p factor (point size), the face fonts of the design spec. */
QFont scaledFont(QFont base, qreal factor)
{
    base.setPointSizeF(base.pointSizeF() * factor);
    return base;
}

/*! One stacked row. The style's tool-button margins (about 10 px a side on
 *  macOS) suit a lone button; a stack row has the 8 px side padding of the
 *  design spec (the application style sheet gives it the same box), and the
 *  saving is what keeps labels visible at common window widths. Contents
 *  are laid out exactly as QToolButton paints them: icon, 4 px, then the
 *  label. Qt centers the icon in those 4 px, which leaves 2 px before the
 *  label; an en space before the label brings it about 8 px off the icon
 *  (the spec's 7 px gap). */
class StackButton final : public QToolButton
{
public:
    explicit StackButton(QWidget *parent) : QToolButton(parent) {}

    QSize sizeHint() const override
    {
        const QSize base = QToolButton::sizeHint();
        if (toolButtonStyle() == Qt::ToolButtonIconOnly || text().isEmpty())
            return base;
        constexpr int kPad = 8;
        QStyleOptionToolButton option;
        initStyleOption(&option);
        const int label = fontMetrics().horizontalAdvance(option.text);
        const int icon =
            toolButtonStyle() == Qt::ToolButtonTextOnly ? 0 : iconSize().width() + 4;
        return QSize(qMin(base.width(), icon + label + 2 * kPad), base.height());
    }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void initStyleOption(QStyleOptionToolButton *option) const override
    {
        QToolButton::initStyleOption(option);
        if (option->toolButtonStyle == Qt::ToolButtonTextBesideIcon && !option->text.isEmpty())
            option->text.prepend(QChar(0x2002)); // en space
    }
};

/*! A large face (design spec, Large face). It fills the 72 px content row,
 *  so icons line up along the row, and it is as wide as its widest label
 *  line plus its 6 px sides, at least kRibbonFaceMinWidth (QToolButton's
 *  own hint adds two spaces and 3 px to the label). Qt centers the label in
 *  the space under the icon, so a one-line label would sit lower than the
 *  first line of a two-line one: a one-line label is laid out as the first
 *  of two lines instead, and the second line holds the menu chevron. Base
 *  is QToolButton, or RibbonSplitButton for a family face. */
template <class Base> class FaceButton final : public Base
{
public:
    template <class... Args>
    explicit FaceButton(Args &&...args) : Base(std::forward<Args>(args)...)
    {
        this->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    }

    QSize sizeHint() const override
    {
        if (this->toolButtonStyle() != Qt::ToolButtonTextUnderIcon)
            return Base::sizeHint();
        this->ensurePolished();
        QStyleOptionToolButton option;
        initStyleOption(&option);
        constexpr int kSides = 6; // padding and border, each side
        // Whole pixels at or above the laid-out width: Qt elides a label line wider than its rect.
        int label = 0;
        const QFontMetricsF metrics(this->font());
        for (const QString &line : this->text().split(QLatin1Char('\n')))
            label = qMax(label, qCeil(metrics.horizontalAdvance(line)));
        const int content = qMax(label, option.iconSize.width());
        // QToolButton measures text(); the height is that of the two lines laid out.
        const int lines = this->fontMetrics().size(Qt::TextShowMnemonic, option.text).height();
        const QSize box = this->style()->sizeFromContents(
            QStyle::CT_ToolButton, &option, QSize(content, option.iconSize.height() + 4 + lines),
            this);
        return QSize(qMax(content + 2 * kSides, kRibbonFaceMinWidth), box.height());
    }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void initStyleOption(QStyleOptionToolButton *option) const override
    {
        Base::initStyleOption(option);
        if (option->toolButtonStyle == Qt::ToolButtonTextUnderIcon &&
            !option->text.contains(QLatin1Char('\n')))
            option->text += QStringLiteral("\n ");
    }
};

} // namespace

RibbonGroup::RibbonGroup(const QString &caption, QWidget *parent)
    : QWidget(parent), mCaption(caption)
{
    // Name the group after its caption ("Display" -> "ribbonGroupDisplay").
    // Every group is otherwise anonymous and indistinguishable by class, so
    // nothing can address one: the user manual's figures need to grab the
    // Display and Performance groups specifically.
    QString slug = caption;
    slug.remove(QLatin1Char('&'));
    slug.remove(QRegularExpression(QStringLiteral("[^A-Za-z0-9]")));
    if (!slug.isEmpty())
        setObjectName(QStringLiteral("ribbonGroup") + slug);

    setFixedHeight(kRibbonRowHeight);
    const QFont baseFont = font();
    // Fixed horizontal policy: the host QToolBar's layout hands leftover
    // row width equally to every item that can grow, which inflated all
    // groups to a uniform pitch and drifted the icons apart. A group is
    // exactly as wide as its measured mode width — leftover space
    // collects in the bar's trailing spacer instead. addWidget() flips
    // this to Expanding when a stretch child (the timeline slider)
    // should absorb the slack.
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);

    // Design spec, Ribbon row: the group body has 6 / 7 / 4 padding (top / sides / bottom) and a
    // 1 px border along its trailing edge, which runs the full row height.
    auto *outer = new QHBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    auto *body = new QHBoxLayout;
    body->setContentsMargins(7, 6, 7, 4);
    body->setSpacing(0);
    outer->addLayout(body, 1);

    mContent = new QWidget(this);
    auto *column = new QVBoxLayout(mContent);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);

    auto *row = new QWidget(mContent);
    mContentLayout = new QHBoxLayout(row);
    mContentLayout->setContentsMargins(0, 0, 0, 0);
    mContentLayout->setSpacing(2);
    column->addWidget(row, 1);

    // Folded face: one large face titled by the caption (group icon above,
    // chevron below) whose menu carries the group's actions, each with its
    // icon and text. It takes the place of the faces row, over the caption.
    // Hidden until setMode(Collapsed).
    mCollapsedButton = makeButton();
    mCollapsedButton->setParent(mContent);
    mCollapsedButton->setText(caption);
    mCollapsedButton->setPopupMode(QToolButton::InstantPopup);
    mCollapsedButton->setMenu(new QMenu(mCollapsedButton));
    mCollapsedButton->hide();
    column->addWidget(mCollapsedButton, 1, Qt::AlignHCenter);

    mCaptionLabel = new QLabel(caption, mContent);
    mCaptionLabel->setAlignment(Qt::AlignHCenter | Qt::AlignVCenter);
    mCaptionLabel->setForegroundRole(QPalette::Mid); // hint token
    mCaptionLabel->setFont(scaledFont(baseFont, kCaptionFontScale));
    mCaptionLabel->setFixedHeight(14); // caption line height of the spec
    column->addWidget(mCaptionLabel, 0);

    body->addWidget(mContent, 1);

    mSeparator = new QFrame(this);
    mSeparator->setFrameShape(QFrame::VLine);
    mSeparator->setFrameShadow(QFrame::Plain);
    mSeparator->setForegroundRole(QPalette::Dark); // border token
    outer->addWidget(mSeparator, 0);
}

RibbonGroup::~RibbonGroup()
{
    // QObject child destruction follows destruction of the derived member containers.
    // Actions parented to this group must not call those containers during teardown.
    for (auto *action : std::as_const(mWatchedActions))
        disconnect(action, nullptr, this, nullptr);
}

QToolButton *RibbonGroup::makeButton()
{
    auto *button = new FaceButton<QToolButton>(this);
    button->setAutoRaise(true);
    button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    button->setIconSize(QSize(kRibbonIconFull, kRibbonIconFull));
    button->setMinimumWidth(kRibbonFaceMinWidth);
    button->setFont(scaledFont(font(), kFaceFontScale));
    return button;
}

QToolButton *RibbonGroup::addAction(QAction *action, const QString &shortLabel)
{
    if (!shortLabel.isEmpty())
        action->setIconText(shortLabel);

    QToolButton *button = makeButton();
    button->setDefaultAction(action);
    mContentLayout->addWidget(button);

    mActions.append(action);
    watchActionPresentation(action);
    mButtons.append(button);
    mCollapsedButton->menu()->addAction(action);
    if (mCollapsedButton->icon().isNull() && !action->icon().isNull())
        mCollapsedButton->setIcon(action->icon());

    invalidateWidthCache();
    applyMode(mMode);
    return button;
}

RibbonSplitButton *RibbonGroup::addFamily(const QString &familyId, const QList<QAction *> &members)
{
    RibbonSplitButton *button = new FaceButton<RibbonSplitButton>(familyId, members, this);
    button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    button->setIconSize(QSize(kRibbonIconFull, kRibbonIconFull));
    button->setMinimumWidth(kRibbonFaceMinWidth);
    button->setFont(scaledFont(font(), kFaceFontScale));
    mContentLayout->addWidget(button);

    mButtons.append(button);
    for (QAction *member : members) {
        mActions.append(member);
        watchActionPresentation(member);
        mCollapsedButton->menu()->addAction(member);
        if (mCollapsedButton->icon().isNull() && !member->icon().isNull())
            mCollapsedButton->setIcon(member->icon());
    }

    invalidateWidthCache();
    applyMode(mMode);
    return button;
}

QList<QToolButton *> RibbonGroup::addStack(const QList<QAction *> &actions, QBoxLayout *into)
{
    QWidget *column = nullptr;
    QBoxLayout *rows = into;
    if (!rows) {
        column = new QWidget(this);
        column->setObjectName(QStringLiteral("ribbonStackColumn"));
        rows = new QVBoxLayout(column);
        rows->setContentsMargins(0, 0, 0, 0);
        rows->setSpacing(4); // rows 4 px apart (design spec)
    }

    QList<QToolButton *> buttons;
    for (QAction *action : actions.mid(0, kRibbonStackRows)) {
        auto *button = new StackButton(rows->parentWidget());
        button->setProperty("ribbonStackRow", true); // the application style sheet's stack row
        button->setAutoRaise(true);
        button->setDefaultAction(action);
        button->setFixedHeight(kRibbonStackRowHeight);
        button->setIconSize(QSize(kRibbonIconStack, kRibbonIconStack));
        button->setFont(scaledFont(font(), kStackFontScale));
        rows->addWidget(button, 0, Qt::AlignLeft);

        mActions.append(action);
        watchActionPresentation(action);
        mButtons.append(button);
        mStackButtons.insert(button);
        mCollapsedButton->menu()->addAction(action);
        if (mCollapsedButton->icon().isNull() && !action->icon().isNull())
            mCollapsedButton->setIcon(action->icon());
        buttons.append(button);
    }
    if (column) {
        rows->addStretch(1);
        mContentLayout->addWidget(column, 0, Qt::AlignTop);
        mStackColumns.insert(column, buttons);
    }

    invalidateWidthCache();
    applyMode(mMode);
    return buttons;
}

void RibbonGroup::watchActionPresentation(QAction *action)
{
    if (mWatchedActions.contains(action))
        return;
    mWatchedActions.insert(action);
    connect(action, &QAction::changed, this, &RibbonGroup::refreshActionPresentation);
    connect(action, &QObject::destroyed, this, [this, action] {
        mWatchedActions.remove(action);
        mActions.removeAll(action);
        refreshActionPresentation();
    });
}

void RibbonGroup::refreshActionPresentation()
{
    QIcon icon = mGroupIcon;
    for (auto *action : std::as_const(mActions)) {
        if (!icon.isNull())
            break;
        icon = action->icon();
    }
    mCollapsedButton->setIcon(icon);
    invalidateWidthCache();
    setMode(mMode);
    applyMode(mMode);
}

QLabel *RibbonGroup::addLabeledWidget(const QString &hint, QWidget *widget)
{
    auto *box = new QWidget(this);
    auto *column = new QVBoxLayout(box);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(4);
    auto *label = new QLabel(hint, box);
    label->setForegroundRole(QPalette::Mid); // hint token
    label->setFont(scaledFont(font(), kHintFontScale));
    column->addStretch(1);
    column->addWidget(label);
    column->addWidget(widget);
    column->addStretch(1);
    addWidget(box);
    return label;
}

void RibbonGroup::addWidget(QWidget *widget, int stretch)
{
    mContentLayout->addWidget(widget, stretch);
    widget->installEventFilter(this); // re-measure when the widget's contents change size
    mCollapsible = false;
    if (stretch > 0)
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    invalidateWidthCache();
}

QToolButton *RibbonGroup::buttonForAction(const QAction *action) const
{
    for (QToolButton *button : mButtons) {
        if (button->defaultAction() == action)
            return button;
        if (auto *split = qobject_cast<RibbonSplitButton *>(button)) {
            if (split->members().contains(const_cast<QAction *>(action)))
                return button;
        }
    }
    return nullptr;
}

void RibbonGroup::setFoldPriority(RibbonFoldPriority priority)
{
    mFoldPriority = priority;
    if (!canFold())
        setMode(RibbonMode::Full);
}

void RibbonGroup::foldToActions()
{
    mCollapsible = true;
    invalidateWidthCache();
}

void RibbonGroup::setGroupIcon(const QIcon &icon)
{
    mGroupIcon = icon;
    refreshActionPresentation();
}

bool RibbonGroup::canFold() const
{
    return mCollapsible && mActions.size() > 1 && mFoldPriority != RibbonFoldPriority::Never;
}

void RibbonGroup::setMode(RibbonMode mode)
{
    if (!canFold())
        mode = RibbonMode::Full; // widget hosts, single tools and Never groups
                                 // never become a caption dropdown
    if (mMode == mode)
        return;
    mMode = mode;
    applyMode(mode);
}

void RibbonGroup::applyMode(RibbonMode mode)
{
    const bool collapsed = (mode == RibbonMode::Collapsed) && mCollapsible;
    mContentLayout->parentWidget()->setVisible(!collapsed);
    mCollapsedButton->setVisible(collapsed);

    for (QToolButton *button : std::as_const(mButtons)) {
        // Icon-less actions (transitional until every catalog row has an
        // icon) show their text only.
        const QAction *face = button->defaultAction();
        const bool hasIcon = face && !face->icon().isNull();
        if (mStackButtons.contains(button)) {
            button->setToolButtonStyle(hasIcon ? Qt::ToolButtonTextBesideIcon
                                               : Qt::ToolButtonTextOnly);
            continue;
        }
        button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        button->setIconSize(QSize(kRibbonIconFull, kRibbonIconFull));
    }

    // The flips above change this group's size hint, but each nested
    // layout (button row → content column → outer row) caches its own
    // totals and only refreshes on an asynchronous LayoutRequest — and a
    // host QToolBar that has hidden an overflowing group behind its
    // extension chevron would keep judging it by the stale (wide) hint
    // and never re-show it. Invalidate the whole chain synchronously and
    // tell host layouts the hint moved.
    for (auto it = mStackColumns.cbegin(); it != mStackColumns.cend(); ++it)
        if (it.key()->layout())
            it.key()->layout()->invalidate();
    mContentLayout->invalidate();
    if (mContent->layout())
        mContent->layout()->invalidate();
    if (layout())
        layout()->invalidate();
    updateGeometry();
}

int RibbonGroup::widthForMode(RibbonMode m) const
{
    if (!canFold())
        m = RibbonMode::Full; // rigid: one width for every mode

    const int key = static_cast<int>(m);
    const auto it = mWidthCache.constFind(key);
    if (it != mWidthCache.cend())
        return it.value();

    // Measure from the CHILDREN's size hints, not the group's layout
    // hint: buttons refresh their own hints synchronously on style /
    // icon-size changes, while cross-widget layout caches only refresh
    // on the next LayoutRequest delivery — the group hint would serve
    // stale numbers here. mMode is left untouched, so the flip is
    // observable only through the cache being filled.
    auto *self = const_cast<RibbonGroup *>(this);
    self->applyMode(m);

    int width = 0;
    if (m == RibbonMode::Collapsed) {
        width = qMax(qMax(mCollapsedButton->sizeHint().width(), mCollapsedButton->minimumWidth()),
                     mCaptionLabel->sizeHint().width());
    } else {
        int row = 0;
        int items = 0;
        for (int i = 0; i < mContentLayout->count(); ++i) {
            if (QWidget *w = mContentLayout->itemAt(i)->widget()) {
                const auto stack = mStackColumns.constFind(w);
                if (stack != mStackColumns.cend()) {
                    // A column is as wide as its widest row. Read the rows
                    // directly: the column's own layout hint is cached and
                    // lags the style flip applied just above.
                    int widest = 0;
                    for (QToolButton *button : stack.value())
                        if (!button->isHidden())
                            widest = qMax(widest, button->sizeHint().width());
                    row += widest;
                    ++items;
                    continue;
                }
                // A raw sizeHint ignores an explicit setMinimumWidth
                // (combos, the timeline slider), while the inner layout
                // clamps the widget back up to it — under-reporting here
                // once made the analysis combos overlap when starved.
                row += qMax(w->sizeHint().width(), w->minimumWidth());
                ++items;
            }
        }
        if (items > 1)
            row += (items - 1) * mContentLayout->spacing();
        width = qMax(row, mCaptionLabel->sizeHint().width());
    }
    // The body's side padding and the trailing border (see the constructor).
    const QMargins margins = layout()->itemAt(0)->layout()->contentsMargins();
    width += margins.left() + margins.right() + mSeparator->sizeHint().width();

    self->applyMode(mMode);

    mWidthCache.insert(key, width);
    return width;
}

QSize RibbonGroup::sizeHint() const
{
    return QSize(widthForMode(mMode), kRibbonRowHeight);
}

QSize RibbonGroup::minimumSizeHint() const
{
    // The compactor manages width through modes; below the current
    // mode's width there is nothing sensible to shrink to.
    return sizeHint();
}

RibbonGroupWidths RibbonGroup::groupWidths() const
{
    RibbonGroupWidths widths;
    widths.full = widthForMode(RibbonMode::Full);
    widths.collapsed = widthForMode(RibbonMode::Collapsed);
    // A single-action group reports non-collapsible so the solver never
    // folds one lone tool into a caption-titled dropdown; its labeled face
    // is about as narrow as a folded one would be.
    widths.collapsible = canFold();
    widths.fold = mFoldPriority;
    return widths;
}

bool RibbonGroup::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::LayoutRequest)
        refreshWidth();
    return QWidget::eventFilter(watched, event);
}

void RibbonGroup::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange)
        invalidateWidthCache();
    QWidget::changeEvent(event);
}

} // namespace openswmmvis::ui
