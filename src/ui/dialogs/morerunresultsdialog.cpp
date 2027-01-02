/**
 * @file      morerunresultsdialog.cpp
 * @brief     Scenario Manager > More results to keep...: the optional result groups of a run.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/morerunresultsdialog.h"

#include "ui/theme/thememanager.h"
#include "ui/theme/themehelpers.h"

#include <QCheckBox>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QVBoxLayout>

namespace openswmmvis::ui
{

namespace
{

/// The results files hold each value in 4 bytes.
QString sizeText(qint64 values)
{
    const qint64 bytes = values * 4;
    return QLocale::c().formattedDataSize(bytes, bytes < 1000000 ? 0 : 1,
                                          QLocale::DataSizeSIFormat);
}

} // namespace

MoreRunResultsDialog::MoreRunResultsDialog(const QVector<simulation::RunResultGroup> &groups,
                                           qint64 steps, const QStringList &chosen, QWidget *parent)
    : QDialog(parent), mGroups(groups), mSteps(steps)
{
    setObjectName(QStringLiteral("moreRunResultsDialog"));
    setWindowTitle(tr("More results to keep"));

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    const auto rule = [this] {
        auto *line = new QFrame(this);
        line->setFrameShape(QFrame::HLine);
        line->setFrameShadow(QFrame::Plain);
        return line;
    };

    auto *title = new QLabel(tr("More results to keep"), this);
    QFont big = title->font();
    big.setPointSizeF(big.pointSizeF() * 16.0 / 13.0);
    big.setWeight(QFont::DemiBold);
    title->setFont(big);
    auto *note = new QLabel(
        tr("For the next runs of this project. RDII and land uses are always kept."), this);
    note->setWordWrap(true);
    theme::applyHintRole(note);
    auto *header = new QVBoxLayout;
    header->setContentsMargins(20, 16, 20, 14);
    header->setSpacing(4);
    header->addWidget(title);
    header->addWidget(note);
    root->addLayout(header);
    root->addWidget(rule());

    auto *grid = new QGridLayout;
    grid->setContentsMargins(20, 12, 20, 12);
    grid->setHorizontalSpacing(18);
    grid->setVerticalSpacing(10);
    grid->setColumnStretch(1, 1);
    for (int i = 0; i < mGroups.size(); ++i) {
        const auto &g = mGroups[i];
        auto *box = new QCheckBox(g.name, this);
        box->setObjectName(QStringLiteral("moreRunResults_") + g.family);
        box->setChecked(chosen.contains(g.family));
        box->setEnabled(g.values > 0);
        box->setAccessibleDescription(g.objects);
        auto *objects = new QLabel(g.objects, this);
        theme::applyHintRole(objects);
        auto *size = new QLabel(g.values == 0 ? QStringLiteral("–")
                                : mSteps > 0  ? sizeText(g.values * mSteps)
                                              : QString(),
                                this);
        size->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        theme::applyHintRole(size);
        grid->addWidget(box, i, 0);
        grid->addWidget(objects, i, 1);
        grid->addWidget(size, i, 2);
        connect(box, &QCheckBox::toggled, this, [this] { refresh(); });
        mBoxes.push_back(box);
    }
    root->addLayout(grid);
    root->addWidget(rule());

    auto *footer = new QHBoxLayout;
    footer->setContentsMargins(20, 14, 20, 14);
    footer->setSpacing(10);
    mTotal = new QLabel(this);
    mTotal->setObjectName(QStringLiteral("moreRunResultsTotal"));
    auto *cancel = new QPushButton(tr("Cancel"), this);
    cancel->setAutoDefault(false);
    mOk = new QPushButton(tr("OK"), this);
    mOk->setObjectName(QStringLiteral("moreRunResultsOk"));
    mOk->setDefault(true);
    footer->addWidget(mTotal, 1);
    footer->addWidget(cancel);
    footer->addWidget(mOk);
    root->addLayout(footer);

    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(mOk, &QPushButton::clicked, this, &QDialog::accept);
    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] { applyTheme(); });
    applyTheme();
    refresh();
    resize(qMax(560, minimumSizeHint().width()), sizeHint().height());
}

QStringList MoreRunResultsDialog::chosen() const
{
    QStringList out;
    for (int i = 0; i < mGroups.size(); ++i)
        if (mBoxes[i]->isChecked())
            out << mGroups[i].family;
    return out;
}

void MoreRunResultsDialog::refresh()
{
    qint64 values = 0;
    for (int i = 0; i < mGroups.size(); ++i)
        if (mBoxes[i]->isChecked())
            values += mGroups[i].values;
    mTotal->setText(values == 0  ? tr("Adds nothing to a run")
                    : mSteps > 0 ? tr("Adds about %1 to each run").arg(sizeText(values * mSteps))
                                 : QString());
}

void MoreRunResultsDialog::applyTheme()
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    mOk->setStyleSheet(QStringLiteral("QPushButton { background-color: %1; color: %2; border: none;"
                                      " border-radius: 6px; padding: 6px 16px; font-weight: 600; }"
                                      " QPushButton:focus { border: 2px solid %3; }")
                           .arg(c.accent.name(), c.accentText.name(), c.focusRing.name()));
}

} // namespace openswmmvis::ui
