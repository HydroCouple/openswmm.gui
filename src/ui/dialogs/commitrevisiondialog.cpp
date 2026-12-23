/**
 * @file      commitrevisiondialog.cpp
 * @brief     Commit revision (screen 03): message, changes, author, model check and options.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/commitrevisiondialog.h"

#include "ui/theme/iconfactory.h"
#include "ui/theme/themehelpers.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

#include <QCheckBox>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStandardItemModel>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include <algorithm>

namespace openswmmvis::ui
{

namespace
{

using history::ChangeKind;

enum Role { KindRole = Qt::UserRole + 1, IdRole, SummaryRole };

/// Sizes relative to the app's base font, as the design's 13 px base sets them.
QFont scaled(QFont f, qreal factor, QFont::Weight weight = QFont::Normal)
{
    f.setPointSizeF(f.pointSizeF() * factor);
    f.setWeight(weight);
    return f;
}

QColor mixed(const QColor &a, const QColor &b, qreal t)
{
    return QColor::fromRgbF(float(a.redF() + (b.redF() - a.redF()) * t),
                            float(a.greenF() + (b.greenF() - a.greenF()) * t),
                            float(a.blueF() + (b.blueF() - a.blueF()) * t));
}

/// @p one for 1, else @p many with the number filled in.
QString plural(int n, const QString &one, const QString &many)
{
    return n == 1 ? one : many.arg(n);
}

/// One changed object: the kind's chip, the bold ID and a grey summary.
class ChangeRowDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    static constexpr int kChipWidth = 64;
    static constexpr int kPad = 10;

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &) const override
    {
        return {kChipWidth * 4, QFontMetrics(option.font).height() + 18};
    }

    void paint(QPainter *p, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        const ThemeColors &c = ThemeManager::instance()->colors();
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const QRect r = option.rect;
        if (index.row() + 1 < index.model()->rowCount()) {
            p->setPen(c.border);
            p->drawLine(r.left() + 1, r.bottom(), r.right() - 1, r.bottom());
        }

        QColor fill, ink;
        switch (ChangeKind(index.data(KindRole).toInt())) {
        case ChangeKind::Added:
            fill = c.changeAddedChip;
            ink = c.changeAddedChipText;
            break;
        case ChangeKind::Removed:
            fill = c.changeRemovedChip;
            ink = c.changeRemovedChipText;
            break;
        case ChangeKind::Modified:
            fill = c.changeModifiedChip;
            ink = c.changeModifiedChipText;
            break;
        case ChangeKind::Moved:
            fill = c.changeMovedChip;
            ink = c.changeMovedChipText;
            break;
        }
        const QFont chipFont = scaled(option.font, 11.5 / 13.0, QFont::DemiBold);
        const int chipHeight = QFontMetrics(chipFont).height() + 4;
        const QRect chip(r.left() + kPad, r.center().y() - chipHeight / 2, kChipWidth, chipHeight);
        p->setPen(Qt::NoPen);
        p->setBrush(fill);
        p->drawRoundedRect(chip, chipHeight / 2.0, chipHeight / 2.0);
        p->setPen(ink);
        p->setFont(chipFont);
        p->drawText(chip, Qt::AlignCenter,
                    history::changeKindName(ChangeKind(index.data(KindRole).toInt())));

        const QFont idFont = scaled(option.font, 1.0, QFont::Bold);
        const QString id = index.data(IdRole).toString();
        const int idWidth = QFontMetrics(idFont).horizontalAdvance(id);
        QRect text(chip.right() + kPad, r.top(), r.right() - chip.right() - 2 * kPad, r.height());
        p->setFont(idFont);
        p->setPen(c.text);
        p->drawText(text, Qt::AlignVCenter | Qt::AlignLeft, id);
        text.setLeft(text.left() + idWidth + kPad);
        p->setFont(option.font);
        p->setPen(c.hintText);
        p->drawText(
            text, Qt::AlignVCenter | Qt::AlignLeft,
            QFontMetrics(option.font)
                .elidedText(index.data(SummaryRole).toString(), Qt::ElideRight, text.width()));
        p->restore();
    }
};

QLabel *sectionLabel(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setFont(scaled(label->font(), 1.0, QFont::DemiBold));
    return label;
}

QLabel *hintLabel(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setFont(scaled(label->font(), 12.0 / 13.0));
    theme::applyHintRole(label);
    return label;
}

} // namespace

CommitRevisionDialog::CommitRevisionDialog(QWidget *parent) : QDialog(parent)
{
    setObjectName(QStringLiteral("commitRevisionDialog"));
    setWindowTitle(tr("Commit revision"));

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    const auto rule = [this] {
        auto *line = new QFrame(this);
        line->setFrameShape(QFrame::HLine);
        line->setFrameShadow(QFrame::Plain);
        line->setObjectName(QStringLiteral("commitRule"));
        return line;
    };

    // Header: what the commit makes.
    auto *header = new QVBoxLayout;
    header->setContentsMargins(20, 16, 20, 16);
    header->setSpacing(2);
    mTitle = new QLabel(this);
    mTitle->setObjectName(QStringLiteral("commitTitle"));
    mTitle->setFont(scaled(mTitle->font(), 16.0 / 13.0, QFont::DemiBold));
    mSubtitle = hintLabel(QString(), this);
    mSubtitle->setObjectName(QStringLiteral("commitSubtitle"));
    header->addWidget(mTitle);
    header->addWidget(mSubtitle);
    root->addLayout(header);
    root->addWidget(rule());

    // Body: the message on the left, the changes and who makes them on the right.
    auto *body = new QGridLayout;
    body->setContentsMargins(20, 16, 20, 16);
    body->setHorizontalSpacing(20);
    body->setColumnStretch(0, 1);
    body->setColumnStretch(1, 1);

    auto *left = new QVBoxLayout;
    left->setSpacing(6);
    auto *summaryLabel = sectionLabel(tr("&Summary"), this);
    mSummary = new QLineEdit(this);
    mSummary->setObjectName(QStringLiteral("commitSummary"));
    summaryLabel->setBuddy(mSummary);
    left->addWidget(summaryLabel);
    left->addWidget(mSummary);
    left->addSpacing(6);
    auto *detailsLabel = sectionLabel(tr("&Details"), this);
    mDetails = new QPlainTextEdit(this);
    mDetails->setObjectName(QStringLiteral("commitDetails"));
    mDetails->setTabChangesFocus(true);
    mDetails->setFont(scaled(mDetails->font(), 12.5 / 13.0));
    mDetails->setMinimumHeight(QFontMetrics(mDetails->font()).lineSpacing() * 6 + 18);
    detailsLabel->setBuddy(mDetails);
    left->addWidget(detailsLabel);
    left->addWidget(mDetails, 1);
    mDraftHint = hintLabel(QString(), this);
    mDraftHint->setObjectName(QStringLiteral("commitDraftHint"));
    mDraftHint->setWordWrap(true);
    mDraftHint->hide();
    left->addWidget(mDraftHint);
    body->addLayout(left, 0, 0);

    auto *right = new QVBoxLayout;
    right->setSpacing(6);
    right->addWidget(sectionLabel(tr("Changes in this revision"), this));
    mChangeRows = new QStandardItemModel(this);
    mChanges = new QListView(this);
    mChanges->setObjectName(QStringLiteral("commitChanges"));
    mChanges->setAccessibleName(tr("Changes in this revision"));
    mChanges->setModel(mChangeRows);
    mChanges->setItemDelegate(new ChangeRowDelegate(mChanges));
    mChanges->setSelectionMode(QAbstractItemView::NoSelection);
    mChanges->setEditTriggers(QAbstractItemView::NoEditTriggers);
    mChanges->setUniformItemSizes(true);
    right->addWidget(mChanges, 1);
    right->addSpacing(6);
    auto *who = new QGridLayout;
    who->setHorizontalSpacing(6);
    who->setVerticalSpacing(2);
    const QFont whoFont = scaled(font(), 12.5 / 13.0);
    const auto whoLabel = [this, &whoFont](const QString &text, bool hint) {
        auto *label = new QLabel(text, this);
        label->setFont(whoFont);
        if (hint)
            theme::applyHintRole(label);
        return label;
    };
    mAuthor = whoLabel(QString(), false);
    mAuthor->setObjectName(QStringLiteral("commitAuthor"));
    mMadeWith = whoLabel(QString(), false);
    mMadeWith->setObjectName(QStringLiteral("commitMadeWith"));
    who->addWidget(whoLabel(tr("Author"), true), 0, 0);
    who->addWidget(mAuthor, 0, 1);
    who->addWidget(whoLabel(tr("Made with"), true), 1, 0);
    who->addWidget(mMadeWith, 1, 1);
    who->setColumnStretch(1, 1);
    right->addLayout(who);
    body->addLayout(right, 0, 1);
    root->addLayout(body, 1);

    // Model check: shown when the check found errors or warnings; it does not block the commit.
    mBanner = new QFrame(this);
    mBanner->setObjectName(QStringLiteral("modelCheckBanner"));
    auto *bannerLayout = new QHBoxLayout(mBanner);
    bannerLayout->setContentsMargins(12, 10, 12, 10);
    bannerLayout->setSpacing(10);
    mBannerIcon = new QLabel(mBanner);
    mBannerIcon->setFixedSize(18, 18);
    bannerLayout->addWidget(mBannerIcon, 0, Qt::AlignTop);
    mBannerText = new QLabel(mBanner);
    mBannerText->setObjectName(QStringLiteral("modelCheckText"));
    mBannerText->setWordWrap(true);
    mBannerText->setTextFormat(Qt::RichText);
    mBannerText->setFont(whoFont);
    bannerLayout->addWidget(mBannerText, 1);
    auto *bannerRow = new QHBoxLayout;
    bannerRow->setContentsMargins(20, 0, 20, 0);
    bannerRow->addWidget(mBanner);
    root->addLayout(bannerRow);
    mBanner->hide();

    // The view (G16): offered when the caller can describe it, unchecked unless asked.
    mView = new QWidget(this);
    auto *view = new QVBoxLayout(mView);
    view->setContentsMargins(20, 14, 20, 0);
    view->setSpacing(6);
    mViewBox = new QFrame(mView);
    mViewBox->setObjectName(QStringLiteral("commitViewBox"));
    auto *viewBox = new QHBoxLayout(mViewBox);
    viewBox->setContentsMargins(12, 8, 12, 8);
    mSaveView = new QCheckBox(tr("Save the current &view with this revision"), mViewBox);
    mSaveView->setObjectName(QStringLiteral("commitSaveView"));
    QFont strong = mSaveView->font();
    strong.setWeight(QFont::DemiBold);
    mSaveView->setFont(strong);
    viewBox->addWidget(mSaveView, 1);
    view->addWidget(mViewBox);
    mViewHint = new QLabel(mView);
    mViewHint->setObjectName(QStringLiteral("commitViewHint"));
    mViewHint->setWordWrap(true);
    mViewHint->setContentsMargins(36, 0, 0, 0);
    theme::applyHintRole(mViewHint);
    view->addWidget(mViewHint);
    root->addWidget(mView);
    mView->hide();

    // Options.
    mOptions = new QWidget(this);
    auto *options = new QHBoxLayout(mOptions);
    options->setContentsMargins(20, 14, 20, 14);
    options->setSpacing(24);
    mRunAfter = new QCheckBox(tr("&Run the model after committing"), this);
    mRunAfter->setObjectName(QStringLiteral("commitRunAfter"));
    mRunAfter->setChecked(true);
    mMilestone = new QCheckBox(tr("Mark as a &milestone"), this);
    mMilestone->setObjectName(QStringLiteral("commitMilestone"));
    mMilestoneName = new QLineEdit(this);
    mMilestoneName->setObjectName(QStringLiteral("commitMilestoneName"));
    mMilestoneName->setAccessibleName(tr("Milestone name"));
    mMilestoneName->setPlaceholderText(tr("Milestone name"));
    mMilestoneName->hide();
    options->addWidget(mRunAfter);
    options->addWidget(mMilestone);
    options->addWidget(mMilestoneName);
    options->addStretch(1);
    root->addWidget(mOptions);
    root->addWidget(rule());

    // Footer.
    auto *footer = new QHBoxLayout;
    footer->setContentsMargins(20, 14, 20, 14);
    footer->setSpacing(10);
    footer->addStretch(1);
    auto *cancel = new QPushButton(tr("Cancel"), this);
    cancel->setObjectName(QStringLiteral("commitCancel"));
    cancel->setAutoDefault(false);
    mCommit = new QPushButton(this);
    mCommit->setObjectName(QStringLiteral("commitAccept"));
    mCommit->setDefault(true);
    footer->addWidget(cancel);
    footer->addWidget(mCommit);
    root->addLayout(footer);

    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(mCommit, &QPushButton::clicked, this, &QDialog::accept);
    connect(mSummary, &QLineEdit::textChanged, this, [this] { updateCommitButton(); });
    connect(mMilestoneName, &QLineEdit::textChanged, this, [this] { updateCommitButton(); });
    connect(mRunAfter, &QCheckBox::toggled, this, [this] { updateCommitButton(); });
    connect(mMilestone, &QCheckBox::toggled, this, [this](bool on) {
        mMilestoneName->setVisible(on);
        if (on)
            mMilestoneName->setFocus();
        updateCommitButton();
    });
    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this,
            &CommitRevisionDialog::applyTheme);

    setTabOrder(mSummary, mDetails);
    setTabOrder(mDetails, mChanges);
    setTabOrder(mChanges, mSaveView);
    setTabOrder(mSaveView, mRunAfter);
    setTabOrder(mRunAfter, mMilestone);
    setTabOrder(mMilestone, mMilestoneName);
    setTabOrder(mMilestoneName, cancel);
    setTabOrder(cancel, mCommit);

    applyTheme();
    updateHeader();
    updateCommitButton();
    resize(820, sizeHint().height());
}

void CommitRevisionDialog::setTarget(const QString &scenario, const QString &newRevision,
                                     const QString &baseRevision)
{
    mScenario = scenario;
    mNewRevision = newRevision;
    mBaseRevision = baseRevision;
    updateHeader();
}

void CommitRevisionDialog::setChanges(const QVector<history::ObjectChange> &objects)
{
    mChangeRows->clear();
    for (const history::ObjectChange &o : objects) {
        auto *item = new QStandardItem(
            tr("%1 %2: %3").arg(history::changeKindName(o.kind), o.objectId, o.summary));
        item->setData(int(o.kind), KindRole);
        item->setData(o.objectId, IdRole);
        item->setData(o.summary, SummaryRole);
        item->setToolTip(o.summary);
        mChangeRows->appendRow(item);
    }
    mObjectCount = int(objects.size());
    // Show up to five rows without scrolling, as the design does; more scroll.
    const int rows = std::clamp(mObjectCount, 1, 5);
    mChanges->setMinimumHeight(rows * (QFontMetrics(mChanges->font()).height() + 18) + 2);
    updateHeader();
}

void CommitRevisionDialog::setDraft(const QStringList &edits)
{
    // The engine's draft (swmm_scn_journal_draft) joins the same edits the same way.
    mSummary->setText(edits.join(QStringLiteral("; ")).trimmed());
    QStringList bullets;
    if (edits.size() > 1)
        for (const QString &edit : edits)
            bullets << QStringLiteral("- ") + edit.trimmed();
    mDetails->setPlainText(bullets.join(QLatin1Char('\n')));
    mDraftHint->setText(
        plural(int(edits.size()), tr("Drafted from 1 edit in this session’s journal. Edit freely."),
               tr("Drafted from %1 edits in this session’s journal. Edit freely.")));
    mDraftHint->setVisible(!edits.isEmpty());
}

void CommitRevisionDialog::setUndo(const QString &revision, const QString &summary)
{
    mUndoRevision = revision;
    mUndoSummary = summary;
    setWindowTitle(tr("Undo revision"));
    mSummary->setText(summary.isEmpty() ? tr("Revert %1").arg(revision)
                                        : QStringLiteral("Revert \"%1\"").arg(summary));
    mDetails->clear();
    mDraftHint->hide();
    mRunAfter->setChecked(false);
    mMilestone->setChecked(false);
    mOptions->hide();
    mView->hide();
    updateHeader();
    updateCommitButton();
}

void CommitRevisionDialog::setViewSummary(const QString &summary)
{
    mViewHint->setText(
        tr("%1. Switching to this revision later offers to restore them.").arg(summary));
    mView->setVisible(!summary.isEmpty() && mUndoRevision.isEmpty());
}

void CommitRevisionDialog::setSaveView(bool save)
{
    mSaveView->setChecked(save);
}

bool CommitRevisionDialog::saveView() const
{
    return mSaveView->isChecked() && mView->isVisibleTo(this);
}

void CommitRevisionDialog::setActor(const history::Actor &actor)
{
    mAuthor->setText(actor.author);
    mMadeWith->setText(tr("%1 · %2").arg(
        actor.app, actor.agentSession.isEmpty() ? tr("no agent") : actor.agentSession));
    updateCommitButton();
}

void CommitRevisionDialog::setModelCheck(int errors, int warnings, const QString &firstMessage)
{
    if (errors == 0 && warnings == 0) {
        mBanner->hide();
        return;
    }
    QString detail = firstMessage.trimmed().toHtmlEscaped();
    if (!detail.isEmpty() && !detail.endsWith(QLatin1Char('.')))
        detail += QLatin1Char('.');
    mBannerText->setText(
        tr("<b>Model check: %1, %2.</b> %3 You can commit and fix it in a later revision.")
            .arg(plural(errors, tr("1 error"), tr("%1 errors")),
                 plural(warnings, tr("1 warning"), tr("%1 warnings")), detail));
    mBanner->show();
}

QString CommitRevisionDialog::message() const
{
    const QString summary = mSummary->text().trimmed();
    const QString details = mDetails->toPlainText().trimmed();
    return details.isEmpty() ? summary : summary + QStringLiteral("\n\n") + details;
}

bool CommitRevisionDialog::runAfterCommit() const
{
    return mRunAfter->isChecked();
}

QString CommitRevisionDialog::milestoneName() const
{
    return mMilestone->isChecked() ? mMilestoneName->text().trimmed() : QString();
}

void CommitRevisionDialog::updateHeader()
{
    if (!mUndoRevision.isEmpty())
        mTitle->setText(mUndoSummary.isEmpty()
                            ? tr("Undo %1").arg(mUndoRevision)
                            : tr("Undo %1 “%2”").arg(mUndoRevision, mUndoSummary));
    else
        mTitle->setText(mScenario.isEmpty() ? tr("Commit the first revision")
                                            : tr("Commit to %1").arg(mScenario));
    const QString objects = plural(mObjectCount, tr("1 changed object"), tr("%1 changed objects"));
    mSubtitle->setText(
        mBaseRevision.isEmpty()
            ? tr("New revision %1 · %2").arg(mNewRevision, objects)
            : tr("New revision %1 on top of %2 · %3").arg(mNewRevision, mBaseRevision, objects));
}

void CommitRevisionDialog::updateCommitButton()
{
    mCommit->setText(!mUndoRevision.isEmpty() ? tr("&Undo revision")
                     : mRunAfter->isChecked() ? tr("&Commit and run")
                                              : tr("&Commit"));
    const bool named = !mMilestone->isChecked() || !mMilestoneName->text().trimmed().isEmpty();
    mCommit->setEnabled(!mSummary->text().trimmed().isEmpty() && !mAuthor->text().isEmpty() &&
                        named);
}

void CommitRevisionDialog::applyTheme()
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    mBanner->setStyleSheet(
        QStringLiteral("QFrame#modelCheckBanner { background-color: %1; border: 1px solid %2;"
                       " border-radius: 8px; }")
            .arg(mixed(c.surfaceRaised, c.warning, 0.08).name(),
                 mixed(c.surfaceRaised, c.warning, 0.45).name()));
    mBannerIcon->setPixmap(IconFactory::tinted(IconFactory::icon(QStringLiteral("Warning")),
                                               QSize(18, 18), devicePixelRatioF(), c.warning));
    mChanges->setStyleSheet(
        QStringLiteral("QListView#commitChanges { background-color: %1; border: 1px solid %2;"
                       " border-radius: 8px; }")
            .arg(c.surfaceRaised.name(), c.border.name()));
    mViewBox->setStyleSheet(
        QStringLiteral("QFrame#commitViewBox { background-color: %1; border: 1px solid %2;"
                       " border-radius: 8px; }")
            .arg(mixed(c.surfaceRaised, c.accent, 0.08).name(), c.accent.name()));
    for (auto *line : findChildren<QFrame *>(QStringLiteral("commitRule")))
        line->setStyleSheet(QStringLiteral("color: %1;").arg(c.border.name()));
}

} // namespace openswmmvis::ui
