/**
 * @file      controlactionspanel.cpp
 * @brief     The Control actions tab (screens 21 and 22c, G23): what a run's controls did.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/panels/controlactionspanel.h"

#include "history/controlactionsmodel.h"
#include "ui/panels/changestyle.h"
#include "ui/theme/thememanager.h"
#include "ui/widgets/overlaychrome.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QSignalBlocker>
#include <QStyleOptionComboBox>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QTextBrowser>
#include <QToolButton>
#include <QVBoxLayout>

namespace openswmmvis::ui
{

using history::ControlActionsModel;

namespace
{

constexpr OverlayGlyph kWarning{"M12 4L21 20H3z M12 10v4.5 M12 17.2v.1", nullptr};

/// A filter that reads "Link: All" closed and lists the bare names open.
class FilterCombo : public QComboBox
{
public:
    FilterCombo(const QString &label, const QString &name, const QString &accessibleName,
                QWidget *parent)
        : QComboBox(parent), mLabel(label)
    {
        setObjectName(name);
        setAccessibleName(accessibleName);
        setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        setMinimumContentsLength(int(label.size()) + 10);
    }

protected:
    void initStyleOption(QStyleOptionComboBox *option) const override
    {
        QComboBox::initStyleOption(option);
        option->currentText = QStringLiteral("%1: %2").arg(mLabel, option->currentText);
    }

private:
    QString mLabel;
};

/// The link in the link color, the source as a chip, the value after in bold.
class ControlActionDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter *p, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        const ThemeColors &c = ThemeManager::instance()->colors();
        QStyleOptionViewItem opt = option;
        initStyleOption(&opt, index);
        p->save();
        if (option.state & QStyle::State_Selected)
            p->fillRect(option.rect, c.selectionFill);
        p->setPen(c.border);
        p->drawLine(option.rect.bottomLeft(), option.rect.bottomRight());
        const QRect cell = option.rect.adjusted(8, 0, -4, 0);
        const QFont bold = scaledFont(option.font, 1.0, QFont::Bold);
        switch (index.column()) {
        case ControlActionsModel::Source: {
            const bool api = index.data(ControlActionsModel::ApiRole).toBool();
            const QFont font = chipFont(option.font);
            const QFontMetrics fm(font);
            const int height = fm.height() + 4;
            const QRect chip(cell.left(), cell.center().y() - height / 2 + 1,
                             fm.horizontalAdvance(opt.text) + 16, height);
            p->setRenderHint(QPainter::Antialiasing);
            p->setPen(Qt::NoPen);
            p->setBrush(api ? c.changeInfoChip : c.surfaceSunken);
            p->drawRoundedRect(chip, height / 2.0, height / 2.0);
            p->setPen(api ? c.changeInfoChipText : c.text);
            p->setFont(font);
            p->drawText(chip, Qt::AlignCenter, opt.text);
            break;
        }
        case ControlActionsModel::Change: {
            const QString lead =
                index.data(ControlActionsModel::BeforeRole).toString() + QStringLiteral(" → ");
            p->setPen(c.text);
            p->setFont(option.font);
            p->drawText(cell, Qt::AlignLeft | Qt::AlignVCenter, lead);
            p->setFont(bold);
            p->drawText(cell.adjusted(QFontMetrics(option.font).horizontalAdvance(lead), 0, 0, 0),
                        Qt::AlignLeft | Qt::AlignVCenter,
                        index.data(ControlActionsModel::AfterRole).toString());
            break;
        }
        default:
            p->setPen(index.column() == ControlActionsModel::Link ? c.accentInk : c.text);
            p->setFont(option.font);
            p->drawText(
                cell, Qt::AlignLeft | Qt::AlignVCenter,
                QFontMetrics(option.font).elidedText(opt.text, Qt::ElideRight, cell.width()));
        }
        p->restore();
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

ControlActionsPanel::ControlActionsPanel(ControlActionsModel *model, QWidget *parent)
    : QWidget(parent), mModel(model)
{
    setObjectName(QStringLiteral("controlActionsPanel"));
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto *bar = new QHBoxLayout;
    bar->setContentsMargins(10, 4, 6, 4);
    bar->setSpacing(10);
    bar->addStretch(1);
    mHeading = new QLabel(this);
    mHeading->setObjectName(QStringLiteral("controlActionsRun"));
    mHeading->setTextFormat(Qt::PlainText);
    bar->addWidget(mHeading);
    mExport = linkButton(tr("Export CSV"), QStringLiteral("controlActionsExport"), this);
    mExport->setToolTip(tr("Save the rows shown as comma-separated values"));
    bar->addWidget(mExport);
    root->addLayout(bar);

    // Rules changed during the run: the run no longer matches its revision's rules.
    mBanner = new QFrame(this);
    mBanner->setObjectName(QStringLiteral("controlActionsBanner"));
    auto *banner = new QHBoxLayout(mBanner);
    banner->setContentsMargins(10, 4, 6, 4);
    banner->setSpacing(8);
    mBannerGlyph = new QLabel(mBanner);
    banner->addWidget(mBannerGlyph);
    mBannerTitle = new QLabel(mBanner);
    mBannerTitle->setObjectName(QStringLiteral("controlActionsBannerTitle"));
    banner->addWidget(mBannerTitle);
    mBannerText = new QLabel(mBanner);
    mBannerText->setObjectName(QStringLiteral("controlActionsBannerText"));
    mBannerText->setTextFormat(Qt::PlainText);
    // Many changes are cut off here; Show changes… lists them all.
    mBannerText->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    banner->addWidget(mBannerText, 1);
    mBannerShow =
        linkButton(tr("Show changes…"), QStringLiteral("controlActionsShowChanges"), mBanner);
    mBannerShow->setToolTip(tr("Show each rule before and after its change"));
    banner->addWidget(mBannerShow);
    auto *bannerRow = new QHBoxLayout;
    bannerRow->setContentsMargins(10, 0, 10, 6);
    bannerRow->addWidget(mBanner);
    root->addLayout(bannerRow);

    auto *filters = new QHBoxLayout;
    filters->setContentsMargins(10, 0, 10, 6);
    filters->setSpacing(8);
    mLink = new FilterCombo(tr("Link"), QStringLiteral("controlActionsLink"), tr("Filter by link"),
                            this);
    mSource = new FilterCombo(tr("Source"), QStringLiteral("controlActionsSource"),
                              tr("Filter by source"), this);
    mRule = new FilterCombo(tr("Rule"), QStringLiteral("controlActionsRule"), tr("Filter by rule"),
                            this);
    mSource->addItem(tr("All"), QString());
    mSource->addItem(tr("Rules"), QStringLiteral("rule"));
    mSource->addItem(tr("API"), QStringLiteral("api"));
    for (QComboBox *combo : {mLink, mSource, mRule})
        filters->addWidget(combo);
    mSearch = new QLineEdit(this);
    mSearch->setObjectName(QStringLiteral("controlActionsSearch"));
    mSearch->setPlaceholderText(tr("Search"));
    mSearch->setAccessibleName(tr("Search the control actions"));
    mSearch->setClearButtonEnabled(true);
    mSearch->setMaximumWidth(240);
    filters->addWidget(mSearch, 1);
    filters->addStretch(1);
    mCount = new QLabel(this);
    mCount->setObjectName(QStringLiteral("controlActionsCount"));
    filters->addWidget(mCount);
    mSources = new QLabel(this);
    mSources->setObjectName(QStringLiteral("controlActionsSources"));
    filters->addWidget(mSources);
    root->addLayout(filters);

    mView = new QTableView(this);
    mView->setObjectName(QStringLiteral("controlActionsTable"));
    mView->setAccessibleName(tr("Control actions"));
    mView->setModel(mModel);
    mView->setItemDelegate(new ControlActionDelegate(mView));
    mView->setSelectionBehavior(QAbstractItemView::SelectRows);
    mView->setSelectionMode(QAbstractItemView::SingleSelection);
    mView->setEditTriggers(QAbstractItemView::NoEditTriggers);
    mView->setShowGrid(false);
    mView->setWordWrap(false);
    mView->verticalHeader()->hide();
    // One height for every row: a run can hold a hundred thousand of them.
    mView->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    mView->verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 12);
    mView->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    mView->horizontalHeader()->setStretchLastSection(true);
    mView->horizontalHeader()->setHighlightSections(false);
    const int em = fontMetrics().horizontalAdvance(QLatin1Char('M'));
    const int widths[] = {10, 9, 7, 16, 9};
    for (int column = 0; column < ControlActionsModel::Change; ++column)
        mView->setColumnWidth(column, em * widths[column]);
    root->addWidget(mView, 1);

    mEmpty = new QLabel(this);
    mEmpty->setObjectName(QStringLiteral("controlActionsEmpty"));
    mEmpty->setTextFormat(Qt::PlainText);
    mEmpty->setWordWrap(true);
    mEmpty->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    mEmpty->setContentsMargins(12, 8, 12, 8);
    root->addWidget(mEmpty, 1);

    mNote = new QLabel(this);
    mNote->setObjectName(QStringLiteral("controlActionsNote"));
    mNote->setWordWrap(true);
    mNote->setContentsMargins(10, 4, 10, 4);
    root->addWidget(mNote);

    connect(mModel, &QAbstractItemModel::modelReset, this, &ControlActionsPanel::onReset);
    connect(mModel, &ControlActionsModel::recordChanged, this, &ControlActionsPanel::fillFilters);
    connect(mView, &QTableView::clicked, this, [this](const QModelIndex &i) { pick(i.row()); });
    connect(mView, &QTableView::activated, this, [this](const QModelIndex &i) { pick(i.row()); });
    connect(mLink, &QComboBox::currentIndexChanged, mModel,
            [this] { mModel->setLinkFilter(mLink->currentData().toString()); });
    connect(mSource, &QComboBox::currentIndexChanged, mModel,
            [this] { mModel->setSourceFilter(mSource->currentData().toString()); });
    connect(mRule, &QComboBox::currentIndexChanged, mModel,
            [this] { mModel->setRuleFilter(mRule->currentData().toString()); });
    connect(mSearch, &QLineEdit::textChanged, mModel, &ControlActionsModel::setSearch);
    connect(mBannerShow, &QToolButton::clicked, this, &ControlActionsPanel::showRuleChanges);
    connect(mExport, &QToolButton::clicked, this, &ControlActionsPanel::exportCsv);
    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this,
            &ControlActionsPanel::applyTheme);
    applyTheme();
    fillFilters();
    onReset();
}

void ControlActionsPanel::setMessage(const QString &text)
{
    mMessage = text;
    onReset();
}

void ControlActionsPanel::fillFilters()
{
    const QSignalBlocker blockLink(mLink), blockSource(mSource), blockRule(mRule),
        blockSearch(mSearch);
    const auto fill = [](QComboBox *combo, const QStringList &names) {
        combo->clear();
        combo->addItem(tr("All"), QString());
        for (const QString &name : names)
            combo->addItem(name, name);
    };
    fill(mLink, mModel->links());
    fill(mRule, mModel->rules());
    mSource->setCurrentIndex(0);
    mSearch->clear();
}

void ControlActionsPanel::onReset()
{
    const int total = mModel->totalCount();
    const int rows = mModel->rowCount();
    mHeading->setText(mModel->heading());
    mExport->setEnabled(rows > 0);
    mBanner->setVisible(!mModel->ruleChanges().isEmpty());
    mBannerTitle->setText(mModel->ruleChangesTitle());
    QStringList changes;
    for (const history::RuleChange &c : mModel->ruleChanges())
        changes << mModel->ruleChangeText(c);
    mBannerText->setText(changes.join(QStringLiteral(" · ")));
    for (QWidget *w :
         std::initializer_list<QWidget *>{mLink, mSource, mRule, mSearch, mCount, mSources, mNote})
        w->setVisible(total > 0);
    mCount->setText(mModel->countText());
    mSources->setText(QStringLiteral("· ") + mModel->sourceText());
    mNote->setText(mModel->hasModulated()
                       ? tr("Curve, time-series and PID actions are listed because this model "
                            "records modulated controls. Picking a row selects its link and moves "
                            "the time slider.")
                       : tr("Curve, time-series and PID actions are listed only when the model's "
                            "RECORD_MODULATED_CONTROLS option is on. Picking a row selects its "
                            "link and moves the time slider."));

    QString empty = mMessage;
    if (empty.isEmpty() && total == 0 && !mModel->runId().isEmpty())
        empty = tr("%1 has no control actions: no rule or API call set a link during it, or it was "
                   "made before runs kept them.")
                    .arg(mModel->runLabel());
    else if (empty.isEmpty() && total > 0 && rows == 0)
        empty = tr("No action matches the filters.");
    mEmpty->setText(empty);
    mEmpty->setVisible(rows == 0);
    mView->setVisible(rows > 0);
}

void ControlActionsPanel::pick(int row)
{
    const QModelIndex i = mModel->index(row, ControlActionsModel::Change);
    if (i.isValid())
        emit actionPicked(i.data(ControlActionsModel::LinkRole).toString(),
                          i.data(ControlActionsModel::TimeRole).toDateTime(), i.data().toString());
}

void ControlActionsPanel::showRuleChanges()
{
    auto *dialog = new QDialog(this);
    dialog->setObjectName(QStringLiteral("ruleChangesDialog"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(tr("Rules changed during %1").arg(mModel->runLabel()));
    auto *layout = new QVBoxLayout(dialog);
    auto *text = new QTextBrowser(dialog);
    text->setObjectName(QStringLiteral("ruleChangesText"));
    text->setAccessibleName(tr("Rule changes"));
    QString html;
    const auto rule = [&html](const QString &caption, const QString &body) {
        if (!body.isEmpty())
            html += QStringLiteral("<p>%1</p><pre>%2</pre>")
                        .arg(caption.toHtmlEscaped(), body.trimmed().toHtmlEscaped());
    };
    for (const history::RuleChange &c : mModel->ruleChanges()) {
        html += QStringLiteral("<h4>%1</h4><p><code>%2</code></p>")
                    .arg(mModel->ruleChangeText(c).toHtmlEscaped(), c.call.toHtmlEscaped());
        rule(tr("Before"), c.before);
        rule(c.before.isEmpty() ? tr("Added") : tr("After"), c.after);
    }
    text->setHtml(html);
    layout->addWidget(text);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog->resize(560, 420);
    dialog->open();
}

bool ControlActionsPanel::exportTo(const ControlActionsModel &model, const QString &path,
                                   QString *error)
{
    QFile f(path);
    const QByteArray text = model.toCsv().toUtf8();
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text) &&
        f.write(text) == text.size() && f.flush())
        return true;
    if (error)
        *error = f.errorString();
    return false;
}

void ControlActionsPanel::exportCsv()
{
    const QString name = QStringLiteral("control_actions.csv");
    const QString path = QFileDialog::getSaveFileName(
        this, tr("Export control actions as CSV"),
        mLastDir.isEmpty() ? name : mLastDir + QLatin1Char('/') + name, tr("CSV (*.csv)"));
    if (path.isEmpty())
        return;
    mLastDir = QFileInfo(path).absolutePath();
    QString error;
    if (!exportTo(*mModel, path, &error))
        QMessageBox::warning(
            this, tr("Export control actions"),
            tr("The control actions could not be saved to %1: %2").arg(path, error));
}

void ControlActionsPanel::applyTheme()
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    const QFont caption = scaledFont(font(), 12.0 / 13.0);
    const auto color = [](QWidget *w, const QColor &ink) {
        QPalette p = w->palette();
        p.setColor(QPalette::WindowText, ink);
        p.setColor(QPalette::ButtonText, ink);
        w->setPalette(p);
    };
    for (QLabel *label : {mHeading, mSources, mNote, mEmpty}) {
        label->setFont(caption);
        color(label, c.hintText);
    }
    mCount->setFont(scaledFont(font(), 12.0 / 13.0, QFont::DemiBold));
    for (QToolButton *b : {mExport, mBannerShow}) {
        b->setFont(caption);
        color(b, c.accentInk);
    }
    mBannerTitle->setFont(scaledFont(font(), 1.0, QFont::DemiBold));
    mBannerText->setFont(caption);
    color(mBannerTitle, c.changeModifiedChipText);
    color(mBannerText, c.changeModifiedChipText);
    mBanner->setStyleSheet(QStringLiteral("QFrame#controlActionsBanner { background: %1; border: "
                                          "1px solid %2; border-radius: 6px; }")
                               .arg(c.changeModifiedChip.name(), c.changeModified.name()));
    QPixmap glyph(QSize(16, 16) * devicePixelRatioF());
    glyph.setDevicePixelRatio(devicePixelRatioF());
    glyph.fill(Qt::transparent);
    {
        QPainter p(&glyph);
        p.setRenderHint(QPainter::Antialiasing);
        paintGlyph(p, QRectF(0, 0, 16, 16), kWarning, c.warning, c.warning);
    }
    mBannerGlyph->setPixmap(glyph);
    mView->viewport()->update();
}

} // namespace openswmmvis::ui
