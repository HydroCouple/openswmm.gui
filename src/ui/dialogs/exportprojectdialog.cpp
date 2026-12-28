/**
 * @file      exportprojectdialog.cpp
 * @brief     File › Export project… (screen 23, G27).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/exportprojectdialog.h"

#include "history/cleanupmodel.h"
#include "history/exportprojectmodel.h"
#include "ui/theme/themehelpers.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

#include <QCheckBox>
#include <QClipboard>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalBlocker>
#include <QTableView>
#include <QVBoxLayout>

namespace openswmmvis::ui
{

namespace
{

using history::CleanUpModel;
using history::ExportProjectModel;
using history::ExportRuns;

/// Rows of the table of files on screen before it scrolls.
constexpr int kVisibleFiles = 4;
/// Input files named before "and N more".
constexpr int kNamedInputs = 4;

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

ExportProjectDialog::ExportProjectDialog(ExportProjectModel *model, bool unsaved, QWidget *parent)
    : QDialog(parent), mModel(model), mUnsaved(unsaved)
{
    setObjectName(QStringLiteral("exportProjectDialog"));
    setWindowTitle(tr("Export project"));
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    const auto rule = [this] {
        auto *line = new QFrame(this);
        line->setFrameShape(QFrame::HLine);
        line->setFrameShadow(QFrame::Plain);
        return line;
    };

    const QFileInfo project(model->projectPath());
    auto *title = new QLabel(tr("Export project"), this);
    title->setFont(scaled(title->font(), 16.0 / 13.0, QFont::DemiBold));
    auto *subtitle =
        new QLabel(QStringList{project.fileName(), CleanUpModel::sizeText(project.size()),
                               tr("one file to send or archive")}
                       .join(QStringLiteral(" · ")),
                   this);
    subtitle->setObjectName(QStringLiteral("exportProjectSubtitle"));
    subtitle->setFont(scaled(subtitle->font(), 12.0 / 13.0));
    theme::applyHintRole(subtitle);
    auto *header = new QVBoxLayout;
    header->setContentsMargins(20, 14, 20, 14);
    header->setSpacing(3);
    header->addWidget(title);
    header->addWidget(subtitle);
    root->addLayout(header);
    root->addWidget(rule());

    mBody = new QWidget(this);
    auto *body = new QVBoxLayout(mBody);
    body->setContentsMargins(20, 16, 20, 16);
    body->setSpacing(12);
    root->addWidget(mBody, 1);

    auto *where = new QHBoxLayout;
    where->setSpacing(10);
    mPath = new QLineEdit(QDir::toNativeSeparators(model->path()), this);
    mPath->setObjectName(QStringLiteral("exportProjectPath"));
    auto *caption = new QLabel(tr("&Save to"), this);
    caption->setBuddy(mPath);
    mBrowse = new QPushButton(tr("&Browse…"), this);
    mBrowse->setObjectName(QStringLiteral("exportProjectBrowse"));
    mBrowse->setAutoDefault(false);
    where->addWidget(caption);
    where->addWidget(mPath, 1);
    where->addWidget(mBrowse);
    body->addLayout(where);

    QVBoxLayout *part = nullptr;
    addPart(body, tr("Model and its input files"), "exportProjectModel", &mAlways, &mModelTotal,
            &part);
    mAlways->setChecked(true);
    mAlways->setEnabled(false);
    mAlways->setToolTip(tr("Always in the export"));
    mModelText = wrapped(this, "exportProjectModelText");
    part->addWidget(mModelText);

    addPart(body, tr("Scenarios and history"), "exportProjectHistory", &mHistory, &mHistoryTotal,
            &part);
    mHistoryText = wrapped(this, "exportProjectHistoryText");
    part->addWidget(mHistoryText);

    addPart(body, tr("Runs and their results"), "exportProjectRuns", &mRuns, &mRunsTotal, &part);
    const auto choice = [&](const char *name, QRadioButton **button, QLabel **size) {
        auto *row = new QHBoxLayout;
        *button = new QRadioButton(this);
        (*button)->setObjectName(QLatin1String(name));
        *size = new QLabel(this);
        row->addWidget(*button, 1);
        row->addWidget(*size);
        part->addLayout(row);
    };
    choice("exportProjectAllRuns", &mAllRuns, &mAllRunsSize);
    choice("exportProjectNewestRuns", &mNewestRuns, &mNewestRunsSize);

    mResultFiles = new QCheckBox(this);
    mResultFiles->setObjectName(QStringLiteral("exportProjectResultFiles"));
    mResultFiles->setToolTip(tr("Without them, the runs are listed but their results cannot be "
                                "opened from the copy"));
    part->addWidget(mResultFiles);

    // What cannot go in.
    mOutside = new QFrame(mBody);
    mOutside->setObjectName(QStringLiteral("exportProjectOutside"));
    auto *outside = new QVBoxLayout(mOutside);
    outside->setContentsMargins(14, 10, 14, 12);
    outside->setSpacing(8);
    auto *head = new QHBoxLayout;
    auto *mark = new QLabel(QStringLiteral("⚠"), mOutside);
    mark->setAccessibleName(tr("Warning"));
    auto *not_in = new QLabel(tr("Not in the exported file"), mOutside);
    not_in->setFont(scaled(not_in->font(), 1.0, QFont::DemiBold));
    auto *copy = new QPushButton(tr("Copy &list"), mOutside);
    copy->setObjectName(QStringLiteral("exportProjectCopyList"));
    copy->setAutoDefault(false);
    copy->setToolTip(tr("Copy the files' locations to the clipboard"));
    head->addWidget(mark);
    head->addWidget(not_in, 1);
    head->addWidget(copy);
    outside->addLayout(head);
    auto *why = wrapped(mOutside, "exportProjectOutsideText");
    why->setText(tr("The project uses these files where they are. Send them separately if they "
                    "are needed."));
    outside->addWidget(why);
    mTable = new QTableView(mOutside);
    mTable->setObjectName(QStringLiteral("exportProjectFiles"));
    mTable->setAccessibleName(tr("Files that are not in the exported file"));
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
    columns->setSectionResizeMode(ExportProjectModel::Name, QHeaderView::Stretch);
    columns->setSectionResizeMode(ExportProjectModel::What, QHeaderView::ResizeToContents);
    columns->setSectionResizeMode(ExportProjectModel::Size, QHeaderView::ResizeToContents);
    outside->addWidget(mTable);
    body->addWidget(mOutside);

    mBanner = new QFrame(this);
    mBanner->setObjectName(QStringLiteral("exportProjectBanner"));
    auto *banner = new QHBoxLayout(mBanner);
    banner->setContentsMargins(12, 8, 12, 8);
    banner->setSpacing(10);
    auto *note = new QLabel(QStringLiteral("ⓘ"), mBanner);
    note->setAccessibleName(tr("Note"));
    banner->addWidget(note, 0, Qt::AlignTop);
    mBannerText = new QLabel(mBanner);
    mBannerText->setObjectName(QStringLiteral("exportProjectBannerText"));
    mBannerText->setWordWrap(true);
    banner->addWidget(mBannerText, 1);
    body->addWidget(mBanner);
    body->addStretch(1);
    root->addWidget(rule());

    auto *footer = new QHBoxLayout;
    footer->setContentsMargins(20, 14, 20, 14);
    footer->setSpacing(10);
    mSummary = wrapped(this, "exportProjectSummary");
    footer->addWidget(mSummary, 1);
    mCancel = new QPushButton(tr("Cancel"), this);
    mCancel->setObjectName(QStringLiteral("exportProjectCancel"));
    mCancel->setAutoDefault(false);
    mExport = new QPushButton(tr("&Export"), this);
    mExport->setObjectName(QStringLiteral("exportProjectExport"));
    mExport->setDefault(true);
    footer->addWidget(mCancel);
    footer->addWidget(mExport);
    root->addLayout(footer);

    mHistory->setChecked(model->withHistory() && model->hasHistory());
    mRuns->setChecked(model->runs() != ExportRuns::None && model->report().runs > 0);
    mNewestRuns->setChecked(model->runs() == ExportRuns::Newest);
    mAllRuns->setChecked(!mNewestRuns->isChecked());
    mResultFiles->setChecked(model->withResultFiles());
    connect(mPath, &QLineEdit::textChanged, this, [this](const QString &text) {
        mFailure.clear();
        mModel->setPath(QDir::fromNativeSeparators(text));
    });
    connect(mBrowse, &QPushButton::clicked, this, &ExportProjectDialog::browse);
    connect(mHistory, &QCheckBox::toggled, model, &ExportProjectModel::setWithHistory);
    const auto runs = [this] {
        mModel->setRuns(!mRuns->isChecked()        ? ExportRuns::None
                        : mNewestRuns->isChecked() ? ExportRuns::Newest
                                                   : ExportRuns::All);
    };
    connect(mRuns, &QCheckBox::toggled, this, runs);
    connect(mNewestRuns, &QRadioButton::toggled, this, runs);
    connect(mResultFiles, &QCheckBox::toggled, model, &ExportProjectModel::setWithResultFiles);
    connect(copy, &QPushButton::clicked, this,
            [this] { QGuiApplication::clipboard()->setText(mModel->listText()); });
    connect(model, &ExportProjectModel::changed, this, &ExportProjectDialog::refresh);
    connect(mCancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(mExport, &QPushButton::clicked, this, &ExportProjectDialog::exportRequested);
    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this,
            &ExportProjectDialog::applyTheme);
    applyTheme();
    resize(720, sizeHint().height());
}

QFrame *ExportProjectDialog::addPart(QVBoxLayout *to, const QString &title, const char *name,
                                     QCheckBox **check, QLabel **total, QVBoxLayout **body)
{
    auto *card = new QFrame(mBody);
    card->setObjectName(QStringLiteral("exportProjectPart"));
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(1, 1, 1, 1);
    layout->setSpacing(0);
    auto *head = new QFrame(card);
    head->setObjectName(QStringLiteral("exportProjectPartHeader"));
    auto *row = new QHBoxLayout(head);
    row->setContentsMargins(14, 9, 14, 9);
    row->setSpacing(10);
    *check = new QCheckBox(title, head);
    (*check)->setObjectName(QLatin1String(name));
    (*check)->setFont(scaled((*check)->font(), 1.0, QFont::DemiBold));
    row->addWidget(*check, 1);
    *total = new QLabel(head);
    (*total)->setObjectName(QLatin1String(name) + QStringLiteral("Total"));
    (*total)->setFont(scaled((*total)->font(), 1.0, QFont::DemiBold));
    row->addWidget(*total);
    layout->addWidget(head);
    auto *content = new QVBoxLayout;
    content->setContentsMargins(14, 10, 14, 12);
    content->setSpacing(6);
    layout->addLayout(content);
    *body = content;
    to->addWidget(card);
    return card;
}

void ExportProjectDialog::browse()
{
    // Replacing a file is asked about once, when the export starts.
    const QString path = QFileDialog::getSaveFileName(this, tr("Export project"), mModel->path(),
                                                      tr("GeoPackage projects (*.gpkg)"), nullptr,
                                                      QFileDialog::DontConfirmOverwrite);
    if (!path.isEmpty())
        mPath->setText(QDir::toNativeSeparators(path));
}

void ExportProjectDialog::setExporting(bool on)
{
    mExporting = on;
    if (on)
        mFailure.clear();
    refresh();
}

void ExportProjectDialog::setFailure(const QString &message)
{
    mFailure = message;
    refresh();
}

void ExportProjectDialog::reject()
{
    if (!mExporting)
        QDialog::reject();
}

void ExportProjectDialog::refresh()
{
    const ExportProjectModel &m = *mModel;
    const history::ExportReport &r = m.report();
    const auto size = &CleanUpModel::sizeText;

    mModelTotal->setText(size(r.modelBytes));
    const QStringList files = m.storedFiles();
    QString text;
    if (files.isEmpty()) {
        text = tr("The working copy as last saved. It reads no input files.");
    } else {
        QStringList named;
        for (const QString &f : files.mid(0, kNamedInputs))
            named << bold(f);
        QString list = named.join(QStringLiteral(", "));
        if (files.size() > kNamedInputs)
            list = tr("%1 and %2 more").arg(list).arg(files.size() - kNamedInputs);
        text = (files.size() == 1
                    ? tr("The working copy as last saved, with its input file inside: %1.")
                    : tr("The working copy as last saved, with its %1 input files inside: %2.")
                          .arg(files.size()))
                   .arg(list);
    }
    if (mUnsaved)
        text += QLatin1Char(' ') + tr("Your unsaved changes are not in it; save first to include "
                                      "them.");
    mModelText->setText(text);

    const auto count = [](int n, const QString &one, const QString &many) {
        return n == 1 ? one : many.arg(n);
    };
    mHistoryTotal->setText(m.hasHistory() ? size(r.historyBytes) : tr("none"));
    mHistoryText->setText(
        m.hasHistory()
            ? tr("%1, %2 and %3, with their messages and authors. Without it, the copy holds the "
                 "working copy alone.")
                  .arg(count(r.scenarios, tr("1 scenario"), tr("%1 scenarios")),
                       count(r.milestones, tr("1 milestone"), tr("%1 milestones")),
                       count(r.revisions, tr("1 revision"), tr("%1 revisions")))
            : tr("This project has no revisions yet."));

    mRunsTotal->setText(r.runs == 0 ? tr("none") : size(r.runBytes));
    mAllRuns->setText(count(r.runs, tr("&The only run"), tr("&All %1 runs")));
    mAllRunsSize->setText(size(r.runBytes));
    mNewestRuns->setText(m.hasHistory() ? tr("The &newest run of each scenario and milestone (%1)")
                                              .arg(count(r.newestRuns, tr("1 run"), tr("%1 runs")))
                                        : tr("The &newest run"));
    mNewestRunsSize->setText(size(r.newestRunBytes));

    const bool idle = !mExporting;
    const bool runs = m.withHistory() && r.runs > 0;
    mPath->setEnabled(idle);
    mBrowse->setEnabled(idle);
    mHistory->setEnabled(idle && m.hasHistory());
    mRuns->setEnabled(idle && runs);
    mAllRuns->setEnabled(idle && runs && mRuns->isChecked());
    mNewestRuns->setEnabled(idle && runs && mRuns->isChecked());
    for (QWidget *w : {static_cast<QWidget *>(mAllRuns), static_cast<QWidget *>(mAllRunsSize)})
        w->setVisible(r.runs > 0);
    for (QWidget *w :
         {static_cast<QWidget *>(mNewestRuns), static_cast<QWidget *>(mNewestRunsSize)})
        w->setVisible(r.runs > r.newestRuns);
    const qint64 resultFiles = m.resultFileBytes();
    mResultFiles->setVisible(r.resultFileBytes > 0);
    mResultFiles->setEnabled(idle && resultFiles > 0);
    mResultFiles->setText(resultFiles > 0 ? tr("Copy their &HDF5 result files (%1)")
                                                .arg(size(resultFiles))
                                          : tr("Copy their &HDF5 result files"));
    mCancel->setEnabled(idle);

    const int shown = qMin(m.rowCount(), kVisibleFiles);
    mOutside->setVisible(shown > 0);
    mTable->setVerticalScrollBarPolicy(m.rowCount() > kVisibleFiles ? Qt::ScrollBarAlwaysOn
                                                                    : Qt::ScrollBarAlwaysOff);
    mTable->setFixedHeight(shown * mTable->verticalHeader()->defaultSectionSize() + 2);

    const QString problem = m.problem();
    const bool bad = !mFailure.isEmpty() || (idle && !problem.isEmpty());
    mBannerText->setText(
        !mFailure.isEmpty() ? mFailure
        : mExporting        ? tr("Exporting. This can take a while for a large project.")
        : bad               ? problem
                            : tr("Input files are stored by name, without this computer's folders. "
                                               "Authors' names stay in the history. Your project is not changed.") +
                    (resultFiles > 0 && m.withResultFiles()
                         ? QLatin1Char(' ') + tr("Results kept in HDF5 files go into a .results "
                                                 "folder beside the copy: send both.")
                         : QString()));
    mBanner->setStyleSheet(
        QStringLiteral("QFrame#exportProjectBanner { %1 border-radius: 6px; } QLabel { %1 }")
            .arg(theme::bannerStyle(bad ? theme::Banner::Error : theme::Banner::Info)));

    mSummary->setText(
        m.diskFree() < 0 ? tr("About %1.").arg(bold(size(m.bytes())))
                         : tr("About %1; %2 free.").arg(bold(size(m.bytes())), size(m.diskFree())));
    mExport->setEnabled(idle && problem.isEmpty());
}

void ExportProjectDialog::applyTheme()
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    mBody->setStyleSheet(
        QStringLiteral("QFrame#exportProjectPart { border: 1px solid %1; border-radius: 8px; }"
                       " QFrame#exportProjectPartHeader { background-color: %2; border: none;"
                       " border-bottom: 1px solid %3; border-top-left-radius: 7px;"
                       " border-top-right-radius: 7px; }"
                       " QFrame#exportProjectOutside { border: 1px solid %4; border-radius: 8px; }"
                       " QTableView::item { padding: 0px 10px; }")
            .arg(c.accent.name(), c.accentSoft.name(), c.border.name(), c.warning.name()));
    mExport->setStyleSheet(
        QStringLiteral("QPushButton:enabled { background-color: %1; color: %2; border: none;"
                       " border-radius: 6px; padding: 6px 16px; font-weight: 600; }"
                       " QPushButton:enabled:focus { border: 2px solid %3; }")
            .arg(c.accent.name(), c.accentText.name(), c.focusRing.name()));
    refresh();
}

} // namespace openswmmvis::ui
