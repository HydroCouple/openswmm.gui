/**
 * @file      applypatchdialog.cpp
 * @brief     History › Apply patch… (screen 04, G10; screen 18, G17/G18).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/applypatchdialog.h"

#include "history/patchapplymodel.h"
#include "history/patchseriesmodel.h"
#include "ui/theme/themehelpers.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"
#include "ui/widgets/patchpreviewview.h"

#include <openswmm/engine/openswmm_scenario.h>

#include <QButtonGroup>
#include <QCheckBox>
#include <QCoreApplication>
#include <QDoubleValidator>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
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
#include <QToolButton>
#include <QVBoxLayout>

#include <utility>

namespace openswmmvis::ui
{

namespace
{

using history::PatchApplyModel;
using history::PatchSeriesModel;
using Status = PatchApplyModel::Status;
using Mode = PatchApplyModel::Mode;
using MatchTone = PatchApplyModel::MatchTone;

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
        const auto tone = MatchTone(index.data(PatchApplyModel::MatchToneRole).toInt());
        // An object found far from where the patch has it asks for a look (screen 18).
        const bool check = tone == MatchTone::Far && status == Status::Clean;
        const bool clean = !check && (status == Status::Clean || status == Status::Resolved);
        const QPointF mark(r.left() + 20.0, r.center().y() + 0.5);
        QPen pen(check ? c.warning : clean ? c.changeAdded : c.hintText, 1.6);
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        p->setPen(pen);
        if (check) {
            p->drawPolygon(QPolygonF(
                {mark + QPointF(0, -5.5), mark + QPointF(5.5, 4.5), mark + QPointF(-5.5, 4.5)}));
            p->drawLine(mark + QPointF(0, -1.8), mark + QPointF(0, 1.2));
        } else if (clean) {
            p->drawPolyline(
                QPolygonF({mark + QPointF(-4, 0), mark + QPointF(-1.2, 3), mark + QPointF(4, -3)}));
        } else {
            p->drawLine(mark + QPointF(-4, 0), mark + QPointF(4, 0));
        }

        const QFont bold = scaled(option.font, 1.0, QFont::DemiBold);
        const QFont small = scaled(option.font, 12.0 / 13.0);
        const QString statusText = check ? QCoreApplication::translate("ApplyPatchDialog", "Check")
                                         : index.data(PatchApplyModel::StatusTextRole).toString();
        const int statusWidth = QFontMetrics(small).horizontalAdvance(statusText);
        const QRect idRect(r.left() + 40, r.top(), 64, r.height());
        const QRect statusRect(r.right() - 16 - statusWidth, r.top(), statusWidth, r.height());
        // The Matched column, when the check matched objects other than by their IDs.
        const bool matchedColumn =
            option.widget && option.widget->property("showsMatched").toBool();
        const int matchedWidth = matchedColumn ? int(r.width() * 0.34) : 0;
        const QRect matchedRect(statusRect.left() - 12 - matchedWidth, r.top(), matchedWidth,
                                r.height());
        const QRect summaryRect(idRect.right() + 8, r.top(),
                                (matchedColumn ? matchedRect.left() : statusRect.left()) - 12 -
                                    idRect.right() - 8,
                                r.height());
        if (matchedColumn) {
            // "MH-1047 · 0.4 ft · by location": the object it matched in bold.
            const QString matched = index.data(PatchApplyModel::MatchedRole).toString();
            const QColor ink = tone == MatchTone::Ambiguous ? c.changeConflictChipText
                               : tone == MatchTone::Far     ? c.warning
                                                            : c.text;
            const int cut = matched.indexOf(QStringLiteral(" · "));
            const QString head = cut > 0 ? matched.left(cut) : matched;
            const QString rest = cut > 0 ? matched.mid(cut) : QString();
            const bool strong =
                tone != MatchTone::Ambiguous && !head.startsWith(QLatin1String("New"));
            const QFont first = strong ? bold : option.font;
            p->setPen(ink);
            p->setFont(first);
            const QString headShown =
                QFontMetrics(first).elidedText(head, Qt::ElideRight, matchedRect.width());
            p->drawText(matchedRect, Qt::AlignVCenter | Qt::AlignLeft, headShown);
            const int used = QFontMetrics(first).horizontalAdvance(headShown);
            p->setFont(option.font);
            p->drawText(
                matchedRect.adjusted(used, 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft,
                option.fontMetrics.elidedText(rest, Qt::ElideRight, matchedRect.width() - used));
        }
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
        p->setPen(check ? c.warning : clean ? c.changeAddedChipText : c.hintText);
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

ApplyPatchDialog::ApplyPatchDialog(PatchApplyModel *model, QWidget *parent) : QDialog(parent)
{
    mSeries = new PatchSeriesModel(this);
    if (model)
        mSeries->setPatches({model}, {QString()});
    build();
}

ApplyPatchDialog::ApplyPatchDialog(PatchSeriesModel *series, QWidget *parent)
    : QDialog(parent), mSeries(series)
{
    build();
}

void ApplyPatchDialog::build()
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

    // Match renamed objects (screen 18): an ID map, by location within a distance, and the
    // matches saved as an ID map.
    mMatchRow = new QWidget(this);
    mMatchRow->setObjectName(QStringLiteral("applyPatchMatchRow"));
    auto *match = new QHBoxLayout(mMatchRow);
    match->setContentsMargins(20, 8, 20, 8);
    match->setSpacing(8);
    auto *matchLabel = new QLabel(tr("Match renamed objects"), mMatchRow);
    matchLabel->setFont(scaled(matchLabel->font(), 1.0, QFont::DemiBold));
    match->addWidget(matchLabel);
    match->addSpacing(4);
    auto *idMapLabel = new QLabel(tr("ID map"), mMatchRow);
    theme::applyHintRole(idMapLabel);
    match->addWidget(idMapLabel);
    mIdMap = new QLabel(mMatchRow);
    mIdMap->setObjectName(QStringLiteral("applyPatchIdMap"));
    mIdMap->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    match->addWidget(mIdMap);
    mIdMapClear = new QToolButton(mMatchRow);
    mIdMapClear->setObjectName(QStringLiteral("applyPatchIdMapClear"));
    mIdMapClear->setText(QStringLiteral("×"));
    mIdMapClear->setAutoRaise(true);
    mIdMapClear->setToolTip(tr("Match without an ID map"));
    mIdMapClear->setAccessibleName(tr("Remove the ID map"));
    match->addWidget(mIdMapClear);
    auto *chooseMap = new QPushButton(tr("C&hoose…"), mMatchRow);
    chooseMap->setObjectName(QStringLiteral("applyPatchIdMapChoose"));
    chooseMap->setAutoDefault(false);
    chooseMap->setAccessibleName(tr("Choose an ID map"));
    idMapLabel->setBuddy(chooseMap);
    match->addWidget(chooseMap);
    auto *bar = new QFrame(mMatchRow);
    bar->setFrameShape(QFrame::VLine);
    bar->setFrameShadow(QFrame::Plain);
    match->addSpacing(6);
    match->addWidget(bar);
    match->addSpacing(6);
    mByLocation = new QCheckBox(tr("By &location within"), mMatchRow);
    mByLocation->setObjectName(QStringLiteral("applyPatchByLocation"));
    match->addWidget(mByLocation);
    mTolerance = new QLineEdit(mMatchRow);
    mTolerance->setObjectName(QStringLiteral("applyPatchTolerance"));
    mTolerance->setAccessibleName(tr("Match by location within this distance"));
    mTolerance->setFixedWidth(64);
    auto *validator = new QDoubleValidator(0.0, 1e9, 3, mTolerance);
    validator->setNotation(QDoubleValidator::StandardNotation);
    validator->setLocale(QLocale::c());
    mTolerance->setValidator(validator);
    match->addWidget(mTolerance);
    mToleranceUnits = new QLabel(mMatchRow);
    match->addWidget(mToleranceUnits);
    match->addStretch(1);
    mSaveMatches = new QPushButton(tr("Save matches as an ID map…"), mMatchRow);
    mSaveMatches->setObjectName(QStringLiteral("applyPatchSaveMatches"));
    mSaveMatches->setAutoDefault(false);
    match->addWidget(mSaveMatches);
    root->addWidget(mMatchRow);
    root->addWidget(rule());

    // The patches of a series, in order (screen 18): one shown at a time (M-3).
    mStrip = new QWidget(this);
    mStrip->setObjectName(QStringLiteral("applyPatchStrip"));
    mStrip->setAccessibleName(tr("Patches"));
    auto *stripColumn = new QVBoxLayout(mStrip);
    stripColumn->setContentsMargins(0, 0, 0, 0);
    stripColumn->setSpacing(0);
    mStripLayout = new QHBoxLayout;
    mStripLayout->setContentsMargins(20, 10, 20, 10);
    mStripLayout->setSpacing(10);
    stripColumn->addLayout(mStripLayout);
    auto *stripRule = new QFrame(mStrip);
    stripRule->setFrameShape(QFrame::HLine);
    stripRule->setFrameShadow(QFrame::Plain);
    stripColumn->addWidget(stripRule);
    root->addWidget(mStrip);

    // The preview, and the changes beside it.
    auto *split = new QHBoxLayout;
    split->setContentsMargins(0, 0, 0, 0);
    split->setSpacing(0);
    mPreview = new PatchPreviewView(this);
    // A series shows the Matched column too, so its side is wider (screen 18).
    const bool wide = mSeries && mSeries->isSeries();
    split->addWidget(mPreview, wide ? 11 : 3);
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
    mChangesHeading = new QLabel(tr("Changes in this patch"), side);
    mChangesHeading->setObjectName(QStringLiteral("applyPatchChangesHeading"));
    mChangesHeading->setFont(scaled(mChangesHeading->font(), 1.0, QFont::DemiBold));
    mChangesHeading->setContentsMargins(16, 14, 16, 10);
    sideLayout->addWidget(mChangesHeading);
    auto *rules = new QFrame(side);
    rules->setFrameShape(QFrame::HLine);
    rules->setFrameShadow(QFrame::Plain);
    sideLayout->addWidget(rules);
    mList = new QListView(side);
    mList->setObjectName(QStringLiteral("applyPatchChanges"));
    mList->setAccessibleName(tr("Changes in this patch"));
    mChangesHeading->setBuddy(mList);
    mProxy = new CleanRowsProxy(mList);
    mList->setModel(mProxy);
    mList->setItemDelegate(new PatchRowDelegate(mList));
    mList->setFrameShape(QFrame::NoFrame);
    mList->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    mList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    mList->setUniformItemSizes(true);
    sideLayout->addWidget(mList);
    // A patch of a series the check has not reached yet.
    mNotChecked = new QLabel(side);
    mNotChecked->setObjectName(QStringLiteral("applyPatchNotChecked"));
    mNotChecked->setWordWrap(true);
    mNotChecked->setContentsMargins(16, 12, 16, 0);
    theme::applyHintRole(mNotChecked);
    mNotChecked->hide();
    sideLayout->addWidget(mNotChecked);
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
    split->addWidget(scroll, wide ? 9 : 2);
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
        if (mSeries)
            mSeries->setMode(Mode(id));
        refresh();
    });
    connect(mIdMapClear, &QToolButton::clicked, this, [this] {
        if (!mSeries)
            return;
        PatchSeriesModel::Matching m = mSeries->matching();
        m.idMapPath.clear();
        mSeries->setMatching(m);
    });
    connect(chooseMap, &QPushButton::clicked, this, &ApplyPatchDialog::chooseIdMap);
    connect(mByLocation, &QCheckBox::toggled, this, [this](bool on) {
        if (!mSeries)
            return;
        PatchSeriesModel::Matching m = mSeries->matching();
        m.byLocation = on;
        mSeries->setMatching(m);
    });
    connect(mTolerance, &QLineEdit::editingFinished, this, &ApplyPatchDialog::setTolerance);
    connect(mSaveMatches, &QPushButton::clicked, this, &ApplyPatchDialog::saveMatchesAs);
    if (mSeries) {
        connect(mSeries, &PatchSeriesModel::currentChanged, this, &ApplyPatchDialog::showCurrent);
        connect(mSeries, &PatchSeriesModel::modelReset, this, [this] {
            rebuildStrip();
            showCurrent();
        });
        connect(mSeries, &PatchSeriesModel::dataChanged, this, &ApplyPatchDialog::refreshStrip);
        connect(mSeries, &PatchSeriesModel::answersChanged, this, &ApplyPatchDialog::refresh);
        connect(mSeries, &PatchSeriesModel::matchingChanged, this,
                &ApplyPatchDialog::refreshMatching);
    }
    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this,
            &ApplyPatchDialog::applyTheme);

    rebuildStrip();
    showCurrent();
    refreshMatching();
    resize(wide ? QSize(1200, 860) : QSize(1160, 780));
}

PatchSeriesModel *ApplyPatchDialog::series() const
{
    return mSeries;
}

void ApplyPatchDialog::showCurrent()
{
    PatchApplyModel *shown = mSeries ? mSeries->currentPatch() : nullptr;
    if (mModel != shown) {
        if (mModel)
            disconnect(mModel, nullptr, this, nullptr);
        mModel = shown;
        mPreview->setModel(shown);
        mProxy->setSourceModel(shown);
        if (shown) {
            connect(shown, &PatchApplyModel::modelReset, this, [this] {
                showPatch();
                rebuildCards();
            });
            connect(shown, &PatchApplyModel::answersChanged, this, &ApplyPatchDialog::refresh);
        }
    }
    showPatch();
    rebuildCards();
    refreshStrip();
}

void ApplyPatchDialog::rebuildStrip()
{
    qDeleteAll(mStripButtons);
    mStripButtons.clear();
    while (QLayoutItem *item = mStripLayout->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    const int n = mSeries ? mSeries->patchCount() : 0;
    mStrip->setVisible(n > 1);
    if (n <= 1)
        return;
    for (int k = 0; k < n; ++k) {
        if (k > 0) {
            auto *arrow = new QLabel(QStringLiteral("→"), mStrip);
            theme::applyHintRole(arrow);
            mStripLayout->addWidget(arrow);
        }
        auto *button = new QPushButton(mStrip);
        button->setObjectName(QStringLiteral("applyPatchStripPatch"));
        button->setProperty("patch", k);
        button->setCheckable(true);
        button->setAutoDefault(false);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        auto *inside = new QVBoxLayout(button);
        inside->setContentsMargins(12, 8, 12, 8);
        inside->setSpacing(4);
        auto *title = new QLabel(button);
        title->setObjectName(QStringLiteral("applyPatchStripTitle"));
        title->setAttribute(Qt::WA_TransparentForMouseEvents);
        auto *outcome = new QLabel(button);
        outcome->setObjectName(QStringLiteral("applyPatchStripOutcome"));
        outcome->setAttribute(Qt::WA_TransparentForMouseEvents);
        outcome->setFont(scaled(outcome->font(), 11.5 / 13.0, QFont::DemiBold));
        inside->addWidget(title);
        inside->addWidget(outcome, 0, Qt::AlignLeft);
        connect(button, &QPushButton::clicked, this, [this, k] {
            if (mSeries)
                mSeries->setCurrent(k);
            refreshStrip();
        });
        mStripLayout->addWidget(button, 1);
        mStripButtons.append(button);
    }
    refreshStrip();
}

void ApplyPatchDialog::refreshStrip()
{
    if (!mSeries)
        return;
    const ThemeColors &c = ThemeManager::instance()->colors();
    for (int k = 0; k < mStripButtons.size(); ++k) {
        QPushButton *button = mStripButtons[k];
        const QModelIndex at = mSeries->index(k);
        const QString title = at.data(PatchSeriesModel::TitleRole).toString();
        const QString outcome = at.data(PatchSeriesModel::OutcomeRole).toString();
        const bool current = k == mSeries->current();
        button->setChecked(current);
        button->setAccessibleName(at.data(Qt::AccessibleTextRole).toString());
        if (auto *t = button->findChild<QLabel *>(QStringLiteral("applyPatchStripTitle"))) {
            t->setText(QStringLiteral("<span style=\"color:%1\">%2</span>\u00A0\u00A0<b>%3</b>")
                           .arg(c.hintText.name())
                           .arg(k + 1)
                           .arg(title.toHtmlEscaped()));
        }
        QColor fill = c.changeAddedChip, ink = c.changeAddedChipText;
        switch (PatchSeriesModel::Tone(at.data(PatchSeriesModel::ToneRole).toInt())) {
        case PatchSeriesModel::Tone::Clean:
            break;
        case PatchSeriesModel::Tone::Warning:
        case PatchSeriesModel::Tone::Conflict:
            fill = c.changeConflictChip;
            ink = c.changeConflictChipText;
            break;
        case PatchSeriesModel::Tone::NotChecked:
            fill = c.surfaceSunken;
            ink = c.hintText;
            break;
        }
        if (auto *o = button->findChild<QLabel *>(QStringLiteral("applyPatchStripOutcome"))) {
            o->setText(outcome);
            o->setStyleSheet(QStringLiteral("QLabel { background-color: %1; color: %2;"
                                            " border-radius: 9px; padding: 1px 8px; }")
                                 .arg(fill.name(), ink.name()));
        }
        button->setStyleSheet(
            QStringLiteral(
                "QPushButton#applyPatchStripPatch { min-height: 56px; padding: 0px; border: %1px"
                " solid %2; border-radius: 8px; background-color: %3; }"
                " QPushButton#applyPatchStripPatch:focus { border: 2px solid %4; }")
                .arg(current ? 2 : 1)
                .arg((current ? c.accent : c.controlBorder).name(),
                     (current ? c.accentSoft : c.surfaceRaised).name(), c.focusRing.name()));
    }
}

void ApplyPatchDialog::refreshMatching()
{
    if (!mSeries)
        return;
    const PatchSeriesModel::Matching m = mSeries->matching();
    const QSignalBlocker block(mByLocation);
    mIdMap->setText(m.idMapPath.isEmpty() ? tr("None") : QFileInfo(m.idMapPath).fileName());
    mIdMap->setToolTip(QDir::toNativeSeparators(m.idMapPath));
    mIdMapClear->setVisible(!m.idMapPath.isEmpty());
    mByLocation->setChecked(m.byLocation);
    if (!mTolerance->hasFocus())
        mTolerance->setText(QLocale::c().toString(m.tolerance, 'g', 6));
    mTolerance->setEnabled(m.byLocation);
    mToleranceUnits->setText(mModel ? mModel->mapUnits() : QString());
    mSaveMatches->setEnabled(!m.idMapPath.isEmpty() || mSeries->hasPicks() ||
                             mSeries->locationMatches() > 0);
}

void ApplyPatchDialog::chooseIdMap()
{
    if (!mSeries)
        return;
    PatchSeriesModel::Matching m = mSeries->matching();
    const QString path = QFileDialog::getOpenFileName(this, tr("ID map"), m.idMapPath,
                                                      tr("ID maps (*.csv *.txt);;All files (*)"));
    if (path.isEmpty())
        return;
    m.idMapPath = path;
    mSeries->setMatching(m);
}

void ApplyPatchDialog::setTolerance()
{
    if (!mSeries)
        return;
    bool ok = false;
    const double tolerance = QLocale::c().toDouble(mTolerance->text().trimmed(), &ok);
    PatchSeriesModel::Matching m = mSeries->matching();
    if (!ok || tolerance <= 0) {
        mTolerance->setText(QLocale::c().toString(m.tolerance, 'g', 6));
        return;
    }
    m.tolerance = tolerance;
    mSeries->setMatching(m);
}

void ApplyPatchDialog::saveMatchesAs()
{
    if (!mSeries)
        return;
    const QString path =
        QFileDialog::getSaveFileName(this, tr("Save matches as an ID map"),
                                     QStringLiteral("matches.csv"), tr("ID maps (*.csv)"));
    if (path.isEmpty())
        return;
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        f.write(mSeries->matchesText().toUtf8());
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
    if (!mSeries || !mSeries->isSeries())
        return f.write(mModel->toMarkdown().toUtf8()) >= 0;
    // A series: each patch's check under its own heading, a level down.
    QString md =
        tr("# Patch series check: %1\n\n- Outcome: %2\n").arg(mTitle->text(), mSeries->footnote());
    for (int k = 0; k < mSeries->patchCount(); ++k) {
        const PatchApplyModel *m = mSeries->patch(k);
        md += QStringLiteral("\n");
        const QString waiting = mSeries->notChecked(k);
        if (!waiting.isEmpty() || !m) {
            md += tr("## Patch %1\n\n%2\n").arg(k + 1).arg(waiting);
            continue;
        }
        QStringList lines = m->toMarkdown().split(QLatin1Char('\n'));
        for (QString &line : lines)
            if (line.startsWith(QLatin1Char('#')))
                line.prepend(QLatin1Char('#'));
        if (!lines.isEmpty())
            lines[0] = tr("## Patch %1: %2").arg(k + 1).arg(m->info().title);
        md += lines.join(QLatin1Char('\n'));
    }
    return f.write(md.toUtf8()) >= 0;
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
    mChangesHeading->setText(tr("Changes in this patch"));
    mNotChecked->hide();
    if (!mSeries || !mSeries->isSeries())
        return;

    // A series (screen 18): the title counts the patches, the subtitle spans them.
    const int n = mSeries->patchCount();
    const int k = mSeries->current();
    const QString folder = QFileInfo(QFileInfo(mSeries->path(0)).absolutePath()).fileName();
    mTitle->setText(tr("Apply patch series: %1 (%2 patches)").arg(folder).arg(n));
    QStringList authors;
    int objects = 0;
    for (int i = 0; i < n; ++i)
        if (const PatchApplyModel *m = mSeries->patch(i)) {
            objects += m->info().blocks;
            if (!m->info().author.isEmpty() && !authors.contains(m->info().author))
                authors << m->info().author;
        }
    const PatchApplyModel *first = mSeries->patch(0);
    const PatchApplyModel *last = mSeries->patch(n - 1);
    QStringList span;
    span << tr("From %1, %2 to %3")
                .arg(first->info().source, revision(mFromLabel, first->info().fromRevision),
                     revision(mToLabel, last->info().toRevision));
    if (!authors.isEmpty())
        span << authors.join(QStringLiteral(", "));
    span << (objects == 1 ? tr("1 object") : tr("%1 objects").arg(objects));
    span << tr("%1 units").arg(info.units);
    span << (info.crs.isEmpty() ? tr("no CRS") : info.crs);
    mSubtitle->setText(span.join(QStringLiteral(" · ")));

    const QString after = k == 0   ? QString()
                          : k == 1 ? tr(", after patch 1")
                          : k == 2 ? tr(", after patches 1 and 2")
                                   : tr(", after patches 1 to %1").arg(k);
    mPreview->setCaption(tr("Dry run of patch %1 on %2").arg(k + 1).arg(targetShown) + after);
    mChangesHeading->setText(
        tr("Patch %1: %2").arg(k + 1).arg(info.title.isEmpty() ? info.patchId : info.title) +
        (info.author.isEmpty() ? QString() : QStringLiteral(" · ") + info.author));
    const QString waiting = mSeries->notChecked(k);
    mNotChecked->setText(waiting);
    mNotChecked->setVisible(!waiting.isEmpty());
    mAfterText->setText(tr("%1 gains %2 revisions, one per patch, each titled with its patch's "
                           "message. Engine load is checked after each; one patch that does not "
                           "apply means none is written.")
                            .arg(targetShown)
                            .arg(n) +
                        (mSeries->locationMatches() > 0
                             ? tr(" Matches made by location are listed in the report.")
                             : QString()));
}

void ApplyPatchDialog::rebuildCards()
{
    if (!mModel)
        return;
    // A card per conflicting change. The old cards go at once: no signal of theirs is running.
    for (QFrame *card : std::as_const(mCardOf))
        delete card;
    mCardOf.clear();
    qDeleteAll(mFarCards);
    mFarCards.clear();
    for (int change : mModel->conflicts()) {
        // An ambiguous match is answered by a candidate (screen 18); any other by keep or take.
        QFrame *card =
            mModel->candidates(change).isEmpty() ? conflictCard(change) : candidateCard(change);
        mCardOf.insert(change, card);
        mCards->addWidget(card);
        showOrigin(change);
    }
    for (int row : mModel->farRows()) {
        QFrame *card = farCard(row);
        mFarCards.append(card);
        mCards->addWidget(card);
    }
    mList->setProperty("showsMatched", mModel->showsMatches());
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

QFrame *ApplyPatchDialog::candidateCard(int change)
{
    const history::PatchChange &c = mModel->report().changes[change];
    const QVector<history::MatchCandidate> candidates = mModel->candidates(change);
    const bool nodes = candidates.front().kind == QLatin1String("node");
    const QString target =
        mModel->targetName().isEmpty() ? tr("The working copy") : mModel->targetName();

    auto *card = new QFrame(this);
    card->setObjectName(QStringLiteral("applyPatchConflict"));
    card->setProperty("change", change);
    card->setProperty("ambiguous", true);
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(14, 10, 14, 12);
    layout->setSpacing(8);
    auto *head = new QHBoxLayout;
    head->setSpacing(8);
    auto *mark = new QLabel(card);
    mark->setObjectName(QStringLiteral("applyPatchConflictMark"));
    mark->setFixedSize(16, 16);
    auto *name = new QLabel(c.objectId, card);
    name->setFont(scaled(name->font(), 1.0, QFont::DemiBold));
    auto *question = new QLabel(nodes ? tr("Which node is %1?").arg(c.objectId)
                                      : tr("Which link is %1?").arg(c.objectId),
                                card);
    auto *status = new QLabel(card);
    status->setObjectName(QStringLiteral("applyPatchConflictStatus"));
    status->setFont(scaled(status->font(), 12.0 / 13.0, QFont::DemiBold));
    head->addWidget(mark);
    head->addWidget(name);
    head->addWidget(question, 1);
    head->addWidget(status);
    layout->addLayout(head);

    const int n = int(candidates.size());
    auto *why = new QLabel(
        nodes ? tr("%1 has no %2. %3 of its nodes lie within %4 of where the patch has %2; the "
                   "patch is not applied to any of them until you choose.")
                    .arg(target, c.objectId)
                    .arg(n)
                    .arg(mModel->distanceText(mModel->tolerance()))
              : tr("%1 has no %2. %3 of its links join the nodes %2's ends match; the patch is "
                   "not applied to any of them until you choose.")
                    .arg(target, c.objectId)
                    .arg(n),
        card);
    why->setObjectName(QStringLiteral("applyPatchCandidateText"));
    why->setWordWrap(true);
    layout->addWidget(why);

    auto *answers = new QWidget(card);
    answers->setObjectName(QStringLiteral("applyPatchAnswers"));
    answers->setAccessibleName(tr("Choose %1").arg(c.objectId));
    auto *choices = new QVBoxLayout(answers);
    choices->setContentsMargins(0, 0, 0, 0);
    choices->setSpacing(4);
    auto *group = new QButtonGroup(card);
    const QString picked =
        mSeries ? mSeries->picked(candidates.front().kind, candidates.front().source) : QString();
    for (int i = 0; i < n; ++i) {
        const history::MatchCandidate &m = candidates[i];
        auto *choice = new QRadioButton(
            tr("%1  %2 away").arg(literal(m.targetId), mModel->distanceText(m.distance)), answers);
        choice->setObjectName(QStringLiteral("applyPatchCandidate"));
        choice->setProperty("target", m.targetId);
        choice->setChecked(picked == m.targetId);
        group->addButton(choice, i);
        choices->addWidget(choice);
    }
    auto *skip = new QRadioButton(tr("S&kip this change"), answers);
    skip->setObjectName(QStringLiteral("applyPatchSkip"));
    const auto answered = mModel->resolution(change);
    skip->setChecked(answered && answered->choice == SWMM_SCN_KEEP_TARGET);
    group->addButton(skip, n);
    choices->addWidget(skip);
    layout->addWidget(answers);
    connect(group, &QButtonGroup::idClicked, this, [this, change, candidates](int id) {
        if (!mModel || !mSeries)
            return;
        const history::MatchCandidate &first = candidates.front();
        if (id >= candidates.size()) {
            // Skipping keeps the target as it is; a pick made before is taken back.
            mSeries->pick(first.kind, first.source, QString());
            mModel->setResolution(change, SWMM_SCN_KEEP_TARGET);
            return;
        }
        // A pick is an ID map entry: the caller checks again with it (M-2).
        mSeries->pick(candidates[id].kind, candidates[id].source, candidates[id].targetId);
    });
    return card;
}

QFrame *ApplyPatchDialog::farCard(int row)
{
    auto *card = new QFrame(this);
    card->setObjectName(QStringLiteral("applyPatchFarMatch"));
    auto *layout = new QHBoxLayout(card);
    layout->setContentsMargins(14, 10, 14, 10);
    layout->setSpacing(8);
    auto *mark = new QLabel(card);
    mark->setObjectName(QStringLiteral("applyPatchFarMark"));
    mark->setFixedSize(16, 16);
    auto *text = new QLabel(mModel->farText(row), card);
    text->setObjectName(QStringLiteral("applyPatchFarText"));
    text->setWordWrap(true);
    layout->addWidget(mark, 0, Qt::AlignTop);
    layout->addWidget(text, 1);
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
    const bool series = mSeries && mSeries->isSeries();
    switch (mModel->mode()) {
    case Mode::Strict:
        mModeHelp->setText(series ? tr("Any conflict in any patch stops the series; nothing is "
                                       "written.")
                                  : tr("Stops at any conflict and writes nothing."));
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
            const bool ambiguous = card->property("ambiguous").toBool();
            status->setText(done ? (ambiguous ? tr("Skipped") : tr("Resolved"))
                                 : (ambiguous ? tr("Ambiguous match") : tr("Conflict")));
            status->setStyleSheet(
                QStringLiteral("color: %1;")
                    .arg((done ? c.changeAddedChipText : c.changeConflictChipText).name()));
        }
        if (auto *mark = card->findChild<QLabel *>(QStringLiteral("applyPatchConflictMark")))
            mark->setPixmap(
                warningMark(done ? c.changeAdded : c.changeConflict, devicePixelRatioF()));
    }

    // A far match is a warning, not a conflict: it asks for a look.
    for (QFrame *card : std::as_const(mFarCards)) {
        card->setStyleSheet(
            QStringLiteral("QFrame#applyPatchFarMatch { background-color: %1; border: 1px solid"
                           " %2; border-radius: 8px; }")
                .arg(mixed(c.surfaceRaised, c.warning, 0.08).name(),
                     mixed(c.surfaceRaised, c.warning, 0.55).name()));
        if (auto *mark = card->findChild<QLabel *>(QStringLiteral("applyPatchFarMark")))
            mark->setPixmap(warningMark(c.warning, devicePixelRatioF()));
    }

    const PatchSeriesModel *s = mSeries;
    mNote->setText(s ? s->footnote() : mModel->footnote());
    mNote->setStyleSheet(
        QStringLiteral("color: %1;")
            .arg(((s ? s->warns() : mModel->warns()) ? c.changeConflictChipText : c.hintText)
                     .name()));
    mApply->setEnabled(s ? s->canApply() : mModel->canApply());
    mApply->setText(series ? tr("&Apply %1 patches and commit").arg(s->patchCount())
                           : tr("&Apply and commit"));
    refreshMatching();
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
