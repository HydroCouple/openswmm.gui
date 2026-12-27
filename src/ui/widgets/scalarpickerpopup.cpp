/**
 * @file      scalarpickerpopup.cpp
 * @brief     "Plot a scalar along the section" popup (see scalarpickerpopup.h).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/widgets/scalarpickerpopup.h"

#include <QEvent>
#include <QGraphicsDropShadowEffect>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QSortFilterProxyModel>
#include <QStandardItemModel>
#include <QStyledItemDelegate>
#include <QTreeView>
#include <QVBoxLayout>

#include <algorithm>

namespace
{
QColor mix(const QColor &a, const QColor &b, double t)
{
    return QColor::fromRgbF(float(a.redF() + (b.redF() - a.redF()) * t),
                            float(a.greenF() + (b.greenF() - a.greenF()) * t),
                            float(a.blueF() + (b.blueF() - a.blueF()) * t));
}

QString groupName(ScalarPickerPopup::Group group)
{
    switch (group) {
    case ScalarPickerPopup::SurfaceResults:
        return QObject::tr("Surface results");
    case ScalarPickerPopup::Groundwater:
        return QObject::tr("Groundwater");
    case ScalarPickerPopup::Attributes:
        return QObject::tr("Attributes");
    }
    return {};
}

QString groupNote(ScalarPickerPopup::Group group)
{
    switch (group) {
    case ScalarPickerPopup::SurfaceResults:
        return QObject::tr("From the active 2D results");
    case ScalarPickerPopup::Groundwater:
        return QObject::tr("From the 2D aquifer results");
    case ScalarPickerPopup::Attributes:
        return QObject::tr("Mesh and aquifer inputs, constant in time");
    }
    return {};
}

constexpr int kIdRole = Qt::UserRole + 1;   ///< a scalar row's entry id
constexpr int kNoteRole = Qt::UserRole + 2; ///< a group row's note
constexpr int kRowHeight = 24;
constexpr int kGroupHeight = 30;
constexpr int kMostRows = 16; ///< rows shown before the list scrolls

/*! \brief A group row: no parent. */
bool isGroup(const QModelIndex &index)
{
    return index.isValid() && !index.parent().isValid();
}

/*! \brief Searches the scalars' names; a group shows while any of its scalars match. */
class ScalarFilter : public QSortFilterProxyModel
{
public:
    using QSortFilterProxyModel::QSortFilterProxyModel;

protected:
    bool filterAcceptsRow(int row, const QModelIndex &parent) const override
    {
        if (!parent.isValid() && !filterRegularExpression().pattern().isEmpty())
            return false; // recursive filtering brings it back for a matching scalar
        return QSortFilterProxyModel::filterAcceptsRow(row, parent);
    }
};

/*!
 * \brief Draws a group row as its name and a muted note over a rule, and ticks a scalar
 *        row from a click anywhere on it or from Space.
 */
class ScalarRowDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QColor muted, rule;

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const QSize size = QStyledItemDelegate::sizeHint(option, index);
        return {size.width(), std::max(size.height(), isGroup(index) ? kGroupHeight : kRowHeight)};
    }

    void paint(QPainter *p, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        if (!isGroup(index)) {
            QStyledItemDelegate::paint(p, option, index);
            return;
        }
        p->save();
        QFont bold = option.font;
        bold.setWeight(QFont::DemiBold);
        const QRect r = option.rect.adjusted(2, 0, -2, 0);
        p->setFont(bold);
        p->setPen(option.palette.color(QPalette::Text));
        const QString name = index.data(Qt::DisplayRole).toString();
        p->drawText(r, Qt::AlignLeft | Qt::AlignVCenter, name);
        QFont small = option.font;
        small.setPixelSize(11);
        p->setFont(small);
        p->setPen(muted);
        const int gap = QFontMetrics(bold).horizontalAdvance(name) + 10;
        p->drawText(r.adjusted(gap, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter,
                    QFontMetrics(small).elidedText(index.data(kNoteRole).toString(),
                                                   Qt::ElideRight, r.width() - gap));
        p->setPen(QPen(rule, 1.0));
        p->drawLine(option.rect.bottomLeft(), option.rect.bottomRight());
        p->restore();
    }

    bool editorEvent(QEvent *event, QAbstractItemModel *model, const QStyleOptionViewItem &option,
                     const QModelIndex &index) override
    {
        if (isGroup(index))
            return false; // the view expands and collapses it
        const QModelIndex box = index.siblingAtColumn(0);
        const auto toggle = [&] {
            const bool on = box.data(Qt::CheckStateRole).toInt() == Qt::Checked;
            return model->setData(box, on ? Qt::Unchecked : Qt::Checked, Qt::CheckStateRole);
        };
        switch (event->type()) {
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonDblClick:
            return static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton;
        case QEvent::MouseButtonRelease:
            if (static_cast<QMouseEvent *>(event)->button() != Qt::LeftButton ||
                !option.rect.contains(static_cast<QMouseEvent *>(event)->position().toPoint()))
                return false;
            return toggle();
        case QEvent::KeyPress: {
            const int key = static_cast<QKeyEvent *>(event)->key();
            return (key == Qt::Key_Space || key == Qt::Key_Select) && toggle();
        }
        default:
            return false;
        }
    }
};
} // namespace

