/**
 * @file      changedetailspanel.cpp
 * @brief     The Change details tab.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/panels/changedetailspanel.h"

#include "history/changesetmodel.h"
#include "history/scenarioservice.h"
#include "ui/panels/changestyle.h"
#include "ui/theme/thememanager.h"

#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QStackedWidget>
#include <QTableWidget>
#include <QVBoxLayout>

namespace openswmmvis::ui
{

using history::Change;
using history::ChangeKind;
using history::ChangeSetModel;
using history::ScenarioService;

namespace
{

QLabel *captionLabel(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text.toUpper(), parent);
    label->setFont(scaledFont(label->font(), 11.5 / 13.0, QFont::DemiBold));
    return label;
}

QString firstLine(const QString &s)
{
    return s.section(QLatin1Char('\n'), 0, 0).trimmed();
}

/// "today 10:42" for a time today, else the locale's short date and time.
QString journalTime(const QDateTime &at)
{
    const QDateTime local = at.toLocalTime();
    if (local.date() == QDate::currentDate())
        return ChangeDetailsPanel::tr("today %1")
            .arg(QLocale().toString(local.time(), QLocale::ShortFormat));
    return QLocale().toString(local, QLocale::ShortFormat);
}

/// The object's kind for display, as the change lists word it: added or removed, else modified
/// (a conduit whose end node moved is still modified), else moved.
ChangeKind objectKind(const QVector<Change> &changes)
{
    bool modified = false;
    for (const Change &c : changes) {
        const ChangeKind kind = history::changeKindOf(c);
        if (kind == ChangeKind::Added || kind == ChangeKind::Removed)
            return kind;
        modified = modified || kind == ChangeKind::Modified;
    }
    return modified ? ChangeKind::Modified : ChangeKind::Moved;
}

} // namespace

ChangeDetailsPanel::ChangeDetailsPanel(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("changeDetailsPanel"));
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    mPages = new QStackedWidget(this);
    root->addWidget(mPages);

    mEmpty = new QLabel(tr("Select a change on the map, in the Changes table or in the "
                           "Scenarios dock to see it here."),
                        this);
    mEmpty->setObjectName(QStringLiteral("changeDetailsEmpty"));
    mEmpty->setWordWrap(true);
    mEmpty->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    mEmpty->setContentsMargins(14, 14, 14, 14);
    mPages->addWidget(mEmpty);

    auto *page = new QWidget(this);
    auto *col = new QVBoxLayout(page);
    col->setContentsMargins(14, 14, 14, 14);
    col->setSpacing(12);

    auto *head = new QHBoxLayout;
    head->setSpacing(8);
    mTitle = new QLabel(page);
    mTitle->setObjectName(QStringLiteral("changeDetailsTitle"));
    mTitle->setTextInteractionFlags(Qt::TextSelectableByMouse);
    mKind = new QLabel(page);
    mKind->setObjectName(QStringLiteral("changeDetailsKind"));
    mChip = new QLabel(page);
    mChip->setObjectName(QStringLiteral("changeDetailsChip"));
    mChip->setAlignment(Qt::AlignCenter);
    head->addWidget(mTitle);
    head->addWidget(mKind);
    head->addStretch(1);
    head->addWidget(mChip);
    col->addLayout(head);

    mFields = new QTableWidget(0, 3, page);
    mFields->setObjectName(QStringLiteral("changeDetailsFields"));
    mFields->setAccessibleName(tr("Changed fields"));
    mFields->verticalHeader()->hide();
    mFields->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    mFields->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    mFields->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    mFields->setEditTriggers(QAbstractItemView::NoEditTriggers);
    mFields->setSelectionMode(QAbstractItemView::NoSelection);
    mFields->setFocusPolicy(Qt::NoFocus);
    mFields->setShowGrid(false);
    mFields->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    mFields->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    col->addWidget(mFields);

    auto *why = new QVBoxLayout;
    why->setSpacing(4);
    mReasonCaption = captionLabel(tr("Why it changed"), page);
    mReason = new QLabel(page);
    mReason->setObjectName(QStringLiteral("changeDetailsReason"));
    mReason->setWordWrap(true);
    mReason->setTextInteractionFlags(Qt::TextSelectableByMouse);
    mReasonBy = new QLabel(page);
    mReasonBy->setObjectName(QStringLiteral("changeDetailsReasonBy"));
    mReasonBy->setWordWrap(true);
    why->addWidget(mReasonCaption);
    why->addWidget(mReason);
    why->addWidget(mReasonBy);
    col->addLayout(why);

    auto *hist = new QVBoxLayout;
    hist->setSpacing(4);
    mHistoryCaption = captionLabel(tr("History"), page);
    mHistory = new QLabel(page);
    mHistory->setObjectName(QStringLiteral("changeDetailsHistory"));
    mHistory->setWordWrap(true);
    mHistory->setTextInteractionFlags(Qt::TextSelectableByMouse);
    hist->addWidget(mHistoryCaption);
    hist->addWidget(mHistory);
    col->addLayout(hist);

    auto *buttons = new QHBoxLayout;
    buttons->setSpacing(8);
    mZoom = new QPushButton(tr("&Zoom to"), page);
    mZoom->setObjectName(QStringLiteral("changeDetailsZoom"));
    mZoom->setAutoDefault(false);
    mRevert = new QPushButton(tr("&Revert this change"), page);
    mRevert->setObjectName(QStringLiteral("changeDetailsRevert"));
    mRevert->setAutoDefault(false);
    buttons->addWidget(mZoom);
    buttons->addWidget(mRevert);
    buttons->addStretch(1);
    col->addLayout(buttons);
    col->addStretch(1);
    mPages->addWidget(page);

    connect(mZoom, &QPushButton::clicked, this, [this] {
        if (mHasExtent)
            emit zoomRequested(mExtent);
    });
    connect(mRevert, &QPushButton::clicked, this,
            [this] { emit revertRequested(mObjectKind, mObjectId); });
    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this,
            &ChangeDetailsPanel::applyTheme);
    applyTheme();
    refresh();
}

void ChangeDetailsPanel::setService(ScenarioService *service)
{
    if (mService == service)
        return;
    if (mService) {
        disconnect(mService, nullptr, this, nullptr);
        disconnect(mService->changes(), nullptr, this, nullptr);
    }
    mService = service;
    if (service) {
        ChangeSetModel *model = service->changes();
        connect(model, &ChangeSetModel::selectedObjectChanged, this, &ChangeDetailsPanel::refresh);
        connect(model, &QAbstractItemModel::modelReset, this, &ChangeDetailsPanel::refresh);
        connect(service, &ScenarioService::busyChanged, this, &ChangeDetailsPanel::refresh);
    }
    refresh();
}

void ChangeDetailsPanel::refresh()
{
    ChangeSetModel *model = mService ? mService->changes() : nullptr;
    const QVector<Change> changes =
        model ? model->changesOf(model->selectedKind(), model->selectedId()) : QVector<Change>();
    if (changes.isEmpty()) {
        mObjectKind.clear();
        mObjectId.clear();
        mHistoryKey.clear();
        mPages->setCurrentWidget(mEmpty);
        return;
    }
    mObjectKind = model->selectedKind();
    mObjectId = model->selectedId();
    mPages->setCurrentIndex(1);

    const Change &first = changes.first();
    const ChangeKind kind = objectKind(changes);
    mTitle->setText(mObjectId);
    mKind->setText(model->kindText(first));
    mChipKind = int(kind);
    mChip->setText(history::changeKindName(kind));
    mHistoryCaption->setText(tr("History of %1").arg(mObjectId).toUpper());

    // Fields: a moved node's position splits into X and Y, as the design shows.
    struct Row {
        QString field, base, target;
    };
    QVector<Row> rows;
    for (const Change &c : changes) {
        const QString units = model->unitsOf(c);
        const QString label =
            units.isEmpty() ? model->fieldLabel(c) : tr("%1 (%2)").arg(model->fieldLabel(c), units);
        const QString base = model->baseText(c), target = model->targetText(c);
        if (history::changeKindOf(c) == ChangeKind::Moved && base.count(QLatin1String(", ")) == 1 &&
            target.count(QLatin1String(", ")) == 1) {
            const QString u = units.isEmpty() ? QString() : tr(" (%1)").arg(units);
            rows.push_back({tr("X%1").arg(u), base.section(QStringLiteral(", "), 0, 0),
                            target.section(QStringLiteral(", "), 0, 0)});
            rows.push_back({tr("Y%1").arg(u), base.section(QStringLiteral(", "), 1, 1),
                            target.section(QStringLiteral(", "), 1, 1)});
            continue;
        }
        rows.push_back({label, base, target});
    }
    const ThemeColors &tc = ThemeManager::instance()->colors();
    mFields->setHorizontalHeaderLabels(
        {tr("Field"), model->baseLabel().isEmpty() ? tr("Base") : model->baseLabel(),
         model->targetLabel().isEmpty() ? tr("Working copy") : model->targetLabel()});
    mFields->setRowCount(int(rows.size()));
    for (int r = 0; r < rows.size(); ++r) {
        auto *field = new QTableWidgetItem(rows[r].field);
        auto *base = new QTableWidgetItem(rows[r].base);
        auto *target = new QTableWidgetItem(rows[r].target);
        QFont struck = mFields->font();
        struck.setStrikeOut(rows[r].base != QStringLiteral("—"));
        base->setFont(struck);
        base->setForeground(tc.changeRemovedChipText);
        QFont strong = mFields->font();
        strong.setWeight(QFont::DemiBold);
        target->setFont(strong);
        target->setForeground(tc.changeAddedChipText);
        base->setToolTip(rows[r].base);
        target->setToolTip(rows[r].target);
        mFields->setItem(r, 0, field);
        mFields->setItem(r, 1, base);
        mFields->setItem(r, 2, target);
    }
    mFields->resizeRowsToContents();
    int height = mFields->horizontalHeader()->height() + 2 * mFields->frameWidth();
    for (int r = 0; r < mFields->rowCount(); ++r)
        height += mFields->rowHeight(r);
    mFields->setFixedHeight(height);

    // Why: the journal's notes on the object, then who made the change.
    const history::State &state = mService->state();
    const QStringList notes = model->notesOf(mObjectKind, mObjectId);
    const history::Revision *target =
        mService->comparesWorkingCopy() ? nullptr : state.revision(mService->compareTo());
    if (!target && !mService->comparesWorkingCopy())
        for (const history::ScenarioRef &ref : state.refs)
            if (ref.name == mService->compareTo())
                target = state.revision(ref.revisionId);
    if (!notes.isEmpty())
        mReason->setText(notes.join(QLatin1Char('\n')));
    else if (target)
        mReason->setText(firstLine(target->message));
    else if (mService->isChangedOutside(mObjectKind, mObjectId))
        mReason->setText(tr("Changed outside SWMMVis."));
    else
        mReason->setText(tr("No journal entry names this change."));
    if (target)
        mReasonBy->setText(
            tr("%1 · %2").arg(target->author, QLocale().toString(target->createdAt.toLocalTime(),
                                                                 QLocale::ShortFormat)));
    else if (const history::JournalEntry *entry =
                 notes.isEmpty() ? nullptr : state.journalEntryFor(mObjectKind, mObjectId))
        mReasonBy->setText(tr("%1 · journal, %2").arg(entry->actor, journalTime(entry->at)));
    else
        mReasonBy->setText(notes.isEmpty() ? QString() : tr("Journal · not committed yet"));
    mReasonBy->setVisible(!mReasonBy->text().isEmpty());

    // History: the revisions up to the compare's base that changed the object.
    const QString historyKey = QStringList{mObjectKind, mObjectId, mService->compareFromRevision(),
                                           history::changeKindName(kind)}
                                   .join(QLatin1Char('\n'));
    if (historyKey == mHistoryKey) {
        // Shown or being read already.
    } else if (kind == ChangeKind::Added) {
        mHistoryKey = historyKey;
        ++mHistoryRequest;
        showHistory({});
    } else {
        mHistoryKey = historyKey;
        mHistory->setText(tr("Reading…"));
        const int request = ++mHistoryRequest;
        const QPointer<ChangeDetailsPanel> self(this);
        // Revisions that changed only its neighbors are listed too, as "untouched".
        const auto &connected = model->describer().connected;
        mService->objectHistory(
            mObjectKind, mObjectId, mService->compareFromRevision(),
            [self, request](const QVector<QPair<QString, QString>> &entries) {
                if (self && request == self->mHistoryRequest)
                    self->showHistory(entries);
            },
            connected ? connected(mObjectKind, mObjectId) : QVector<QPair<QString, QString>>());
    }

    // Zoom to the union of the change extents; revert only what the working copy changed.
    mExtent = QRectF();
    mHasExtent = false;
    for (const Change &c : changes) {
        if (!c.hasExtent)
            continue;
        mExtent = mHasExtent ? mExtent.united(c.extent) : c.extent;
        mHasExtent = true;
    }
    mZoom->setEnabled(mHasExtent);
    const bool canRevert =
        mService->isAvailable() && mService->comparesWorkingCopy() && !mService->isBusy();
    mRevert->setEnabled(canRevert);
    mRevert->setToolTip(canRevert
                            ? tr("Put %1 back as %2 has it").arg(mObjectId, model->baseLabel())
                            : tr("Only changes in the working copy can be reverted."));
    applyTheme();
}

void ChangeDetailsPanel::showHistory(const QVector<QPair<QString, QString>> &entries)
{
    ChangeSetModel *model = mService ? mService->changes() : nullptr;
    const QVector<Change> changes =
        model ? model->changesOf(mObjectKind, mObjectId) : QVector<Change>();
    if (!changes.isEmpty() && objectKind(changes) == ChangeKind::Added) {
        mHistory->setText(mService->comparesWorkingCopy()
                              ? tr("New in the working copy")
                              : tr("New in %1").arg(model->targetLabel()));
        return;
    }
    const history::State &state = mService->state();
    QStringList lines;
    for (const auto &[revision, change] : entries) {
        const history::Revision *r = state.revision(revision);
        const QString label = state.revisionLabel(revision);
        const QString message = r ? firstLine(r->message) : QString();
        QString line = message.isEmpty() ? label : tr("%1 · %2").arg(label, message);
        if (change == QLatin1String("untouched"))
            line = tr("%1 (%2 untouched)").arg(line, mObjectId);
        lines << line;
    }
    mHistory->setText(lines.isEmpty() ? tr("No earlier revision changed %1.").arg(mObjectId)
                                      : lines.join(QLatin1Char('\n')));
}

void ChangeDetailsPanel::applyTheme()
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    mTitle->setFont(scaledFont(font(), 17.0 / 13.0, QFont::Bold));
    mKind->setFont(scaledFont(font(), 12.0 / 13.0));
    const auto ink = [](QLabel *l, const QColor &color) {
        QPalette p = l->palette();
        p.setColor(QPalette::WindowText, color);
        l->setPalette(p);
    };
    ink(mKind, c.hintText);
    ink(mEmpty, c.hintText);
    ink(mReasonBy, c.hintText);
    ink(mReasonCaption, c.hintText);
    ink(mHistoryCaption, c.hintText);
    mReasonBy->setFont(scaledFont(font(), 12.0 / 13.0));
    // The table's header in the caption size, so "Working copy" fits a third of the panel.
    mFields->horizontalHeader()->setFont(chipFont(font()));
    // The values the table already shows take the theme's colors too.
    for (int r = 0; r < mFields->rowCount(); ++r) {
        if (QTableWidgetItem *base = mFields->item(r, 1))
            base->setForeground(c.changeRemovedChipText);
        if (QTableWidgetItem *target = mFields->item(r, 2))
            target->setForeground(c.changeAddedChipText);
    }
    if (mChipKind >= 0) {
        const ChangeKindColors k = changeKindColors(ChangeKind(mChipKind));
        const QFont f = chipFont(font());
        mChip->setFont(f);
        mChip->setStyleSheet(QStringLiteral("QLabel#changeDetailsChip { background: %1; color: %2; "
                                            "border-radius: %3px; padding: 2px 8px; }")
                                 .arg(k.chip.name(), k.chipText.name())
                                 .arg((QFontMetrics(f).height() + 4) / 2));
    }
}

} // namespace openswmmvis::ui
