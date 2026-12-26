/**
 * @file      updatescenariosdialog.cpp
 * @brief     History › Update from Baseline… (screen 05, G14).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/updatescenariosdialog.h"

#include "history/lanecolors.h"
#include "history/updateplanmodel.h"
#include "ui/theme/themehelpers.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

#include <openswmm/engine/openswmm_scenario.h>

#include <QButtonGroup>
#include <QCheckBox>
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

using history::UpdatePlanModel;
using Outcome = UpdatePlanModel::Outcome;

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

/// A chip's fill and ink for an outcome.
std::pair<QColor, QColor> chipColors(Outcome o)
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    switch (o) {
    case Outcome::Clean:
    case Outcome::Resolved:
        return {c.changeAddedChip, c.changeAddedChipText};
    case Outcome::Conflict:
        return {c.changeConflictChip, c.changeConflictChipText};
    case Outcome::CommitFirst:
        return {c.changeInfoChip, c.changeInfoChipText};
    case Outcome::UpToDate:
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

/// The scenario with its lane's dot, and the result as a chip.
class UpdateRowDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QSize s = QStyledItemDelegate::sizeHint(option, index);
        s.setHeight(option.fontMetrics.height() + 20);
        return s;
    }

    void paint(QPainter *p, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        const int column = index.column();
        if (column != UpdatePlanModel::ScenarioColumn && column != UpdatePlanModel::ResultColumn) {
            QStyleOptionViewItem o = option;
            if (column != UpdatePlanModel::IncludeColumn)
                o.palette.setColor(QPalette::Text, ThemeManager::instance()->colors().text);
            QStyledItemDelegate::paint(p, o, index);
            return;
        }
        const ThemeColors &c = ThemeManager::instance()->colors();
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        if (option.state & QStyle::State_Selected)
            p->fillRect(option.rect, c.selectionFill);
        const QRect r = option.rect.adjusted(6, 0, -6, 0);
        const QString text = index.data(Qt::DisplayRole).toString();
        if (column == UpdatePlanModel::ScenarioColumn) {
            const int lane = index.data(UpdatePlanModel::LaneRole).toInt();
            p->setPen(Qt::NoPen);
            p->setBrush(history::laneColor(std::max(0, lane), darkTheme()));
            p->drawEllipse(QPointF(r.left() + 5.0, r.center().y() + 0.5), 4.5, 4.5);
            const QFont bold = scaled(option.font, 1.0, QFont::DemiBold);
            p->setFont(bold);
            p->setPen(c.text);
            const QRect textRect = r.adjusted(16, 0, 0, 0);
            p->drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft,
                        QFontMetrics(bold).elidedText(text, Qt::ElideRight, textRect.width()));
        } else {
            const auto [fill, ink] =
                chipColors(Outcome(index.data(UpdatePlanModel::OutcomeRole).toInt()));
            const QFont small = scaled(option.font, 11.5 / 13.0, QFont::DemiBold);
            const QFontMetrics fm(small);
            const QRectF chip(r.left(), r.center().y() - fm.height() / 2.0 - 2,
                              fm.horizontalAdvance(text) + 18, fm.height() + 4);
            p->setPen(Qt::NoPen);
            p->setBrush(fill);
            p->drawRoundedRect(chip, chip.height() / 2, chip.height() / 2);
            p->setFont(small);
            p->setPen(ink);
            p->drawText(chip, Qt::AlignCenter, text);
        }
        p->restore();
    }
};

QString originKey(const QString &scenario, const QString &kind, const QString &id)
{
    return scenario + QLatin1Char('\n') + kind + QLatin1Char('\n') + id;
}

/// "today 14:02", "Dec 18 09:30"
QString whenText(const QDateTime &at)
{
    const QDateTime local = at.toLocalTime();
    const QString time = local.toString(QStringLiteral("HH:mm"));
    if (local.date() == QDate::currentDate())
        return UpdateScenariosDialog::tr("today %1").arg(time);
    return local.toString(QStringLiteral("MMM d ")) + time;
}

} // namespace

UpdateScenariosDialog::UpdateScenariosDialog(UpdatePlanModel *model, QWidget *parent)
    : QDialog(parent), mModel(model)
{
    setObjectName(QStringLiteral("updateScenariosDialog"));
    setWindowTitle(tr("Update scenarios"));

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    const auto rule = [this] {
        auto *line = new QFrame(this);
        line->setFrameShape(QFrame::HLine);
        line->setFrameShadow(QFrame::Plain);
        return line;
    };

    // Header: the source and its newest revision.
    auto *heading = new QVBoxLayout;
    heading->setContentsMargins(20, 16, 20, 14);
    heading->setSpacing(4);
    mTitle = new QLabel(this);
    mTitle->setObjectName(QStringLiteral("updateScenariosTitle"));
    mTitle->setFont(scaled(mTitle->font(), 16.0 / 13.0, QFont::DemiBold));
    mSubtitle = new QLabel(this);
    mSubtitle->setObjectName(QStringLiteral("updateScenariosSubtitle"));
    mSubtitle->setTextFormat(Qt::RichText);
    mSubtitle->setFont(scaled(mSubtitle->font(), 12.0 / 13.0));
    mSubtitle->setWordWrap(true);
    theme::applyHintRole(mSubtitle);
    heading->addWidget(mTitle);
    heading->addWidget(mSubtitle);
    root->addLayout(heading);
    root->addWidget(rule());

    // Method, what to send, and the counts.
    auto *bar = new QHBoxLayout;
    bar->setContentsMargins(20, 10, 20, 10);
    bar->setSpacing(12);
    auto *methodLabel = new QLabel(tr("Method"), this);
    methodLabel->setFont(scaled(methodLabel->font(), 1.0, QFont::DemiBold));
    bar->addWidget(methodLabel);
    auto *segments = new QHBoxLayout;
    segments->setSpacing(0);
    mMethods = new QButtonGroup(this);
    mMethods->setExclusive(true);
    const QString source = model ? model->source() : QString();
    const struct {
        int method;
        const char *name;
        QString text;
        QString tip;
    } kMethods[] = {
        {SWMM_SCN_UPDATE_REBASE, "updateMethodRebase", tr("&Rebase onto %1").arg(literal(source)),
         tr("Each scenario becomes %1 plus its own edits").arg(source)},
        {SWMM_SCN_UPDATE_MERGE, "updateMethodMerge", tr("&Merge %1 in").arg(literal(source)),
         tr("Each scenario gains a merge revision with %1's changes").arg(source)},
    };
    for (const auto &m : kMethods) {
        auto *button = new QPushButton(m.text, this);
        button->setObjectName(QLatin1String(m.name));
        button->setCheckable(true);
        button->setAutoDefault(false);
        button->setToolTip(m.tip);
        mMethods->addButton(button, m.method);
        segments->addWidget(button);
    }
    bar->addLayout(segments);
    bar->addSpacing(12);
    auto *sendLabel = new QLabel(tr("Send"), this);
    sendLabel->setFont(scaled(sendLabel->font(), 1.0, QFont::DemiBold));
    bar->addWidget(sendLabel);
    mSendAll = new QRadioButton(tr("&All missing %1 changes").arg(literal(source)), this);
    mSendAll->setObjectName(QStringLiteral("updateSendAll"));
    mSendOnly = new QRadioButton(this);
    mSendOnly->setObjectName(QStringLiteral("updateSendOnly"));
    auto *sends = new QButtonGroup(this);
    sends->addButton(mSendAll, 0);
    sends->addButton(mSendOnly, 1);
    bar->addWidget(mSendAll);
    bar->addWidget(mSendOnly);
    bar->addStretch(1);
    const auto chip = [this, bar](const char *name) {
        auto *label = new QLabel(this);
        label->setObjectName(QLatin1String(name));
        label->setFont(scaled(label->font(), 11.5 / 13.0, QFont::DemiBold));
        bar->addWidget(label);
        return label;
    };
    mReadyChip = chip("updateReadyChip");
    mDecisionChip = chip("updateDecisionChip");
    mUpToDateChip = chip("updateUpToDateChip");
    mCommitFirstChip = chip("updateCommitFirstChip");
    root->addLayout(bar);
    root->addWidget(rule());

    // The scenarios, and the selected one beside them.
    auto *split = new QSplitter(Qt::Horizontal, this);
    split->setObjectName(QStringLiteral("updateScenariosSplit"));
    split->setChildrenCollapsible(false);
    mTable = new QTableView(split);
    mTable->setObjectName(QStringLiteral("updateScenariosTable"));
    mTable->setAccessibleName(tr("Scenarios to update"));
    mTable->setModel(model);
    mTable->setItemDelegate(new UpdateRowDelegate(mTable));
    mTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    mTable->setSelectionMode(QAbstractItemView::SingleSelection);
    mTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    mTable->setShowGrid(false);
    mTable->setFrameShape(QFrame::NoFrame);
    mTable->setWordWrap(false);
    mTable->verticalHeader()->hide();
    mTable->horizontalHeader()->setHighlightSections(false);
    mTable->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    mTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    mTable->horizontalHeader()->setStretchLastSection(true);
    mTable->setColumnWidth(UpdatePlanModel::IncludeColumn, 40);
    mTable->setColumnWidth(UpdatePlanModel::ScenarioColumn, 230);
    mTable->setColumnWidth(UpdatePlanModel::BuiltOnColumn, 70);
    mTable->setColumnWidth(UpdatePlanModel::BringsColumn, 130);
    mTable->setColumnWidth(UpdatePlanModel::ResultColumn, 120);

    auto *scroll = new QScrollArea(split);
    scroll->setObjectName(QStringLiteral("updateScenariosDetail"));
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
    mDetailTitle->setObjectName(QStringLiteral("updateDetailTitle"));
    mDetailTitle->setTextFormat(Qt::RichText);
    mDetailTitle->setFont(scaled(mDetailTitle->font(), 14.0 / 13.0, QFont::DemiBold));
    mDetailChip = new QLabel(side);
    mDetailChip->setObjectName(QStringLiteral("updateDetailChip"));
    mDetailChip->setFont(scaled(mDetailChip->font(), 11.5 / 13.0, QFont::DemiBold));
    detailHead->addWidget(mDetailTitle, 1);
    detailHead->addWidget(mDetailChip, 0, Qt::AlignVCenter);
    sideLayout->addLayout(detailHead);
    mDetailSummary = new QLabel(side);
    mDetailSummary->setObjectName(QStringLiteral("updateDetailSummary"));
    mDetailSummary->setWordWrap(true);
    sideLayout->addWidget(mDetailSummary);
    mCards = new QVBoxLayout;
    mCards->setContentsMargins(0, 0, 0, 0);
    mCards->setSpacing(10);
    sideLayout->addLayout(mCards);
    mAfterText = new QLabel(side);
    mAfterText->setObjectName(QStringLiteral("updateDetailAfter"));
    mAfterText->setWordWrap(true);
    mAfterText->setFont(scaled(mAfterText->font(), 12.0 / 13.0));
    theme::applyHintRole(mAfterText);
    sideLayout->addWidget(mAfterText);
    mMethodCard = new QFrame(side);
    mMethodCard->setObjectName(QStringLiteral("updateMethodCard"));
    auto *methodLayout = new QVBoxLayout(mMethodCard);
    methodLayout->setContentsMargins(12, 10, 12, 10);
    methodLayout->setSpacing(3);
    mMethodTitle = new QLabel(mMethodCard);
    mMethodTitle->setObjectName(QStringLiteral("updateMethodTitle"));
    mMethodTitle->setFont(scaled(mMethodTitle->font(), 1.0, QFont::DemiBold));
    mMethodText = new QLabel(mMethodCard);
    mMethodText->setObjectName(QStringLiteral("updateMethodText"));
    mMethodText->setWordWrap(true);
    methodLayout->addWidget(mMethodTitle);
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
    options->setSpacing(24);
    mChildren = new QCheckBox(this);
    mChildren->setObjectName(QStringLiteral("updateIncludeChildren"));
    mMarkRuns = new QCheckBox(tr("Mark their latest runs as out of date"), this);
    mMarkRuns->setObjectName(QStringLiteral("updateMarkRuns"));
    mMarkRuns->setChecked(true);
    mMarkRuns->setEnabled(false);
    mMarkRuns->setToolTip(
        tr("A run is out of date once its scenario moves past the revision it ran."));
    mRunAfter = new QCheckBox(tr("Run the updated scenarios afterwards"), this);
    mRunAfter->setObjectName(QStringLiteral("updateRunAfterwards"));
    mRunAfter->setEnabled(false);
    mRunAfter->setToolTip(tr("Running several scenarios in a row comes in a later version."));
    options->addWidget(mChildren);
    options->addWidget(mMarkRuns);
    options->addWidget(mRunAfter);
    options->addStretch(1);
    root->addLayout(options);
    root->addWidget(rule());

    // Footer.
    auto *footer = new QHBoxLayout;
    footer->setContentsMargins(20, 14, 20, 14);
    footer->setSpacing(10);
    mNote = new QLabel(this);
    mNote->setObjectName(QStringLiteral("updateScenariosNote"));
    mNote->setWordWrap(true);
    footer->addWidget(mNote, 1);
    auto *cancel = new QPushButton(tr("Cancel"), this);
    cancel->setObjectName(QStringLiteral("updateScenariosCancel"));
    cancel->setAutoDefault(false);
    mUpdate = new QPushButton(this);
    mUpdate->setObjectName(QStringLiteral("updateScenariosUpdate"));
    mUpdate->setDefault(true);
    footer->addWidget(cancel);
    footer->addWidget(mUpdate);
    root->addLayout(footer);

    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(mUpdate, &QPushButton::clicked, this, &QDialog::accept);
    if (model) {
        connect(mMethods, &QButtonGroup::idClicked, model, &UpdatePlanModel::setMethod);
        connect(sends, &QButtonGroup::idClicked, model,
                [model](int id) { model->setSendOnlyHead(id == 1); });
        connect(mChildren, &QCheckBox::toggled, model, &UpdatePlanModel::setIncludeChildren);
        connect(model, &UpdatePlanModel::modelReset, this, [this] {
            showDetail();
            refresh();
        });
        connect(model, &UpdatePlanModel::planChanged, this, &UpdateScenariosDialog::refresh);
        connect(model, &UpdatePlanModel::checkNeeded, this, &UpdateScenariosDialog::refresh);
    }
    connect(mTable->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
            [this](const QModelIndex &current) {
                if (!mModel || !current.isValid())
                    return;
                const QString name = mModel->scenario(current.row()).name;
                if (name == mSelected)
                    return;
                mSelected = name;
                showDetail();
                refresh();
            });
    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this,
            &UpdateScenariosDialog::applyTheme);

    showHeader();
    showDetail();
    applyTheme();
    resize(1200, 840);
}

void UpdateScenariosDialog::setSourceRevision(const QString &message, const QString &author,
                                              const QDateTime &at)
{
    mMessage = message;
    mAuthor = author;
    mAt = at;
    showHeader();
}

void UpdateScenariosDialog::setOrigin(const QString &scenario, const QString &kind,
                                      const QString &id, const QString &text)
{
    mOriginOf.insert(originKey(scenario, kind, id), text);
    showOrigins();
}

void UpdateScenariosDialog::setChecking(bool checking)
{
    mChecking = checking;
    refresh();
}

void UpdateScenariosDialog::selectScenario(const QString &name)
{
    if (!mModel)
        return;
    const int row = mModel->rowOf(name);
    if (row >= 0)
        mTable->setCurrentIndex(mModel->index(row, UpdatePlanModel::ScenarioColumn));
}

QString UpdateScenariosDialog::selectedScenario() const
{
    return mSelected;
}

void UpdateScenariosDialog::showHeader()
{
    if (!mModel)
        return;
    const QString source = mModel->source();
    mTitle->setText(tr("Update scenarios from %1").arg(source));
    const QString head = mModel->sourceHeadLabel();
    QString text = tr("%1 is now at <b>%2</b>").arg(source.toHtmlEscaped(), head.toHtmlEscaped());
    const QString first = mMessage.section(QLatin1Char('\n'), 0, 0);
    if (!first.isEmpty())
        text += QStringLiteral(" “%1”").arg(first.toHtmlEscaped());
    if (const QString summary = mModel->sourceSummary(); !summary.isEmpty())
        text += QStringLiteral(" (%1)").arg(summary.toHtmlEscaped());
    if (!mAuthor.isEmpty())
        text += QStringLiteral(" · ") + mAuthor.toHtmlEscaped();
    if (mAt.isValid())
        text += QStringLiteral(" · ") + whenText(mAt);
    mSubtitle->setText(text);
    mSendOnly->setText(tr("&Only %1").arg(literal(head)));
}

void UpdateScenariosDialog::showDetail()
{
    if (!mModel)
        return;
    // The old cards go at once: no signal of theirs is running.
    qDeleteAll(mCardList);
    mCardList.clear();
    int row = mModel->rowOf(mSelected);
    if (row < 0 && mModel->rowCount() > 0) {
        // The first scenario that needs a decision, else the first.
        row = 0;
        for (int r = 0; r < mModel->rowCount(); ++r)
            if (mModel->outcome(r) == Outcome::Conflict && !mModel->conflictsOf(r).isEmpty()) {
                row = r;
                break;
            }
        mSelected = mModel->scenario(row).name;
    }
    if (row >= 0) {
        const QSignalBlocker block(mTable->selectionModel());
        mTable->setCurrentIndex(mModel->index(row, UpdatePlanModel::ScenarioColumn));
        mTable->selectRow(row);
        for (int change : mModel->conflictsOf(row)) {
            QFrame *card = conflictCard(row, change, mCardList.isEmpty());
            mCardList.append(card);
            mCards->addWidget(card);
        }
    }
    showOrigins();
    applyTheme();
}

QFrame *UpdateScenariosDialog::conflictCard(int row, int change, bool first)
{
    const history::UpdateScenario &s = mModel->scenario(row);
    const history::UpdateChange &c = s.changes[change];
    const bool whole = c.table.isEmpty();
    const QString units = mModel->unitsOf(row, change);
    const QString source = mModel->source();

    auto *card = new QFrame(this);
    card->setObjectName(QStringLiteral("updateConflict"));
    card->setProperty("change", change);
    card->setProperty("originKey", originKey(s.name, c.objectKind, c.objectId));
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(14, 10, 14, 12);
    layout->setSpacing(8);

    auto *head = new QHBoxLayout;
    head->setSpacing(8);
    auto *name = new QLabel(tr("%1 %2").arg(mModel->objectTypeOf(row, change), c.objectId), card);
    name->setFont(scaled(name->font(), 1.0, QFont::DemiBold));
    auto *field = new QLabel(mModel->fieldOf(row, change), card);
    field->setObjectName(QStringLiteral("updateConflictField"));
    auto *status = new QLabel(card);
    status->setObjectName(QStringLiteral("updateConflictStatus"));
    status->setFont(scaled(status->font(), 12.0 / 13.0, QFont::DemiBold));
    head->addWidget(name);
    head->addWidget(field, 1);
    head->addWidget(status);
    layout->addLayout(head);

    // Old Baseline / New Baseline (R8) / the scenario.
    auto *values = new QGridLayout;
    values->setHorizontalSpacing(20);
    values->setVerticalSpacing(2);
    const struct {
        const char *name;
        QString caption;
        QString value;
    } columns[] = {
        {"updateAncestorValue", tr("Old %1").arg(source),
         withUnits(mModel->ancestorText(row, change), units)},
        {"updateSourceValue", tr("New %1 (%2)").arg(source, mModel->sourceHeadLabel()),
         withUnits(mModel->sourceText(row, change), units)},
        {"updateScenarioValue", s.name, withUnits(mModel->scenarioText(row, change), units)},
    };
    for (int i = 0; i < 3; ++i) {
        auto *caption = new QLabel(columns[i].caption, card);
        caption->setFont(scaled(caption->font(), 11.5 / 13.0));
        theme::applyHintRole(caption);
        auto *value = new QLabel(columns[i].value, card);
        value->setObjectName(QLatin1String(columns[i].name));
        value->setFont(scaled(value->font(), 1.0, QFont::DemiBold));
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        values->addWidget(caption, 0, i);
        values->addWidget(value, 1, i);
        values->setColumnStretch(i, 1);
    }
    layout->addLayout(values);

    auto *origin = new QLabel(card);
    origin->setObjectName(QStringLiteral("updateOrigin"));
    origin->setWordWrap(true);
    origin->setFont(scaled(origin->font(), 12.0 / 13.0));
    theme::applyHintRole(origin);
    origin->hide();
    layout->addWidget(origin);

    // The answers. Only the first card has mnemonics: Alt+K would name a button on every card.
    auto *answers = new QWidget(card);
    answers->setObjectName(QStringLiteral("updateAnswers"));
    answers->setAccessibleName(tr("Resolve %1 in %2").arg(c.objectId, s.name));
    auto *choices = new QVBoxLayout(answers);
    choices->setContentsMargins(0, 0, 0, 0);
    choices->setSpacing(4);
    const auto keyed = [first](QString text) {
        return first ? text : text.remove(text.indexOf(QLatin1Char('&')), 1);
    };
    const QString mine = withUnits(mModel->scenarioText(row, change), units);
    const QString theirs = withUnits(mModel->sourceText(row, change), units);
    // An object deleted on one side and changed on the other, in the design's words (screen 05).
    QString keepText, takeText;
    if (!whole) {
        keepText = keyed(tr("&Keep this scenario’s %1")).arg(literal(mine));
        takeText = keyed(tr("&Take %1’s %2")).arg(literal(source), literal(theirs));
    } else if (!c.hasScenario) {
        keepText = keyed(tr("&Keep it deleted; %1’s change does not apply to %2"))
                       .arg(literal(source), literal(s.name));
        takeText =
            keyed(tr("Res&tore %1 with %2’s change")).arg(literal(c.objectId), literal(source));
    } else if (!c.hasSource) {
        keepText = keyed(tr("&Keep %1 with this scenario’s changes")).arg(literal(c.objectId));
        takeText = keyed(tr("Delete i&t, as %1 did")).arg(literal(source));
    } else {
        keepText = keyed(tr("&Keep this scenario’s version"));
        takeText = keyed(tr("&Take %1’s version")).arg(literal(source));
    }
    auto *keep = new QRadioButton(keepText, answers);
    keep->setObjectName(QStringLiteral("updateKeep"));
    keep->setEnabled(c.canKeep);
    auto *take = new QRadioButton(takeText, answers);
    take->setObjectName(QStringLiteral("updateTake"));
    take->setEnabled(c.canTake);
    auto *group = new QButtonGroup(card);
    group->addButton(keep, SWMM_SCN_KEEP_SCENARIO);
    group->addButton(take, SWMM_SCN_TAKE_SOURCE);
    choices->addWidget(keep);
    choices->addWidget(take);
    QLineEdit *value = nullptr;
    QRadioButton *use = nullptr;
    if (c.canValue) {
        auto *valueRow = new QHBoxLayout;
        valueRow->setSpacing(8);
        use = new QRadioButton(keyed(tr("&Use another value")), answers);
        use->setObjectName(QStringLiteral("updateUseValue"));
        value = new QLineEdit(answers);
        value->setObjectName(QStringLiteral("updateValue"));
        value->setAccessibleName(tr("Value for %1 in %2").arg(c.objectId, s.name));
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

    // The same conflict in other scenarios (C3-36).
    QCheckBox *same = nullptr;
    const QVector<int> others = mModel->sameConflictRows(row, change);
    if (!others.isEmpty()) {
        auto *line = new QFrame(card);
        line->setFrameShape(QFrame::HLine);
        line->setFrameShadow(QFrame::Plain);
        layout->addWidget(line);
        QStringList names{s.name};
        for (int r : others)
            names << mModel->scenario(r).name;
        const QString list =
            names.size() == 2
                ? tr("%1 and %2").arg(names[0], names[1])
                : tr("%1 and %2").arg(names.mid(0, names.size() - 1).join(", "), names.back());
        // Two lines: a check box does not wrap, and one line would widen the pane.
        same = new QCheckBox(
            tr("Use this choice for %1,\nwhich have the same conflict").arg(literal(list)), card);
        same->setObjectName(QStringLiteral("updateSameConflict"));
        same->setChecked(true);
        layout->addWidget(same);
    }

    // The answer given so far.
    if (const auto a = mModel->answer(row, change)) {
        if (QAbstractButton *b = group->button(a->choice))
            b->setChecked(true);
        if (value && a->choice == SWMM_SCN_USE_VALUE)
            value->setText(a->value);
    }

    const QPointer<history::UpdatePlanModel> model(mModel);
    const auto answer = [model, row, change, same, value](int choice) {
        if (model)
            model->setAnswer(row, change, choice,
                             choice == SWMM_SCN_USE_VALUE && value ? value->text() : QString(),
                             same && same->isChecked());
    };
    connect(group, &QButtonGroup::idClicked, this, answer);
    if (value) {
        connect(value, &QLineEdit::textEdited, this, [use, answer] {
            use->setChecked(true);
            answer(SWMM_SCN_USE_VALUE);
        });
        connect(use, &QRadioButton::clicked, this, [value] { value->setFocus(); });
    }
    if (same)
        connect(same, &QCheckBox::toggled, this, [group, answer] {
            if (group->checkedId() >= 0)
                answer(group->checkedId());
        });
    return card;
}

void UpdateScenariosDialog::showOrigins()
{
    for (QFrame *card : std::as_const(mCardList)) {
        const QString text = mOriginOf.value(card->property("originKey").toString());
        if (auto *origin = card->findChild<QLabel *>(QStringLiteral("updateOrigin"))) {
            origin->setText(text);
            origin->setVisible(!text.isEmpty());
        }
    }
}

void UpdateScenariosDialog::refresh()
{
    if (!mModel)
        return;
    const ThemeColors &c = ThemeManager::instance()->colors();
    if (QAbstractButton *b = mMethods->button(mModel->method()))
        b->setChecked(true);
    mSendOnly->setEnabled(mModel->canSendOnlyHead());
    (mModel->sendsOnlyHead() ? mSendOnly : mSendAll)->setChecked(true);
    {
        const QSignalBlocker block(mChildren);
        mChildren->setChecked(mModel->includesChildren());
    }
    const QString example = mModel->childExample();
    mChildren->setText(example.isEmpty()
                           ? tr("Update scenarios &built on these too")
                           : tr("Update scenarios &built on these too (%1)").arg(literal(example)));

    const auto setChip = [](QLabel *chip, int n, const QString &text, Outcome o) {
        chip->setVisible(n > 0);
        chip->setText(text);
        chip->setStyleSheet(chipStyle(chipColors(o)));
    };
    const int ready = mModel->count(Outcome::Clean);
    const int decide = mModel->count(Outcome::Conflict);
    const int upToDate = mModel->count(Outcome::UpToDate);
    const int commitFirst = mModel->count(Outcome::CommitFirst);
    setChip(mReadyChip, ready, tr("%1 ready").arg(ready), Outcome::Clean);
    setChip(mDecisionChip, decide,
            decide == 1 ? tr("1 needs a decision") : tr("%1 need a decision").arg(decide),
            Outcome::Conflict);
    setChip(mUpToDateChip, upToDate, tr("%1 up to date").arg(upToDate), Outcome::UpToDate);
    setChip(mCommitFirstChip, commitFirst, tr("%1 commit first").arg(commitFirst),
            Outcome::CommitFirst);

    // The selected scenario.
    const int row = mModel->rowOf(mSelected);
    if (row >= 0) {
        const QModelIndex at = mModel->index(row, UpdatePlanModel::ScenarioColumn);
        const QColor lane = history::laneColor(
            std::max(0, at.data(UpdatePlanModel::LaneRole).toInt()), darkTheme());
        mDetailTitle->setText(QStringLiteral("<span style=\"color:%1\">●</span> %2")
                                  .arg(lane.name(), at.data().toString().toHtmlEscaped()));
        const QString result = mModel->index(row, UpdatePlanModel::ResultColumn).data().toString();
        mDetailChip->setText(result);
        mDetailChip->setStyleSheet(chipStyle(chipColors(mModel->outcome(row))));
        mDetailChip->show();
        mDetailSummary->setText(mModel->summaryOf(row));
        const Outcome o = mModel->outcome(row);
        mAfterText->setVisible(o != Outcome::UpToDate && o != Outcome::CommitFirst);
        mAfterText->setText(mModel->afterText(row));
    } else {
        mDetailTitle->setText(tr("No scenario is built on %1.").arg(mModel->source()));
        mDetailChip->hide();
        mDetailSummary->clear();
        mAfterText->hide();
    }
    mMethodTitle->setText(mModel->methodTitle());
    mMethodText->setText(mModel->methodText());

    for (QFrame *card : std::as_const(mCardList)) {
        const bool done = row >= 0 && mModel->answer(row, card->property("change").toInt());
        const QColor tone = done ? c.changeAdded : c.changeConflict;
        card->setStyleSheet(
            QStringLiteral("QFrame#updateConflict { background-color: %1; border: 1px solid %2;"
                           " border-radius: 8px; }")
                .arg(mixed(c.surfaceRaised, tone, 0.06).name(),
                     mixed(c.surfaceRaised, tone, 0.55).name()));
        if (auto *status = card->findChild<QLabel *>(QStringLiteral("updateConflictStatus"))) {
            status->setText(done ? tr("Resolved") : tr("Conflict"));
            status->setStyleSheet(
                QStringLiteral("color: %1;")
                    .arg((done ? c.changeAddedChipText : c.changeConflictChipText).name()));
        }
    }

    mNote->setText(mChecking ? tr("Checking what each scenario would get…") : mModel->footnote());
    mNote->setStyleSheet(QStringLiteral("color: %1;").arg(c.hintText.name()));
    mUpdate->setText(mModel->actionText());
    mUpdate->setEnabled(!mChecking && mModel->canUpdate());
}

void UpdateScenariosDialog::applyTheme()
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    // The methods as one segmented control.
    const QString segments =
        QStringLiteral("QPushButton { border: 1px solid %1; border-radius: 0px; padding: 5px 14px;"
                       " background-color: %2; color: %3; margin-left: -1px; }"
                       " QPushButton:checked { background-color: %4; color: %5; font-weight: 600; }"
                       " QPushButton:focus { border: 2px solid %6; }")
            .arg(c.controlBorder.name(), c.surfaceRaised.name(), c.text.name(), c.accent.name(),
                 c.accentText.name(), c.focusRing.name());
    for (QAbstractButton *b : mMethods->buttons()) {
        QString style = segments;
        if (b == mMethods->buttons().front())
            style += QStringLiteral(" QPushButton { border-top-left-radius: 6px;"
                                    " border-bottom-left-radius: 6px; margin-left: 0px; }");
        if (b == mMethods->buttons().back())
            style += QStringLiteral(" QPushButton { border-top-right-radius: 6px;"
                                    " border-bottom-right-radius: 6px; }");
        b->setStyleSheet(style);
    }
    mMethodCard->setStyleSheet(QStringLiteral("QFrame#updateMethodCard { border: 1px solid %1;"
                                              " border-radius: 8px; background-color: %2; }")
                                   .arg(c.border.name(), c.surfaceRaised.name()));
    mTable->setStyleSheet(
        QStringLiteral("QTableView { background-color: %1; selection-background-color: %2;"
                       " selection-color: %3; }")
            .arg(c.surfaceRaised.name(), c.selectionFill.name(), c.text.name()));
    refresh();
}

} // namespace openswmmvis::ui
