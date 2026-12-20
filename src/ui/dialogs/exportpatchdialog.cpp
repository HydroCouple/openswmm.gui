/**
 * @file      exportpatchdialog.cpp
 * @brief     History › Export patch…: pick two states of the project and a title.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/exportpatchdialog.h"

#include "history/scenariohistory.h"
#include "ui/theme/themehelpers.h"

#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace openswmmvis::ui
{

namespace
{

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

} // namespace

ExportPatchDialog::ExportPatchDialog(QWidget *parent) : QDialog(parent)
{
    setObjectName(QStringLiteral("exportPatchDialog"));
    setWindowTitle(tr("Export patch"));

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
    mFrom = new QComboBox(this);
    mFrom->setObjectName(QStringLiteral("exportPatchFrom"));
    body->addWidget(fieldLabel(tr("&From"), mFrom, this));
    body->addWidget(mFrom);
    body->addSpacing(10);
    mTo = new QComboBox(this);
    mTo->setObjectName(QStringLiteral("exportPatchTo"));
    body->addWidget(fieldLabel(tr("&To"), mTo, this));
    body->addWidget(mTo);
    mProblem = new QLabel(this);
    mProblem->setObjectName(QStringLiteral("exportPatchProblem"));
    mProblem->setStyleSheet(theme::errorTextStyle());
    mProblem->hide();
    body->addWidget(mProblem);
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
    root->addLayout(body, 1);
    root->addWidget(rule());

    auto *footer = new QHBoxLayout;
    footer->setContentsMargins(20, 14, 20, 14);
    footer->setSpacing(10);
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
    connect(mFrom, &QComboBox::currentIndexChanged, this, [this] { validate(); });
    connect(mTo, &QComboBox::currentIndexChanged, this, [this] { validate(); });

    setTabOrder(mFrom, mTo);
    setTabOrder(mTo, mTitle);
    setTabOrder(mTitle, cancel);
    setTabOrder(cancel, mExport);
    validate();
    resize(480, sizeHint().height());
}

void ExportPatchDialog::setState(const history::State &state)
{
    using namespace history;
    mBaseRevision = state.status.baseRevisionId;
    mFrom->clear();
    mTo->clear();
    const QString base = state.revisionLabel(mBaseRevision);
    mFrom->addItem(base.isEmpty() ? tr("The working copy's base")
                                  : tr("%1, the working copy's base").arg(base),
                   QString());
    mFrom->setItemData(0, mBaseRevision, kRevisionRole);
    mTo->addItem(tr("Working copy"), QString());
    const auto add = [this](const QString &text, const QString &ref, const QString &revision) {
        for (QComboBox *box : {mFrom, mTo}) {
            box->addItem(text, ref);
            box->setItemData(box->count() - 1, revision, kRevisionRole);
        }
    };
    for (const ScenarioRef &r : state.refs)
        if (r.isScenario())
            add(tr("Scenario %1 (%2)").arg(r.name, state.revisionLabel(r.revisionId)), r.name,
                r.revisionId);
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
    validate();
}

QString ExportPatchDialog::fromRef() const
{
    return mFrom->currentData().toString();
}

QString ExportPatchDialog::toRef() const
{
    return mTo->currentData().toString();
}

QString ExportPatchDialog::title() const
{
    return mTitle->text().trimmed();
}

void ExportPatchDialog::validate()
{
    // The working copy (To's first entry) has no revision of its own: it may hold changes.
    const QString from = mFrom->currentData(kRevisionRole).toString();
    const QString to =
        mTo->currentIndex() > 0 ? mTo->currentData(kRevisionRole).toString() : QString();
    const bool same = !from.isEmpty() && from == to;
    mProblem->setText(same ? tr("From and To are the same revision: the patch would be empty.")
                           : QString());
    mProblem->setVisible(same);
    mExport->setEnabled(mFrom->count() > 0 && !same);
}

} // namespace openswmmvis::ui
