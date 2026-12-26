/**
 * @file      follownotice.cpp
 * @brief     The Follow Baseline notice over the map (G20, screen 19): who moved and who stayed.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/panels/follownotice.h"

#include "history/updateplanmodel.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"
#include "ui/widgets/overlaychrome.h"

#include <openswmm/engine/openswmm_scenario.h>

#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QToolButton>

namespace openswmmvis::ui
{

using history::Revision;
using history::ScenarioRef;
using history::State;
using history::UpdatePlanModel;
using history::UpdateScenario;

namespace
{

constexpr OverlayGlyph kMoved{"M5 12.5l4.5 4.5L19 7.5", nullptr};
constexpr OverlayGlyph kStayed{"M12 4L21 20H3z M12 10v4.5 M12 17.2v.1", nullptr};

QPixmap glyphPixmap(const OverlayGlyph &glyph, const QColor &color, int size, qreal ratio)
{
    QPixmap pixmap(QSize(size, size) * ratio);
    pixmap.setDevicePixelRatio(ratio);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    paintGlyph(painter, QRectF(0, 0, size, size), glyph, color, color);
    return pixmap;
}

} // namespace

FollowNotice::FollowNotice(QWidget *parent) : QFrame(parent)
{
    setObjectName(QStringLiteral("followNotice"));
    setAccessibleName(tr("Follow notice"));
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(18, 10, 10, 12);
    outer->setSpacing(6);

    auto *head = new QHBoxLayout;
    mTitle = new QLabel(this);
    mTitle->setObjectName(QStringLiteral("followNoticeTitle"));
    mTitle->setTextFormat(Qt::PlainText);
    mTitle->setWordWrap(true);
    QFont bold = font();
    bold.setBold(true);
    mTitle->setFont(bold);
    head->addWidget(mTitle, 1);
    mClose = new QToolButton(this);
    mClose->setObjectName(QStringLiteral("followNoticeClose"));
    mClose->setAutoRaise(true);
    mClose->setText(QStringLiteral("×"));
    mClose->setToolTip(tr("Close"));
    mClose->setAccessibleName(tr("Close the follow notice"));
    connect(mClose, &QToolButton::clicked, this, &QWidget::hide);
    head->addWidget(mClose, 0, Qt::AlignTop);
    outer->addLayout(head);

    mRows = new QGridLayout;
    mRows->setHorizontalSpacing(8);
    mRows->setVerticalSpacing(4);
    mRows->setColumnStretch(2, 1);
    outer->addLayout(mRows);

    auto *buttons = new QHBoxLayout;
    buttons->setSpacing(8);
    mReview = new QPushButton(this);
    mReview->setObjectName(QStringLiteral("followNoticeReview"));
    connect(mReview, &QPushButton::clicked, this,
            [this] { emit reviewRequested(mConflicts, mSource); });
    buttons->addWidget(mReview);
    mUndo = new QPushButton(tr("&Undo update"), this);
    mUndo->setObjectName(QStringLiteral("followNoticeUndo"));
    connect(mUndo, &QPushButton::clicked, this, [this] { emit undoRequested(mBatch, mMoved); });
    buttons->addWidget(mUndo);
    mUndoText = new QLabel(this);
    mUndoText->setObjectName(QStringLiteral("followNoticeUndoText"));
    mUndoText->setTextFormat(Qt::PlainText);
    buttons->addWidget(mUndoText, 1);
    outer->addLayout(buttons);

    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this, &FollowNotice::applyTheme);
    applyTheme();
}

void FollowNotice::setFollow(const UpdatePlanModel &plan,
                             const QHash<QString, QString> &previousHeads)
{
    const State &state = plan.state();
    mSource = plan.source();
    mBatch = plan.report().batch;
    mMoved.clear();
    mConflicts.clear();
    mLines.clear();

    int followers = 0;
    for (const ScenarioRef &ref : state.refs)
        if (ref.follows == mSource)
            ++followers;
    const Revision *head = state.revision(plan.sourceHead());
    const QString change = head && head->kind == QLatin1String("edit")
                               ? tr("%1 %2 committed.").arg(mSource, plan.sourceHeadLabel())
                               : tr("%1 is now at %2.").arg(mSource, plan.sourceHeadLabel());
    mTitle->setText(change + QLatin1Char(' ') +
                    (followers == 1 ? tr("1 scenario follows %1.").arg(mSource)
                                    : tr("%1 scenarios follow %2.").arg(followers).arg(mSource)));

    for (int row = 0; row < plan.report().scenarios.size(); ++row) {
        const UpdateScenario &s = plan.scenario(row);
        const ScenarioRef *ref = state.scenario(s.name);
        const ScenarioRef *onto = ref ? state.scenario(ref->follows) : nullptr;
        if (!onto)
            continue;
        const QString target = state.revisionLabel(onto->revisionId);
        const QString now = state.revisionLabel(ref->revisionId);
        Line line;
        line.scenario = s.name;
        if (!s.revisionId.isEmpty()) {
            line.moved = true;
            mMoved << s.name;
            line.text =
                s.revisionId == onto->revisionId
                    ? tr("moved to %1.").arg(target)
                    : tr("moved onto %1 as %2.").arg(target, state.revisionLabel(s.revisionId));
        } else if (s.outcome == SWMM_SCN_UPDATE_UP_TO_DATE) {
            line.moved = true;
            line.text = tr("already has %1.").arg(target);
        } else if (s.outcome == SWMM_SCN_UPDATE_COMMIT_FIRST) {
            line.text = tr("stayed on %1: it has uncommitted changes.").arg(now);
        } else {
            mConflicts << s.name;
            const QVector<int> conflicts = plan.conflictsOf(row);
            if (conflicts.isEmpty()) {
                line.text = tr("stayed on %1: %2.").arg(now, s.reason);
            } else if (conflicts.size() == 1) {
                const history::UpdateChange &c = s.changes[conflicts.first()];
                const QString field = plan.fieldOf(row, conflicts.first());
                const QString what =
                    field.isEmpty()
                        ? c.objectId
                        : tr("%1 %2").arg(c.objectId, field.at(0).toLower() + field.mid(1));
                line.text =
                    tr("stayed on %1: %2 was changed in both (%1 and %3).").arg(now, what, target);
            } else {
                line.text = tr("stayed on %1: %2 conflicts with %3.")
                                .arg(now)
                                .arg(conflicts.size())
                                .arg(target);
            }
        }
        mLines << line;
    }

    mReview->setVisible(!mConflicts.isEmpty());
    mReview->setText(mConflicts.size() == 1 ? tr("Review %1…").arg(mConflicts.first())
                                            : tr("Review %1 scenarios…").arg(mConflicts.size()));
    const bool canUndo = !mBatch.isEmpty() && !mMoved.isEmpty();
    mUndo->setVisible(canUndo);
    QString back;
    if (mMoved.size() == 1) {
        const QString label = state.revisionLabel(previousHeads.value(mMoved.first()));
        back = label.isEmpty() ? tr("Undo moves %1 back.").arg(mMoved.first())
                               : tr("Undo moves %1 back to %2.").arg(mMoved.first(), label);
    } else if (canUndo) {
        back = tr("Undo moves %1 scenarios back.").arg(mMoved.size());
    }
    mUndoText->setText(canUndo ? back : QString());
    showLines();
}

void FollowNotice::showLines()
{
    while (QLayoutItem *item = mRows->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    const ThemeColors &c = ThemeManager::instance()->colors();
    QFont bold = font();
    bold.setBold(true);
    for (int i = 0; i < mLines.size(); ++i) {
        const Line &line = mLines[i];
        auto *icon = new QLabel(this);
        icon->setPixmap(glyphPixmap(line.moved ? kMoved : kStayed,
                                    line.moved ? c.success : c.warning, 16, devicePixelRatioF()));
        auto *name = new QLabel(line.scenario, this);
        name->setTextFormat(Qt::PlainText);
        name->setFont(bold);
        auto *text = new QLabel(line.text, this);
        text->setObjectName(QStringLiteral("followNoticeLine"));
        text->setTextFormat(Qt::PlainText);
        text->setWordWrap(true);
        mRows->addWidget(icon, i, 0, Qt::AlignTop);
        mRows->addWidget(name, i, 1, Qt::AlignTop);
        mRows->addWidget(text, i, 2, Qt::AlignTop);
    }
}

void FollowNotice::applyTheme()
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    setStyleSheet(QStringLiteral("QFrame#followNotice { background: %1; border: 1px solid %2; "
                                 "border-left: 4px solid %3; border-radius: 6px; }")
                      .arg(c.surfaceRaised.name(), c.border.name(), c.accent.name()));
    QPalette hint = mUndoText->palette();
    hint.setColor(QPalette::WindowText, c.hintText);
    mUndoText->setPalette(hint);
    showLines();
}

} // namespace openswmmvis::ui
