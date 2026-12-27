/**
 * @file      scenariocomparebar.cpp
 * @brief     The compare bar above the map and its change overlay.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/panels/scenariocomparebar.h"

#include "history/scenarioservice.h"
#include "map/scenariochangesoverlay.h"
#include "ui/panels/changestyle.h"
#include "ui/theme/thememanager.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QToolButton>
#include <QVBoxLayout>

namespace openswmmvis::ui
{

using history::ChangeKind;
using history::ChangeSetModel;
using history::ScenarioService;

namespace
{

/// "R5 · Alt A": the label, then the scenarios whose head it is, else the message's first line.
QString revisionText(const history::State &state, const history::Revision &r)
{
    const QString label = state.revisionLabel(r.id);
    QString what = r.scenarios.join(QStringLiteral(", "));
    if (what.isEmpty())
        what = r.message.section(QLatin1Char('\n'), 0, 0).trimmed();
    if (what.size() > 40)
        what = what.left(39) + QChar(0x2026);
    return what.isEmpty() ? label : ScenarioCompareBar::tr("%1 · %2").arg(label, what);
}

} // namespace

ScenarioCompareBar::ScenarioCompareBar(QWidget *parent)
    : QWidget(parent), mOverlay(std::make_unique<ScenarioChangesOverlay>())
{
    setObjectName(QStringLiteral("scenarioCompareBar"));
    setAttribute(Qt::WA_StyledBackground);
    auto *rows = new QVBoxLayout(this);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setSpacing(0);
    mRow = new QHBoxLayout;
    mRow->setContentsMargins(12, 6, 8, 6);
    mRow->setSpacing(8);
    rows->addLayout(mRow);
    mSecondRow = new QWidget(this);
    auto *second = new QHBoxLayout(mSecondRow);
    second->setContentsMargins(12, 0, 8, 6);
    second->setSpacing(8);
    mSecondRow->hide();
    rows->addWidget(mSecondRow);

    auto *showing = new QLabel(tr("Showing"), this);
    mShowing = showing;
    mTarget = new QComboBox(this);
    mTarget->setObjectName(QStringLiteral("compareTarget"));
    mTarget->setAccessibleName(tr("Showing"));
    mTarget->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    showing->setBuddy(mTarget);
    auto *against = new QLabel(tr("against"), this);
    mAgainst = against;
    mBase = new QComboBox(this);
    mBase->setObjectName(QStringLiteral("compareBase"));
    mBase->setAccessibleName(tr("Against"));
    mBase->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    against->setBuddy(mBase);

    // How the compare is shown (G15): one map with the changes over it, or two maps, beside each
    // other or as one picture split by a divider (screen 15b).
    mViews = new QWidget(this);
    mViews->setObjectName(QStringLiteral("compareViews"));
    auto *views = new QHBoxLayout(mViews);
    views->setContentsMargins(0, 0, 0, 0);
    views->setSpacing(0);
    auto *viewGroup = new QButtonGroup(mViews);
    for (QToolButton **button : {&mOverlayView, &mSideBySideView, &mSwipeView}) {
        *button = new QToolButton(mViews);
        (*button)->setCheckable(true);
        (*button)->setCursor(Qt::PointingHandCursor);
        viewGroup->addButton(*button);
        views->addWidget(*button);
    }
    mOverlayView->setObjectName(QStringLiteral("compareOverlay"));
    mOverlayView->setText(tr("Overlay"));
    mOverlayView->setToolTip(tr("Draw the changes over the map"));
    mOverlayView->setChecked(true);
    mSideBySideView->setObjectName(QStringLiteral("compareSideBySide"));
    mSideBySideView->setText(tr("Side by side"));
    mSideBySideView->setToolTip(
        tr("Show the working copy beside the revision it is compared with"));
    mSwipeView->setObjectName(QStringLiteral("compareSwipe"));
    mSwipeView->setText(tr("Swipe"));
    mSwipeView->setToolTip(tr("Show the working copy and the revision it is compared with as one "
                              "map, split by a divider you drag"));
    mLink = new QCheckBox(tr("&Link pan, zoom and selection"), this);
    mLink->setObjectName(QStringLiteral("compareLink"));
    mLink->setChecked(true);
    mLink->setToolTip(tr("Pan, zoom and select on both maps at once"));
    mLink->hide();

    mRule = new QFrame(this);
    mRule->setFrameShape(QFrame::VLine);
    mRule->setFixedHeight(22);

    const char *names[history::kChangeKindCount] = {"chipAdded", "chipRemoved", "chipModified",
                                                    "chipMoved"};
    for (int k = 0; k < history::kChangeKindCount; ++k) {
        auto *chip = new QToolButton(this);
        chip->setObjectName(QLatin1String(names[k]));
        chip->setCheckable(true);
        chip->setChecked(true);
        chip->setCursor(Qt::PointingHandCursor);
        chip->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        chip->setIconSize(QSize(8, 8));
        mChips[std::size_t(k)] = chip;
        connect(chip, &QToolButton::toggled, this, [this, k](bool on) {
            if (mService)
                mService->changes()->setKindVisible(ChangeKind(k), on);
            updateChips();
        });
    }
    mGhost = new QCheckBox(tr("&Ghost of base revision"), this);
    mGhost->setObjectName(QStringLiteral("compareGhost"));
    mGhost->setChecked(true);
    mGhost->setToolTip(tr("Show where moved objects were in the base revision"));
    mClose = new QToolButton(this);
    mClose->setObjectName(QStringLiteral("compareClose"));
    mClose->setAutoRaise(true);
    mClose->setText(QStringLiteral("×"));
    mClose->setToolTip(tr("Hide the changes on the map"));
    mClose->setAccessibleName(tr("Hide the changes on the map"));

    connect(mTarget, &QComboBox::currentIndexChanged, this, &ScenarioCompareBar::onComboChanged);
    connect(mBase, &QComboBox::currentIndexChanged, this, &ScenarioCompareBar::onComboChanged);
    connect(mGhost, &QCheckBox::toggled, this, [this](bool on) {
        mOverlay->setGhostVisible(on);
        emit overlayChanged();
    });
    connect(mClose, &QToolButton::clicked, this, &ScenarioCompareBar::closeRequested);
    connect(viewGroup, &QButtonGroup::buttonToggled, this, [this](QAbstractButton *, bool on) {
        if (on)
            onViewChanged();
    });
    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] {
        applyTheme();
        emit overlayChanged();
    });
    mOverlay->setVisible(false);
    applyTheme();
    updateChips();
}

ScenarioCompareBar::~ScenarioCompareBar() = default;

bool ScenarioCompareBar::isSideBySide() const
{
    return mSideBySideView->isChecked();
}

bool ScenarioCompareBar::isSwipe() const
{
    return mSwipeView->isChecked();
}

void ScenarioCompareBar::onViewChanged()
{
    const bool twoMaps = isTwoMaps();
    // On two maps, the left one is the working copy (owner, 2026-12-21): it is what is shown.
    mAgainst->setText(twoMaps ? tr("beside") : tr("against"));
    mBase->setAccessibleName(twoMaps ? tr("Beside") : tr("Against"));
    if (twoMaps && mTarget->currentIndex() != 0)
        mTarget->setCurrentIndex(0);
    mTarget->setEnabled(mTarget->count() > 1 && !twoMaps);
    // Swipe is one picture: its maps always move together (C4-6). The user's choice comes back
    // after it.
    if (isSwipe() && mLink->isEnabled()) {
        mLinkBeforeSwipe = mLink->isChecked();
        mLink->setChecked(true);
        mLink->setEnabled(false);
        mLink->setToolTip(tr("Swipe always pans, zooms and selects on both maps at once"));
    } else if (!isSwipe() && !mLink->isEnabled()) {
        mLink->setEnabled(true);
        mLink->setChecked(mLinkBeforeSwipe);
        mLink->setToolTip(tr("Pan, zoom and select on both maps at once"));
    }
    mWrap = -1;
    placeWrapped();
    emit viewChanged();
}

void ScenarioCompareBar::setService(ScenarioService *service)
{
    if (mService == service)
        return;
    if (mService) {
        disconnect(mService, nullptr, this, nullptr);
        disconnect(mService->changes(), nullptr, this, nullptr);
    }
    mService = service;
    mOverlay->setModel(service ? service->changes() : nullptr);
    if (service) {
        ChangeSetModel *model = service->changes();
        connect(service, &ScenarioService::stateChanged, this, &ScenarioCompareBar::onStateChanged);
        connect(service, &ScenarioService::compareChanged, this,
                &ScenarioCompareBar::onCompareChanged);
        connect(model, &ChangeSetModel::filtersChanged, this,
                &ScenarioCompareBar::onCompareChanged);
        connect(model, &ChangeSetModel::selectedObjectChanged, this, [this] {
            mOverlay->rebuild();
            emit overlayChanged();
        });
        for (int k = 0; k < history::kChangeKindCount; ++k) {
            const QSignalBlocker block(mChips[std::size_t(k)]);
            mChips[std::size_t(k)]->setChecked(model->isKindVisible(ChangeKind(k)));
        }
    }
    onStateChanged();
    onCompareChanged();
}

void ScenarioCompareBar::onStateChanged()
{
    // Refill the choices; keep what the service compares selected.
    mFilling = true;
    mTarget->clear();
    mBase->clear();
    if (mService) {
        const history::State &state = mService->state();
        mTarget->addItem(tr("Working copy"), QString());
        for (const history::Revision &r : state.revisions) {
            mTarget->addItem(revisionText(state, r), r.id);
            mBase->addItem(revisionText(state, r), r.id);
        }
        const QString to = mService->compareTo();
        int target = 0;
        for (const history::Revision &r : state.revisions)
            if (!to.isEmpty() && r.id.startsWith(to))
                target = mTarget->findData(r.id);
        mTarget->setCurrentIndex(qMax(0, target));
        mBase->setCurrentIndex(qMax(0, mBase->findData(mService->compareFromRevision())));
    }
    mTarget->setEnabled(mTarget->count() > 1 && !isTwoMaps());
    mBase->setEnabled(mBase->count() > 0);
    mFilling = false;
}

void ScenarioCompareBar::onComboChanged()
{
    if (mFilling || !mService)
        return;
    const QString to = mTarget->currentData().toString();
    const QString from = mBase->currentData().toString();
    // The working copy against its own base is the service's default: it follows every refresh.
    if (to.isEmpty() && from == mService->state().status.baseRevisionId)
        mService->compare({}, {});
    else
        mService->compare(from, to);
}

void ScenarioCompareBar::onCompareChanged()
{
    mOverlay->rebuild();
    updateChips();
    emit overlayChanged();
}

void ScenarioCompareBar::updateChips()
{
    ChangeSetModel *model = mService ? mService->changes() : nullptr;
    for (int k = 0; k < history::kChangeKindCount; ++k) {
        QToolButton *chip = mChips[std::size_t(k)];
        const ChangeKind kind = ChangeKind(k);
        const int count = model ? model->objectCount(kind) : 0;
        chip->setText(QStringLiteral("%1  %2").arg(history::changeKindName(kind)).arg(count));
        chip->setAccessibleName(tr("%1: %2 objects, %3")
                                    .arg(history::changeKindName(kind))
                                    .arg(count)
                                    .arg(chip->isChecked() ? tr("shown") : tr("hidden")));
        chip->setToolTip(chip->isChecked()
                             ? tr("Hide %1 objects").arg(history::changeKindName(kind).toLower())
                             : tr("Show %1 objects").arg(history::changeKindName(kind).toLower()));
    }
    applyTheme();
    placeWrapped();
}

void ScenarioCompareBar::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    mOverlay->setVisible(true);
    emit overlayChanged();
}

void ScenarioCompareBar::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);
    // Closing the compare ends side by side and swipe; it opens again as an overlay. (Hidden with
    // its window, as on a tab switch, the bar is not hidden itself.)
    if (isHidden() && isTwoMaps())
        mOverlayView->setChecked(true);
    mOverlay->setVisible(false);
    emit overlayChanged();
}

void ScenarioCompareBar::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    placeWrapped();
}

void ScenarioCompareBar::placeWrapped()
{
    // What one row needs: the combos and their labels and the close button, then the chips, then
    // the ghost check.
    const int gap = mRow->spacing();
    const QMargins m = mRow->contentsMargins();
    int fixed = m.left() + m.right() + 6 * gap;
    for (QWidget *w : {static_cast<QWidget *>(mShowing), static_cast<QWidget *>(mTarget),
                       static_cast<QWidget *>(mAgainst), static_cast<QWidget *>(mBase), mViews,
                       static_cast<QWidget *>(mClose)})
        fixed += w->sizeHint().width();
    int chips = mRule->sizeHint().width() + gap;
    for (QToolButton *chip : mChips)
        chips += chip->sizeHint().width() + gap;
    // Overlay shows the ghost check; on two maps, the link check in its place.
    QCheckBox *const trailing = isTwoMaps() ? mLink : mGhost;
    QCheckBox *const other = trailing == mLink ? mGhost : mLink;
    const int ghost = trailing->sizeHint().width() + gap;
    const int wrap = width() >= fixed + chips + ghost ? 0 : width() >= fixed + chips ? 1 : 2;
    if (wrap != mWrap) {
        mWrap = wrap;
        auto *second = static_cast<QHBoxLayout *>(mSecondRow->layout());
        for (QLayout *row : {static_cast<QLayout *>(mRow), static_cast<QLayout *>(second)})
            while (QLayoutItem *item = row->takeAt(0))
                delete item;
        mRow->addWidget(mShowing);
        mRow->addWidget(mTarget);
        mRow->addWidget(mAgainst);
        mRow->addWidget(mBase);
        mRow->addWidget(mViews);
        mRule->setVisible(wrap < 2);
        if (wrap < 2)
            mRow->addWidget(mRule);
        QHBoxLayout *chipRow = wrap == 2 ? second : mRow;
        for (QToolButton *chip : mChips)
            chipRow->addWidget(chip);
        mRow->addStretch(1);
        if (wrap == 0) {
            mRow->addWidget(trailing);
        } else {
            if (wrap == 2)
                second->addStretch(1);
            second->addWidget(trailing);
            if (wrap == 1)
                second->addStretch(1);
        }
        mRow->addWidget(mClose);
        mSecondRow->setVisible(wrap > 0);
        // A widget given to another row's parent is hidden until shown: show it now, so the
        // height counts it and Tab reaches it.
        for (QToolButton *chip : mChips)
            chip->show();
        trailing->show();
        other->hide();
    }
    layout()->activate();
    const int h = layout()->sizeHint().height();
    if (h != height())
        resize(width(), h);
    // While the bar is being shown that resize sends no event: lay the rows out in it now.
    layout()->setGeometry(rect());
}

void ScenarioCompareBar::applyTheme()
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    const QFont small = scaledFont(font(), 12.0 / 13.0);
    QString sheet = QStringLiteral("QWidget#scenarioCompareBar { background: %1; border-bottom: "
                                   "1px solid %2; }")
                        .arg(c.surfaceWindow.name(), c.border.name());
    for (int k = 0; k < history::kChangeKindCount; ++k) {
        const ChangeKindColors kc = changeKindColors(ChangeKind(k));
        const bool on = mChips[std::size_t(k)]->isChecked();
        // Fully rounded: a radius over half the height is ignored, so derive it from the font.
        const int radius = (QFontMetrics(small).height() + 6) / 2;
        sheet += QStringLiteral("QToolButton#%1 { border: 1px solid %2; border-radius: %5px; "
                                "padding: 2px 10px; background: %3; color: %4; }")
                     .arg(mChips[std::size_t(k)]->objectName(), (on ? kc.stroke : c.border).name(),
                          (on ? kc.chip : c.surfaceRaised).name(),
                          (on ? kc.chipText : c.hintText).name(), QString::number(radius));
        mChips[std::size_t(k)]->setFont(small);
        // The dot: the kind's stroke when shown, the control border when hidden.
        QPixmap dot(16, 16);
        dot.setDevicePixelRatio(2.0);
        dot.fill(Qt::transparent);
        QPainter paint(&dot);
        paint.setRenderHint(QPainter::Antialiasing);
        paint.setPen(Qt::NoPen);
        paint.setBrush(on ? kc.stroke : c.controlBorder);
        paint.drawEllipse(QRectF(0, 0, 8, 8));
        paint.end();
        mChips[std::size_t(k)]->setIcon(QIcon(dot));
    }
    // Overlay | Side by side | Swipe: one segmented control, the chosen part filled with the
    // accent.
    sheet += QStringLiteral("QToolButton#compareOverlay, QToolButton#compareSideBySide, "
                            "QToolButton#compareSwipe { border: 1px solid %1; padding: 2px 10px; "
                            "background: %2; color: %3; }"
                            "QToolButton#compareOverlay { border-top-left-radius: 6px; "
                            "border-bottom-left-radius: 6px; }"
                            "QToolButton#compareSideBySide { border-left: none; }"
                            "QToolButton#compareSwipe { border-left: none; "
                            "border-top-right-radius: 6px; border-bottom-right-radius: 6px; }"
                            "QToolButton#compareOverlay:checked, "
                            "QToolButton#compareSideBySide:checked, "
                            "QToolButton#compareSwipe:checked { background: %4; color: %5; "
                            "border-color: %4; font-weight: 600; }")
                 .arg(c.controlBorder.name(), c.surfaceRaised.name(), c.text.name(),
                      c.accent.name(), c.accentText.name());
    for (QToolButton *view : {mOverlayView, mSideBySideView, mSwipeView})
        view->setFont(small);
    setStyleSheet(sheet);
    for (QLabel *label : findChildren<QLabel *>(QString(), Qt::FindDirectChildrenOnly)) {
        label->setFont(small);
        QPalette p = label->palette();
        p.setColor(QPalette::WindowText, c.hintText);
        label->setPalette(p);
    }
    mGhost->setFont(small);
    mLink->setFont(small);
}

} // namespace openswmmvis::ui
