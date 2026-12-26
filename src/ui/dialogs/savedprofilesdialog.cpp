/**
 * @file      savedprofilesdialog.cpp
 * @brief     The Saved profiles manager.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#include "ui/dialogs/savedprofilesdialog.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QVBoxLayout>

namespace openswmmvis::ui
{
using project::SavedProfileEntry;
using project::SavedProfilesModel;
using ProfileSection::ProfileKind;

namespace
{
/** @brief One card per profile: name, kind tag and origin, detail line, saved time. */
class SavedProfileCard : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &) const override
    {
        const int line = option.fontMetrics.height();
        return {320, 2 * line + 22};
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const QPalette &palette = option.palette;
        const bool selected = option.state.testFlag(QStyle::State_Selected);
        const QRectF card = QRectF(option.rect).adjusted(2.5, 2.5, -2.5, -2.5);
        QColor fill = selected ? palette.color(QPalette::Highlight) : palette.color(QPalette::Base);
        if (selected)
            fill.setAlpha(60);
        QColor edge = selected ? palette.color(QPalette::Highlight) : palette.color(QPalette::Mid);
        painter->setPen(QPen(edge, 1.0));
        painter->setBrush(fill);
        painter->drawRoundedRect(card, 6, 6);

        const QFontMetrics metrics = option.fontMetrics;
        const int pad = 10;
        const int line = metrics.height();
        QRect row(int(card.left()) + pad, int(card.top()) + 6, int(card.width()) - 2 * pad, line);

        const QString saved = index.data(SavedProfilesModel::SavedRole).toString();
        QFont small = option.font;
        small.setPointSizeF(small.pointSizeF() * 0.9);
        const QFontMetrics smallMetrics(small);
        const int savedWidth = smallMetrics.horizontalAdvance(saved);
        painter->setFont(small);
        painter->setPen(palette.color(QPalette::PlaceholderText));
        painter->drawText(row, Qt::AlignRight | Qt::AlignVCenter, saved);

        QFont bold = option.font;
        bold.setBold(true);
        painter->setFont(bold);
        painter->setPen(palette.color(QPalette::Text));
        const int nameRoom = row.width() - savedWidth - 150;
        const QString name = QFontMetrics(bold).elidedText(
            index.data(SavedProfilesModel::NameRole).toString(), Qt::ElideRight, qMax(60, nameRoom));
        painter->drawText(row, Qt::AlignLeft | Qt::AlignVCenter, name);
        int x = row.left() + QFontMetrics(bold).horizontalAdvance(name) + 8;

        const bool section = index.data(SavedProfilesModel::KindRole).toInt() == int(ProfileKind::Section);
        const QString tag = index.data(SavedProfilesModel::KindLabelRole).toString();
        const QRectF pill(x, row.top() + 1, smallMetrics.horizontalAdvance(tag) + 12, line - 2);
        painter->setPen(Qt::NoPen);
        painter->setBrush(section ? QColor(0x9C, 0xCB, 0xEE) : QColor(0xE8, 0xC2, 0x7A));
        painter->drawRoundedRect(pill, pill.height() / 2, pill.height() / 2);
        painter->setFont(small);
        painter->setPen(QColor(0x1b, 0x1b, 0x1b));
        painter->drawText(pill, Qt::AlignCenter, tag);
        x = int(pill.right()) + 8;
        if (index.data(SavedProfilesModel::OriginRole).toInt() ==
            int(SavedProfileEntry::Origin::Model)) {
            QFont italic = small;
            italic.setItalic(true);
            painter->setFont(italic);
            painter->setPen(palette.color(QPalette::PlaceholderText));
            painter->drawText(QRect(x, row.top(), row.right() - x - savedWidth - 8, line),
                              Qt::AlignLeft | Qt::AlignVCenter,
                              SavedProfilesModel::tr("from the model"));
        }

        row.translate(0, line + 4);
        painter->setFont(option.font);
        painter->setPen(palette.color(QPalette::PlaceholderText));
        painter->drawText(row, Qt::AlignLeft | Qt::AlignVCenter,
                          metrics.elidedText(index.data(SavedProfilesModel::DetailRole).toString(),
                                             Qt::ElideRight, row.width()));
        painter->restore();
    }
};

QToolButton *filterButton(const QString &name, QWidget *parent)
{
    auto *button = new QToolButton(parent);
    button->setObjectName(name);
    button->setCheckable(true);
    button->setAutoRaise(true);
    button->setToolButtonStyle(Qt::ToolButtonTextOnly);
    return button;
}
} // namespace