ScalarPickerPopup::ScalarPickerPopup(QWidget *parent)
    : QFrame(parent, Qt::Popup | Qt::FramelessWindowHint)
{
    setObjectName(QStringLiteral("scalarPickerPopup"));
    setAttribute(Qt::WA_TranslucentBackground);

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(14, 6, 14, 22); // room for the shadow
    m_card = new QFrame(this);
    m_card->setObjectName(QStringLiteral("card"));
    m_card->setFixedWidth(460); // widened to the longest name by fitToContents
    auto *shadow = new QGraphicsDropShadowEffect(m_card);
    shadow->setBlurRadius(24);
    shadow->setOffset(0, 8);
    shadow->setColor(QColor(0, 0, 0, 51));
    m_card->setGraphicsEffect(shadow);
    outer->addWidget(m_card);

    auto *v = new QVBoxLayout(m_card);
    v->setContentsMargins(14, 12, 14, 12);
    v->setSpacing(8);
    auto *head = new QHBoxLayout;
    head->setSpacing(8);
    auto *title = new QLabel(tr("Plot a scalar along the section"), m_card);
    title->setObjectName(QStringLiteral("title"));
    head->addWidget(title);
    m_count = new QLabel(m_card);
    m_count->setObjectName(QStringLiteral("count"));
    head->addWidget(m_count);
    head->addStretch();
    auto *done = new QPushButton(tr("Done"), m_card);
    done->setObjectName(QStringLiteral("done"));
    done->setFixedHeight(24);
    done->setCursor(Qt::PointingHandCursor);
    connect(done, &QPushButton::clicked, this, &QWidget::close);
    head->addWidget(done);
    v->addLayout(head);

    m_search = new QLineEdit(m_card);
    m_search->setObjectName(QStringLiteral("scalarSearch"));
    m_search->setPlaceholderText(tr("Search results and attributes"));
    m_search->setAccessibleName(tr("Search scalars"));
    m_search->setClearButtonEnabled(true);
    m_search->setFixedHeight(26);
    v->addWidget(m_search);

    // The scalars: one list, a checkable row each, under its group; the search filters it.
    m_model = new QStandardItemModel(0, 3, this);
    m_filter = new ScalarFilter(this);
    m_filter->setSourceModel(m_model);
    m_filter->setRecursiveFilteringEnabled(true);
    m_filter->setFilterCaseSensitivity(Qt::CaseInsensitive);
    m_filter->setFilterKeyColumn(0);
    m_view = new QTreeView(m_card);
    m_view->setObjectName(QStringLiteral("scalarList"));
    m_view->setAccessibleName(tr("Scalars"));
    m_view->setModel(m_filter);
    m_view->setItemDelegate(new ScalarRowDelegate(m_view));
    m_view->setHeaderHidden(true);
    m_view->setIndentation(14);
    m_view->setUniformRowHeights(false);
    m_view->setSelectionMode(QAbstractItemView::NoSelection);
    m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_view->setTextElideMode(Qt::ElideMiddle); // only when the screen is narrower than a name
    m_view->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_view->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); // sized to the longest name
    m_view->setMouseTracking(true);
    m_view->header()->setStretchLastSection(false);
    m_view->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_view->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_view->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    v->addWidget(m_view);
    m_empty = new QLabel(m_card);
    m_empty->setObjectName(QStringLiteral("muted"));
    m_empty->setAlignment(Qt::AlignCenter);
    m_empty->setMinimumHeight(48);
    v->addWidget(m_empty);
    connect(m_model, &QStandardItemModel::itemChanged, this, [this](QStandardItem *item) {
        const QString id = item->data(kIdRole).toString();
        if (m_syncing || id.isEmpty())
            return;
        // The host answers with setEntries (it may drop the oldest track).
        emit toggled(id, item->checkState() == Qt::Checked);
    });

    auto *note = new QLabel(tr("Tick up to three scalars. Each gets its own track and axis under "
                               "the section, with the value at the marker. Attributes are drawn "
                               "as one step per cell."),
                            m_card);
    note->setObjectName(QStringLiteral("note"));
    note->setWordWrap(true);
    v->addWidget(note);
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString &text) {
        m_filter->setFilterFixedString(text.trimmed());
        m_view->expandAll();
        fitToContents();
    });
    restyle();
    rebuildList();
}

