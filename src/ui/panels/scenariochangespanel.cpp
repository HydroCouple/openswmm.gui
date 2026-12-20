/**
 * @file      scenariochangespanel.cpp
 * @brief     The Changes tab: table, row count and exports.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/panels/scenariochangespanel.h"

#include "history/changesetmodel.h"
#include "ui/panels/changestyle.h"
#include "ui/theme/thememanager.h"

#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QToolButton>
#include <QVBoxLayout>

namespace openswmmvis::ui
{

using history::ChangeKind;
using history::ChangeSetModel;

namespace
{

/// The Change column as a chip, the object as a bold link-colored ID, the base value and the
/// units in the secondary color, the selected object's rows in the selection fill.
class ChangeCellDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override
    {
        QStyledItemDelegate::initStyleOption(option, index);
        const ThemeColors &c = ThemeManager::instance()->colors();
        switch (index.column()) {
        case ChangeSetModel::ObjectColumn:
            option->font.setWeight(QFont::DemiBold);
            option->palette.setColor(QPalette::Text, c.accentInk);
            break;
        case ChangeSetModel::BaseColumn:
        case ChangeSetModel::UnitsColumn:
            option->palette.setColor(QPalette::Text, c.hintText);
            break;
        default:
            break;
        }
    }

    void paint(QPainter *p, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        const ThemeColors &c = ThemeManager::instance()->colors();
        const bool selected = index.data(ChangeSetModel::SelectedRole).toBool();
        if (selected)
            p->fillRect(option.rect, c.selectionFill);
        p->save();
        p->setPen(c.border);
        p->drawLine(option.rect.bottomLeft(), option.rect.bottomRight());
        p->restore();
        QStyleOptionViewItem opt = option;
        opt.state &= ~QStyle::State_Selected; // the selection fill stands for it
        opt.state &= ~QStyle::State_HasFocus;
        if (index.column() != ChangeSetModel::ChangeColumn) {
            QStyledItemDelegate::paint(p, opt, index);
            return;
        }
        paintChangeChip(p, option.rect.adjusted(8, 0, 0, 0),
                        ChangeKind(index.data(ChangeSetModel::ChangeKindRole).toInt()),
                        chipFont(option.font));
    }

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QSize s = QStyledItemDelegate::sizeHint(option, index);
        s.setHeight(qMax(s.height(), QFontMetrics(option.font).height() + 12));
        if (index.column() == ChangeSetModel::ChangeColumn)
            s.setWidth(chipWidth(ChangeKind::Modified, chipFont(option.font)) + 16);
        return s;
    }
};

QToolButton *linkButton(const QString &text, const QString &name, QWidget *parent)
{
    auto *b = new QToolButton(parent);
    b->setObjectName(name);
    b->setText(text);
    b->setAutoRaise(true);
    b->setCursor(Qt::PointingHandCursor);
    return b;
}

} // namespace

ScenarioChangesPanel::ScenarioChangesPanel(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("scenarioChangesPanel"));
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto *bar = new QHBoxLayout;
    bar->setContentsMargins(10, 4, 6, 4);
    bar->setSpacing(10);
    bar->addStretch(1);
    mRowCount = new QLabel(this);
    mRowCount->setObjectName(QStringLiteral("changesRowCount"));
    bar->addWidget(mRowCount);
    mExportCsv = linkButton(tr("Export CSV"), QStringLiteral("changesExportCsv"), this);
    mExportCsv->setToolTip(tr("Save the rows shown as comma-separated values"));
    mExportMarkdown =
        linkButton(tr("Export Markdown"), QStringLiteral("changesExportMarkdown"), this);
    mExportMarkdown->setToolTip(tr("Save the rows shown as a Markdown table"));
    bar->addWidget(mExportCsv);
    bar->addWidget(mExportMarkdown);
    root->addLayout(bar);

    mView = new QTableView(this);
    mView->setObjectName(QStringLiteral("changesTable"));
    mView->setAccessibleName(tr("Changes"));
    mView->setItemDelegate(new ChangeCellDelegate(mView));
    mView->setSelectionMode(QAbstractItemView::NoSelection);
    mView->setEditTriggers(QAbstractItemView::NoEditTriggers);
    mView->setShowGrid(false);
    mView->setWordWrap(false);
    mView->verticalHeader()->hide();
    mView->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    mView->horizontalHeader()->setStretchLastSection(true);
    mView->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    root->addWidget(mView, 1);

    connect(mView, &QTableView::clicked, this,
            [this](const QModelIndex &index) { onClicked(index.row()); });
    connect(mView, &QTableView::activated, this,
            [this](const QModelIndex &index) { onClicked(index.row()); });
    connect(mExportCsv, &QToolButton::clicked, this, [this] { exportAs(false); });
    connect(mExportMarkdown, &QToolButton::clicked, this, [this] { exportAs(true); });
    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this,
            &ScenarioChangesPanel::applyTheme);
    applyTheme();
    onRowsChanged();
}

void ScenarioChangesPanel::setModel(ChangeSetModel *model)
{
    if (mModel == model)
        return;
    if (mModel)
        disconnect(mModel, nullptr, this, nullptr);
    mModel = model;
    mView->setModel(model);
    if (model) {
        connect(model, &QAbstractItemModel::modelReset, this, &ScenarioChangesPanel::onRowsChanged);
        connect(model, &ChangeSetModel::filtersChanged, this, &ScenarioChangesPanel::onRowsChanged);
        connect(model, &ChangeSetModel::selectedObjectChanged, this,
                &ScenarioChangesPanel::onSelectedObjectChanged);
        const QFontMetrics fm(font());
        mView->setColumnWidth(ChangeSetModel::ChangeColumn,
                              chipWidth(ChangeKind::Modified, chipFont(font())) + 24);
        mView->setColumnWidth(ChangeSetModel::ObjectColumn,
                              fm.horizontalAdvance(QLatin1Char('M')) * 7);
        mView->setColumnWidth(ChangeSetModel::KindColumn,
                              fm.horizontalAdvance(QLatin1Char('M')) * 8);
        mView->setColumnWidth(ChangeSetModel::FieldColumn,
                              fm.horizontalAdvance(QLatin1Char('M')) * 12);
        mView->setColumnWidth(ChangeSetModel::BaseColumn,
                              fm.horizontalAdvance(QLatin1Char('M')) * 15);
        mView->setColumnWidth(ChangeSetModel::TargetColumn,
                              fm.horizontalAdvance(QLatin1Char('M')) * 15);
    }
    onRowsChanged();
}

void ScenarioChangesPanel::onRowsChanged()
{
    const int rows = mModel ? mModel->rowCount() : 0;
    mRowCount->setText(rows == 1 ? tr("1 row") : tr("%1 rows").arg(rows));
    mExportCsv->setEnabled(rows > 0);
    mExportMarkdown->setEnabled(rows > 0);
}

void ScenarioChangesPanel::onSelectedObjectChanged()
{
    mView->viewport()->update();
    if (!mModel)
        return;
    for (int row = 0; row < mModel->rowCount(); ++row) {
        const QModelIndex index = mModel->index(row, 0);
        if (index.data(ChangeSetModel::SelectedRole).toBool()) {
            mView->scrollTo(index);
            return;
        }
    }
}

void ScenarioChangesPanel::onClicked(int row)
{
    if (!mModel || row < 0 || row >= mModel->rowCount())
        return;
    const QModelIndex index = mModel->index(row, 0);
    const QString kind = index.data(ChangeSetModel::ObjectKindRole).toString();
    const QString id = index.data(ChangeSetModel::ObjectIdRole).toString();
    mModel->setSelectedObject(kind, id);
    emit objectActivated(kind, id);
}

bool ScenarioChangesPanel::exportTo(const ChangeSetModel &model, const QString &path, bool markdown,
                                    QString *error)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        if (error)
            *error = f.errorString();
        return false;
    }
    const QByteArray text = (markdown ? model.toMarkdown() : model.toCsv()).toUtf8();
    if (f.write(text) != text.size()) {
        if (error)
            *error = f.errorString();
        return false;
    }
    return true;
}

void ScenarioChangesPanel::exportAs(bool markdown)
{
    if (!mModel || mModel->rowCount() == 0)
        return;
    const QString name = markdown ? QStringLiteral("changes.md") : QStringLiteral("changes.csv");
    const QString filter = markdown ? tr("Markdown (*.md)") : tr("CSV (*.csv)");
    const QString path = QFileDialog::getSaveFileName(
        this, markdown ? tr("Export changes as Markdown") : tr("Export changes as CSV"),
        mLastDir.isEmpty() ? name : mLastDir + QLatin1Char('/') + name, filter);
    if (path.isEmpty())
        return;
    mLastDir = QFileInfo(path).absolutePath();
    QString error;
    if (!exportTo(*mModel, path, markdown, &error))
        QMessageBox::warning(this, tr("Export changes"),
                             tr("The changes could not be saved to %1: %2").arg(path, error));
}

void ScenarioChangesPanel::applyTheme()
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    const QFont caption = scaledFont(font(), 12.0 / 13.0);
    mRowCount->setFont(caption);
    QPalette hint = mRowCount->palette();
    hint.setColor(QPalette::WindowText, c.hintText);
    mRowCount->setPalette(hint);
    for (QToolButton *b : {mExportCsv, mExportMarkdown}) {
        b->setFont(caption);
        QPalette link = b->palette();
        link.setColor(QPalette::ButtonText, c.accentInk);
        b->setPalette(link);
    }
    mView->viewport()->update();
}

} // namespace openswmmvis::ui
