/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "ui/dialogs/composeropendialog.h"

#include "simulation/composerlaunch.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

ComposerOpenDialog::ComposerOpenDialog(const QString &suggestedName, const QString &mode, int installedFolders,
                                       QWidget *parent)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("composerOpenDialog"));
    setWindowTitle(tr("Open in Composer"));
    setMinimumWidth(560);
    auto *layout = new QVBoxLayout(this);
    auto *form = new QFormLayout;

    name_ = new QLineEdit(suggestedName, this);
    name_->setObjectName(QStringLiteral("composerName"));
    name_->setAccessibleName(tr("Composition name"));
    form->addRow(tr("&Name"), name_);

    mode_ = new QComboBox(this);
    mode_->setObjectName(QStringLiteral("composerArrangement"));
    mode_->setAccessibleName(tr("Arrangement"));
    mode_->addItem(tr("Component: complete model"), QStringLiteral("complete"));
    mode_->addItem(tr("Component: split water"), QStringLiteral("split_water"));
    mode_->addItem(tr("Component: split pollutant"), QStringLiteral("split_material"));
    mode_->setCurrentIndex(qMax(0, mode_->findData(mode)));
    form->addRow(tr("&Arrangement"), mode_);

    fromModel_ = new QCheckBox(tr("&Start from the current model"), this);
    fromModel_->setObjectName(QStringLiteral("composerFromModel"));
    fromModel_->setChecked(true);
    form->addRow(QString(), fromModel_);
    layout->addLayout(form);

    auto *note = new QLabel(this);
    note->setObjectName(QStringLiteral("composerNote"));
    note->setWordWrap(true);
    note->setTextFormat(Qt::PlainText);
    note->setText(
        tr("SWMMVis writes the composition to a compositions folder beside the model and opens "
           "HydroCouple Composer on it. Composer is given the saved model. Its palette holds the "
           "component library folder and the components installed from the catalogue.\n"
           "Folders of installed components: %1")
            .arg(installedFolders));
    layout->addWidget(note);

    message_ = new QLabel(this);
    message_->setObjectName(QStringLiteral("composerError"));
    message_->setWordWrap(true);
    message_->setTextFormat(Qt::PlainText);
    layout->addWidget(message_);
    layout->addStretch(1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Open in Composer"));
    connect(buttons, &QDialogButtonBox::accepted, this, &ComposerOpenDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

QString ComposerOpenDialog::name() const { return name_->text().trimmed(); }
QString ComposerOpenDialog::mode() const { return mode_->currentData().toString(); }
bool ComposerOpenDialog::fromModel() const { return fromModel_->isChecked(); }

void ComposerOpenDialog::accept()
{
    const auto problem = openswmmvis::simulation::composerNameProblem(name());
    message_->setText(problem);
    if (problem.isEmpty())
        QDialog::accept();
}
