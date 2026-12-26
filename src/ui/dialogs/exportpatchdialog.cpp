/**
 * @file      exportpatchdialog.cpp
 * @brief     History › Export patch…: pick two states of the project and a title, or one patch
 *            per revision into a folder (screen 17, G17).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/exportpatchdialog.h"

#include "history/exportseriesmodel.h"
#include "history/scenariohistory.h"
#include "ui/theme/themehelpers.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QVBoxLayout>

namespace openswmmvis::ui
{

namespace
{

using history::ExportSeriesModel;

QFont scaled(QFont f, qreal factor, QFont::Weight weight = QFont::Normal)
{
    f.setPointSizeF(f.pointSizeF() * factor);
    f.setWeight(weight);
    return f;
}

QLabel *fieldLabel(const QString &text, QWidget *buddy, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setFont(scaled(label->font(), 1.0, QFont::DemiBold));
    label->setBuddy(buddy);
    return label;
}

/// Item data: the ref, and the revision it names (to tell two names of one state apart).
constexpr int kRevisionRole = Qt::UserRole + 1;
/// To's entries: the scenario whose line a series follows; empty for a milestone or revision.
constexpr int kLineRole = Qt::UserRole + 2;

/// The Revision column: "R4 Upsize C4 and C5" in bold and plain, its author, date and objects
/// below in the hint color.
class RevisionDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &) const override
    {
        return {240, option.fontMetrics.height() * 2 + 18};
    }

    void paint(QPainter *p, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        const ThemeColors &c = ThemeManager::instance()->colors();
        p->save();
        const QRect r = option.rect.adjusted(10, 8, -10, -8);
        const QFont bold = scaled(option.font, 1.0, QFont::DemiBold);
        const QFont small = scaled(option.font, 12.0 / 13.0);
        const QString label = index.data(ExportSeriesModel::LabelRole).toString();
        const QString message = index.data(ExportSeriesModel::MessageRole).toString();
        const int labelWidth = QFontMetrics(bold).horizontalAdvance(label);
        const int line = option.fontMetrics.height();
        p->setFont(bold);
        p->setPen(c.text);
        p->drawText(QRect(r.left(), r.top(), labelWidth, line), Qt::AlignLeft | Qt::AlignVCenter,
                    label);
        p->setFont(option.font);
        const QRect rest(r.left() + labelWidth + 6, r.top(), r.width() - labelWidth - 6, line);
        p->drawText(rest, Qt::AlignLeft | Qt::AlignVCenter,
                    option.fontMetrics.elidedText(message, Qt::ElideRight, rest.width()));
        p->setFont(small);
        p->setPen(c.hintText);
        p->drawText(QRect(r.left(), r.top() + line + 2, r.width(), line),
                    Qt::AlignLeft | Qt::AlignVCenter,
                    index.data(ExportSeriesModel::DetailRole).toString());
        p->restore();
    }
};

} // namespace

ExportPatchDialog::ExportPatchDialog(QWidget *parent) : QDialog(parent)
{
    setObjectName(QStringLiteral("exportPatchDialog"));
    setWindowTitle(tr("Export patch"));
    mSeriesModel = new ExportSeriesModel(this);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    const auto rule = [this] {
        auto *line = new QFrame(this);
        line->setFrameShape(QFrame::HLine);
        line->setFrameShadow(QFrame::Plain);
        return line;
    };

    auto *title = new QLabel(tr("Export patch"), this);
    title->setObjectName(QStringLiteral("exportPatchHeading"));
    title->setFont(scaled(title->font(), 16.0 / 13.0, QFont::DemiBold));
    auto *header = new QVBoxLayout;
    header->setContentsMargins(20, 16, 20, 16);
    header->setSpacing(4);
    header->addWidget(title);
    auto *intro = new QLabel(
        tr("Writes the changes from one state of the project to another as a patch file, which "
           "another project can apply."),
        this);
    intro->setWordWrap(true);
    theme::applyHintRole(intro);
    header->addWidget(intro);
    root->addLayout(header);
    root->addWidget(rule());

    auto *body = new QVBoxLayout;
    body->setContentsMargins(20, 16, 20, 16);
    body->setSpacing(6);
    // From and To side by side.
    auto *ends = new QGridLayout;
    ends->setHorizontalSpacing(14);
    ends->setVerticalSpacing(6);
    mFrom = new QComboBox(this);
    mFrom->setObjectName(QStringLiteral("exportPatchFrom"));
    mTo = new QComboBox(this);
    mTo->setObjectName(QStringLiteral("exportPatchTo"));
    ends->addWidget(fieldLabel(tr("&From"), mFrom, this), 0, 0);
    ends->addWidget(fieldLabel(tr("&To"), mTo, this), 0, 1);
    ends->addWidget(mFrom, 1, 0);
    ends->addWidget(mTo, 1, 1);
    ends->setColumnStretch(0, 1);
    ends->setColumnStretch(1, 1);
    body->addLayout(ends);
    mProblem = new QLabel(this);
    mProblem->setObjectName(QStringLiteral("exportPatchProblem"));
    mProblem->setStyleSheet(theme::errorTextStyle());
    mProblem->setWordWrap(true);
    mProblem->hide();
    body->addWidget(mProblem);
    body->addSpacing(10);

    // One patch per revision.
    mSeriesBox = new QFrame(this);
    mSeriesBox->setObjectName(QStringLiteral("exportPatchSeriesBox"));
    auto *box = new QVBoxLayout(mSeriesBox);
    box->setContentsMargins(14, 10, 14, 12);
    box->setSpacing(4);
    mSeries = new QCheckBox(tr("&One patch per revision"), mSeriesBox);
    mSeries->setObjectName(QStringLiteral("exportPatchSeries"));
    mSeries->setFont(scaled(mSeries->font(), 1.0, QFont::DemiBold));
    mSeriesText = new QLabel(mSeriesBox);
    mSeriesText->setObjectName(QStringLiteral("exportPatchSeriesText"));
    mSeriesText->setWordWrap(true);
    mSeriesText->setContentsMargins(24, 0, 0, 0);
    box->addWidget(mSeries);
    box->addWidget(mSeriesText);
    body->addWidget(mSeriesBox);
    body->addSpacing(10);

    mTitle = new QLineEdit(this);
    mTitle->setObjectName(QStringLiteral("exportPatchTitle"));
    mTitle->setPlaceholderText(tr("The newest revision's message"));
    auto *titleRow = new QHBoxLayout;
    titleRow->setSpacing(4);
    titleRow->addWidget(fieldLabel(tr("T&itle"), mTitle, this));
    auto *optional = new QLabel(tr("(optional)"), this);
    theme::applyHintRole(optional);
    titleRow->addWidget(optional);
    titleRow->addStretch(1);
    body->addLayout(titleRow);
    body->addWidget(mTitle);

    // The series' patches and its folder.
    mPatches = new QWidget(this);
    auto *patches = new QVBoxLayout(mPatches);
    patches->setContentsMargins(0, 10, 0, 0);
    patches->setSpacing(6);
    auto *patchesHead = new QHBoxLayout;
    patchesHead->setSpacing(8);
    mPatchTable = new QTableView(mPatches);
    mPatchTable->setObjectName(QStringLiteral("exportPatchPatches"));
    mPatchTable->setAccessibleName(tr("Patches"));
    patchesHead->addWidget(fieldLabel(tr("&Patches"), mPatchTable, mPatches));
    mPatchesHint = new QLabel(mPatches);
    mPatchesHint->setObjectName(QStringLiteral("exportPatchPatchesHint"));
    theme::applyHintRole(mPatchesHint);
    patchesHead->addWidget(mPatchesHint, 1);
    patches->addLayout(patchesHead);
    mPatchTable->setModel(mSeriesModel);
    mPatchTable->setItemDelegateForColumn(ExportSeriesModel::RevisionColumn,
                                          new RevisionDelegate(mPatchTable));
    mPatchTable->verticalHeader()->hide();
    mPatchTable->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    mPatchTable->setSelectionMode(QAbstractItemView::NoSelection);
    mPatchTable->setFocusPolicy(Qt::TabFocus);
    mPatchTable->setShowGrid(false);
    mPatchTable->setWordWrap(false);
    mPatchTable->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    mPatchTable->horizontalHeader()->setSectionResizeMode(ExportSeriesModel::NumberColumn,
                                                          QHeaderView::Fixed);
    mPatchTable->horizontalHeader()->setSectionResizeMode(ExportSeriesModel::RevisionColumn,
                                                          QHeaderView::Fixed);
    mPatchTable->horizontalHeader()->setSectionResizeMode(ExportSeriesModel::FileColumn,
                                                          QHeaderView::Stretch);
    mPatchTable->setColumnWidth(ExportSeriesModel::NumberColumn, 72);
    mPatchTable->setColumnWidth(ExportSeriesModel::RevisionColumn, 300);
    mPatchTable->setTextElideMode(Qt::ElideMiddle); // a long file name keeps its number
    mPatchTable->verticalHeader()->setDefaultSectionSize(
        RevisionDelegate().sizeHint(QStyleOptionViewItem(), {}).height());
    patches->addWidget(mPatchTable);

    mFolderRow = new QWidget(mPatches);
    auto *folderRow = new QVBoxLayout(mFolderRow);
    folderRow->setContentsMargins(0, 12, 0, 0);
    folderRow->setSpacing(6);
    mFolder = new QLineEdit(mFolderRow);
    mFolder->setObjectName(QStringLiteral("exportPatchFolder"));
    folderRow->addWidget(fieldLabel(tr("Fol&der"), mFolder, mFolderRow));
    auto *folderPick = new QHBoxLayout;
    folderPick->setSpacing(8);
    folderPick->addWidget(mFolder, 1);
    auto *choose = new QPushButton(tr("&Choose…"), mFolderRow);
    choose->setObjectName(QStringLiteral("exportPatchChooseFolder"));
    choose->setAutoDefault(false);
    folderPick->addWidget(choose);
    folderRow->addLayout(folderPick);
    patches->addWidget(mFolderRow);

    mUncommittedNote = new QLabel(mPatches);
    mUncommittedNote->setObjectName(QStringLiteral("exportPatchUncommitted"));
    mUncommittedNote->setWordWrap(true);
    patches->addSpacing(6);
    patches->addWidget(mUncommittedNote);
    body->addWidget(mPatches, 1);
    root->addLayout(body, 1);
    root->addWidget(rule());

    auto *footer = new QHBoxLayout;
    footer->setContentsMargins(20, 14, 20, 14);
    footer->setSpacing(10);
    mCount = new QLabel(this);
    mCount->setObjectName(QStringLiteral("exportPatchCount"));
    theme::applyHintRole(mCount);
    footer->addWidget(mCount);
    footer->addStretch(1);
    auto *cancel = new QPushButton(tr("Cancel"), this);
    cancel->setObjectName(QStringLiteral("exportPatchCancel"));
    cancel->setAutoDefault(false);
    mExport = new QPushButton(tr("E&xport…"), this);
    mExport->setObjectName(QStringLiteral("exportPatchExport"));
    mExport->setDefault(true);
    footer->addWidget(cancel);
    footer->addWidget(mExport);
    root->addLayout(footer);

    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(mExport, &QPushButton::clicked, this, &QDialog::accept);
    connect(choose, &QPushButton::clicked, this, &ExportPatchDialog::chooseFolder);
    connect(mFrom, &QComboBox::currentIndexChanged, this, [this] { showSeries(); });
    connect(mTo, &QComboBox::currentIndexChanged, this, [this] { showSeries(); });
    connect(mSeries, &QCheckBox::toggled, this, [this] { showSeries(); });
    connect(mFolder, &QLineEdit::textChanged, this, [this] { validate(); });
    connect(mSeriesModel, &QAbstractItemModel::dataChanged, this, [this] { validate(); });
    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this,
            &ExportPatchDialog::applyTheme);

    setTabOrder(mFrom, mTo);
    setTabOrder(mTo, mSeries);
    setTabOrder(mSeries, mTitle);
    setTabOrder(mTitle, mPatchTable);
    setTabOrder(mPatchTable, mFolder);
    setTabOrder(mFolder, choose);
    setTabOrder(choose, cancel);
    setTabOrder(cancel, mExport);
    applyTheme();
    showSeries();
    resize(760, sizeHint().height());
}

void ExportPatchDialog::setState(const history::State &state)
{
    using namespace history;
    mBaseRevision = state.status.baseRevisionId;
    mScenario = state.status.scenario;
    mUncommitted = state.status.dirty ? std::max(1, state.changedObjects()) : 0;
    mSeriesModel->setState(state);
    const QSignalBlocker fromBlock(mFrom), toBlock(mTo);
    mFrom->clear();
    mTo->clear();
    const QString base = state.revisionLabel(mBaseRevision);
    mFrom->addItem(base.isEmpty() ? tr("The working copy's base")
                                  : tr("%1, the working copy's base").arg(base),
                   QString());
    mFrom->setItemData(0, mBaseRevision, kRevisionRole);
    mTo->addItem(tr("Working copy"), QString());
    mTo->setItemData(0, mBaseRevision, kRevisionRole); // a series ends at its base
    mTo->setItemData(0, mScenario, kLineRole);
    const auto add = [this](const QString &text, const QString &ref, const QString &revision,
                            const QString &line = QString()) {
        for (QComboBox *box : {mFrom, mTo}) {
            box->addItem(text, ref);
            box->setItemData(box->count() - 1, revision, kRevisionRole);
        }
        mTo->setItemData(mTo->count() - 1, line, kLineRole);
    };
    for (const ScenarioRef &r : state.refs)
        if (r.isScenario())
            add(tr("Scenario %1 (%2)").arg(r.name, state.revisionLabel(r.revisionId)), r.name,
                r.revisionId, r.name);
    for (const ScenarioRef &r : state.refs)
        if (!r.isScenario())
            add(tr("Milestone %1 (%2)").arg(r.name, state.revisionLabel(r.revisionId)), r.name,
                r.revisionId);
    for (const Revision &r : state.revisions) // newest first
        add(tr("%1 · %2").arg(state.revisionLabel(r.id),
                              r.message.section(QLatin1Char('\n'), 0, 0)),
            r.id, r.id);
    mFrom->setCurrentIndex(0);
    mTo->setCurrentIndex(0);
    showSeries();
}

QString ExportPatchDialog::fromRef() const
{
    const QString ref = mFrom->currentData().toString();
    return ref.isEmpty() && isSeries() ? mFrom->currentData(kRevisionRole).toString() : ref;
}

QString ExportPatchDialog::toRef() const
{
    return mTo->currentData().toString();
}

QString ExportPatchDialog::title() const
{
    return isSeries() ? QString() : mTitle->text().trimmed();
}

bool ExportPatchDialog::isSeries() const
{
    return mSeries->isChecked();
}

void ExportPatchDialog::setSeries(bool series)
{
    mSeries->setChecked(series);
}

QString ExportPatchDialog::folder() const
{
    return mFolder->text().trimmed();
}

void ExportPatchDialog::setFolder(const QString &folder)
{
    mFolder->setText(folder);
}

void ExportPatchDialog::chooseFolder()
{
    const QString chosen =
        QFileDialog::getExistingDirectory(this, tr("Folder for the patches"), folder());
    if (!chosen.isEmpty())
        mFolder->setText(chosen);
}

void ExportPatchDialog::showSeries()
{
    const bool series = isSeries();
    const QString from = mFrom->currentData(kRevisionRole).toString();
    const QString to = mTo->currentData(kRevisionRole).toString();
    // The line a series follows: To's scenario when it names one.
    const QString toRef = mTo->currentData().toString();
    const QString line = mTo->currentData(kLineRole).toString();
    const QString fromLabel = mSeriesModel->label(from);
    const QString toLabel = mSeriesModel->label(to);
    mSeriesText->setText(
        line.isEmpty()
            ? tr("Writes a numbered patch for each revision after %1 up to %2, each titled with "
                 "its revision's message and keeping its author. Another project applies them in "
                 "order, one revision each.")
                  .arg(fromLabel, toLabel)
            : tr("Writes a numbered patch for each revision on %1's line after %2, each titled "
                 "with its revision's message and keeping its author. Another project applies "
                 "them in order, one revision each.")
                  .arg(line, fromLabel));
    mTitle->setEnabled(!series);
    mTitle->setPlaceholderText(series ? tr("Each patch is titled with its revision's message")
                                      : tr("The newest revision's message"));
    mPatches->setVisible(series);
    if (series) {
        mSeriesModel->setRange(from, to);
        const int n = mSeriesModel->rowCount();
        const QString range = n == 1 ? tr("1 revision") : tr("%1 revisions").arg(n);
        mPatchesHint->setText(
            mSeriesModel->problem().isEmpty()
                ? (line.isEmpty()
                       ? tr("%1 from %2 to %3").arg(range, fromLabel, toLabel)
                       : tr("%1 from %2 to %3 on %4's line").arg(range, fromLabel, toLabel, line))
                : QString());
        fitPatchTable();
        // Uncommitted changes are never in a series (owner, M-1).
        const bool working =
            mTo->currentIndex() == 0 || (!mScenario.isEmpty() && toRef == mScenario);
        mUncommittedNote->setVisible(working && mUncommitted > 0);
        const QString who = mScenario.isEmpty() ? tr("The working copy") : mScenario;
        mUncommittedNote->setText(
            (mUncommitted == 1 ? tr("%1 has 1 uncommitted change.").arg(who)
                               : tr("%1 has %2 uncommitted changes.").arg(who).arg(mUncommitted)) +
            QLatin1Char(' ') +
            tr("They are not in the series: commit them first to include them."));
        emit seriesRangeChanged();
    }
    validate();
    if (isVisible())
        adjustSize();
}

void ExportPatchDialog::fitPatchTable()
{
    const int rows = std::min(mSeriesModel->rowCount(), 5);
    mPatchTable->setFixedHeight(mPatchTable->horizontalHeader()->sizeHint().height() +
                                2 * mPatchTable->frameWidth() +
                                rows * mPatchTable->verticalHeader()->defaultSectionSize());
}

void ExportPatchDialog::showEvent(QShowEvent *event)
{
    QDialog::showEvent(event);
    fitPatchTable();
}

void ExportPatchDialog::validate()
{
    if (isSeries()) {
        const QString problem = mSeriesModel->problem();
        const int files = mSeriesModel->patchCount();
        const int objects = mSeriesModel->objectCount();
        mProblem->setText(problem);
        mProblem->setVisible(!problem.isEmpty());
        mCount->setText(problem.isEmpty()
                            ? (files == 1 ? tr("1 file") : tr("%1 files").arg(files)) +
                                  QStringLiteral(", ") +
                                  (objects == 1 ? tr("1 changed object")
                                                : tr("%1 changed objects").arg(objects))
                            : QString());
        mCount->setVisible(true);
        mExport->setText(files == 1 ? tr("E&xport 1 patch") : tr("E&xport %1 patches").arg(files));
        mExport->setEnabled(problem.isEmpty() && files > 0 && !folder().isEmpty());
        return;
    }
    // The working copy (To's first entry) has no revision of its own: it may hold changes.
    const QString from = mFrom->currentData(kRevisionRole).toString();
    const QString to =
        mTo->currentIndex() > 0 ? mTo->currentData(kRevisionRole).toString() : QString();
    const bool same = !from.isEmpty() && from == to;
    mProblem->setText(same ? tr("From and To are the same revision: the patch would be empty.")
                           : QString());
    mProblem->setVisible(same);
    mCount->clear();
    mCount->setVisible(false);
    mExport->setText(tr("E&xport…"));
    mExport->setEnabled(mFrom->count() > 0 && !same);
}

void ExportPatchDialog::applyTheme()
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    mSeriesBox->setStyleSheet(
        QStringLiteral("QFrame#exportPatchSeriesBox { border: 1px solid %1; border-radius: 8px;"
                       " background-color: %2; }")
            .arg(c.accent.name(), c.accentSoft.name()));
    mSeriesText->setStyleSheet(QStringLiteral("color: %1;").arg(c.accentInk.name()));
    mUncommittedNote->setStyleSheet(theme::bannerStyle(theme::Banner::Info) +
                                    QStringLiteral(" border-radius: 6px; padding: 8px 12px;"));
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    mono.setPointSizeF(font().pointSizeF() * 12.0 / 13.0);
    mPatchTable->setStyleSheet(
        QStringLiteral("QTableView { border: 1px solid %1; border-radius: 6px; }")
            .arg(c.border.name()));
    mFolder->setFont(mono);
}

} // namespace openswmmvis::ui
