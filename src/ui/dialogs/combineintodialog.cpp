/**
 * @file      combineintodialog.cpp
 * @brief     History › Combine into… (screen 13, G13).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/combineintodialog.h"

#include "history/combineplanmodel.h"
#include "history/lanecolors.h"
#include "ui/theme/themehelpers.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

#include <openswmm/engine/openswmm_scenario.h>

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSplitter>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QVBoxLayout>

namespace openswmmvis::ui
{

namespace
{

using history::CombinePlanModel;
using Outcome = CombinePlanModel::Outcome;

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

/// A name inside a button's text: an ampersand is shown, not taken as a mnemonic.
QString literal(QString text)
{
    return text.replace(QLatin1Char('&'), QStringLiteral("&&"));
}

QString withUnits(const QString &value, const QString &units)
{
    if (value.isEmpty())
        return QStringLiteral("—");
    return units.isEmpty() ? value : value + QLatin1Char(' ') + units;
}

bool darkTheme()
{
    return ThemeManager::instance()->colors().surfaceRaised.lightnessF() < 0.5;
}

/// A chip's fill and ink for a result.
std::pair<QColor, QColor> chipColors(Outcome o)
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    switch (o) {
    case Outcome::Clean:
    case Outcome::BothKept:
    case Outcome::Resolved:
        return {c.changeAddedChip, c.changeAddedChipText};
    case Outcome::Conflict:
        return {c.changeConflictChip, c.changeConflictChipText};
    case Outcome::AdjacentEdit:
        return {mixed(c.surfaceRaised, c.warning, 0.14), c.warning};
    case Outcome::MergedByLine:
        break;
    }
    return {c.changeMovedChip, c.changeMovedChipText};
}

QString chipStyle(const std::pair<QColor, QColor> &colors)
{
    return QStringLiteral("QLabel { background-color: %1; color: %2; border-radius: 10px;"
                          " padding: 2px 9px; }")
        .arg(colors.first.name(), colors.second.name());
}

QString originKey(const QString &kind, const QString &id)
{
    return kind + QLatin1Char('\n') + id;
}

/// A scenario's lane dot, for the pickers.
QIcon laneDot(int lane)
{
    QPixmap dot(12, 12);
    dot.fill(Qt::transparent);
    QPainter p(&dot);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(history::laneColor(std::max(0, lane), darkTheme()));
    p.drawEllipse(QRectF(1.5, 1.5, 9, 9));
    return QIcon(dot);
}

/// The object as its ID in bold and its type, and the result as a chip.
class CombineRowDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QSize s = QStyledItemDelegate::sizeHint(option, index);
        s.setHeight(std::max(s.height() + 12, option.fontMetrics.height() + 20));
        return s;
    }

    void paint(QPainter *p, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        const int column = index.column();
        const ThemeColors &c = ThemeManager::instance()->colors();
        if (column != CombinePlanModel::ObjectColumn && column != CombinePlanModel::ResultColumn) {
            QStyleOptionViewItem o = option;
            o.palette.setColor(QPalette::Text, c.text);
            o.rect = option.rect.adjusted(6, 0, -6, 0);
            QStyledItemDelegate::paint(p, o, index);
            return;
        }
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        if (option.state & QStyle::State_Selected)
            p->fillRect(option.rect, c.selectionFill);
        const QRect r = option.rect.adjusted(6, 0, -6, 0);
        const QString text = index.data(Qt::DisplayRole).toString();
        if (column == CombinePlanModel::ObjectColumn) {
            const QFont bold = scaled(option.font, 1.0, QFont::DemiBold);
            const int w = QFontMetrics(bold).horizontalAdvance(text);
            p->setFont(bold);
            p->setPen(c.text);
            p->drawText(r, Qt::AlignVCenter | Qt::AlignLeft, text);
            p->setFont(option.font);
            p->setPen(c.hintText);
            const QRect typeRect = r.adjusted(w + 6, 0, 0, 0);
            p->drawText(
                typeRect, Qt::AlignVCenter | Qt::AlignLeft,
                option.fontMetrics.elidedText(index.data(CombinePlanModel::TypeRole).toString(),
                                              Qt::ElideRight, typeRect.width()));
        } else {
            const Outcome o = Outcome(index.data(CombinePlanModel::OutcomeRole).toInt());
            const auto [fill, ink] = chipColors(o);
            const QFont small = scaled(option.font, 11.5 / 13.0, QFont::DemiBold);
            const QFontMetrics fm(small);
            const QRectF chip(r.left(), r.center().y() - fm.height() / 2.0 - 2,
                              fm.horizontalAdvance(text) + 18, fm.height() + 4);
            p->setPen(o == Outcome::AdjacentEdit ? QPen(mixed(c.surfaceRaised, c.warning, 0.6), 1)
                                                 : QPen(Qt::NoPen));
            p->setBrush(fill);
            p->drawRoundedRect(chip, chip.height() / 2, chip.height() / 2);
            p->setFont(small);
            p->setPen(ink);
            p->drawText(chip, Qt::AlignCenter, text);
        }
        p->restore();
    }
};

} // namespace

CombineIntoDialog::CombineIntoDialog(CombinePlanModel *model, QWidget *parent)
    : QDialog(parent), mModel(model)
{
    setObjectName(QStringLiteral("combineIntoDialog"));
    setWindowTitle(tr("Combine into"));

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    const auto rule = [this] {
        auto *line = new QFrame(this);
        line->setFrameShape(QFrame::HLine);
        line->setFrameShadow(QFrame::Plain);
        return line;
    };

    // Header: the pair, and where the two parted.
    auto *heading = new QVBoxLayout;
    heading->setContentsMargins(20, 16, 20, 14);
    heading->setSpacing(4);
    mTitle = new QLabel(this);
    mTitle->setObjectName(QStringLiteral("combineTitle"));
    mTitle->setFont(scaled(mTitle->font(), 16.0 / 13.0, QFont::DemiBold));
    mSubtitle = new QLabel(this);
    mSubtitle->setObjectName(QStringLiteral("combineSubtitle"));
    mSubtitle->setTextFormat(Qt::RichText);
    mSubtitle->setFont(scaled(mSubtitle->font(), 12.0 / 13.0));
    mSubtitle->setWordWrap(true);
    theme::applyHintRole(mSubtitle);
    heading->addWidget(mTitle);
    heading->addWidget(mSubtitle);
    root->addLayout(heading);
    root->addWidget(rule());

    // The pickers, the common revision and the counts.
    auto *bar = new QHBoxLayout;
    bar->setContentsMargins(20, 10, 20, 10);
    bar->setSpacing(10);
    auto *combineLabel = new QLabel(tr("Co&mbine"), this);
    combineLabel->setFont(scaled(combineLabel->font(), 1.0, QFont::DemiBold));
    mSource = new QComboBox(this);
    mSource->setObjectName(QStringLiteral("combineSource"));
    mSource->setAccessibleName(tr("Scenario to combine"));
    combineLabel->setBuddy(mSource);
    auto *intoLabel = new QLabel(tr("&into"), this);
    intoLabel->setFont(scaled(intoLabel->font(), 1.0, QFont::DemiBold));
    mTarget = new QComboBox(this);
    mTarget->setObjectName(QStringLiteral("combineTarget"));
    mTarget->setAccessibleName(tr("Scenario to combine into"));
    intoLabel->setBuddy(mTarget);
    mCommon = new QLabel(this);
    mCommon->setObjectName(QStringLiteral("combineCommon"));
    theme::applyHintRole(mCommon);
    bar->addWidget(combineLabel);
    bar->addWidget(mSource);
    bar->addWidget(intoLabel);
    bar->addWidget(mTarget);
    bar->addSpacing(8);
    bar->addWidget(mCommon);
    bar->addStretch(1);
    const auto chip = [this, bar](const char *name) {
        auto *label = new QLabel(this);
        label->setObjectName(QLatin1String(name));
        label->setFont(scaled(label->font(), 11.5 / 13.0, QFont::DemiBold));
        bar->addWidget(label);
        return label;
    };
    mCleanChip = chip("combineCleanChip");
    mDecisionChip = chip("combineDecisionChip");
    mResolvedChip = chip("combineResolvedChip");
    mAdjacentChip = chip("combineAdjacentChip");
    mByLineChip = chip("combineByLineChip");
    root->addLayout(bar);

    // The banner: combining happens in the target's working copy (C3-42).
    mBanner = new QFrame(this);
    mBanner->setObjectName(QStringLiteral("combineBanner"));
    auto *bannerLayout = new QHBoxLayout(mBanner);
    bannerLayout->setContentsMargins(20, 8, 20, 8);
    bannerLayout->setSpacing(10);
    mBannerIcon = new QLabel(QStringLiteral("ⓘ"), mBanner);
    mBannerIcon->setObjectName(QStringLiteral("combineBannerIcon"));
    mBannerIcon->setAccessibleName(tr("Note"));
    bannerLayout->addWidget(mBannerIcon, 0, Qt::AlignTop);
    auto *bannerBody = new QVBoxLayout;
    bannerBody->setSpacing(6);
    mBannerText = new QLabel(mBanner);
    mBannerText->setObjectName(QStringLiteral("combineBannerText"));
    mBannerText->setWordWrap(true);
    bannerBody->addWidget(mBannerText);
    mBannerChoices = new QWidget(mBanner);
    mBannerChoices->setObjectName(QStringLiteral("combineBannerChoices"));
    auto *choices = new QGridLayout(mBannerChoices);
    choices->setContentsMargins(0, 0, 0, 0);
    choices->setHorizontalSpacing(10);
    choices->setVerticalSpacing(4);
    mCommitFirst = new QRadioButton(mBannerChoices);
    mCommitFirst->setObjectName(QStringLiteral("combineCommitFirst"));
    mCommitFirst->setChecked(true);
    mCommitMessage = new QLineEdit(mBannerChoices);
    mCommitMessage->setObjectName(QStringLiteral("combineCommitMessage"));
    mCommitMessage->setAccessibleName(tr("Commit message"));
    mCommitMessage->setPlaceholderText(tr("Commit message"));
    mPark = new QRadioButton(mBannerChoices);
    mPark->setObjectName(QStringLiteral("combinePark"));
    mDiscard = new QRadioButton(tr("&Discard them"), mBannerChoices);
    mDiscard->setObjectName(QStringLiteral("combineDiscard"));
    auto *answers = new QButtonGroup(this);
    answers->addButton(mCommitFirst, int(Uncommitted::Commit));
    answers->addButton(mPark, int(Uncommitted::Park));
    answers->addButton(mDiscard, int(Uncommitted::Discard));
    mContinue = new QPushButton(tr("C&ontinue"), mBannerChoices);
    mContinue->setObjectName(QStringLiteral("combineContinue"));
    mContinue->setAutoDefault(false);
    choices->addWidget(mCommitFirst, 0, 0);
    choices->addWidget(mCommitMessage, 0, 1);
    choices->addWidget(mPark, 1, 0, 1, 2);
    choices->addWidget(mDiscard, 2, 0, 1, 2);
    choices->addWidget(mContinue, 3, 0, 1, 1, Qt::AlignLeft);
    choices->setColumnStretch(2, 1);
    mCommitMessage->setMinimumWidth(320);
    bannerBody->addWidget(mBannerChoices);
    bannerLayout->addLayout(bannerBody, 1);
    root->addWidget(mBanner);

    // The changed objects, and the selected one beside them.
    auto *split = new QSplitter(Qt::Horizontal, this);
    split->setObjectName(QStringLiteral("combineSplit"));
    split->setChildrenCollapsible(false);
    mTable = new QTableView(split);
    mTable->setObjectName(QStringLiteral("combineTable"));
    mTable->setAccessibleName(tr("Changed objects"));
    mTable->setModel(model);
    mTable->setItemDelegate(new CombineRowDelegate(mTable));
    mTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    mTable->setSelectionMode(QAbstractItemView::SingleSelection);
    mTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    mTable->setShowGrid(false);
    mTable->setFrameShape(QFrame::NoFrame);
    mTable->setWordWrap(true);
    mTable->verticalHeader()->hide();
    mTable->verticalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    mTable->horizontalHeader()->setHighlightSections(false);
    mTable->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    mTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    mTable->horizontalHeader()->setStretchLastSection(true);
    mTable->setColumnWidth(CombinePlanModel::ObjectColumn, 205);
    mTable->setColumnWidth(CombinePlanModel::TheirsColumn, 220);
    mTable->setColumnWidth(CombinePlanModel::OursColumn, 200);

    auto *scroll = new QScrollArea(split);
    scroll->setObjectName(QStringLiteral("combineDetail"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *side = new QWidget(scroll);
    auto *sideLayout = new QVBoxLayout(side);
    sideLayout->setContentsMargins(16, 14, 16, 16);
    sideLayout->setSpacing(10);
    auto *detailHead = new QHBoxLayout;
    detailHead->setSpacing(8);
    mDetailTitle = new QLabel(side);
    mDetailTitle->setObjectName(QStringLiteral("combineDetailTitle"));
    mDetailTitle->setTextFormat(Qt::RichText);
    mDetailTitle->setFont(scaled(mDetailTitle->font(), 14.0 / 13.0));
    mDetailChip = new QLabel(side);
    mDetailChip->setObjectName(QStringLiteral("combineDetailChip"));
    mDetailChip->setFont(scaled(mDetailChip->font(), 11.5 / 13.0, QFont::DemiBold));
    mDetailChip->setMinimumHeight(22); // a radius over half the height draws square corners
    detailHead->addWidget(mDetailTitle, 1);
    detailHead->addWidget(mDetailChip, 0, Qt::AlignVCenter);
    sideLayout->addLayout(detailHead);
    mDetailSummary = new QLabel(side);
    mDetailSummary->setObjectName(QStringLiteral("combineDetailSummary"));
    mDetailSummary->setWordWrap(true);
    sideLayout->addWidget(mDetailSummary);
    mCards = new QVBoxLayout;
    mCards->setContentsMargins(0, 0, 0, 0);
    mCards->setSpacing(10);
    sideLayout->addLayout(mCards);
    mWarnings = new QFrame(side);
    mWarnings->setObjectName(QStringLiteral("combineWarnings"));
    auto *warningsLayout = new QHBoxLayout(mWarnings);
    warningsLayout->setContentsMargins(12, 10, 12, 10);
    warningsLayout->setSpacing(8);
    auto *warningIcon = new QLabel(QStringLiteral("⚠"), mWarnings);
    warningIcon->setObjectName(QStringLiteral("combineWarningsIcon"));
    warningIcon->setAccessibleName(tr("Warning"));
    mWarningsText = new QLabel(mWarnings);
    mWarningsText->setObjectName(QStringLiteral("combineWarningsText"));
    mWarningsText->setTextFormat(Qt::RichText);
    mWarningsText->setWordWrap(true);
    warningsLayout->addWidget(warningIcon, 0, Qt::AlignTop);
    warningsLayout->addWidget(mWarningsText, 1);
    sideLayout->addWidget(mWarnings);
    mMethodCard = new QFrame(side);
    mMethodCard->setObjectName(QStringLiteral("combineMethodCard"));
    auto *methodLayout = new QVBoxLayout(mMethodCard);
    methodLayout->setContentsMargins(12, 10, 12, 10);
    methodLayout->setSpacing(3);
    auto *methodTitle = new QLabel(tr("Combine (three-way)"), mMethodCard);
    methodTitle->setObjectName(QStringLiteral("combineMethodTitle"));
    methodTitle->setFont(scaled(methodTitle->font(), 1.0, QFont::DemiBold));
    mMethodText = new QLabel(mMethodCard);
    mMethodText->setObjectName(QStringLiteral("combineMethodText"));
    mMethodText->setWordWrap(true);
    methodLayout->addWidget(methodTitle);
    methodLayout->addWidget(mMethodText);
    sideLayout->addWidget(mMethodCard);
    sideLayout->addStretch(1);
    scroll->setWidget(side);
    split->addWidget(mTable);
    split->addWidget(scroll);
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 2);
    split->setSizes({790, 410});
    root->addWidget(split, 1);
    root->addWidget(rule());

    // Options.
    auto *options = new QHBoxLayout;
    options->setContentsMargins(20, 10, 20, 10);
    mRunAfter = new QCheckBox(this);
    mRunAfter->setObjectName(QStringLiteral("combineRunAfter"));
    mRunAfter->setEnabled(false);
    mRunAfter->setToolTip(tr("Running after combining comes in a later version."));
    options->addWidget(mRunAfter);
    options->addStretch(1);
    root->addLayout(options);
    root->addWidget(rule());

    // Footer.
    auto *footer = new QHBoxLayout;
    footer->setContentsMargins(20, 14, 20, 14);
    footer->setSpacing(10);
    mNote = new QLabel(this);
    mNote->setObjectName(QStringLiteral("combineNote"));
    mNote->setWordWrap(true);
    footer->addWidget(mNote, 1);
    auto *cancel = new QPushButton(tr("Cancel"), this);
    cancel->setObjectName(QStringLiteral("combineCancel"));
    cancel->setAutoDefault(false);
    mCombine = new QPushButton(tr("Com&bine and commit"), this);
    mCombine->setObjectName(QStringLiteral("combineCommit"));
    mCombine->setDefault(true);
    footer->addWidget(cancel);
    footer->addWidget(mCombine);
    root->addLayout(footer);

    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(mCombine, &QPushButton::clicked, this, &CombineIntoDialog::combineRequested);
    connect(mContinue, &QPushButton::clicked, this, &CombineIntoDialog::continueRequested);
    connect(answers, &QButtonGroup::idToggled, this,
            [this] { mCommitMessage->setEnabled(mCommitFirst->isChecked()); });
    connect(mSource, &QComboBox::activated, this, [this] { pick(mSource); });
    connect(mTarget, &QComboBox::activated, this, [this] { pick(mTarget); });
    if (model) {
        connect(model, &CombinePlanModel::modelReset, this, [this] {
            fillPickers();
            showDetail();
        });
        connect(model, &CombinePlanModel::planChanged, this, &CombineIntoDialog::refresh);
    }
    connect(mTable->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
            [this](const QModelIndex &current) {
                if (!mModel || !current.isValid())
                    return;
                const QString kind = mModel->objectKind(current.row());
                const QString id = mModel->objectId(current.row());
                if (kind == mSelectedKind && id == mSelectedId)
                    return;
                mSelectedKind = kind;
                mSelectedId = id;
                showDetail();
            });
    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this,
            &CombineIntoDialog::applyTheme);

    fillPickers();
    showDetail();
    resize(1200, 840);
}

void CombineIntoDialog::setWorkingCopy(const QString &open, int uncommitted, const QString &draft)
{
    mOpen = open;
    mUncommitted = uncommitted;
    mStarted = uncommitted == 0;
    mCommitMessage->setText(draft);
    refresh();
}

void CombineIntoDialog::setStarted()
{
    mStarted = true;
    refresh();
}

CombineIntoDialog::Uncommitted CombineIntoDialog::uncommitted() const
{
    if (mPark->isChecked() && !mPark->isHidden())
        return Uncommitted::Park;
    return mDiscard->isChecked() ? Uncommitted::Discard : Uncommitted::Commit;
}

QString CombineIntoDialog::commitMessage() const
{
    return mCommitMessage->text().trimmed();
}

void CombineIntoDialog::setBusy(bool busy, const QString &what)
{
    mBusy = busy;
    mBusyText = what;
    refresh();
}

void CombineIntoDialog::setOrigin(const QString &kind, const QString &id, const QString &text)
{
    mOriginOf.insert(originKey(kind, id), text);
    showOrigins();
}

void CombineIntoDialog::selectObject(const QString &kind, const QString &id)
{
    if (!mModel)
        return;
    const int row = mModel->rowOf(kind, id);
    if (row >= 0)
        mTable->setCurrentIndex(mModel->index(row, CombinePlanModel::ObjectColumn));
}

void CombineIntoDialog::fillPickers()
{
    if (!mModel)
        return;
    for (QComboBox *box : {mSource, mTarget}) {
        const QSignalBlocker block(box);
        box->clear();
        for (const QString &name : mModel->scenarios())
            box->addItem(laneDot(mModel->laneOf(name)), mModel->titleOf(name), name);
    }
    mSource->setCurrentIndex(mSource->findData(mModel->source()));
    mTarget->setCurrentIndex(mTarget->findData(mModel->target()));
}

void CombineIntoDialog::pick(QComboBox *changed)
{
    if (!mModel)
        return;
    QString source = mSource->currentData().toString();
    QString target = mTarget->currentData().toString();
    // One scenario on both sides: the other picker takes the one this replaced.
    if (source == target) {
        if (changed == mSource)
            target = mModel->source();
        else
            source = mModel->target();
    }
    if (source != mModel->source() || target != mModel->target())
        mOriginOf.clear(); // they named the other pair's revisions
    mModel->setPair(source, target);
    fillPickers();
}

void CombineIntoDialog::showDetail()
{
    if (!mModel)
        return;
    // The old cards go at once: no signal of theirs is running.
    qDeleteAll(mCardList);
    mCardList.clear();
    int row = mModel->rowOf(mSelectedKind, mSelectedId);
    if (row < 0 && mModel->rowCount() > 0) {
        row = 0; // conflicts come first
        mSelectedKind = mModel->objectKind(row);
        mSelectedId = mModel->objectId(row);
    }
    if (row >= 0) {
        const QSignalBlocker block(mTable->selectionModel());
        mTable->setCurrentIndex(mModel->index(row, CombinePlanModel::ObjectColumn));
        mTable->selectRow(row);
        for (int conflict : mModel->conflictsOf(row)) {
            QFrame *card = conflictCard(conflict, mCardList.isEmpty());
            mCardList.append(card);
            mCards->addWidget(card);
        }
    }
    showOrigins();
    applyTheme();
}

QFrame *CombineIntoDialog::conflictCard(int conflict, bool first)
{
    const history::MergeConflict &c = mModel->plan().merge.conflicts[conflict];
    const bool whole = c.table.isEmpty();
    const QString units = mModel->unitsOf(conflict);
    const QString source = mModel->source(), target = mModel->target();

    auto *card = new QFrame(this);
    card->setObjectName(QStringLiteral("combineConflict"));
    card->setProperty("conflict", conflict);
    card->setProperty("originKey", originKey(c.objectKind, c.objectId));
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(14, 10, 14, 12);
    layout->setSpacing(8);

    auto *head = new QHBoxLayout;
    head->setSpacing(8);
    auto *name = new QLabel(c.objectId, card);
    name->setFont(scaled(name->font(), 1.0, QFont::DemiBold));
    auto *field = new QLabel(mModel->fieldOf(conflict), card);
    auto *status = new QLabel(card);
    status->setObjectName(QStringLiteral("combineConflictStatus"));
    status->setFont(scaled(status->font(), 12.0 / 13.0, QFont::DemiBold));
    head->addWidget(name);
    head->addWidget(field, 1);
    head->addWidget(status);
    layout->addLayout(head);

    // Both had (R1) / the target / the scenario combined in.
    auto *values = new QGridLayout;
    values->setHorizontalSpacing(20);
    values->setVerticalSpacing(2);
    const QString ancestor = mModel->state().revisionLabel(mModel->plan().merge.ancestor);
    const struct {
        const char *name;
        QString caption;
        QString value;
    } columns[] = {
        {"combineAncestorValue", tr("Both had (%1)").arg(ancestor),
         withUnits(mModel->ancestorText(conflict), units)},
        {"combineOursValue", target, withUnits(mModel->oursText(conflict), units)},
        {"combineTheirsValue", source, withUnits(mModel->theirsText(conflict), units)},
    };
    for (int i = 0; i < 3; ++i) {
        auto *caption = new QLabel(columns[i].caption, card);
        caption->setTextFormat(Qt::PlainText);
        caption->setFont(scaled(caption->font(), 11.5 / 13.0));
        theme::applyHintRole(caption);
        auto *value = new QLabel(columns[i].value, card);
        value->setObjectName(QLatin1String(columns[i].name));
        value->setTextFormat(Qt::PlainText);
        value->setWordWrap(true);
        value->setFont(scaled(value->font(), 1.0, QFont::DemiBold));
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        values->addWidget(caption, 0, i);
        values->addWidget(value, 1, i);
        values->setColumnStretch(i, 1);
    }
    layout->addLayout(values);

    auto *origin = new QLabel(card);
    origin->setObjectName(QStringLiteral("combineOrigin"));
    origin->setWordWrap(true);
    origin->setFont(scaled(origin->font(), 12.0 / 13.0));
    theme::applyHintRole(origin);
    origin->hide();
    layout->addWidget(origin);

    // The answers. Only the first card has mnemonics: Alt+K would name a button on every card.
    auto *answers = new QWidget(card);
    answers->setObjectName(QStringLiteral("combineAnswers"));
    answers->setAccessibleName(tr("Resolve %1").arg(c.objectId));
    auto *choices = new QVBoxLayout(answers);
    choices->setContentsMargins(0, 0, 0, 0);
    choices->setSpacing(4);
    const auto keyed = [first](QString text) {
        return first ? text : text.remove(text.indexOf(QLatin1Char('&')), 1);
    };
    const QString ours = withUnits(mModel->oursText(conflict), units);
    const QString theirs = withUnits(mModel->theirsText(conflict), units);
    auto *keep =
        new QRadioButton(whole ? keyed(tr("&Keep %1’s version")).arg(literal(target))
                               : keyed(tr("&Keep %1’s %2")).arg(literal(target), literal(ours)),
                         answers);
    keep->setObjectName(QStringLiteral("combineKeep"));
    auto *take =
        new QRadioButton(whole ? keyed(tr("&Take %1’s version")).arg(literal(source))
                               : keyed(tr("&Take %1’s %2")).arg(literal(source), literal(theirs)),
                         answers);
    take->setObjectName(QStringLiteral("combineTake"));
    take->setEnabled(c.canTake);
    auto *group = new QButtonGroup(card);
    group->addButton(keep, SWMM_SCN_KEEP_TARGET);
    group->addButton(take, SWMM_SCN_TAKE_PATCH);
    choices->addWidget(keep);
    choices->addWidget(take);
    QLineEdit *value = nullptr;
    QRadioButton *use = nullptr;
    if (c.canValue) {
        auto *valueRow = new QHBoxLayout;
        valueRow->setSpacing(8);
        use = new QRadioButton(keyed(tr("&Use another value")), answers);
        use->setObjectName(QStringLiteral("combineUseValue"));
        value = new QLineEdit(answers);
        value->setObjectName(QStringLiteral("combineValue"));
        value->setAccessibleName(tr("Value for %1").arg(c.objectId));
        value->setPlaceholderText(mModel->ancestorText(conflict));
        value->setFixedWidth(110);
        group->addButton(use, SWMM_SCN_USE_VALUE);
        valueRow->addWidget(use);
        valueRow->addWidget(value);
        if (!units.isEmpty())
            valueRow->addWidget(new QLabel(units, answers));
        valueRow->addStretch(1);
        choices->addLayout(valueRow);
    }
    layout->addWidget(answers);

    // The answer given so far.
    if (const auto a = mModel->answer(conflict)) {
        if (QAbstractButton *b = group->button(a->choice))
            b->setChecked(true);
        if (value && a->choice == SWMM_SCN_USE_VALUE)
            value->setText(a->value);
    }

    const QPointer<CombinePlanModel> model(mModel);
    const auto answer = [model, conflict, value](int choice) {
        if (model)
            model->setAnswer(conflict, choice,
                             choice == SWMM_SCN_USE_VALUE && value ? value->text() : QString());
    };
    connect(group, &QButtonGroup::idClicked, this, answer);
    if (value) {
        connect(value, &QLineEdit::textEdited, this, [use, answer] {
            use->setChecked(true);
            answer(SWMM_SCN_USE_VALUE);
        });
        connect(use, &QRadioButton::clicked, this, [value] { value->setFocus(); });
    }
    return card;
}

void CombineIntoDialog::showOrigins()
{
    for (QFrame *card : std::as_const(mCardList)) {
        const QString text = mOriginOf.value(card->property("originKey").toString());
        if (auto *origin = card->findChild<QLabel *>(QStringLiteral("combineOrigin"))) {
            origin->setText(text);
            origin->setVisible(!text.isEmpty());
        }
    }
}

void CombineIntoDialog::refresh()
{
    if (!mModel)
        return;
    const ThemeColors &c = ThemeManager::instance()->colors();
    const QString source = mModel->source(), target = mModel->target();
    mTitle->setText(mModel->titleText());
    mSubtitle->setText(mModel->subtitleText());
    mSubtitle->setVisible(!mSubtitle->text().isEmpty());
    mCommon->setText(mModel->commonText());

    const auto setChip = [](QLabel *chip, int n, const QString &text, Outcome o) {
        chip->setVisible(n > 0);
        chip->setText(text);
        QString style = chipStyle(chipColors(o));
        if (o == Outcome::AdjacentEdit) {
            const ThemeColors &tc = ThemeManager::instance()->colors();
            style.replace(QStringLiteral(" }"),
                          QStringLiteral(" border: 1px solid %1; }")
                              .arg(mixed(tc.surfaceRaised, tc.warning, 0.6).name()));
        }
        chip->setStyleSheet(style);
    };
    int decide = 0;
    for (int row = 0; row < mModel->rowCount(); ++row)
        if (mModel->outcome(row) == Outcome::Conflict)
            ++decide;
    const int clean = mModel->count(Outcome::Clean);
    const int resolved = mModel->count(Outcome::Resolved);
    const int adjacent = mModel->count(Outcome::AdjacentEdit);
    const int byLine = mModel->count(Outcome::MergedByLine);
    setChip(mCleanChip, clean, tr("%1 clean").arg(clean), Outcome::Clean);
    setChip(mDecisionChip, decide,
            decide == 1 ? tr("1 needs a decision") : tr("%1 need a decision").arg(decide),
            Outcome::Conflict);
    setChip(mResolvedChip, resolved, tr("%1 resolved").arg(resolved), Outcome::Resolved);
    setChip(mAdjacentChip, adjacent,
            adjacent == 1 ? tr("1 adjacent edit") : tr("%1 adjacent edits").arg(adjacent),
            Outcome::AdjacentEdit);
    setChip(mByLineChip, byLine, tr("%1 merged by line").arg(byLine), Outcome::MergedByLine);

    // The banner: what happens to the working copy.
    const bool here = target == mOpen;
    const bool asking = !mStarted && mUncommitted > 0;
    const QString changes = mUncommitted == 1 ? tr("1 uncommitted change")
                                              : tr("%1 uncommitted changes").arg(mUncommitted);
    QString banner;
    if (asking)
        banner = here ? tr("%1 has %2. Combining happens in its working copy, so first:")
                            .arg(mOpen, changes)
                      : tr("%1 has %2. The working copy switches to %3 to combine, so first:")
                            .arg(mOpen, changes, target);
    else if (here)
        banner = tr("Combining happens in %1’s working copy; Cancel puts it back as it was.")
                     .arg(target);
    else
        banner = tr("The working copy switches to %1 to combine, and back to %2 if you cancel.")
                     .arg(target, mOpen);
    if (!asking && mUncommitted == 0 && !mOpen.isEmpty())
        banner +=
            QLatin1Char(' ') +
            tr("%1 has no uncommitted changes, so nothing needs to be committed first.").arg(mOpen);
    mBannerText->setText(banner);
    mBannerChoices->setVisible(asking);
    // As the Switch dialog words them. A parked revision is on no scenario's line: it is not
    // combined. In place, nothing switches, so nothing can be parked.
    mCommitFirst->setText(mOpen.isEmpty() ? tr("&Commit them first")
                                          : tr("&Commit them to %1 first").arg(literal(mOpen)));
    mPark->setText(tr("&Park them as an unnamed revision"));
    mPark->setVisible(!here);
    if (here && mPark->isChecked())
        mCommitFirst->setChecked(true);
    mCommitMessage->setEnabled(mCommitFirst->isChecked());
    mContinue->setEnabled(!mBusy);

    // The selected object.
    const int row = mModel->rowOf(mSelectedKind, mSelectedId);
    if (row >= 0) {
        const QModelIndex at = mModel->index(row, CombinePlanModel::ObjectColumn);
        mDetailTitle->setText(
            // No "&nbsp;": a label's ampersand reads as a mnemonic.
            QStringLiteral("<b>%1</b>\u00a0\u00a0<span style=\"color:%2\">%3</span>")
                .arg(mSelectedId.toHtmlEscaped(), c.hintText.name(),
                     at.data(CombinePlanModel::TypeRole).toString().toHtmlEscaped()));
        mDetailTitle->show();
        mDetailChip->setText(mModel->index(row, CombinePlanModel::ResultColumn).data().toString());
        QString style = chipStyle(chipColors(mModel->outcome(row)));
        mDetailChip->setStyleSheet(style);
        mDetailChip->show();
        mDetailSummary->setText(mModel->summaryOf(row));
        mDetailSummary->setVisible(mModel->conflictsOf(row).isEmpty());
    } else {
        mDetailTitle->setVisible(mModel->hasPlan());
        mDetailTitle->setText(tr("Nothing to combine."));
        mDetailChip->hide();
        mDetailSummary->hide();
    }
    const QStringList warnings = mModel->adjacentEdits();
    mWarnings->setVisible(!warnings.isEmpty());
    QStringList lines;
    for (const QString &w : warnings)
        lines << w.toHtmlEscaped();
    mWarningsText->setText(
        QStringLiteral("<b>%1</b> %2")
            .arg(tr("Adjacent edits.").toHtmlEscaped(), lines.join(QStringLiteral("<br>"))));
    mMethodText->setText(mModel->methodText());
    mMethodCard->setVisible(!source.isEmpty() && !target.isEmpty());

    for (QFrame *card : std::as_const(mCardList)) {
        const bool done = mModel->answer(card->property("conflict").toInt()).has_value();
        const QColor tone = done ? c.changeAdded : c.changeConflict;
        card->setStyleSheet(
            QStringLiteral("QFrame#combineConflict { background-color: %1; border: 1px solid %2;"
                           " border-radius: 8px; }")
                .arg(mixed(c.surfaceRaised, tone, 0.06).name(),
                     mixed(c.surfaceRaised, tone, 0.55).name()));
        if (auto *status = card->findChild<QLabel *>(QStringLiteral("combineConflictStatus"))) {
            status->setText(done ? tr("Resolved") : tr("Conflict"));
            status->setStyleSheet(
                QStringLiteral("color: %1;")
                    .arg((done ? c.changeAddedChipText : c.changeConflictChipText).name()));
        }
    }

    mRunAfter->setText(tr("Run %1 after combining").arg(literal(target)));
    QString note = mModel->note();
    if (mBusy)
        note = mBusyText;
    else if (asking)
        note = tr("Choose what happens to the uncommitted changes, then Continue.");
    mNote->setText(note);
    mNote->setStyleSheet(
        QStringLiteral("color: %1;")
            .arg((!mBusy && mModel->noteIsError() ? c.bannerErrorFg : c.hintText).name()));
    mSource->setEnabled(!mBusy);
    mTarget->setEnabled(!mBusy);
    mCombine->setEnabled(!mBusy && mStarted && mModel->canCombine());
}

void CombineIntoDialog::applyTheme()
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    mBanner->setStyleSheet(
        QStringLiteral("QFrame#combineBanner { %1 }").arg(theme::bannerStyle(theme::Banner::Info)) +
        QStringLiteral(" QLabel { color: %1; }").arg(c.bannerInfoFg.name()));
    mWarnings->setStyleSheet(
        QStringLiteral("QFrame#combineWarnings { background-color: %1; border: 1px solid %2;"
                       " border-radius: 8px; } QLabel#combineWarningsIcon { color: %3; }")
            .arg(mixed(c.surfaceRaised, c.warning, 0.08).name(),
                 mixed(c.surfaceRaised, c.warning, 0.5).name(), c.warning.name()));
    mMethodCard->setStyleSheet(QStringLiteral("QFrame#combineMethodCard { border: 1px solid %1;"
                                              " border-radius: 8px; background-color: %2; }")
                                   .arg(c.border.name(), c.surfaceRaised.name()));
    mTable->setStyleSheet(
        QStringLiteral("QTableView { background-color: %1; selection-background-color: %2;"
                       " selection-color: %3; }")
            .arg(c.surfaceRaised.name(), c.selectionFill.name(), c.text.name()));
    // The lane dots follow the theme.
    if (mModel)
        for (QComboBox *box : {mSource, mTarget})
            for (int i = 0; i < box->count(); ++i)
                box->setItemIcon(i, laneDot(mModel->laneOf(box->itemData(i).toString())));
    refresh();
}

} // namespace openswmmvis::ui
