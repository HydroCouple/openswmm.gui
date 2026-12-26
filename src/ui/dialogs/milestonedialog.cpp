/**
 * @file      milestonedialog.cpp
 * @brief     History › Milestone…: name a revision (a small dialog in the style of screen 02).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/milestonedialog.h"

#include "ui/theme/themehelpers.h"

#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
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

} // namespace

MilestoneDialog::MilestoneDialog(QWidget *parent) : QDialog(parent)
{
    setObjectName(QStringLiteral("milestoneDialog"));
    setWindowTitle(tr("Milestone"));

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    const auto rule = [this] {
        auto *line = new QFrame(this);
        line->setFrameShape(QFrame::HLine);
        line->setFrameShadow(QFrame::Plain);
        return line;
    };

    auto *title = new QLabel(tr("New milestone"), this);
    title->setObjectName(QStringLiteral("milestoneTitle"));
    title->setFont(scaled(title->font(), 16.0 / 13.0, QFont::DemiBold));
    // The margins go on a layout, as in the Commit dialog: the label's own contents margins
    // did not show in the built captures.
    auto *header = new QVBoxLayout;
    header->setContentsMargins(20, 16, 20, 16);
    header->addWidget(title);
    root->addLayout(header);
    root->addWidget(rule());

    auto *body = new QVBoxLayout;
    body->setContentsMargins(20, 16, 20, 16);
    body->setSpacing(6);
    mName = new QLineEdit(this);
    mName->setObjectName(QStringLiteral("milestoneName"));
    body->addWidget(fieldLabel(tr("Milestone &name"), mName, this));
    body->addWidget(mName);
    mNameProblem = new QLabel(this);
    mNameProblem->setObjectName(QStringLiteral("milestoneNameProblem"));
    mNameProblem->setStyleSheet(theme::errorTextStyle());
    mNameProblem->hide();
    body->addWidget(mNameProblem);
    body->addSpacing(10);
    mRevision = new QComboBox(this);
    mRevision->setObjectName(QStringLiteral("milestoneRevision"));
    body->addWidget(fieldLabel(tr("&Revision"), mRevision, this));
    body->addWidget(mRevision);
    body->addSpacing(10);
    mNote = new QPlainTextEdit(this);
    mNote->setObjectName(QStringLiteral("milestoneNote"));
    mNote->setTabChangesFocus(true);
    mNote->setFixedHeight(QFontMetrics(mNote->font()).lineSpacing() * 2 + 18);
    auto *noteRow = new QHBoxLayout;
    noteRow->setSpacing(4);
    noteRow->addWidget(fieldLabel(tr("N&ote"), mNote, this));
    auto *optional = new QLabel(tr("(optional)"), this);
    theme::applyHintRole(optional);
    noteRow->addWidget(optional);
    noteRow->addStretch(1);
    body->addLayout(noteRow);
    body->addWidget(mNote);
    root->addLayout(body);
    root->addWidget(rule());

    auto *footer = new QHBoxLayout;
    footer->setContentsMargins(20, 14, 20, 14);
    footer->setSpacing(10);
    footer->addStretch(1);
    auto *cancel = new QPushButton(tr("Cancel"), this);
    cancel->setObjectName(QStringLiteral("milestoneCancel"));
    cancel->setAutoDefault(false);
    mCreate = new QPushButton(tr("&Create milestone"), this);
    mCreate->setObjectName(QStringLiteral("milestoneCreate"));
    mCreate->setDefault(true);
    footer->addWidget(cancel);
    footer->addWidget(mCreate);
    root->addLayout(footer);

    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(mCreate, &QPushButton::clicked, this, &QDialog::accept);
    connect(mName, &QLineEdit::textChanged, this, [this] { validate(); });
    connect(mRevision, &QComboBox::currentIndexChanged, this, [this] { validate(); });

    validate();
    resize(480, sizeHint().height());
}

void MilestoneDialog::addRevision(const QString &id, const QString &label)
{
    mRevision->addItem(label, id);
    validate();
}

void MilestoneDialog::setCurrentRevision(const QString &id)
{
    const int i = mRevision->findData(id);
    if (i >= 0)
        mRevision->setCurrentIndex(i);
}

void MilestoneDialog::setTakenNames(const QStringList &names)
{
    mTaken = names;
    validate();
}

QString MilestoneDialog::name() const
{
    return mName->text().trimmed();
}

QString MilestoneDialog::revisionId() const
{
    return mRevision->currentData().toString();
}

QString MilestoneDialog::note() const
{
    return mNote->toPlainText().trimmed();
}

void MilestoneDialog::validate()
{
    const QString n = name();
    const bool taken = mTaken.contains(n);
    mNameProblem->setText(taken ? tr("A scenario or milestone is already named %1.").arg(n)
                                : QString());
    mNameProblem->setVisible(taken);
    mCreate->setEnabled(!n.isEmpty() && !taken && !revisionId().isEmpty());
}

} // namespace openswmmvis::ui