SavedProfilesDialog::SavedProfilesDialog(ProfileSectionStore *store,
                                         project::ModelProfilesAccess model,
                                         const QString &projectFile, QWidget *parent)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("savedProfilesDialog"));
    setWindowTitle(tr("Saved profiles"));
    m_model = new SavedProfilesModel(store, std::move(model), this);
    m_filter = new project::SavedProfilesFilter(this);
    m_filter->setSourceModel(m_model);

    auto *root = new QHBoxLayout(this);
    auto *left = new QVBoxLayout;
    root->addLayout(left, 3);

    m_project = new QLabel(this);
    m_project->setObjectName(QStringLiteral("savedProfilesProject"));
    m_project->setTextFormat(Qt::PlainText);
    left->addWidget(m_project);
    setProjectFile(projectFile);

    auto *filters = new QHBoxLayout;
    m_find = new QLineEdit(this);
    m_find->setObjectName(QStringLiteral("savedProfilesFind"));
    m_find->setPlaceholderText(tr("Find"));
    m_find->setClearButtonEnabled(true);
    m_find->setAccessibleName(tr("Find a saved profile by name"));
    filters->addWidget(m_find, 1);
    m_all = filterButton(QStringLiteral("filterAll"), this);
    m_network = filterButton(QStringLiteral("filterNetwork"), this);
    m_section = filterButton(QStringLiteral("filterSection"), this);
    auto *group = new QButtonGroup(this);
    group->setExclusive(true);
    for (auto *button : {m_all, m_network, m_section}) {
        group->addButton(button);
        filters->addWidget(button);
    }
    m_all->setChecked(true);
    left->addLayout(filters);

    m_list = new QListView(this);
    m_list->setObjectName(QStringLiteral("savedProfilesList"));
    m_list->setAccessibleName(tr("Saved profiles"));
    m_list->setModel(m_filter);
    m_list->setItemDelegate(new SavedProfileCard(m_list));
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_list->setUniformItemSizes(true);
    m_list->setSpacing(1);
    left->addWidget(m_list, 1);

    auto *buttons = new QHBoxLayout;
    m_open = new QPushButton(tr("&Open"), this);
    m_open->setObjectName(QStringLiteral("savedProfileOpen"));
    m_open->setDefault(true);
    m_rename = new QPushButton(tr("&Rename…"), this);
    m_rename->setObjectName(QStringLiteral("savedProfileRename"));
    m_duplicate = new QPushButton(tr("D&uplicate"), this);
    m_duplicate->setObjectName(QStringLiteral("savedProfileDuplicate"));
    m_delete = new QPushButton(tr("&Delete…"), this);
    m_delete->setObjectName(QStringLiteral("savedProfileDelete"));
    for (auto *button : {m_open, m_rename, m_duplicate, m_delete}) {
        button->setAutoDefault(false);
        buttons->addWidget(button);
    }
    m_open->setAutoDefault(true);
    buttons->addStretch(1);
    m_count = new QLabel(this);
    m_count->setObjectName(QStringLiteral("savedProfilesCount"));
    buttons->addWidget(m_count);
    left->addLayout(buttons);

    // What a saved profile keeps, and the project's reopen setting.
    auto *right = new QVBoxLayout;
    root->addLayout(right, 2);
    auto *keeps = new QLabel(this);
    keeps->setObjectName(QStringLiteral("savedProfilesKeeps"));
    keeps->setWordWrap(true);
    keeps->setTextFormat(Qt::RichText);
    keeps->setText(
        tr("<b>A saved profile keeps</b><ul style='margin-left:-20px'>"
           "<li>The path: the section line, or the pipes and nodes</li>"
           "<li>What is shown, and each item's color, width and pattern</li>"
           "<li>Its scalars and tracks</li>"
           "<li>The groundwater display</li>"
           "<li>The marker: on or off, and where it stands</li>"
           "<li>The zoom</li></ul>"
           "Not kept: the time step. A reopened profile follows the animation."));
    right->addWidget(keeps);
    auto *opens = new QLabel(tr("<b>When the project opens</b>"), this);
    right->addWidget(opens);
    m_reopen = new QCheckBox(tr("Reopen the profiles that were open when it was saved"), this);
    m_reopen->setObjectName(QStringLiteral("reopenProfiles"));
    m_reopen->setChecked(true);
    right->addWidget(m_reopen);
    auto *model1D = new QLabel(
        tr("Network profiles are also written to the model's [PROFILES] section, by name and "
           "pipes only, so other SWMM tools still list them."),
        this);
    model1D->setWordWrap(true);
    right->addWidget(model1D);
    right->addStretch(1);

    connect(m_find, &QLineEdit::textChanged, this, [this](const QString &text) {
        m_filter->setText(text);
        refreshCounts();
    });
    connect(group, &QButtonGroup::buttonClicked, this, [this](QAbstractButton *button) {
        m_filter->setKind(button == m_network   ? std::optional(ProfileKind::Network)
                          : button == m_section ? std::optional(ProfileKind::Section)
                                                : std::nullopt);
        refreshCounts();
    });
    connect(m_model, &QAbstractItemModel::modelAboutToBeReset, this, [this] {
        if (m_keptName.isEmpty())
            m_keptName = m_list->currentIndex().data(SavedProfilesModel::NameRole).toString();
    });
    connect(m_model, &QAbstractItemModel::modelReset, this, [this] {
        selectName(m_keptName);
        m_keptName.clear();
        refreshCounts();
    });
    connect(m_list->selectionModel(), &QItemSelectionModel::currentChanged, this,
            &SavedProfilesDialog::refreshButtons);
    connect(m_list, &QListView::doubleClicked, this, [this] {
        if (selectedRow() >= 0)
            emit openRequested(m_model->entry(selectedRow()));
    });
    connect(m_open, &QPushButton::clicked, this, [this] {
        if (selectedRow() >= 0)
            emit openRequested(m_model->entry(selectedRow()));
    });
    connect(m_rename, &QPushButton::clicked, this, [this] {
        const int row = selectedRow();
        if (row < 0)
            return;
        bool accepted = false;
        const QString name = QInputDialog::getText(this, tr("Rename profile"), tr("Name:"),
                                                   QLineEdit::Normal, m_model->entry(row).name,
                                                   &accepted);
        if (accepted)
            renameSelected(name);
    });
    connect(m_duplicate, &QPushButton::clicked, this, &SavedProfilesDialog::duplicateSelected);
    connect(m_delete, &QPushButton::clicked, this, [this] {
        const int row = selectedRow();
        if (row < 0)
            return;
        const auto entry = m_model->entry(row);
        const QString where = entry.origin == SavedProfileEntry::Origin::Project ? tr("the project")
                              : entry.origin == SavedProfileEntry::Origin::Model
                                  ? tr("the model")
                                  : tr("the project and the model");
        if (QMessageBox::question(this, tr("Delete profile"),
                                  tr("Delete the saved profile %1 from %2?").arg(entry.name, where)) ==
            QMessageBox::Yes)
            removeSelected();
    });
    connect(m_reopen, &QCheckBox::clicked, this, &SavedProfilesDialog::reopenChanged);

    if (m_filter->rowCount() > 0)
        m_list->setCurrentIndex(m_filter->index(0, 0));
    refreshCounts();
    refreshButtons();
    resize(860, 480);
}

