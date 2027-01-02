/**
 * @file      scenariospanel.cpp
 * @brief     The Scenarios dock: scenario cards and the revision graph of the active project.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/panels/scenariospanel.h"

#include "history/lanecolors.h"
#include "history/revisiongraphmodel.h"
#include "history/scenariolistmodel.h"
#include "history/scenarioservice.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListView>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSet>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QVBoxLayout>

#include <functional>

using openswmmvis::history::RevisionGraphModel;
using openswmmvis::history::ScenarioListModel;
using openswmmvis::history::ScenarioService;

namespace openswmmvis::ui
{

QHash<int, QVector<GraphSegment>> graphSegments(const QVector<int> &lanes,
                                                const QVector<QList<int>> &parents,
                                                const QVector<int> &shown)
{
    QHash<int, QVector<GraphSegment>> out;
    QHash<int, int> position; // row -> place among the shown rows
    for (int i = 0; i < shown.size(); ++i) {
        position.insert(shown[i], i);
        out.insert(shown[i], {});
    }
    for (const int child : shown) {
        const int childLane = lanes.value(child);
        const QList<int> ps = parents.value(child);
        for (int k = 0; k < ps.size(); ++k) {
            const int parent = ps[k];
            if (!position.contains(parent) || position[parent] <= position[child])
                continue;
            const int parentLane = lanes.value(parent);
            // The first parent continues the child's line; another parent is reached on its own.
            const int travel = k == 0 ? childLane : parentLane;
            const int color = k == 0 ? childLane : parentLane;
            out[child].push_back({GraphSegment::Bottom, childLane, travel, color});
            for (int i = position[child] + 1; i < position[parent]; ++i)
                out[shown[i]].push_back({GraphSegment::Through, travel, travel, color});
            out[parent].push_back({GraphSegment::Top, travel, parentLane, color});
        }
    }
    return out;
}

namespace
{

constexpr int kLaneWidth = 16;
constexpr int kNodeRadius = 5;
constexpr int kRevisionRowHeight = 44;
constexpr int kCardHeight = 56;
/// The row a card gains for "Follows Baseline" and Review….
constexpr int kFollowRowHeight = 20;

bool darkScheme()
{
    return ThemeManager::instance()->colors().surfaceRaised.lightnessF() < 0.5;
}

QFont smaller(const QFont &f)
{
    QFont s = f;
    s.setPointSizeF(f.pointSizeF() * 0.9);
    return s;
}

/// Pills for run labels, right-aligned at @p right, centered on @p centerY.
QVector<QRect> pillRects(const QStringList &labels, const QFont &font, int right, int centerY)
{
    const QFontMetrics fm(font);
    QVector<QRect> rects(labels.size());
    int x = right;
    for (int i = int(labels.size()) - 1; i >= 0; --i) {
        const int w = fm.horizontalAdvance(labels[i]) + 14;
        const int h = fm.height() + 4;
        x -= w;
        rects[i] = QRect(x, centerY - h / 2, w, h);
        x -= 4;
    }
    return rects;
}

void paintPill(QPainter *p, const QRect &r, const QString &text, const QFont &font)
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    p->setPen(Qt::NoPen);
    p->setBrush(c.accentSoft);
    p->drawRoundedRect(r, r.height() / 2.0, r.height() / 2.0);
    p->setPen(c.accentInk);
    p->setFont(font);
    p->drawText(r, Qt::AlignCenter, text);
}

/// The flag of a milestone, drawn in @p r.
void paintFlag(QPainter *p, const QRectF &r)
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    QPen pen(c.flag, 1.4);
    pen.setCapStyle(Qt::RoundCap);
    p->setPen(pen);
    p->setBrush(c.flag);
    const qreal x = r.left() + 1.5;
    p->drawLine(QPointF(x, r.bottom()), QPointF(x, r.top()));
    QPainterPath flag;
    flag.moveTo(x, r.top());
    flag.lineTo(r.right(), r.top() + r.height() * 0.25);
    flag.lineTo(x, r.top() + r.height() * 0.5);
    flag.closeSubpath();
    p->drawPath(flag);
}

/// Mouse release inside one of @p rects: its index, else -1.
int hit(QEvent *event, const QVector<QRect> &rects)
{
    if (event->type() != QEvent::MouseButtonRelease)
        return -1;
    const auto *me = static_cast<QMouseEvent *>(event);
    if (me->button() != Qt::LeftButton)
        return -1;
    for (int i = 0; i < rects.size(); ++i)
        if (rects[i].contains(me->position().toPoint()))
            return i;
    return -1;
}

class ScenarioCardDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    std::function<void(const QString &runId, const QPoint &globalPos)> onRunBadge;
    std::function<void(const QString &scenario, const QString &source)> onReview;

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &index) const override
    {
        const bool follows = !index.data(ScenarioListModel::FollowsRole).toString().isEmpty();
        // The view widens a card to its own width; a wider hint would outlast a scroll bar.
        return QSize(120, kCardHeight + (follows ? kFollowRowHeight : 0));
    }

    void paint(QPainter *p, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        const ThemeColors &c = ThemeManager::instance()->colors();
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const QRect card = cardRect(option.rect);
        const bool current = index.data(ScenarioListModel::CurrentRole).toBool();
        const bool selected = option.state & QStyle::State_Selected;
        const bool behind = index.data(ScenarioListModel::BehindRole).toBool();
        p->setPen(QPen(current  ? c.accent
                       : behind ? c.changeConflict
                                : c.border,
                       current ? 1.5 : 1.0));
        p->setBrush(selected ? c.selectionFill : c.surfaceRaised);
        p->drawRoundedRect(QRectF(card).adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);

        // The lane's color names the scenario in the graph too.
        const QColor lane =
            history::laneColor(index.data(ScenarioListModel::LaneRole).toInt(), darkScheme());
        p->setPen(Qt::NoPen);
        p->setBrush(lane);
        p->drawEllipse(QPointF(card.left() + 14, card.top() + 18), 4.5, 4.5);

        const QString runLabel = index.data(ScenarioListModel::LatestRunLabelRole).toString();
        const QFont pillFont = smaller(option.font);
        const QVector<QRect> pills = runPills(option, index);
        const int textRight = pills.isEmpty() ? card.right() - 10 : pills.first().left() - 6;

        QFont bold = option.font;
        bold.setBold(true);
        p->setFont(bold);
        p->setPen(selected ? c.selectionText : c.text);
        const QRect nameRect(card.left() + 26, card.top() + 8, textRight - card.left() - 26,
                             QFontMetrics(bold).height());
        QString name = index.data(ScenarioListModel::NameRole).toString();
        const QString description = index.data(ScenarioListModel::DescriptionRole).toString();
        if (!description.isEmpty())
            name += QStringLiteral(": ") + description;
        int nameWidth = nameRect.width();
        if (current) {
            const QString tag = QCoreApplication::translate("ScenariosPanel", "current");
            const int tagWidth = QFontMetrics(pillFont).horizontalAdvance(tag) + 12;
            nameWidth -= tagWidth + 6;
            const QString shown = QFontMetrics(bold).elidedText(name, Qt::ElideRight, nameWidth);
            p->drawText(nameRect, Qt::AlignLeft | Qt::AlignVCenter, shown);
            const int x = nameRect.left() + QFontMetrics(bold).horizontalAdvance(shown) + 6;
            const QRect tagRect(x, nameRect.center().y() - QFontMetrics(pillFont).height() / 2 - 1,
                                tagWidth, QFontMetrics(pillFont).height() + 2);
            p->setPen(Qt::NoPen);
            p->setBrush(c.changeInfoChip);
            p->drawRoundedRect(tagRect, 4, 4);
            p->setPen(c.changeInfoChipText);
            p->setFont(pillFont);
            p->drawText(tagRect, Qt::AlignCenter, tag);
        } else {
            p->drawText(nameRect, Qt::AlignLeft | Qt::AlignVCenter,
                        QFontMetrics(bold).elidedText(name, Qt::ElideRight, nameWidth));
        }

        p->setFont(smaller(option.font));
        p->setPen(selected ? c.selectionText : (behind ? c.warning : c.hintText));
        const QRect detailRect(card.left() + 26, nameRect.bottom() + 3,
                               textRight - card.left() - 26, QFontMetrics(p->font()).height());
        p->drawText(
            detailRect, Qt::AlignLeft | Qt::AlignVCenter,
            QFontMetrics(p->font()).elidedText(index.data(ScenarioListModel::DetailRole).toString(),
                                               Qt::ElideRight, detailRect.width()));
        if (!pills.isEmpty())
            paintPill(p, pills.first(), runLabel, pillFont);
        const FollowRow row = followRow(option, index);
        if (!row.badge.isNull())
            paintPill(p, row.badge, row.text, pillFont);
        if (!row.review.isNull()) {
            QFont link = option.font;
            link.setUnderline(true);
            p->setFont(link);
            p->setPen(selected ? c.selectionText : c.accent);
            p->drawText(row.review, Qt::AlignLeft | Qt::AlignVCenter, reviewText());
        }
        p->restore();
    }

    bool editorEvent(QEvent *event, QAbstractItemModel *, const QStyleOptionViewItem &option,
                     const QModelIndex &index) override
    {
        const QVector<QRect> pills = runPills(option, index);
        if (hit(event, pills) == 0 && onRunBadge) {
            onRunBadge(index.data(ScenarioListModel::LatestRunIdRole).toString(),
                       option.widget ? option.widget->mapToGlobal(pills.first().bottomLeft())
                                     : QPoint());
            return true;
        }
        const FollowRow row = followRow(option, index);
        if (!row.review.isNull() && hit(event, {row.review}) == 0 && onReview) {
            onReview(index.data(ScenarioListModel::NameRole).toString(),
                     index.data(ScenarioListModel::FollowsRole).toString());
            return true;
        }
        return false;
    }

    /// The card's last row: the "Follows Baseline" badge and, when it is behind, Review….
    struct FollowRow {
        QString text;
        QRect badge;
        QRect review;
    };
    static FollowRow followRow(const QStyleOptionViewItem &option, const QModelIndex &index)
    {
        FollowRow row;
        const QString source = index.data(ScenarioListModel::FollowsRole).toString();
        if (source.isEmpty())
            return row;
        const QRect card = cardRect(option.rect);
        const QFontMetrics fm(smaller(option.font)), linkFm(option.font);
        const bool behind = index.data(ScenarioListModel::BehindRole).toBool();
        const int left = card.left() + 26, right = card.right() - 10;
        const int linkWidth = behind ? linkFm.horizontalAdvance(reviewText()) + 2 : 0;
        const int height = fm.height() + 4, top = card.bottom() - height - 6;
        const int room = right - left - 14 - (behind ? linkWidth + 8 : 0);
        row.text =
            fm.elidedText(QCoreApplication::translate("ScenariosPanel", "Follows %1").arg(source),
                          Qt::ElideRight, qMax(0, room));
        row.badge = QRect(left, top, fm.horizontalAdvance(row.text) + 14, height);
        if (behind)
            row.review = QRect(row.badge.right() + 8, top, linkWidth, height);
        return row;
    }
    static QString reviewText() { return QCoreApplication::translate("ScenariosPanel", "Review…"); }

private:
    static QRect cardRect(const QRect &r) { return r.adjusted(6, 3, -6, -3); }

    static QVector<QRect> runPills(const QStyleOptionViewItem &option, const QModelIndex &index)
    {
        const QString label = index.data(ScenarioListModel::LatestRunLabelRole).toString();
        if (label.isEmpty())
            return {};
        const QRect card = cardRect(option.rect);
        // Level with the name and detail rows, whatever row follows them.
        return pillRects({label}, smaller(option.font), card.right() - 10,
                         card.top() + (kCardHeight - 6) / 2);
    }
};

} // namespace

class RevisionDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    std::function<void(const QString &runId, const QPoint &globalPos)> onRunBadge;
    std::function<void()> onCommit;
    QHash<int, QVector<GraphSegment>> segments;
    int laneCount = 1;

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override
    {
        return QSize(240, kRevisionRowHeight);
    }

    void paint(QPainter *p, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        const ThemeColors &c = ThemeManager::instance()->colors();
        const bool dark = darkScheme();
        const bool selected = option.state & QStyle::State_Selected;
        const QRect r = option.rect;
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        if (selected)
            p->fillRect(r, c.selectionFill);

        const qreal centerY = r.top() + 15.5;
        const auto laneX = [&r](int lane) { return r.left() + 10.5 + lane * kLaneWidth; };
        for (const GraphSegment &s : segments.value(index.row())) {
            QPen pen(history::laneColor(s.colorLane, dark), 2.0);
            pen.setCapStyle(Qt::FlatCap);
            p->setPen(pen);
            p->setBrush(Qt::NoBrush);
            QPainterPath path;
            const qreal x1 = laneX(s.fromLane), x2 = laneX(s.toLane);
            const qreal top = r.top(), bottom = r.bottom() + 1;
            switch (s.part) {
            case GraphSegment::Through:
                path.moveTo(x1, top);
                path.lineTo(x1, bottom);
                break;
            case GraphSegment::Top: {
                const qreal mid = (top + centerY) / 2;
                path.moveTo(x1, top);
                path.cubicTo(x1, mid, x2, mid, x2, centerY);
                break;
            }
            case GraphSegment::Bottom: {
                const qreal mid = (centerY + bottom) / 2;
                path.moveTo(x1, centerY);
                path.cubicTo(x1, mid, x2, mid, x2, bottom);
                break;
            }
            }
            p->drawPath(path);
        }

        const bool wc = index.data(RevisionGraphModel::WorkingCopyRole).toBool();
        const int lane = index.data(RevisionGraphModel::LaneRole).toInt();
        const QColor laneColor = history::laneColor(lane, dark);
        const QPointF node(laneX(lane), centerY);
        if (wc) {
            QPen dashed(laneColor, 1.6, Qt::DashLine);
            p->setPen(dashed);
            p->setBrush(c.surfaceRaised);
            p->drawEllipse(node, kNodeRadius, kNodeRadius);
        } else {
            p->setPen(QPen(c.surfaceRaised, 1.5));
            p->setBrush(laneColor);
            p->drawEllipse(node, kNodeRadius, kNodeRadius);
            if (index.data(RevisionGraphModel::HeadRole).toBool()) {
                p->setPen(QPen(laneColor, 1.2));
                p->setBrush(Qt::NoBrush);
                p->drawEllipse(node, kNodeRadius + 2.5, kNodeRadius + 2.5);
            }
        }

        const int textLeft = r.left() + graphWidth() + 4;
        const QFont pillFont = smaller(option.font);
        const QVector<QRect> pills = runPills(option, index);
        const QRect link = commitLink(option, index);
        int textRight = r.right() - 8;
        if (!pills.isEmpty())
            textRight = pills.first().left() - 6;
        if (!link.isNull())
            textRight = link.left() - 6;

        QFont bold = option.font;
        bold.setBold(true);
        const QFontMetrics boldFm(bold);
        const QRect line1(textLeft, r.top() + 6, textRight - textLeft, boldFm.height());
        const QString label = index.data(RevisionGraphModel::LabelRole).toString();
        const QString title = index.data(RevisionGraphModel::TitleRole).toString();
        p->setFont(bold);
        p->setPen(wc ? c.accent : (selected ? c.selectionText : c.text));
        p->drawText(line1, Qt::AlignLeft | Qt::AlignVCenter, label);
        const int labelWidth = boldFm.horizontalAdvance(label) + 8;
        QFont subFont = smaller(option.font);
        const QFontMetrics subFm(subFont);
        if (!wc) {
            p->setFont(option.font);
            p->setPen(selected ? c.selectionText : c.text);
            const QRect titleRect = line1.adjusted(labelWidth, 0, 0, 0);
            p->drawText(
                titleRect, Qt::AlignLeft | Qt::AlignVCenter,
                QFontMetrics(option.font).elidedText(title, Qt::ElideRight, titleRect.width()));
        }

        // Second line: the working copy's change count, or who made the revision and when.
        QRect line2(textLeft, line1.bottom() + 3, r.right() - 8 - textLeft, subFm.height());
        if (!index.data(RevisionGraphModel::MilestonesRole).toStringList().isEmpty()) {
            paintFlag(p, QRectF(line2.left(), line2.top() + 1.5, 8, line2.height() - 3));
            line2.setLeft(line2.left() + 12);
        }
        p->setFont(subFont);
        p->setPen(selected ? c.selectionText : c.hintText);
        const QString sub = wc ? title : index.data(RevisionGraphModel::SubtitleRole).toString();
        p->drawText(line2, Qt::AlignLeft | Qt::AlignVCenter,
                    subFm.elidedText(sub, Qt::ElideRight, line2.width()));

        const QStringList runs = index.data(RevisionGraphModel::RunLabelsRole).toStringList();
        for (int i = 0; i < pills.size(); ++i)
            paintPill(p, pills[i], runs.value(i), pillFont);
        if (!link.isNull()) {
            QFont linkFont = option.font;
            linkFont.setUnderline(true);
            p->setFont(linkFont);
            p->setPen(c.accent);
            p->drawText(link, Qt::AlignRight | Qt::AlignVCenter, commitText());
        }
        p->restore();
    }

    bool editorEvent(QEvent *event, QAbstractItemModel *, const QStyleOptionViewItem &option,
                     const QModelIndex &index) override
    {
        const QVector<QRect> pills = runPills(option, index);
        const int i = hit(event, pills);
        if (i >= 0 && onRunBadge) {
            const QStringList ids = index.data(RevisionGraphModel::RunIdsRole).toStringList();
            onRunBadge(ids.value(i), option.widget
                                         ? option.widget->mapToGlobal(pills[i].bottomLeft())
                                         : QPoint());
            return true;
        }
        const QRect link = commitLink(option, index);
        if (!link.isNull() && hit(event, {link}) == 0 && onCommit) {
            onCommit();
            return true;
        }
        return false;
    }

    /// Where the run badges of @p index are drawn.
    QVector<QRect> runPills(const QStyleOptionViewItem &option, const QModelIndex &index) const
    {
        const QStringList runs = index.data(RevisionGraphModel::RunLabelsRole).toStringList();
        if (runs.isEmpty())
            return {};
        QFont bold = option.font;
        bold.setBold(true);
        const int centerY = option.rect.top() + 6 + QFontMetrics(bold).height() / 2;
        return pillRects(runs, smaller(option.font), option.rect.right() - 8, centerY);
    }

    /// Where the working copy's Commit… link is drawn; null for a revision.
    QRect commitLink(const QStyleOptionViewItem &option, const QModelIndex &index) const
    {
        if (!index.data(RevisionGraphModel::WorkingCopyRole).toBool())
            return {};
        QFont bold = option.font;
        bold.setBold(true);
        const int w = QFontMetrics(option.font).horizontalAdvance(commitText()) + 2;
        return QRect(option.rect.right() - 8 - w, option.rect.top() + 6, w,
                     QFontMetrics(bold).height());
    }

    static QString commitText() { return QCoreApplication::translate("ScenariosPanel", "Commit…"); }

private:
    int graphWidth() const { return 10 + qMax(1, laneCount) * kLaneWidth; }
};

ScenariosPanel::ScenariosPanel(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("scenariosPanel"));
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    mPages = new QStackedWidget(this);
    outer->addWidget(mPages);

    // Page 0: why there is no history to show.
    auto *none = new QWidget(mPages);
    auto *noneLayout = new QVBoxLayout(none);
    noneLayout->setContentsMargins(12, 12, 12, 12);
    mUnavailable = new QLabel(none);
    mUnavailable->setObjectName(QStringLiteral("scenariosUnavailable"));
    mUnavailable->setWordWrap(true);
    mUnavailable->setTextFormat(Qt::PlainText);
    noneLayout->addWidget(mUnavailable);
    mSaveAs = new QPushButton(tr("Save as GeoPackage…"), none);
    mSaveAs->setObjectName(QStringLiteral("scenariosSaveAs"));
    connect(mSaveAs, &QPushButton::clicked, this, &ScenariosPanel::saveAsGeoPackageRequested);
    noneLayout->addWidget(mSaveAs, 0, Qt::AlignLeft);
    noneLayout->addStretch(1);
    mPages->addWidget(none);

    // Page 1: the cards and the graph.
    auto *page = new QWidget(mPages);
    auto *v = new QVBoxLayout(page);
    v->setContentsMargins(0, 6, 0, 0);
    v->setSpacing(4);
    auto *head = new QHBoxLayout;
    head->setContentsMargins(10, 0, 6, 0);
    auto *title = new QLabel(tr("Scenarios"), page);
    QFont bold = title->font();
    bold.setBold(true);
    title->setFont(bold);
    head->addWidget(title);
    head->addStretch(1);
    mNew = new QToolButton(page);
    mNew->setObjectName(QStringLiteral("scenariosNew"));
    mNew->setText(tr("New…"));
    mNew->setToolTip(tr("Start a new scenario"));
    mNew->setAutoRaise(true);
    connect(mNew, &QToolButton::clicked, this, &ScenariosPanel::newScenarioRequested);
    head->addWidget(mNew);
    v->addLayout(head);

    mScenarioView = new QListView(page);
    mScenarioView->setObjectName(QStringLiteral("scenariosCards"));
    mScenarioView->setAccessibleName(tr("Scenarios"));
    mScenarioView->setFrameShape(QFrame::NoFrame);
    mScenarioView->setMouseTracking(true);
    mScenarioView->setContextMenuPolicy(Qt::CustomContextMenu);
    mScenarioView->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    auto *cards = new ScenarioCardDelegate(mScenarioView);
    cards->onRunBadge = [this](const QString &run, const QPoint &at) { showRunMenu(run, at); };
    cards->onReview = [this](const QString &scenario, const QString &source) {
        emit reviewFollowRequested(scenario, source);
    };
    mScenarioView->setItemDelegate(cards);
    connect(mScenarioView, &QListView::doubleClicked, this, [this](const QModelIndex &index) {
        if (!index.data(ScenarioListModel::CurrentRole).toBool())
            emit switchRequested(index.data(ScenarioListModel::NameRole).toString());
    });
    connect(mScenarioView, &QListView::customContextMenuRequested, this, [this](const QPoint &at) {
        const QModelIndex index = mScenarioView->indexAt(at);
        if (!index.isValid())
            return;
        QMenu *menu = createScenarioMenu(index.data(ScenarioListModel::NameRole).toString(), this);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->popup(mScenarioView->viewport()->mapToGlobal(at));
    });
    v->addWidget(mScenarioView, 2);

    auto *revHead = new QHBoxLayout;
    revHead->setContentsMargins(10, 4, 6, 0);
    auto *revTitle = new QLabel(tr("Revisions"), page);
    revTitle->setFont(bold);
    revHead->addWidget(revTitle);
    revHead->addStretch(1);
    mFilter = new QComboBox(page);
    mFilter->setObjectName(QStringLiteral("scenariosRevisionFilter"));
    mFilter->setAccessibleName(tr("Show revisions of"));
    connect(mFilter, &QComboBox::activated, this, [this](int i) {
        mFilterScenario = mFilter->itemData(i).toString();
        applyFilter();
    });
    revHead->addWidget(mFilter);
    v->addLayout(revHead);

    mRevisionView = new QListView(page);
    mRevisionView->setObjectName(QStringLiteral("scenariosRevisions"));
    mRevisionView->setAccessibleName(tr("Revisions"));
    mRevisionView->setFrameShape(QFrame::NoFrame);
    mRevisionView->setUniformItemSizes(true);
    mRevisionView->setMouseTracking(true);
    mRevisionDelegate = new RevisionDelegate(mRevisionView);
    mRevisionDelegate->onRunBadge = [this](const QString &run, const QPoint &at) {
        showRunMenu(run, at);
    };
    mRevisionDelegate->onCommit = [this] { emit commitRequested(); };
    mRevisionView->setItemDelegate(mRevisionDelegate);
    v->addWidget(mRevisionView, 5);
    mEmpty = new QLabel(tr("No revisions yet. Commit… records the first one."), page);
    mEmpty->setObjectName(QStringLiteral("scenariosNoRevisions"));
    mEmpty->setWordWrap(true);
    mEmpty->setContentsMargins(10, 0, 10, 8);
    v->addWidget(mEmpty);
    mPages->addWidget(page);

    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] {
        mScenarioView->viewport()->update();
        mRevisionView->viewport()->update();
    });
    setService(nullptr);
}

ScenariosPanel::~ScenariosPanel() = default;

void ScenariosPanel::setService(ScenarioService *service)
{
    if (mService)
        disconnect(mService, nullptr, this, nullptr);
    mService = service;
    mFilterScenario.clear();
    mScenarioView->setModel(service ? service->scenarios() : nullptr);
    mRevisionView->setModel(service ? service->revisions() : nullptr);
    if (service)
        connect(service, &ScenarioService::stateChanged, this, &ScenariosPanel::onStateChanged);
    onStateChanged();
}

void ScenariosPanel::onStateChanged()
{
    const bool available = mService && mService->isAvailable();
    mPages->setCurrentIndex(available ? 1 : 0);
    if (!available) {
        mUnavailable->setText(mService ? mService->unavailableReason()
                                       : tr("Open a project to see its scenarios."));
        mSaveAs->setVisible(bool(mService));
        return;
    }
    // The filter lists the scenarios; a scenario that went away shows them all again.
    QStringList names;
    for (int r = 0; r < mService->scenarios()->rowCount(); ++r)
        names << mService->scenarios()->index(r).data(ScenarioListModel::NameRole).toString();
    if (!names.contains(mFilterScenario))
        mFilterScenario.clear();
    mFilter->clear();
    mFilter->addItem(tr("All scenarios"), QString());
    for (const QString &n : std::as_const(names))
        mFilter->addItem(n, n);
    mFilter->setCurrentIndex(qMax(0, mFilter->findData(mFilterScenario)));
    applyFilter();
}

void ScenariosPanel::setRevisionFilter(const QString &scenario)
{
    mFilterScenario = scenario;
    mFilter->setCurrentIndex(qMax(0, mFilter->findData(scenario)));
    applyFilter();
}

void ScenariosPanel::applyFilter()
{
    if (!mService)
        return;
    const RevisionGraphModel *model = mService->revisions();
    const history::State &state = mService->state();

    // A scenario's revisions are its head and everything the head was built on.
    QSet<QString> keep;
    if (!mFilterScenario.isEmpty()) {
        QStringList todo;
        for (const auto &ref : state.refs)
            if (ref.isScenario() && ref.name == mFilterScenario)
                todo << ref.revisionId;
        while (!todo.isEmpty()) {
            const QString id = todo.takeLast();
            if (id.isEmpty() || keep.contains(id))
                continue;
            keep.insert(id);
            if (const history::Revision *r = state.revision(id))
                todo << r->parents;
        }
    }

    QVector<int> lanes(model->rowCount());
    QVector<QList<int>> parents(model->rowCount());
    QVector<int> shown;
    for (int row = 0; row < model->rowCount(); ++row) {
        const QModelIndex i = model->index(row);
        lanes[row] = i.data(RevisionGraphModel::LaneRole).toInt();
        parents[row] = i.data(RevisionGraphModel::ParentRowsRole).value<QList<int>>();
        bool visible = true;
        if (!mFilterScenario.isEmpty()) {
            visible = i.data(RevisionGraphModel::WorkingCopyRole).toBool()
                          ? state.status.scenario == mFilterScenario
                          : keep.contains(i.data(RevisionGraphModel::RevisionIdRole).toString());
        }
        mRevisionView->setRowHidden(row, !visible);
        if (visible)
            shown << row;
    }
    mRevisionDelegate->segments = graphSegments(lanes, parents, shown);
    mRevisionDelegate->laneCount = model->laneCount();
    mEmpty->setVisible(shown.isEmpty());
    mRevisionView->viewport()->update();
}

QMenu *ScenariosPanel::createScenarioMenu(const QString &scenario, QWidget *parent)
{
    auto *menu = new QMenu(parent);
    menu->setObjectName(QStringLiteral("scenariosScenarioMenu"));
    if (!mService)
        return menu;
    const history::State &state = mService->state();
    QAction *sw = menu->addAction(tr("Switch to %1").arg(scenario));
    sw->setEnabled(scenario != state.status.scenario);
    connect(sw, &QAction::triggered, this, [this, scenario] { emit switchRequested(scenario); });
    QAction *only = menu->addAction(tr("Show its revisions only"));
    connect(only, &QAction::triggered, this, [this, scenario] { setRevisionFilter(scenario); });

    // Follow Baseline (screen 19); a scenario made to follow another one, by the command line or
    // a script, shows that one.
    const history::ScenarioRef *ref = state.scenario(scenario);
    const QString follows = ref ? ref->follows : QString();
    const QString source = follows.isEmpty() ? history::kBaselineScenario : follows;
    if (ref && scenario != source && state.scenario(source)) {
        menu->addSeparator();
        QAction *follow = menu->addAction(tr("Follow %1").arg(source));
        follow->setObjectName(QStringLiteral("scenariosFollow"));
        follow->setCheckable(true);
        follow->setChecked(!follows.isEmpty());
        connect(follow, &QAction::triggered, this, [this, scenario, source](bool on) {
            emit followRequested(scenario, on ? source : QString());
        });
        QAction *what = menu->addAction(
            tr("Updates it with each new revision of %1. It never resolves a conflict.")
                .arg(source));
        what->setEnabled(false);
    }

    // Rename and Delete (screen 19). The engine refuses both for Baseline.
    menu->addSeparator();
    menu->setToolTipsVisible(true);
    QAction *rename = menu->addAction(tr("Rename…"));
    rename->setObjectName(QStringLiteral("scenariosRename"));
    connect(rename, &QAction::triggered, this,
            [this, scenario] { emit renameRequested(scenario); });
    QAction *remove = menu->addAction(tr("Delete…"));
    remove->setObjectName(QStringLiteral("scenariosDelete"));
    connect(remove, &QAction::triggered, this,
            [this, scenario] { emit deleteRequested(scenario); });
    if (scenario == history::kBaselineScenario) {
        for (QAction *action : {rename, remove}) {
            action->setEnabled(false);
            action->setToolTip(tr("Other scenarios are updated from Baseline: it keeps its name."));
        }
    } else if (scenario == state.status.scenario) {
        remove->setEnabled(false);
        remove->setToolTip(tr("%1 is open. Switch to another scenario first.").arg(scenario));
    }
    return menu;
}

QMenu *ScenariosPanel::createRunMenu(const QString &runId, QWidget *parent)
{
    auto *menu = new QMenu(parent);
    menu->setObjectName(QStringLiteral("scenariosRunMenu"));
    QString label = runId;
    if (mService)
        if (const history::Run *run = mService->state().run(runId))
            label = run->label;
    menu->setTitle(label);
    connect(menu->addAction(tr("Plot results")), &QAction::triggered, this,
            [this, runId] { emit plotResultsRequested(runId); });
    if (const QString surface =
            mService ? history::engine::runSurfaceFile(mService->projectPath(), runId) : QString();
        !surface.isEmpty())
        connect(menu->addAction(tr("Show 2D results on the map")), &QAction::triggered, this,
                [this, runId, surface] { emit show2DResultsRequested(runId, surface); });
    QAction *compare = menu->addAction(tr("Compare with current run"));
    const QString current = mService ? mService->latestRun() : QString();
    compare->setEnabled(!current.isEmpty() && current != runId);
    connect(compare, &QAction::triggered, this,
            [this, runId] { emit compareWithCurrentRunRequested(runId); });
    connect(menu->addAction(tr("Control actions…")), &QAction::triggered, this,
            [this, runId] { emit controlActionsRequested(runId); });
    connect(menu->addAction(tr("New scenario from this run…")), &QAction::triggered, this,
            [this, runId] { emit newScenarioFromRunRequested(runId); });
    return menu;
}

void ScenariosPanel::showRunMenu(const QString &runId, const QPoint &globalPos)
{
    if (runId.isEmpty())
        return;
    QMenu *menu = createRunMenu(runId, this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->popup(globalPos);
}

} // namespace openswmmvis::ui
