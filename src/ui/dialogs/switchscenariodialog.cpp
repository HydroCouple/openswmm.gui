/**
 * @file      switchscenariodialog.cpp
 * @brief     History › Switch scenario…: load another scenario into the working copy (a small
 *            dialog in the style of screen 02).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/switchscenariodialog.h"

#include "history/lanecolors.h"
#include "history/scenariolistmodel.h"
#include "ui/theme/themehelpers.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QCoreApplication>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QPainter>
#include <QPushButton>
#include <QRadioButton>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include <algorithm>

namespace openswmmvis::ui
{

namespace
{

using history::ScenarioListModel;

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

QLabel *fieldLabel(const QString &text, QWidget *buddy, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setFont(scaled(label->font(), 1.0, QFont::DemiBold));
    label->setBuddy(buddy);
    return label;
}

/// One scenario: its lane's dot, "Alt A: upsized trunk" in bold, then its head and state.
class ScenarioRowDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &) const override
    {
        return {240, 2 * QFontMetrics(option.font).height() + 16};
    }

    void paint(QPainter *p, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        const ThemeColors &c = ThemeManager::instance()->colors();
        const bool selected = option.state & QStyle::State_Selected;
        const bool current = index.data(ScenarioListModel::CurrentRole).toBool();
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const QRect r = option.rect;
        if (selected)
            p->fillRect(r, c.selectionFill);
        else if (index.row() + 1 < index.model()->rowCount()) {
            p->setPen(c.border);
            p->drawLine(r.left() + 1, r.bottom(), r.right() - 1, r.bottom());
        }

        const int line = QFontMetrics(option.font).height();
        const bool dark = c.surfaceRaised.lightnessF() < 0.5;
        p->setPen(Qt::NoPen);
        p->setBrush(history::laneColor(index.data(ScenarioListModel::LaneRole).toInt(), dark));
        p->drawEllipse(QPointF(r.left() + 16, r.top() + 8 + line / 2.0), 5, 5);

        QString name = index.data(ScenarioListModel::NameRole).toString();
        const QString description = index.data(ScenarioListModel::DescriptionRole).toString();
        if (!description.isEmpty())
            name += QStringLiteral(": ") + description;
        const QRect text(r.left() + 30, r.top() + 8, r.width() - 40, line);
        QFont bold = option.font;
        bold.setBold(true);
        p->setFont(bold);
        p->setPen(selected ? c.selectionText : c.text);
        p->drawText(text, Qt::AlignLeft | Qt::AlignVCenter,
                    QFontMetrics(bold).elidedText(name, Qt::ElideRight, text.width()));

        QString detail = index.data(ScenarioListModel::DetailRole).toString();
        if (current)
            detail =
                QCoreApplication::translate("SwitchScenarioDialog", "Current · %1").arg(detail);
        p->setFont(option.font);
        p->setPen(selected ? c.selectionText : c.hintText);
        p->drawText(text.translated(0, line + 2), Qt::AlignLeft | Qt::AlignVCenter,
                    QFontMetrics(option.font).elidedText(detail, Qt::ElideRight, text.width()));
        p->restore();
    }
};

} // namespace

SwitchScenarioDialog::SwitchScenarioDialog(QAbstractItemModel *scenarios, QWidget *parent)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("switchScenarioDialog"));
    setWindowTitle(tr("Switch scenario"));

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    const auto rule = [this] {
        auto *line = new QFrame(this);
        line->setFrameShape(QFrame::HLine);
        line->setFrameShadow(QFrame::Plain);
        return line;
    };

    auto *title = new QLabel(tr("Switch scenario"), this);
    title->setObjectName(QStringLiteral("switchTitle"));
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
    mList = new QListView(this);
    mList->setObjectName(QStringLiteral("switchScenarios"));
    mList->setModel(scenarios);
    mList->setItemDelegate(new ScenarioRowDelegate(mList));
    mList->setSelectionMode(QAbstractItemView::SingleSelection);
    mList->setEditTriggers(QAbstractItemView::NoEditTriggers);
    mList->setUniformItemSizes(true);
    const int rows = std::clamp(scenarios ? scenarios->rowCount() : 0, 2, 5);
    mList->setMinimumHeight(rows * (2 * QFontMetrics(mList->font()).height() + 16) + 2);
    body->addWidget(fieldLabel(tr("&Scenario"), mList, this));
    body->addWidget(mList, 1);
    body->addSpacing(10);

    // Uncommitted changes: shown only when the working copy has some, as on screen 02.
    mChanges = new QGroupBox(this);
    mChanges->setObjectName(QStringLiteral("switchUncommitted"));
    auto *choices = new QVBoxLayout(mChanges);
    choices->setContentsMargins(14, 8, 14, 10);
    choices->setSpacing(4);
    mChoice = new QButtonGroup(this);
    mCommit = new QRadioButton(mChanges);
    mCommit->setObjectName(QStringLiteral("switchCommit"));
    mMessage = new QLineEdit(mChanges);
    mMessage->setObjectName(QStringLiteral("switchCommitMessage"));
    mMessage->setAccessibleName(tr("Commit message"));
    mMessage->setPlaceholderText(tr("Commit message"));
    mMessage->hide();
    auto *park = new QRadioButton(tr("&Park them as an unnamed revision"), mChanges);
    park->setObjectName(QStringLiteral("switchPark"));
    park->setChecked(true);
    auto *discard = new QRadioButton(tr("&Discard them"), mChanges);
    discard->setObjectName(QStringLiteral("switchDiscard"));
    mChoice->addButton(mCommit, int(Uncommitted::Commit));
    mChoice->addButton(park, int(Uncommitted::Park));
    mChoice->addButton(discard, int(Uncommitted::Discard));
    choices->addWidget(mCommit);
    choices->addWidget(mMessage);
    choices->addWidget(park);
    choices->addWidget(discard);
    body->addWidget(mChanges);
    mChanges->hide();
    body->addSpacing(6);

    // The view saved with the scenario's head (G16): offered when there is one.
    mViewBox = new QFrame(this);
    mViewBox->setObjectName(QStringLiteral("switchViewBox"));
    auto *viewBox = new QVBoxLayout(mViewBox);
    viewBox->setContentsMargins(14, 10, 14, 10);
    viewBox->setSpacing(2);
    mRestoreView = new QCheckBox(tr("&Restore the saved view"), mViewBox);
    mRestoreView->setObjectName(QStringLiteral("switchRestoreView"));
    mRestoreView->setFont(scaled(mRestoreView->font(), 1.0, QFont::DemiBold));
    mViewDetail = new QLabel(mViewBox);
    mViewDetail->setObjectName(QStringLiteral("switchViewDetail"));
    mViewDetail->setWordWrap(true);
    mViewDetail->setContentsMargins(24, 0, 0, 0);
    theme::applyHintRole(mViewDetail);
    viewBox->addWidget(mRestoreView);
    viewBox->addWidget(mViewDetail);
    body->addWidget(mViewBox);
    mViewBox->hide();
    body->addSpacing(6);

    auto *note = new QLabel(
        tr("Switching loads the scenario from the project file and clears Undo history."), this);
    note->setObjectName(QStringLiteral("switchNote"));
    note->setWordWrap(true);
    theme::applyHintRole(note);
    body->addWidget(note);
    root->addLayout(body, 1);
    root->addWidget(rule());

    auto *footer = new QHBoxLayout;
    footer->setContentsMargins(20, 14, 20, 14);
    footer->setSpacing(10);
    footer->addStretch(1);
    auto *cancel = new QPushButton(tr("Cancel"), this);
    cancel->setObjectName(QStringLiteral("switchCancel"));
    cancel->setAutoDefault(false);
    mSwitch = new QPushButton(tr("S&witch"), this);
    mSwitch->setObjectName(QStringLiteral("switchAccept"));
    mSwitch->setDefault(true);
    footer->addWidget(cancel);
    footer->addWidget(mSwitch);
    root->addLayout(footer);

    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(mSwitch, &QPushButton::clicked, this, &QDialog::accept);
    connect(mList->selectionModel(), &QItemSelectionModel::currentChanged, this,
            [this] { validate(); });
    connect(mList, &QListView::doubleClicked, this, [this] {
        if (mSwitch->isEnabled())
            accept();
    });
    connect(mCommit, &QRadioButton::toggled, this, [this](bool on) {
        mMessage->setVisible(on);
        if (on)
            mMessage->setFocus();
        validate();
    });
    connect(mMessage, &QLineEdit::textChanged, this, [this] { validate(); });
    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this,
            &SwitchScenarioDialog::applyTheme);

    setTabOrder(mList, mCommit);
    setTabOrder(mCommit, mMessage);
    setTabOrder(mMessage, park);
    setTabOrder(park, discard);
    setTabOrder(discard, mRestoreView);
    setTabOrder(mRestoreView, cancel);
    setTabOrder(cancel, mSwitch);

    applyTheme();
    validate();
    resize(480, sizeHint().height());
}

void SwitchScenarioDialog::setScenario(const QString &name)
{
    auto *model = mList->model();
    for (int row = 0; model && row < model->rowCount(); ++row) {
        const QModelIndex index = model->index(row, 0);
        if (index.data(ScenarioListModel::NameRole).toString() == name) {
            mList->setCurrentIndex(index);
            break;
        }
    }
    validate();
}

void SwitchScenarioDialog::setUncommitted(int count, const QString &scenario,
                                          const QString &baseRevision, const QString &draft)
{
    mUncommitted = count;
    mBaseRevision = baseRevision;
    const QString changes =
        count == 1 ? tr("1 uncommitted change") : tr("%1 uncommitted changes").arg(count);
    mChanges->setTitle(scenario.isEmpty() ? tr("The working copy has %1").arg(changes)
                                          : tr("%1 has %2").arg(scenario, changes));
    mCommit->setText(scenario.isEmpty() ? tr("&Commit them first")
                                        : tr("&Commit them to %1 first").arg(scenario));
    mMessage->setText(draft.trimmed());
    validate();
}

void SwitchScenarioDialog::setViewOffers(const QHash<QString, ViewOffer> &offers)
{
    mOffers = offers;
    mOfferedHead.clear();
    validate();
}

bool SwitchScenarioDialog::restoreView() const
{
    return mViewBox->isVisibleTo(this) && mRestoreView->isChecked();
}

QString SwitchScenarioDialog::scenario() const
{
    const QModelIndex index = mList->currentIndex();
    if (!index.isValid() || index.data(ScenarioListModel::CurrentRole).toBool())
        return {};
    return index.data(ScenarioListModel::NameRole).toString();
}

SwitchScenarioDialog::Uncommitted SwitchScenarioDialog::uncommitted() const
{
    return mChanges->isVisibleTo(this) ? Uncommitted(mChoice->checkedId()) : Uncommitted::None;
}

QString SwitchScenarioDialog::commitMessage() const
{
    return mMessage->text().trimmed();
}

void SwitchScenarioDialog::validate()
{
    const QString head = mList->currentIndex().data(ScenarioListModel::HeadRevisionRole).toString();
    const bool ask = mUncommitted > 0 && !scenario().isEmpty() && head != mBaseRevision;
    const QString offered = scenario().isEmpty() || !mOffers.contains(head) ? QString() : head;
    if (offered != mOfferedHead) {
        mOfferedHead = offered;
        const ViewOffer offer = mOffers.value(offered);
        mRestoreView->setText(tr("&Restore the view saved with %1").arg(offer.revision));
        mRestoreView->setChecked(true);
        mViewDetail->setText(tr("%1 Unchecked, the current view stays.").arg(offer.detail));
    }
    if (ask != mChanges->isVisibleTo(this) || offered.isEmpty() == mViewBox->isVisibleTo(this)) {
        mChanges->setVisible(ask);
        mViewBox->setVisible(!offered.isEmpty());
        resize(width(), sizeHint().height());
    }
    const bool needsMessage = uncommitted() == Uncommitted::Commit;
    mSwitch->setEnabled(!scenario().isEmpty() && (!needsMessage || !commitMessage().isEmpty()));
}

void SwitchScenarioDialog::applyTheme()
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    mChanges->setStyleSheet(
        QStringLiteral("QGroupBox#switchUncommitted { background-color: %1; border: 1px solid %2;"
                       " border-radius: 8px; margin-top: 1.4em; padding-top: 4px; }"
                       " QGroupBox#switchUncommitted::title { subcontrol-origin: margin;"
                       " left: 12px; padding: 0 4px; font-weight: 600; }")
            .arg(mixed(c.surfaceRaised, c.warning, 0.08).name(),
                 mixed(c.surfaceRaised, c.warning, 0.45).name()));
    mViewBox->setStyleSheet(
        QStringLiteral("QFrame#switchViewBox { background-color: %1; border: 1px solid %2;"
                       " border-radius: 8px; }")
            .arg(mixed(c.surfaceRaised, c.accent, 0.08).name(), c.accent.name()));
    mList->setStyleSheet(
        QStringLiteral("QListView#switchScenarios { background-color: %1; border: 1px solid %2;"
                       " border-radius: 8px; }")
            .arg(c.surfaceRaised.name(), c.border.name()));
}

} // namespace openswmmvis::ui