void SavedProfilesDialog::setReopen(bool reopen)
{
    m_reopen->setChecked(reopen);
}

bool SavedProfilesDialog::reopen() const
{
    return m_reopen->isChecked();
}

void SavedProfilesDialog::showKind(std::optional<ProfileKind> kind)
{
    QToolButton *button = !kind                           ? m_all
                          : *kind == ProfileKind::Network ? m_network
                                                          : m_section;
    button->setChecked(true);
    m_filter->setKind(kind);
    refreshCounts();
}

void SavedProfilesDialog::setProjectFile(const QString &projectFile)
{
    m_project->setText(projectFile.isEmpty()
                           ? tr("Kept in the project file once the project is saved")
                           : tr("Kept in the project file: %1").arg(QFileInfo(projectFile).fileName()));
    m_project->setToolTip(projectFile);
}

int SavedProfilesDialog::selectedRow() const
{
    const QModelIndex index = m_list->currentIndex();
    return index.isValid() ? m_filter->mapToSource(index).row() : -1;
}

void SavedProfilesDialog::selectName(const QString &name)
{
    if (name.isEmpty())
        return;
    for (int row = 0; row < m_filter->rowCount(); ++row) {
        const QModelIndex index = m_filter->index(row, 0);
        if (index.data(SavedProfilesModel::NameRole).toString() == name) {
            m_list->setCurrentIndex(index);
            return;
        }
    }
}

void SavedProfilesDialog::refreshCounts()
{
    m_all->setText(tr("All (%1)").arg(m_model->count(std::nullopt)));
    m_network->setText(tr("1D network (%1)").arg(m_model->count(ProfileKind::Network)));
    m_section->setText(tr("2D section (%1)").arg(m_model->count(ProfileKind::Section)));
    m_count->setText(tr("%1 of %2 profiles shown").arg(m_filter->rowCount()).arg(m_model->rowCount()));
    refreshButtons();
}

void SavedProfilesDialog::refreshButtons()
{
    const bool any = selectedRow() >= 0;
    for (auto *button : {m_open, m_rename, m_duplicate, m_delete})
        button->setEnabled(any);
}

void SavedProfilesDialog::report(const QString &title, const QString &error)
{
    if (!error.isEmpty())
        QMessageBox::warning(this, title, error);
}

bool SavedProfilesDialog::renameSelected(const QString &name)
{
    const int row = selectedRow();
    QString error;
    m_keptName = name.trimmed();
    const bool ok = m_model->rename(row, name, &error);
    m_keptName.clear();
    if (!ok)
        report(tr("Rename profile"), error);
    return ok;
}

bool SavedProfilesDialog::duplicateSelected()
{
    QString error, copy;
    if (!m_model->duplicate(selectedRow(), &error, &copy)) {
        report(tr("Duplicate profile"), error);
        return false;
    }
    selectName(copy);
    return true;
}

bool SavedProfilesDialog::removeSelected()
{
    QString error;
    const bool ok = m_model->remove(selectedRow(), &error);
    if (!ok)
        report(tr("Delete profile"), error);
    return ok;
}

} // namespace openswmmvis::ui