void ScalarPickerPopup::setEntries(const QVector<Entry> &entries, const QSet<QString> &drawn)
{
    const auto sameScalars = [&] {
        if (entries.size() != m_entries.size())
            return false;
        for (int i = 0; i < entries.size(); ++i)
            if (entries[i].id != m_entries[i].id || entries[i].label != m_entries[i].label ||
                entries[i].units != m_entries[i].units || entries[i].tag != m_entries[i].tag ||
                entries[i].group != m_entries[i].group)
                return false;
        return true;
    };
    const bool same = sameScalars();
    m_entries = entries;
    m_drawn = drawn;
    if (same)
        syncTicks(); // the answer to a tick: the list stays as it is
    else
        rebuildList();
}

void ScalarPickerPopup::syncTicks()
{
    m_count->setText(tr("%n shown", nullptr, int(m_drawn.size())));
    m_syncing = true;
    for (int g = 0; g < m_model->rowCount(); ++g) {
        QStandardItem *group = m_model->item(g);
        for (int r = 0; r < group->rowCount(); ++r) {
            QStandardItem *item = group->child(r);
            const Qt::CheckState state =
                m_drawn.contains(item->data(kIdRole).toString()) ? Qt::Checked : Qt::Unchecked;
            if (item->checkState() != state)
                item->setCheckState(state);
        }
    }
    m_syncing = false;
}

void ScalarPickerPopup::rebuildList()
{
    m_count->setText(tr("%n shown", nullptr, int(m_drawn.size())));
    // Groups the user collapsed stay collapsed.
    QSet<int> collapsed;
    for (int g = 0; g < m_model->rowCount(); ++g)
        if (!m_view->isExpanded(m_filter->mapFromSource(m_model->index(g, 0))))
            collapsed.insert(m_model->item(g)->data(kIdRole + 10).toInt());
    m_syncing = true;
    m_model->removeRows(0, m_model->rowCount());
    for (const Group group : {SurfaceResults, Groundwater, Attributes}) {
        QList<QList<QStandardItem *>> rows;
        for (const Entry &e : m_entries) {
            if (e.group != group)
                continue;
            auto *name = new QStandardItem(e.label);
            name->setFlags(Qt::ItemIsEnabled);
            name->setCheckable(false); // the delegate ticks it from a click anywhere on the row
            name->setData(m_drawn.contains(e.id) ? Qt::Checked : Qt::Unchecked,
                          Qt::CheckStateRole);
            name->setData(e.id, kIdRole);
            name->setToolTip(e.units.isEmpty() ? e.label
                                               : QStringLiteral("%1 (%2)").arg(e.label, e.units));
            name->setAccessibleText(e.label);
            auto *tag = new QStandardItem(e.tag);
            tag->setFlags(Qt::ItemIsEnabled);
            auto *units = new QStandardItem(e.units);
            units->setFlags(Qt::ItemIsEnabled);
            units->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            rows.append({name, tag, units});
        }
        if (rows.isEmpty())
            continue;
        auto *head = new QStandardItem(groupName(group));
        head->setFlags(Qt::ItemIsEnabled);
        head->setData(groupNote(group), kNoteRole);
        head->setData(int(group), kIdRole + 10);
        head->setToolTip(groupNote(group));
        for (const auto &row : rows)
            head->appendRow(row);
        m_model->appendRow({head, new QStandardItem, new QStandardItem});
    }
    m_syncing = false;
    m_view->expandAll();
    for (int g = 0; g < m_model->rowCount(); ++g) {
        const QModelIndex at = m_filter->mapFromSource(m_model->index(g, 0));
        m_view->setFirstColumnSpanned(at.row(), QModelIndex(), true);
        if (collapsed.contains(m_model->item(g)->data(kIdRole + 10).toInt()))
            m_view->collapse(at);
    }
    restyle(); // the muted columns' color
    fitToContents();
}

