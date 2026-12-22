/**
 * @file      applypatchdialog.cpp
 * @brief     History › Apply patch… (screen 04, G10).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/applypatchdialog.h"

#include "history/patchapplymodel.h"
#include "ui/theme/themehelpers.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"
#include "ui/widgets/patchpreviewview.h"

#include <openswmm/engine/openswmm_scenario.h>

#include <QButtonGroup>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QPainter>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSortFilterProxyModel>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include <utility>

namespace openswmmvis::ui
{

namespace
{

using history::PatchApplyModel;
using Status = PatchApplyModel::Status;
using Mode = PatchApplyModel::Mode;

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

/// The conflict card's mark, 16 px: a triangle with "!".
QPixmap warningMark(const QColor &color, qreal dpr)
{
    QPixmap pixmap(QSize(16, 16) * dpr);
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    QPen pen(color, 1.5);
    pen.setJoinStyle(Qt::RoundJoin);
    pen.setCapStyle(Qt::RoundCap);
    p.setPen(pen);
    p.drawPolygon(QPolygonF({QPointF(8, 1.8), QPointF(14.6, 14), QPointF(1.4, 14)}));
    p.drawLine(QPointF(8, 6), QPointF(8, 9.6));
    p.drawPoint(QPointF(8, 12));
    return pixmap;
}

/// One row of "Changes in this patch": a check or a dash, the object, its summary, its status.
class PatchRowDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &) const override
    {
        return {200, option.fontMetrics.height() + 20};
    }

    void paint(QPainter *p, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        const ThemeColors &c = ThemeManager::instance()->colors();
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const QRect r = option.rect;
        if (option.state & QStyle::State_Selected)
            p->fillRect(r, c.selectionFill);
        p->setPen(c.border);
        p->drawLine(r.bottomLeft(), r.bottomRight());

        const auto status = Status(index.data(PatchApplyModel::StatusRole).toInt());
        const bool clean = status == Status::Clean || status == Status::Resolved;
        const QPointF mark(r.left() + 20.0, r.center().y() + 0.5);
        QPen pen(clean ? c.changeAdded : c.hintText, 1.6);
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        p->setPen(pen);
        if (clean)
            p->drawPolyline(
                QPolygonF({mark + QPointF(-4, 0), mark + QPointF(-1.2, 3), mark + QPointF(4, -3)}));
        else
            p->drawLine(mark + QPointF(-4, 0), mark + QPointF(4, 0));

        const QFont bold = scaled(option.font, 1.0, QFont::DemiBold);
        const QFont small = scaled(option.font, 12.0 / 13.0);
        const QString statusText = index.data(PatchApplyModel::StatusTextRole).toString();
        const int statusWidth = QFontMetrics(small).horizontalAdvance(statusText);
        const QRect idRect(r.left() + 40, r.top(), 64, r.height());
        const QRect statusRect(r.right() - 16 - statusWidth, r.top(), statusWidth, r.height());
        const QRect summaryRect(idRect.right() + 8, r.top(),
                                statusRect.left() - 12 - idRect.right() - 8, r.height());
        p->setFont(bold);
        p->setPen(c.text);
        p->drawText(idRect, Qt::AlignVCenter | Qt::AlignLeft,
                    QFontMetrics(bold).elidedText(index.data(Qt::DisplayRole).toString(),
                                                  Qt::ElideRight, idRect.width()));
        p->setFont(option.font);
        p->drawText(
            summaryRect, Qt::AlignVCenter | Qt::AlignLeft,
            option.fontMetrics.elidedText(index.data(PatchApplyModel::SummaryRole).toString(),
                                          Qt::ElideRight, summaryRect.width()));
        p->setFont(small);
        p->setPen(clean ? c.changeAddedChipText : c.hintText);
        p->drawText(statusRect, Qt::AlignVCenter | Qt::AlignRight, statusText);
        p->restore();
    }
};

/// The rows without a conflict; a conflicting object gets a card instead.
class CleanRowsProxy : public QSortFilterProxyModel
{
public:
    using QSortFilterProxyModel::QSortFilterProxyModel;

protected:
    bool filterAcceptsRow(int row, const QModelIndex &parent) const override
    {
        return !sourceModel()->index(row, 0, parent).data(PatchApplyModel::ConflictRole).toBool();
    }
};

} // namespace

ApplyPatchDialog::ApplyPatchDialog(PatchApplyModel *model, QWidget *parent)
    : QDialog(parent), mModel(model)
{
    setObjectName(QStringLiteral("applyPatchDialog"));
    setWindowTitle(tr("Apply patch"));

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    const auto rule = [this] {
        auto *line = new QFrame(this);
        line->setFrameShape(QFrame::HLine);
        line->setFrameShadow(QFrame::Plain);
        return line;
    };

    // Header: the patch, where it came from, and what it applies to.
    auto *header = new QHBoxLayout;
    header->setContentsMargins(20, 16, 20, 14);
    header->setSpacing(16);
    auto *heading = new QVBoxLayout;
    heading->setSpacing(4);
    mTitle = new QLabel(this);
    mTitle->setObjectName(QStringLiteral("applyPatchTitle"));
    mTitle->setFont(scaled(mTitle->font(), 16.0 / 13.0, QFont::DemiBold));
    mSubtitle = new QLabel(this);
    mSubtitle->setObjectName(QStringLiteral("applyPatchSubtitle"));
    mSubtitle->setFont(scaled(mSubtitle->font(), 12.0 / 13.0));
    mSubtitle->setWordWrap(true);
    theme::applyHintRole(mSubtitle);
    heading->addWidget(mTitle);
    heading->addWidget(mSubtitle);
    header->addLayout(heading, 1);
    auto *applyTo = new QLabel(tr("Apply to"), this);
    theme::applyHintRole(applyTo);
    mTarget = new QLabel(this);
    mTarget->setObjectName(QStringLiteral("applyPatchTarget"));
    mTarget->setTextFormat(Qt::RichText);
    applyTo->setBuddy(mTarget);
    header->addWidget(applyTo, 0, Qt::AlignTop);
    header->addWidget(mTarget, 0, Qt::AlignTop);
    root->addLayout(header);
    root->addWidget(rule());

    // Conflict mode, its help and the counts.
    auto *modes = new QHBoxLayout;
    modes->setContentsMargins(20, 10, 20, 10);
    modes->setSpacing(12);
    auto *modeLabel = new QLabel(tr("Conflict mode"), this);
    modeLabel->setFont(scaled(modeLabel->font(), 1.0, QFont::DemiBold));
    modes->addWidget(modeLabel);
    auto *segments = new QHBoxLayout;
    segments->setSpacing(0);
    mModes = new QButtonGroup(this);
    mModes->setExclusive(true);
    const struct {
        Mode mode;
        const char *name;
        const char *text;
        const char *tip;
    } kModes[] = {
        {Mode::Strict, "applyPatchModeStrict", QT_TR_NOOP("&Strict"),
         QT_TR_NOOP("Any conflict stops the apply; nothing is written")},
        {Mode::Interactive, "applyPatchModeInteractive", QT_TR_NOOP("&Interactive"),
         QT_TR_NOOP("Resolve each conflict here")},
        {Mode::ThreeWay, "applyPatchModeThreeWay", QT_TR_NOOP("Three-way"), ""},
        {Mode::Force, "applyPatchModeForce", QT_TR_NOOP("&Force"),
         QT_TR_NOOP("Take the patch value for every conflict")},
    };
    for (const auto &m : kModes) {
        auto *button = new QPushButton(tr(m.text), this);
        button->setObjectName(QLatin1String(m.name));
        button->setCheckable(true);
        button->setAutoDefault(false);
        button->setToolTip(*m.tip ? tr(m.tip) : QString());
        mModes->addButton(button, int(m.mode));
        segments->addWidget(button);
    }
    modes->addLayout(segments);
    mModeHelp = new QLabel(this);
    mModeHelp->setObjectName(QStringLiteral("applyPatchModeHelp"));
    theme::applyHintRole(mModeHelp);
    modes->addWidget(mModeHelp, 1);
    const auto chip = [this, modes](const char *name) {
        auto *label = new QLabel(this);
        label->setObjectName(QLatin1String(name));
        label->setFont(scaled(label->font(), 11.5 / 13.0, QFont::DemiBold));
        modes->addWidget(label);
        return label;
    };
    mCleanChip = chip("applyPatchCleanChip");
    mAlreadyChip = chip("applyPatchAlreadyChip");
    mSkippedChip = chip("applyPatchSkippedChip");
    mConflictChip = chip("applyPatchConflictChip");
    root->addLayout(modes);
    root->addWidget(rule());

    // The preview, and the changes beside it.
    auto *split = new QHBoxLayout;
    split->setContentsMargins(0, 0, 0, 0);
    split->setSpacing(0);
    mPreview = new PatchPreviewView(this);
    mPreview->setModel(model);
    split->addWidget(mPreview, 3);
    auto *divider = new QFrame(this);
    divider->setFrameShape(QFrame::VLine);
    divider->setFrameShadow(QFrame::Plain);
    split->addWidget(divider);

    auto *scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("applyPatchSide"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto *side = new QWidget(scroll);
    auto *sideLayout = new QVBoxLayout(side);
    sideLayout->setContentsMargins(0, 0, 0, 16);
    sideLayout->setSpacing(0);
    auto *changesHeading = new QLabel(tr("Changes in this patch"), side);
    changesHeading->setFont(scaled(changesHeading->font(), 1.0, QFont::DemiBold));
    changesHeading->setContentsMargins(16, 14, 16, 10);
    sideLayout->addWidget(changesHeading);
    auto *rules = new QFrame(side);
    rules->setFrameShape(QFrame::HLine);
    rules->setFrameShadow(QFrame::Plain);
    sideLayout->addWidget(rules);
    mList = new QListView(side);
    mList->setObjectName(QStringLiteral("applyPatchChanges"));
    mList->setAccessibleName(tr("Changes in this patch"));
    changesHeading->setBuddy(mList);
    auto *proxy = new CleanRowsProxy(mList);
    proxy->setSourceModel(model);
    mList->setModel(proxy);
    mList->setItemDelegate(new PatchRowDelegate(mList));
    mList->setFrameShape(QFrame::NoFrame);
    mList->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    mList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    mList->setUniformItemSizes(true);
    sideLayout->addWidget(mList);
    mCards = new QVBoxLayout;
    mCards->setContentsMargins(16, 12, 16, 0);
    mCards->setSpacing(10);
    sideLayout->addLayout(mCards);

    mAfter = new QFrame(side);
    mAfter->setObjectName(QStringLiteral("applyPatchAfter"));
    auto *after = new QVBoxLayout(mAfter);
    after->setContentsMargins(12, 10, 12, 10);
    after->setSpacing(3);
    auto *afterTitle = new QLabel(tr("After applying"), mAfter);
    afterTitle->setFont(scaled(afterTitle->font(), 1.0, QFont::DemiBold));
    mAfterText = new QLabel(mAfter);
    mAfterText->setObjectName(QStringLiteral("applyPatchAfterText"));
    mAfterText->setWordWrap(true);
    after->addWidget(afterTitle);
    after->addWidget(mAfterText);
    auto *afterRow = new QVBoxLayout;
    afterRow->setContentsMargins(16, 12, 16, 0);
    afterRow->addWidget(mAfter);
    sideLayout->addLayout(afterRow);
    sideLayout->addStretch(1);
    scroll->setWidget(side);
    split->addWidget(scroll, 2);
    root->addLayout(split, 1);
    root->addWidget(rule());

    // Footer: what applying would do, and the buttons.
    auto *footer = new QHBoxLayout;
    footer->setContentsMargins(20, 14, 20, 14);
    footer->setSpacing(10);
    mNote = new QLabel(this);
    mNote->setObjectName(QStringLiteral("applyPatchNote"));
    mNote->setWordWrap(true);
    footer->addWidget(mNote, 1);
    auto *save = new QPushButton(tr("Save &report…"), this);
    save->setObjectName(QStringLiteral("applyPatchSaveReport"));
    save->setAutoDefault(false);
    auto *cancel = new QPushButton(tr("Cancel"), this);
    cancel->setObjectName(QStringLiteral("applyPatchCancel"));
    cancel->setAutoDefault(false);
    mApply = new QPushButton(tr("&Apply and commit"), this);
    mApply->setObjectName(QStringLiteral("applyPatchApply"));
    mApply->setDefault(true);
    footer->addWidget(save);
    footer->addWidget(cancel);
    footer->addWidget(mApply);
    root->addLayout(footer);

    connect(save, &QPushButton::clicked, this, &ApplyPatchDialog::saveReportAs);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(mApply, &QPushButton::clicked, this, &QDialog::accept);
    connect(mModes, &QButtonGroup::idClicked, this, [this](int id) {
        if (mModel)
            mModel->setMode(Mode(id));
        refresh();
    });
    if (model) {
        connect(model, &PatchApplyModel::modelReset, this, [this] {
            showPatch();
            rebuildCards();
        });
        connect(model, &PatchApplyModel::answersChanged, this, &ApplyPatchDialog::refresh);
    }
    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this,
            &ApplyPatchDialog::applyTheme);

    showPatch();
    rebuildCards();
    resize(1160, 780);
}

void ApplyPatchDialog::setPatchFile(const QString &fileName, const QString &fromLabel,
                                    const QString &toLabel)
{
    mFileName = fileName;
    mFromLabel = fromLabel;
    mToLabel = toLabel;
    showPatch();
    refresh(); // the mode tooltips and help name the from revision
}

void ApplyPatchDialog::setTarget(const QString &title, const QColor &lane)
{
    mTargetTitle = title;
    mLane = lane;
    showPatch();
}

void ApplyPatchDialog::setNetwork(const history::NetworkSketch &network)
{
    mPreview->setNetwork(network);
}

void ApplyPatchDialog::setOrigin(const QString &kind, const QString &id, const QString &text)
{
    mOriginOf.insert(originKey(kind, id), text);
    for (auto it = mCardOf.cbegin(); it != mCardOf.cend(); ++it)
        showOrigin(it.key());
}

QString ApplyPatchDialog::originKey(const QString &kind, const QString &id)
{
    return kind + QLatin1Char('\n') + id;
}

void ApplyPatchDialog::showOrigin(int change)
{
    QFrame *card = mCardOf.value(change);
    if (!card || !mModel)
        return;
    const history::PatchChange &c = mModel->report().changes[change];
    const QString text =
        mOriginOf.value(originKey(c.objectKind, c.targetId.isEmpty() ? c.objectId : c.targetId));
    if (auto *origin = card->findChild<QLabel *>(QStringLiteral("applyPatchOrigin"))) {
        origin->setText(text);
        origin->setVisible(!text.isEmpty());
    }
}

bool ApplyPatchDialog::saveReport(const QString &path) const
{
    if (!mModel)
        return false;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        return false;
    return f.write(mModel->toMarkdown().toUtf8()) >= 0;
}

void ApplyPatchDialog::saveReportAs()
{
    const QString base = QFileInfo(mFileName).completeBaseName();
    const QString path = QFileDialog::getSaveFileName(
        this, tr("Save report"), base.isEmpty() ? QString() : base + QStringLiteral("-report.md"),
        tr("Markdown (*.md)"));
    if (!path.isEmpty())
        saveReport(path);
}

void ApplyPatchDialog::showPatch()
{
    if (!mModel)
        return;
    const history::PatchInfo &info = mModel->info();
    const QString target = mModel->targetName();
    const QString targetShown = target.isEmpty() ? tr("the working copy") : target;

    mTitle->setText(tr("Apply patch: %1").arg(mFileName.isEmpty() ? info.title : mFileName));
    const auto revision = [](const QString &label, const QString &id) {
        return !label.isEmpty() ? label : id.left(7);
    };
    QStringList about;
    if (!info.title.isEmpty())
        about << QStringLiteral("“%1”").arg(info.title);
    if (!info.author.isEmpty())
        about << (info.agent.isEmpty() ? info.author
                                       : tr("%1 for %2").arg(info.agent, info.author));
    about << tr("from %1, %2 to %3")
                 .arg(info.source, revision(mFromLabel, info.fromRevision),
                      info.toRevision.isEmpty() ? tr("working copy")
                                                : revision(mToLabel, info.toRevision));
    about << (info.blocks == 1 ? tr("1 object") : tr("%1 objects").arg(info.blocks));
    about << tr("%1 units").arg(info.units);
    about << (info.crs.isEmpty() ? tr("no CRS") : info.crs);
    mSubtitle->setText(about.join(QStringLiteral(" · ")));

    const QString title = mTargetTitle.isEmpty() ? targetShown : mTargetTitle;
    const QString dot = mLane.isValid()
                            ? QStringLiteral("<span style=\"color:%1\">●</span> ").arg(mLane.name())
                            : QString();
    mTarget->setText(dot + tr("%1 · working copy").arg(title.toHtmlEscaped()));
    mTarget->setAccessibleName(tr("Apply to: %1, working copy").arg(title));

    mPreview->setCaption(tr("Dry run preview on %1").arg(targetShown));
    mAfterText->setText(
        tr("The engine loads the result before anything is kept. A new revision on %1 records "
           "this patch, its source (%2, %3) and the outcome of each change.")
            .arg(targetShown, info.source,
                 info.toRevision.isEmpty() ? tr("working copy")
                                           : revision(mToLabel, info.toRevision)));
}

void ApplyPatchDialog::rebuildCards()
{
    if (!mModel)
        return;
    // A card per conflicting change. The old cards go at once: no signal of theirs is running.
    for (QFrame *card : std::as_const(mCardOf))
        delete card;
    mCardOf.clear();
    for (int change : mModel->conflicts()) {
        QFrame *card = conflictCard(change);
        mCardOf.insert(change, card);
        mCards->addWidget(card);
        showOrigin(change);
    }
    const int rows = mList->model()->rowCount();
    mList->setFixedHeight(rows > 0 ? rows * mList->sizeHintForRow(0) : 0);
    mList->setVisible(rows > 0);
    applyTheme();
    refresh();
}

QFrame *ApplyPatchDialog::conflictCard(int change)
{
    const QString target =
        mModel->targetName().isEmpty() ? tr("The working copy") : mModel->targetName();
    const int row = mModel->rowOfChange(change);
    const QString id = row >= 0 ? mModel->blocks()[row].objectId : QString();
    const history::PatchChange &c = mModel->report().changes[change];
    const bool whole = c.table.isEmpty();
    const QString units = mModel->unitsOf(change);

    auto *card = new QFrame(this);
    card->setObjectName(QStringLiteral("applyPatchConflict"));
    card->setProperty("change", change);
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(14, 10, 14, 12);
    layout->setSpacing(8);

    auto *head = new QHBoxLayout;
    head->setSpacing(8);
    auto *mark = new QLabel(card);
    mark->setObjectName(QStringLiteral("applyPatchConflictMark"));
    mark->setFixedSize(16, 16);
    auto *name = new QLabel(id, card);
    name->setFont(scaled(name->font(), 1.0, QFont::DemiBold));
    auto *field = new QLabel(whole ? mModel->blocks()[row].summary : mModel->fieldOf(change), card);
    auto *status = new QLabel(card);
    status->setObjectName(QStringLiteral("applyPatchConflictStatus"));
    status->setFont(scaled(status->font(), 12.0 / 13.0, QFont::DemiBold));
    head->addWidget(mark);
    head->addWidget(name);
    head->addWidget(field, 1);
    head->addWidget(status);
    layout->addLayout(head);

    // Patch expects / <target> has / Patch sets.
    auto *values = new QGridLayout;
    values->setHorizontalSpacing(20);
    values->setVerticalSpacing(2);
    const QString verb = c.change == QLatin1String("add") ? tr("Adds it") : tr("Removes it");
    const struct {
        const char *name;
        QString caption;
        QString value;
    } columns[] = {
        {"applyPatchExpected", tr("Patch expects"), withUnits(mModel->expectedText(change), units)},
        {"applyPatchTargetValue", tr("%1 has").arg(target),
         withUnits(mModel->targetText(change), units)},
        {"applyPatchPatchValue", tr("Patch sets"),
         whole ? verb : withUnits(mModel->patchText(change), units)},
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
    origin->setObjectName(QStringLiteral("applyPatchOrigin"));
    origin->setWordWrap(true);
    origin->setFont(scaled(origin->font(), 12.0 / 13.0));
    theme::applyHintRole(origin);
    origin->hide();
    layout->addWidget(origin);

    // The answers.
    auto *answers = new QWidget(card);
    answers->setObjectName(QStringLiteral("applyPatchAnswers"));
    answers->setAccessibleName(tr("Resolve %1").arg(id));
    auto *choices = new QVBoxLayout(answers);
    choices->setContentsMargins(0, 0, 0, 0);
    choices->setSpacing(4);
    auto *group = new QButtonGroup(card);
    const QString targetValue = withUnits(mModel->targetText(change), units);
    const QString patchValue = withUnits(mModel->patchText(change), units);
    // Only the first card has mnemonics: Alt+K would otherwise name a button on every card.
    const bool first = mCardOf.isEmpty();
    const auto keyed = [first](QString text) {
        return first ? text : text.remove(text.indexOf(QLatin1Char('&')), 1);
    };
    auto *keep = new QRadioButton(
        whole ? keyed(tr("&Keep %1’s version")).arg(literal(target))
              : keyed(tr("&Keep %1’s %2")).arg(literal(target), literal(targetValue)),
        answers);
    keep->setObjectName(QStringLiteral("applyPatchKeep"));
    auto *take =
        new QRadioButton(whole ? keyed(tr("&Take the patch’s version"))
                               : keyed(tr("&Take the patch’s %1")).arg(literal(patchValue)),
                         answers);
    take->setObjectName(QStringLiteral("applyPatchTake"));
    take->setEnabled(mModel->canTake(change));
    group->addButton(keep, SWMM_SCN_KEEP_TARGET);
    group->addButton(take, SWMM_SCN_TAKE_PATCH);
    choices->addWidget(keep);
    choices->addWidget(take);
    if (mModel->canValue(change)) {
        auto *valueRow = new QHBoxLayout;
        valueRow->setSpacing(8);
        auto *use = new QRadioButton(keyed(tr("&Use another value")), answers);
        use->setObjectName(QStringLiteral("applyPatchUseValue"));
        auto *value = new QLineEdit(answers);
        value->setObjectName(QStringLiteral("applyPatchValue"));
        value->setAccessibleName(tr("Value for %1").arg(id));
        value->setFixedWidth(110);
        group->addButton(use, SWMM_SCN_USE_VALUE);
        valueRow->addWidget(use);
        valueRow->addWidget(value);
        if (!units.isEmpty())
            valueRow->addWidget(new QLabel(units, answers));
        valueRow->addStretch(1);
        choices->addLayout(valueRow);
        connect(value, &QLineEdit::textEdited, this, [this, change, use](const QString &text) {
            use->setChecked(true);
            if (mModel)
                mModel->setResolution(change, SWMM_SCN_USE_VALUE, text);
        });
        connect(use, &QRadioButton::clicked, this, [value] { value->setFocus(); });
    }
    layout->addWidget(answers);
    connect(group, &QButtonGroup::idClicked, this, [this, change, card](int choice) {
        if (!mModel)
            return;
        auto *value = card->findChild<QLineEdit *>(QStringLiteral("applyPatchValue"));
        mModel->setResolution(change, choice,
                              choice == SWMM_SCN_USE_VALUE && value ? value->text() : QString());
    });
    return card;
}

void ApplyPatchDialog::refresh()
{
    if (!mModel)
        return;
    const ThemeColors &c = ThemeManager::instance()->colors();
    if (QAbstractButton *b = mModes->button(int(mModel->mode())))
        b->setChecked(true);
    // Three-way needs the patch's from revision in the target's history (the engine's check).
    const history::PatchInfo &info = mModel->info();
    const QString from = !mFromLabel.isEmpty() ? mFromLabel : info.fromRevision.left(7);
    const QString target =
        mModel->targetName().isEmpty() ? tr("the working copy") : mModel->targetName();
    QAbstractButton *threeWay = mModes->button(int(Mode::ThreeWay));
    threeWay->setEnabled(mModel->canThreeWay());
    threeWay->setToolTip(
        mModel->canThreeWay()
            ? tr("Merge the patch against %1, the revision it was made from").arg(from)
        : mModel->threeWayRefusal().isEmpty()
            ? tr("Needs %1 in the history of %2.").arg(from, target)
            : mModel->threeWayRefusal());
    switch (mModel->mode()) {
    case Mode::Strict:
        mModeHelp->setText(tr("Stops at any conflict and writes nothing."));
        break;
    case Mode::Interactive:
        mModeHelp->setText(tr("Resolve each conflict below, then apply."));
        break;
    case Mode::Force:
        mModeHelp->setText(
            tr("Takes the patch value for every conflict and reports what it overwrote."));
        break;
    case Mode::ThreeWay:
        mModeHelp->setText(
            tr("Merges with what changed since %1; resolve what both changed.").arg(from));
        break;
    }

    const auto setChip = [](QLabel *chip, int n, const QString &text, const QColor &fill,
                            const QColor &ink) {
        chip->setVisible(n > 0);
        chip->setText(text);
        chip->setStyleSheet(QStringLiteral("QLabel { background-color: %1; color: %2;"
                                           " border-radius: 10px; padding: 2px 9px; }")
                                .arg(fill.name(), ink.name()));
    };
    const int clean = mModel->count(Status::Clean);
    const int already = mModel->count(Status::Already);
    const int skipped = mModel->count(Status::Skipped);
    const int open = mModel->count(Status::Conflict);
    const int resolved = mModel->count(Status::Resolved);
    setChip(mCleanChip, clean, tr("%1 clean").arg(clean), c.changeAddedChip, c.changeAddedChipText);
    setChip(mAlreadyChip, already, tr("%1 already applied").arg(already), c.changeMovedChip,
            c.changeMovedChipText);
    setChip(mSkippedChip, skipped, tr("%1 skipped").arg(skipped), c.changeMovedChip,
            c.changeMovedChipText);
    if (open > 0)
        setChip(mConflictChip, open, open == 1 ? tr("1 conflict") : tr("%1 conflicts").arg(open),
                c.changeConflictChip, c.changeConflictChipText);
    else
        setChip(mConflictChip, resolved,
                resolved == 1 ? tr("1 conflict resolved")
                              : tr("%1 conflicts resolved").arg(resolved),
                c.changeAddedChip, c.changeAddedChipText);

    for (auto it = mCardOf.cbegin(); it != mCardOf.cend(); ++it) {
        const bool done = mModel->isResolved(it.key());
        QFrame *card = it.value();
        const QColor tone = done ? c.changeAdded : c.changeConflict;
        card->setStyleSheet(
            QStringLiteral("QFrame#applyPatchConflict { background-color: %1; border: 1px solid"
                           " %2; border-radius: 8px; }")
                .arg(mixed(c.surfaceRaised, tone, 0.06).name(),
                     mixed(c.surfaceRaised, tone, 0.55).name()));
        if (auto *status = card->findChild<QLabel *>(QStringLiteral("applyPatchConflictStatus"))) {
            status->setText(done ? tr("Resolved") : tr("Conflict"));
            status->setStyleSheet(
                QStringLiteral("color: %1;")
                    .arg((done ? c.changeAddedChipText : c.changeConflictChipText).name()));
        }
        if (auto *mark = card->findChild<QLabel *>(QStringLiteral("applyPatchConflictMark")))
            mark->setPixmap(
                warningMark(done ? c.changeAdded : c.changeConflict, devicePixelRatioF()));
    }

    mNote->setText(mModel->footnote());
    mNote->setStyleSheet(
        QStringLiteral("color: %1;")
            .arg((mModel->warns() ? c.changeConflictChipText : c.hintText).name()));
    mApply->setEnabled(mModel->canApply());
}

void ApplyPatchDialog::applyTheme()
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    mTarget->setStyleSheet(
        QStringLiteral("QLabel#applyPatchTarget { border: 1px solid %1; border-radius: 6px;"
                       " padding: 4px 10px; background-color: %2; }")
            .arg(c.controlBorder.name(), c.surfaceRaised.name()));
    // The modes as one segmented control.
    const QString segments =
        QStringLiteral("QPushButton { border: 1px solid %1; border-radius: 0px; padding: 5px 14px;"
                       " background-color: %2; color: %3; margin-left: -1px; }"
                       " QPushButton:checked { background-color: %4; color: %5; font-weight: 600; }"
                       " QPushButton:disabled { background-color: %6; color: %7; }"
                       " QPushButton:focus { border: 2px solid %8; }")
            .arg(c.controlBorder.name(), c.surfaceRaised.name(), c.text.name(), c.accent.name(),
                 c.accentText.name(), c.surfaceSunken.name(), c.hintText.name(),
                 c.focusRing.name());
    for (QAbstractButton *b : mModes->buttons()) {
        QString style = segments;
        if (b == mModes->buttons().front())
            style += QStringLiteral(" QPushButton { border-top-left-radius: 6px;"
                                    " border-bottom-left-radius: 6px; margin-left: 0px; }");
        if (b == mModes->buttons().back())
            style += QStringLiteral(" QPushButton { border-top-right-radius: 6px;"
                                    " border-bottom-right-radius: 6px; }");
        b->setStyleSheet(style);
    }
    mAfter->setStyleSheet(QStringLiteral("QFrame#applyPatchAfter { border: 1px solid %1;"
                                         " border-radius: 8px; background-color: %2; }")
                              .arg(c.border.name(), c.surfaceRaised.name()));
    mList->setStyleSheet(
        QStringLiteral("QListView { background-color: %1; }").arg(c.surfaceRaised.name()));
    refresh();
}

} // namespace openswmmvis::ui
