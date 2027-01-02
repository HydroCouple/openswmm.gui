/**
 * @file      cleanuphistorydialog.cpp
 * @brief     Scenario Manager › Clean up… (screen 20, G22).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/cleanuphistorydialog.h"

#include "history/cleanupmodel.h"
#include "ui/theme/themehelpers.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

#include <QCheckBox>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTableView>
#include <QVBoxLayout>

namespace openswmmvis::ui
{

namespace
{

using history::CleanUpModel;

/// Rows of the runs table on screen before it scrolls.
constexpr int kVisibleRuns = 4;

QFont scaled(QFont f, qreal factor, QFont::Weight weight = QFont::Normal)
{
    f.setPointSizeF(f.pointSizeF() * factor);
    f.setWeight(weight);
    return f;
}

QString bold(const QString &text)
{
    return QStringLiteral("<b>%1</b>").arg(text.toHtmlEscaped());
}

QLabel *wrapped(QWidget *parent, const char *name)
{
    auto *label = new QLabel(parent);
    label->setObjectName(QLatin1String(name));
    label->setWordWrap(true);
    label->setTextFormat(Qt::RichText);
    return label;
}

} // namespace

CleanUpHistoryDialog::CleanUpHistoryDialog(CleanUpModel *model, const QString &project, int runs,
                                           QWidget *parent)
    : QDialog(parent), mModel(model), mProject(project), mRunCount(runs)
{
    setObjectName(QStringLiteral("cleanUpHistoryDialog"));
    setWindowTitle(tr("Clean up history"));
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    const auto rule = [this] {
        auto *line = new QFrame(this);
        line->setFrameShape(QFrame::HLine);
        line->setFrameShadow(QFrame::Plain);
        return line;
    };

    auto *title = new QLabel(tr("Clean up history"), this);
    title->setObjectName(QStringLiteral("cleanUpTitle"));
    title->setFont(scaled(title->font(), 16.0 / 13.0, QFont::DemiBold));
    mSubtitle = new QLabel(this);
    mSubtitle->setObjectName(QStringLiteral("cleanUpSubtitle"));
    mSubtitle->setFont(scaled(mSubtitle->font(), 12.0 / 13.0));
    theme::applyHintRole(mSubtitle);
    auto *header = new QVBoxLayout;
    header->setContentsMargins(20, 14, 20, 14);
    header->setSpacing(3);
    header->addWidget(title);
    header->addWidget(mSubtitle);
    root->addLayout(header);
    root->addWidget(rule());

    mBody = new QWidget(this);
    auto *body = new QVBoxLayout(mBody);
    body->setContentsMargins(20, 16, 20, 16);
    body->setSpacing(12);
    root->addWidget(mBody, 1);

    // 1: the model data of old revisions, and why the others keep theirs.
    QVBoxLayout *part = nullptr;
    addPart(body, 1, tr("Model data of old revisions"), "cleanUpModels", &mModels, &mModelsTotal,
            &part);
    mModelsText = wrapped(this, "cleanUpModelsText");
    part->addWidget(mModelsText);
    mKept = new QFrame(this);
    mKept->setObjectName(QStringLiteral("cleanUpKept"));
    auto *kept = new QVBoxLayout(mKept);
    kept->setContentsMargins(10, 8, 10, 8);
    kept->setSpacing(4);
    mKeptTitle = new QLabel(mKept);
    mKeptTitle->setObjectName(QStringLiteral("cleanUpKeptTitle"));
    mKeptTitle->setFont(scaled(mKeptTitle->font(), 11.0 / 13.0, QFont::DemiBold));
    theme::applyHintRole(mKeptTitle);
    kept->addWidget(mKeptTitle);
    mKeptGrid = new QGridLayout;
    mKeptGrid->setHorizontalSpacing(12);
    mKeptGrid->setVerticalSpacing(3);
    mKeptGrid->setColumnStretch(0, 1);
    mKeptGrid->setColumnStretch(3, 1);
    mKeptGrid->setColumnMinimumWidth(2, 12);
    kept->addLayout(mKeptGrid);
    auto *once =
        new QLabel(tr("Each kept revision is counted once, under its first reason."), mKept);
    once->setFont(scaled(once->font(), 11.0 / 13.0));
    theme::applyHintRole(once);
    kept->addWidget(once);
    part->addWidget(mKept);

    // 2: the runs, by rule.
    addPart(body, 2, tr("Runs not on a scenario head or milestone"), "cleanUpRuns", &mRuns,
            &mRunsTotal, &part);
    auto *rules = new QHBoxLayout;
    rules->setSpacing(6);
    mOlder = new QCheckBox(tr("Only runs &older than"), this);
    mOlder->setObjectName(QStringLiteral("cleanUpOlder"));
    mOlder->setChecked(true);
    mDays = new QSpinBox(this);
    mDays->setObjectName(QStringLiteral("cleanUpDays"));
    mDays->setAccessibleName(tr("Age in days"));
    mDays->setRange(1, 9999);
    mDays->setValue(int(model->checkOptions().runsOlderThanDays));
    mDays->setKeyboardTracking(false);
    mNewest = new QCheckBox(tr("&Keep the newest run of each revision"), this);
    mNewest->setObjectName(QStringLiteral("cleanUpNewest"));
    mNewest->setChecked(model->checkOptions().keepLatestRun);
    rules->addWidget(mOlder);
    rules->addWidget(mDays);
    rules->addWidget(new QLabel(tr("days"), this));
    rules->addSpacing(16);
    rules->addWidget(mNewest);
    rules->addStretch(1);
    part->addLayout(rules);
    mTable = new QTableView(this);
    mTable->setObjectName(QStringLiteral("cleanUpTable"));
    mTable->setAccessibleName(tr("Runs to delete"));
    mTable->setModel(model);
    mTable->setSelectionMode(QAbstractItemView::NoSelection);
    mTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    mTable->setShowGrid(false);
    mTable->setWordWrap(false);
    mTable->setTabKeyNavigation(false);
    mTable->verticalHeader()->hide();
    mTable->verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 12);
    auto *columns = mTable->horizontalHeader();
    columns->hide(); // as drawn: the values name themselves
    columns->setStretchLastSection(false);
    columns->setSectionResizeMode(CleanUpModel::RunName, QHeaderView::ResizeToContents);
    columns->setSectionResizeMode(CleanUpModel::RevisionName, QHeaderView::Stretch);
    mTable->setColumnWidth(CleanUpModel::Date, 140);
    mTable->setColumnWidth(CleanUpModel::Size, 100);
    part->addWidget(mTable);
    mRunsNote = wrapped(this, "cleanUpRunsNote");
    mRunsNote->setFont(scaled(mRunsNote->font(), 12.0 / 13.0));
    theme::applyHintRole(mRunsNote);
    part->addWidget(mRunsNote);

    // 3: compacting.
    addPart(body, 3, tr("Compact the file"), "cleanUpCompact", &mCompact, nullptr, &part);
    mCompactText = wrapped(this, "cleanUpCompactText");
    part->addWidget(mCompactText);

    mBanner = new QFrame(this);
    mBanner->setObjectName(QStringLiteral("cleanUpBanner"));
    auto *banner = new QHBoxLayout(mBanner);
    banner->setContentsMargins(12, 8, 12, 8);
    banner->setSpacing(10);
    auto *mark = new QLabel(QStringLiteral("ⓘ"), mBanner);
    mark->setAccessibleName(tr("Note"));
    banner->addWidget(mark, 0, Qt::AlignTop);
    mBannerText = new QLabel(mBanner);
    mBannerText->setObjectName(QStringLiteral("cleanUpBannerText"));
    mBannerText->setWordWrap(true);
    banner->addWidget(mBannerText, 1);
    body->addWidget(mBanner);
    body->addStretch(1);
    root->addWidget(rule());

    auto *footer = new QHBoxLayout;
    footer->setContentsMargins(20, 14, 20, 14);
    footer->setSpacing(10);
    mSummary = wrapped(this, "cleanUpSummary");
    footer->addWidget(mSummary, 1);
    mCancel = new QPushButton(tr("Cancel"), this);
    mCancel->setObjectName(QStringLiteral("cleanUpCancel"));
    mCancel->setAutoDefault(false);
    // Never the default button: Enter must not delete runs.
    mFree = new QPushButton(this);
    mFree->setObjectName(QStringLiteral("cleanUpFree"));
    mFree->setAutoDefault(false);
    footer->addWidget(mCancel);
    footer->addWidget(mFree);
    root->addLayout(footer);

    mModels->setChecked(model->freesModels());
    mRuns->setChecked(model->deletesRuns());
    mCompact->setChecked(true);
    connect(mModels, &QCheckBox::toggled, model, &CleanUpModel::setFreesModels);
    connect(mRuns, &QCheckBox::toggled, model, &CleanUpModel::setDeletesRuns);
    connect(mCompact, &QCheckBox::toggled, model, &CleanUpModel::setCompacts);
    const auto rulesChanged = [this] {
        mModel->setRunRules(mOlder->isChecked() ? mDays->value() : -1, mNewest->isChecked());
        refresh();
    };
    connect(mOlder, &QCheckBox::toggled, this, rulesChanged);
    connect(mDays, &QSpinBox::valueChanged, this, rulesChanged);
    connect(mNewest, &QCheckBox::toggled, this, rulesChanged);
    connect(model, &CleanUpModel::changed, this, &CleanUpHistoryDialog::refresh);
    connect(mCancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(mFree, &QPushButton::clicked, this, &CleanUpHistoryDialog::freeRequested);
    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this,
            &CleanUpHistoryDialog::applyTheme);
    applyTheme();
    refresh();
    resize(780, sizeHint().height());
}

QFrame *CleanUpHistoryDialog::addPart(QVBoxLayout *to, int number, const QString &title,
                                      const char *name, QCheckBox **check, QLabel **total,
                                      QVBoxLayout **body)
{
    auto *card = new QFrame(mBody);
    card->setObjectName(QStringLiteral("cleanUpPart"));
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(1, 1, 1, 1);
    layout->setSpacing(0);
    auto *head = new QFrame(card);
    head->setObjectName(QStringLiteral("cleanUpPartHeader"));
    auto *row = new QHBoxLayout(head);
    row->setContentsMargins(14, 9, 14, 9);
    row->setSpacing(10);
    *check = new QCheckBox(head);
    (*check)->setObjectName(QLatin1String(name));
    (*check)->setAccessibleName(title);
    row->addWidget(*check);
    auto *ordinal = new QLabel(QString::number(number), head);
    theme::applyHintRole(ordinal);
    row->addWidget(ordinal);
    auto *text = new QLabel(title, head);
    text->setFont(scaled(text->font(), 1.0, QFont::DemiBold));
    row->addWidget(text, 1);
    if (total) {
        *total = new QLabel(head);
        (*total)->setObjectName(QLatin1String(name) + QStringLiteral("Total"));
        (*total)->setFont(scaled((*total)->font(), 1.0, QFont::DemiBold));
        row->addWidget(*total);
    }
    layout->addWidget(head);
    auto *content = new QVBoxLayout;
    content->setContentsMargins(14, 10, 14, 12);
    content->setSpacing(8);
    layout->addLayout(content);
    *body = content;
    to->addWidget(card);
    return card;
}

void CleanUpHistoryDialog::setChecking(bool on)
{
    mChecking = on;
    if (on)
        mFailure.clear();
    refresh();
}

void CleanUpHistoryDialog::setFreeing(bool on)
{
    mFreeing = on;
    if (on)
        mFailure.clear();
    refresh();
}

void CleanUpHistoryDialog::setFailure(const QString &message)
{
    mFailure = message;
    refresh();
}

void CleanUpHistoryDialog::reject()
{
    if (!mFreeing)
        QDialog::reject();
}

void CleanUpHistoryDialog::refresh()
{
    const CleanUpModel &m = *mModel;
    const auto size = &CleanUpModel::sizeText;
    const int revisions = m.revisionCount();
    mSubtitle->setText(
        QStringList{mProject, size(m.fileBytes()),
                    revisions == 1 ? tr("1 revision") : tr("%1 revisions").arg(revisions),
                    mRunCount == 1 ? tr("1 run") : tr("%1 runs").arg(mRunCount)}
            .join(QStringLiteral(" · ")));

    // 1
    const int pruned = m.prunedRevisions();
    mModelsTotal->setText(size(m.modelBytes()));
    QString text =
        pruned > 0
            ? tr("The model data of %1 is not needed by anything below. Their messages, authors "
                 "and recorded changes stay in the log; opening, exporting or comparing their "
                 "model is refused after clean up.")
                  .arg(bold(tr("%1 of %2 revisions").arg(pruned).arg(revisions)))
            : tr("Every revision's model data is needed: there is nothing to free here.");
    if (const int already = m.alreadyPruned(); already > 0)
        text += QLatin1Char(' ') +
                (already == 1 ? tr("An earlier clean up freed 1 revision's.")
                              : tr("An earlier clean up freed %1 revisions'.").arg(already));
    mModelsText->setText(text);
    const int keptCount = m.keptRevisions();
    mKeptTitle->setText(keptCount == 1 ? tr("KEPT: 1 REVISION")
                                       : tr("KEPT: %1 REVISIONS").arg(keptCount));
    while (QLayoutItem *item = mKeptGrid->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    const auto lines = m.kept();
    for (int i = 0; i < lines.size(); ++i) {
        auto *reason = new QLabel(lines[i].reason, mKept);
        auto *count = new QLabel(QString::number(lines[i].count), mKept);
        count->setFont(scaled(count->font(), 1.0, QFont::DemiBold));
        const int column = i % 2 == 0 ? 0 : 3;
        mKeptGrid->addWidget(reason, i / 2, column);
        mKeptGrid->addWidget(count, i / 2, column + 1, Qt::AlignRight);
    }

    // 2
    const int runs = m.rowCount();
    mRunsTotal->setText(runs == 0
                            ? tr("none")
                            : tr("%1 · %2").arg(runs == 1 ? tr("1 run") : tr("%1 runs").arg(runs),
                                                size(m.runBytes())));
    mTable->setVisible(runs > 0);
    const int shown = qMin(runs, kVisibleRuns);
    mTable->setVerticalScrollBarPolicy(runs > kVisibleRuns ? Qt::ScrollBarAlwaysOn
                                                           : Qt::ScrollBarAlwaysOff);
    mTable->setFixedHeight(shown * mTable->verticalHeader()->defaultSectionSize() + 2);
    const int freed = m.freedWithRuns();
    if (runs == 0)
        mRunsNote->setText(tr("No run matches."));
    else if (freed > 0 && m.freesModels())
        mRunsNote->setText(freed == 1 ? tr("Deleting these runs lets 1 more revision's model data "
                                           "go; it is counted above.")
                                      : tr("Deleting these runs lets %1 more revisions' model data "
                                           "go; it is counted above.")
                                            .arg(freed));
    else
        mRunsNote->clear();
    if (const qint64 files = m.resultFileBytes(); files > 0)
        mRunsNote->setText(
            QStringList{mRunsNote->text(),
                        tr("%1 of this is in HDF5 files beside the project.").arg(size(files))}
                .join(QLatin1Char(' '))
                .trimmed());
    mRunsNote->setVisible(!mRunsNote->text().isEmpty());

    // 3
    const QString needed =
        m.diskFree() < 0 ? tr("%1 needed").arg(size(m.fileBytes()))
                         : tr("%1 needed, %2 free").arg(size(m.fileBytes()), size(m.diskFree()));
    text = tr("SQLite keeps freed space inside the file until the file is compacted. Compacting "
              "rewrites the file and needs free disk space about its size: %1.")
               .arg(bold(needed));
    if (!m.canCompact())
        text += QLatin1Char(' ') + tr("There is not enough room to compact it.");
    mCompactText->setText(text);

    const bool idle = !mFreeing;
    mModels->setEnabled(idle);
    mRuns->setEnabled(idle);
    mCompact->setEnabled(idle && m.canCompact());
    mOlder->setEnabled(idle && mRuns->isChecked());
    mDays->setEnabled(idle && mRuns->isChecked() && mOlder->isChecked());
    mNewest->setEnabled(idle && mRuns->isChecked());
    mTable->setEnabled(mRuns->isChecked());
    mCancel->setEnabled(idle);

    const QString banner = !mFailure.isEmpty() ? mFailure
                           : mFreeing ? tr("Cleaning up. This can take a while for a large file.")
                           : mChecking
                               ? tr("Checking what can go…")
                               : tr("Nothing a kept run, an applied patch or Undo update needs is "
                                    "removed. This is a dry run: nothing has changed yet.");
    mBannerText->setText(banner);
    mBanner->setStyleSheet(
        QStringLiteral("QFrame#cleanUpBanner { %1 border-radius: 6px; } QLabel { %1 }")
            .arg(theme::bannerStyle(mFailure.isEmpty() ? theme::Banner::Info
                                                       : theme::Banner::Error)));

    const bool can = m.canFree();
    const QString gain = size(m.gain());
    if (!can)
        mSummary->setText(tr("There is nothing to clean up."));
    else if (m.compacts())
        mSummary->setText(tr("Frees about %1; the file goes from %2 to about %3.")
                              .arg(bold(gain), size(m.fileBytes()), size(m.fileBytesAfter())));
    else if (const qint64 files = m.resultFileBytes(); files > 0)
        mSummary->setText(tr("Frees about %1: %2 in HDF5 files, the rest inside the project file, "
                             "which stays %3 until it is compacted.")
                              .arg(bold(gain), size(files), size(m.fileBytes())));
    else
        mSummary->setText(tr("Frees about %1 inside the file, which stays %2 until it is "
                             "compacted; new runs use the space first.")
                              .arg(bold(gain), size(m.fileBytes())));
    mFree->setText(can ? tr("&Free %1").arg(gain) : tr("&Free"));
    mFree->setEnabled(can && idle && !mChecking);
}

void CleanUpHistoryDialog::applyTheme()
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    mBody->setStyleSheet(
        QStringLiteral("QFrame#cleanUpPart { border: 1px solid %1; border-radius: 8px; }"
                       " QFrame#cleanUpPartHeader { background-color: %2; border: none;"
                       " border-bottom: 1px solid %3; border-top-left-radius: 7px;"
                       " border-top-right-radius: 7px; }"
                       " QFrame#cleanUpKept { background-color: %4; border-radius: 6px; }"
                       " QTableView::item { padding: 0px 10px; }")
            .arg(c.accent.name(), c.accentSoft.name(), c.border.name(), c.surfaceSunken.name()));
    mFree->setStyleSheet(
        QStringLiteral("QPushButton:enabled { background-color: %1; color: %2; border: none;"
                       " border-radius: 6px; padding: 6px 16px; font-weight: 600; }"
                       " QPushButton:enabled:focus { border: 2px solid %3; }")
            .arg(c.accent.name(), c.accentText.name(), c.focusRing.name()));
    refresh();
}

} // namespace openswmmvis::ui