void ScalarPickerPopup::fitToContents()
{
    // Wide enough for the longest name, its tag and units, up to most of the screen.
    const QFontMetrics fm(m_view->font());
    int name = 0, tag = 0, units = 0;
    for (const Entry &e : m_entries) {
        name = std::max(name, fm.horizontalAdvance(e.label));
        tag = std::max(tag, fm.horizontalAdvance(e.tag));
        units = std::max(units, fm.horizontalAdvance(e.units));
    }
    const int chrome = 14 /*indent*/ + 32 /*box and its gap*/ + 3 * 20 /*cell padding*/ +
                       18 /*scroll bar*/ + 12 /*list frame and padding*/ +
                       2 * 14 /*card margins*/ + 2 * 14 /*shadow margins*/;
    int widest = 1600;
    if (const QScreen *screen = this->screen() ? this->screen() : QGuiApplication::primaryScreen())
        widest = int(screen->availableGeometry().width() * 0.9);
    m_card->setFixedWidth(std::clamp(name + tag + units + chrome, 460, std::max(460, widest)));
    // Tall enough for every visible row, up to kMostRows; the rest scrolls.
    int rows = 0, groups = 0;
    for (int g = 0; g < m_filter->rowCount(); ++g) {
        ++groups;
        const QModelIndex group = m_filter->index(g, 0);
        if (m_view->isExpanded(group))
            rows += m_filter->rowCount(group);
    }
    const bool none = groups == 0;
    m_view->setVisible(!none);
    m_empty->setVisible(none);
    m_empty->setText(m_entries.isEmpty() ? tr("These results offer no scalars.")
                                         : tr("No scalar matches the search."));
    // Every group heading, then scalar rows up to kMostRows rows in all.
    const int scalarRows = std::clamp(kMostRows - groups, 1, std::max(1, rows));
    m_view->setFixedHeight(groups * kGroupHeight + scalarRows * kRowHeight +
                           2 * m_view->frameWidth() + 4 /*padding*/);
    if (isVisible()) {
        if (QLayout *l = m_card->layout())
            l->activate();
        adjustSize();
    }
}

void ScalarPickerPopup::restyle()
{
    if (m_restyling)
        return;
    m_restyling = true;
    // The mock's light look, carried by the palette so the dark theme reads too.
    const QPalette pal = palette();
    const QColor base = pal.color(QPalette::Base), text = pal.color(QPalette::Text);
    const QColor accent = pal.color(QPalette::Highlight);
    const QColor border = mix(text, base, 0.62);  // #9aa0a6 on white
    const QColor control = mix(text, base, 0.70); // #b9b9b4
    const QColor muted = mix(text, base, 0.30);   // #57606a
    const QColor raised = mix(text, base, 0.96);  // #f6f6f4
    const QColor rule = mix(text, base, 0.85);    // #dcdcd8
    const QColor onBg = mix(accent, base, 0.90);  // #e7f0fa
    m_card->setStyleSheet(QStringLiteral(
        "QFrame#card { background: %1; border: 1px solid %2; border-radius: 8px; }"
        "QLabel { color: %3; background: transparent; }"
        "QLabel#title { font-size: 13px; font-weight: 600; }"
        "QLabel#count, QLabel#muted, QLabel#tag { font-size: 11px; color: %4; }"
        "QLabel#groupName { font-weight: 600; }"
        "QWidget#groupHead { border-bottom: 1px solid %7; margin-bottom: 3px; }"
        "QLabel#note { font-size: 11px; color: %4; border-top: 1px solid %7; padding-top: 7px; }"
        "QPushButton#done { padding: 0 10px; border: 1px solid %5; border-radius: 5px;"
        "  background: %6; color: %3; }"
        "QLineEdit#scalarSearch { border: 1px solid %2; border-radius: 5px; padding: 0 8px;"
        "  background: %1; color: %3; }"
        "QTreeView#scalarList { border: 1px solid %7; border-radius: 5px; background: %1;"
        "  color: %3; padding: 2px; }"
        "QTreeView#scalarList::item { border: none; padding: 0 4px; }"
        "QTreeView#scalarList::item:hover { background: %8; }")
                              .arg(base.name(), border.name(), text.name(), muted.name(),
                                   control.name(), raised.name(), rule.name(), onBg.name()));
    if (auto *delegate = static_cast<ScalarRowDelegate *>(m_view->itemDelegate())) {
        delegate->muted = muted;
        delegate->rule = rule;
    }
    // The tag and units columns read muted.
    for (int g = 0; g < m_model->rowCount(); ++g)
        for (int r = 0; r < m_model->item(g)->rowCount(); ++r)
            for (int c = 1; c < 3; ++c)
                if (QStandardItem *item = m_model->item(g)->child(r, c))
                    item->setForeground(muted);
    m_restyling = false;
}

void ScalarPickerPopup::changeEvent(QEvent *event)
{
    QFrame::changeEvent(event);
    if (event->type() == QEvent::PaletteChange && !m_restyling && m_card)
        restyle();
}

void ScalarPickerPopup::popUpBelow(QWidget *anchor)
{
    if (!anchor)
        return;
    adjustSize();
    const QPoint global = anchor->mapToGlobal(QPoint(0, anchor->height() + 4));
    QPoint at = global - QPoint(14, 6); // the card's corner, not the shadow margin's
    if (const QScreen *screen = QGuiApplication::screenAt(global)) {
        const QRect area = screen->availableGeometry();
        at.setX(std::clamp(at.x(), area.left(), std::max(area.left(), area.right() - width())));
        at.setY(std::clamp(at.y(), area.top(), std::max(area.top(), area.bottom() - height())));
    }
    move(at);
    show();
    raise();
}
