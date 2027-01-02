/**
 * @file      mesh2dgroundwaterdialog.cpp
 * @brief     GG1-GG4, GG6 (2026-09-07) — the 2D two-zone groundwater editor.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/mesh2dgroundwaterdialog.h"
#include "ui/hydrothermalstate.h"
#include "ui/processlock.h"

#include "core/unitsystem.h"
#include "results/gwledgermodel.h"
#include "ui/dialogs/mesh2daquifermodel.h"
#include "ui/dialogs/mesh2dgwsourcemodel.h"
#include "ui/dialogs/mesh2dsectionroweditor.h"
#include "ui/dialogs/mesh2dsectionrowmodel.h"
#include "ui/panels/groundwaterpanelwidgets.h"
#include "ui/theme/themehelpers.h"
#include "ui/util/tableclipboard.h"

#include <openswmm/engine/openswmm_gw2d.h>
#include <openswmm/engine/openswmm_heat.h>
#include <openswmm/engine/openswmm_model.h>
#include <openswmm/engine/openswmm_2d.h>
#include <openswmm/engine/openswmm_tables.h>

#include <initializer_list>

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QDoubleValidator>
#include <QEvent>
#include <QFontDatabase>
#include <QFormLayout>
#include <QSignalBlocker>
#include <QUndoStack>
#include <QUndoCommand>
#include <QApplication>
#include <QItemSelectionModel>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemDelegate>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QMetaMethod>
#include <QPlainTextEdit>
#include <QLineEdit>
#include <QScrollArea>
#include <openswmm/engine/openswmm_gw_transport.h>
#include <QPushButton>
#include <QPointer>
#include <QRegularExpression>
#include <QSet>
#include <QSpinBox>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QVector>
#include <QWidget>

#include <algorithm>
#include <cmath>

namespace openswmmvis::ui
{

namespace
{

/*! Combo-box editor for a column whose value IS the combo's row index.
 *  Used for the soil law and the closure, where the model deliberately keeps
 *  index == enum code so a reorder cannot silently remap authored rows. */
class ComboDelegate : public QStyledItemDelegate
{
public:
    /**
     * @brief Own an ordered combo-label catalog for integer-valued model fields.
     * @param[in] items Owned labels moved into the delegate; their zero-based order is stored as
     * item data.
     * @param[in] parent Optional Qt owner of the delegate.
     * @param[in] inherited True prepends a model-default item with data -1 without shifting the
     * ordinary stored ordinals.
     */
    ComboDelegate(QStringList items, QObject *parent, bool inherited = false)
        : QStyledItemDelegate(parent), m_items(std::move(items)), m_inherited(inherited)
    {
    }

    /**
     * @brief Create a combo containing optional inheritance and copied ordinal labels.
     * @param[in] parent Optional Qt parent owning the new editor.
     * @return Newly allocated QComboBox; caller/parent owns it. Unnamed style-option/index
     * inputs are ignored and no engine state is queried.
     */
    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &,
                          const QModelIndex &) const override
    {
        auto *cb = new QComboBox(parent);
        if (m_inherited)
            cb->addItem(tr("(model default)"), -1);
        for (int i = 0; i < m_items.size(); ++i)
            cb->addItem(m_items[i], i);
        return cb;
    }
    /**
     * @brief Select the combo item whose user data matches the cell's edit integer.
     * @param[in,out] editor Borrowed editor; non-QComboBox values are ignored via qobject_cast.
     * @param[in] index Borrowed model cell; its EditRole value is converted with toInt().
     * @details No matching data selects index -1; does not write model state.
     */
    void setEditorData(QWidget *editor, const QModelIndex &index) const override
    {
        if (auto *cb = qobject_cast<QComboBox *>(editor))
            cb->setCurrentIndex(cb->findData(index.data(Qt::EditRole).toInt()));
    }
    /**
     * @brief Write the combo's current stored ordinal into a model cell.
     * @param[in] editor Borrowed editor; non-QComboBox values are ignored.
     * @param[in,out] model Non-null borrowed target model when a combo is supplied.
     * @param[in] index Borrowed destination cell passed unchanged to setData(Qt::EditRole).
     * @details Does not inspect setter success or retain arguments.
     */
    void setModelData(QWidget *editor, QAbstractItemModel *model,
                      const QModelIndex &index) const override
    {
        if (auto *cb = qobject_cast<QComboBox *>(editor))
            model->setData(index, cb->currentData().toInt(), Qt::EditRole);
    }

private:
    QStringList m_items;
    bool m_inherited = false;
};

/// The fixed-width face of numbers, at the size of \p like.
QFont numberFont(const QFont &like)
{
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (like.pointSizeF() > 0)
        font.setPointSizeF(like.pointSizeF());
    else
        font.setPixelSize(like.pixelSize());
    return font;
}

/*! The delegate of every table here: the models' own choices, and numbers in the fixed-width
 *  face. */
class TableDelegate final : public Mesh2DChoiceDelegate
{
public:
    using Mesh2DChoiceDelegate::Mesh2DChoiceDelegate;

protected:
    void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override
    {
        Mesh2DChoiceDelegate::initStyleOption(option, index);
        bool number = false;
        index.data().toString().toDouble(&number);
        if (number) {
            option->font = numberFont(option->font);
            option->fontMetrics = QFontMetrics(option->font);
        }
    }
};

/*! A number field that shows 0.5 rather than 0.500000000; the value keeps its decimals. With a
 *  special value text, an emptied field is the minimum. */
class NumberField final : public QDoubleSpinBox
{
public:
    using QDoubleSpinBox::QDoubleSpinBox;

    QString textFromValue(double value) const override
    {
        QString text = QDoubleSpinBox::textFromValue(value);
        const QString point = locale().decimalPoint();
        if (text.contains(point)) {
            while (text.endsWith(locale().zeroDigit()))
                text.chop(1);
            if (text.endsWith(point))
                text.chop(point.size());
        }
        return text;
    }
    double valueFromText(const QString &text) const override
    {
        return emptied(text) ? minimum() : QDoubleSpinBox::valueFromText(text);
    }
    QValidator::State validate(QString &text, int &pos) const override
    {
        return emptied(text) ? QValidator::Acceptable : QDoubleSpinBox::validate(text, pos);
    }

private:
    bool emptied(const QString &text) const
    {
        return !specialValueText().isEmpty() && text.trimmed().isEmpty();
    }
};

/// Secondary text below a field, a table or a page heading.
QLabel *hintLabel(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setWordWrap(true);
    theme::applyHintRole(label);
    return label;
}

/// The selected rows of \p view, last first, so each can be removed without moving the rest.
QList<int> selectedRows(const QTableView *view)
{
    QList<int> rows;
    for (const QModelIndex &index : view->selectionModel()->selectedRows())
        rows.append(index.row());
    std::sort(rows.begin(), rows.end(), std::greater<int>());
    return rows;
}

/*! The window's look in the theme's tokens: the settings list and the tab strip on the raised
 *  surface, tables as rounded cards with a sunken header, and the footer bar. */
QString windowSheet(const ThemeColors &c)
{
    const auto hex = [](const QColor &color) { return color.name(QColor::HexRgb); };
    return QStringLiteral(
               "QListWidget#gwSettingsPages { background: %1; border: none;"
               " border-right: 1px solid %2; padding: 11px 9px; outline: 0px; }\n"
               "QListWidget#gwSettingsPages::item { color: %4; border-radius: 7px;"
               " padding: 0px 10px; }\n"
               "QListWidget#gwSettingsPages::item:selected { background: %8; color: %9; }\n"
               "QListWidget#gwSettingsPages::item:selected:focus { border: 2px solid %10;"
               " padding: 0px 8px; }\n"
               "QTabWidget::pane { border: none; }\n"
               "QTabBar { background: %1; border-bottom: 1px solid %2; font-weight: 600; }\n"
               "QTabBar::tab { background: transparent; color: %5; border: none;"
               " border-bottom: 2px solid transparent; padding: 0px 4px; margin-right: 18px;"
               " min-height: 32px; }\n"
               "QTabBar::tab:first { margin-left: 18px; }\n"
               "QTabBar::tab:hover:!selected { color: %4; }\n"
               "QTabBar::tab:selected { color: %6; border-bottom: 2px solid %7; }\n"
               "QTableView { background: %1; border: 1px solid %2; border-radius: 8px;"
               " gridline-color: %2; }\n"
               "QTableView::item { padding: 0px 7px; }\n"
               "QTableView QHeaderView { background: transparent; }\n"
               "QTableView QHeaderView::section { background: %3; color: %4; font-weight: 600;"
               " border: none; border-right: 1px solid %2; border-bottom: 1px solid %2;"
               " padding: 0px 10px; min-height: 31px; }\n"
               "QTableView QHeaderView::section:first { border-top-left-radius: 7px; }\n"
               "QTableView QHeaderView::section:last { border-right: none;"
               " border-top-right-radius: 7px; }\n"
               "QWidget#gwFooter { background: %1; border-top: 1px solid %2; }\n"
               "QPushButton { padding-left: 11px; padding-right: 11px; }\n"
               "QWidget#gwFooter QPushButton { min-width: 54px; }\n"
               "QCheckBox { min-height: 18px; }\n"
               // Apply, Cancel, OK at the right on every platform (the GNOME order).
               "QDialogButtonBox { button-layout: 3; }\n")
        .arg(hex(c.surfaceRaised), hex(c.border), hex(c.surfaceSunken), hex(c.text),
             hex(c.hintText), hex(c.accentInk), hex(c.accent), hex(c.selectionFill),
             hex(c.selectionText), hex(c.focusRing));
}

/*! The look of every table here: its card ends with its last row, as long as that fits. */
void styleTable(QTableView *view)
{
    view->setItemDelegate(new TableDelegate(view));
    view->verticalHeader()->hide();
    view->verticalHeader()->setDefaultSectionSize(28);
    view->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    view->setSizeAdjustPolicy(QAbstractScrollArea::AdjustToContents);
    view->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);
    view->setMinimumHeight(34); // the header alone
}

class NodeConnectionUndo final : public QUndoCommand
{
    std::shared_ptr<Mesh2DAquiferNodeModel> draft_;
    SWMM_Engine engine_;
    std::function<bool()> current_;
    std::function<void()> edited_;
    bool first_ = true;
    /**
     * @brief Replay the captured node-bed/bottom draft only while the external context guard
     * passes.
     * @param[in] forward True calls draft commit(engine,false), false calls
     * restoreLoaded(engine).
     * @details Missing/false guard or model/helper error makes the command obsolete and warns;
     * success invokes the optional edited callback. Delegated model concurrency/restoration
     * contracts remain applicable and this wrapper adds no independent transaction or exception
     * handling.
     */
    void install(bool forward)
    {
        QString error;
        if (!current_ || !current_())
            error = QObject::tr("The model or mesh changed after this connection edit.");
        else
            error = forward ? draft_->commit(engine_, false) : draft_->restoreLoaded(engine_);
        if (!error.isEmpty()) {
            setObsolete(true);
            QMessageBox::warning(QApplication::activeWindow(), QObject::tr("LID bottom connection"),
                                 error);
            return;
        }
        if (edited_)
            edited_();
    }

public:
    /**
     * @brief Own an already-applied node-bed/bottom transaction draft for guarded undo/redo.
     * @param[in] draft Non-null shared model containing retained before/after snapshots, moved
     * into the command; independent of editor lifetime.
     * @param[in] engine Borrowed engine pointer used only while current() authorizes replay;
     * never owned.
     * @param[in] current Owned GUI-thread callback required to confirm engine/model identity is
     * still safe before every replay; missing/false refuses.
     * @param[in] edited Optional owned GUI-thread nonthrowing callback after successful replay;
     * must not require a live dialog.
     * @details First redo intentionally skips the already-installed Apply. Command owns
     * callbacks/model, not the engine or external context.
     */
    NodeConnectionUndo(std::shared_ptr<Mesh2DAquiferNodeModel> draft, SWMM_Engine engine,
                       std::function<bool()> current, std::function<void()> edited)
        : draft_(std::move(draft)), engine_(engine), current_(std::move(current)),
          edited_(std::move(edited))
    {
        setText(QObject::tr("Edit node bottom connections"));
    }
    /**
     * @brief Restore the captured loaded state through guarded install(false).
     * @details Expected-state/context failures mark obsolete and warn rather than merging newer
     * unrelated edits.
     */
    void undo() override { install(false); }
    /**
     * @brief Skip the initial push, then replay through guarded install(true).
     * @details Later successful publication retains the original draft baseline for subsequent
     * undo; initial redo writes/notifies nothing.
     */
    void redo() override
    {
        if (first_) {
            first_ = false;
            return;
        }
        install(true);
    }
};

class BoundaryUndo final : public QUndoCommand
{
    std::shared_ptr<Mesh2DAquiferBoundaryModel> draft_;
    SWMM_Engine engine_;
    std::function<bool()> current_;
    std::function<void()> edited_;
    bool first_ = true;
    /**
     * @brief Replay the captured boundary draft only while the external context guard passes.
     * @param[in] forward True calls draft commit(engine,false), false calls
     * restoreLoaded(engine).
     * @details Missing/false guard or model/helper error makes the command obsolete and warns;
     * success invokes the optional edited callback. Delegated model concurrency/restoration
     * contracts remain applicable and this wrapper adds no independent transaction or exception
     * handling.
     */
    void install(bool forward)
    {
        QString error;
        if (!current_ || !current_())
            error = QObject::tr("The model or mesh changed after this boundary edit.");
        else
            error = forward ? draft_->commit(engine_, false) : draft_->restoreLoaded(engine_);
        if (!error.isEmpty()) {
            setObsolete(true);
            QMessageBox::warning(QApplication::activeWindow(),
                                 QObject::tr("Groundwater boundaries"), error);
            return;
        }
        if (edited_)
            edited_();
    }

public:
    /**
     * @brief Own an already-applied boundary transaction draft for guarded undo/redo.
     * @param[in] draft Non-null shared model containing retained before/after snapshots, moved
     * into the command; independent of editor lifetime.
     * @param[in] engine Borrowed engine pointer used only while current() authorizes replay;
     * never owned.
     * @param[in] current Owned GUI-thread callback required to confirm engine/model identity is
     * still safe before every replay; missing/false refuses.
     * @param[in] edited Optional owned GUI-thread nonthrowing callback after successful replay;
     * must not require a live dialog.
     * @details First redo intentionally skips the already-installed Apply. Command owns
     * callbacks/model, not the engine or external context.
     */
    BoundaryUndo(std::shared_ptr<Mesh2DAquiferBoundaryModel> draft, SWMM_Engine engine,
                 std::function<bool()> current, std::function<void()> edited)
        : draft_(std::move(draft)), engine_(engine), current_(std::move(current)),
          edited_(std::move(edited))
    {
        setText(QObject::tr("Edit groundwater boundaries"));
    }
    /**
     * @brief Restore the captured loaded state through guarded install(false).
     * @details Expected-state/context failures mark obsolete and warn rather than merging newer
     * unrelated edits.
     */
    void undo() override { install(false); }
    /**
     * @brief Skip the initial push, then replay through guarded install(true).
     * @details Later successful publication retains the original draft baseline for subsequent
     * undo; initial redo writes/notifies nothing.
     */
    void redo() override
    {
        if (first_) {
            first_ = false;
            return;
        }
        install(true);
    }
};

/**
 * @brief Read a groundwater or prefixed transport option into an owned string.
 * @param[in] e Borrowed engine queried synchronously.
 * @param[in] key Borrowed non-null UTF-8 NUL-terminated key; GW_TRANSPORT: dispatches its suffix
 * to transport getters, other keys to gw2d getters.
 * @return UTF-8 QString from a zero-initialized 128-byte buffer on SWMM_OK, otherwise empty.
 * Does not independently detect successful API truncation or modify authoring state.
 */
QString optionText(SWMM_Engine e, const char *key)
{
    char buf[128] = {0};
    const QString name = QString::fromUtf8(key);
    const int result =
        name.startsWith("GW_TRANSPORT:")
            ? swmm_gw_transport_option_get(e, name.mid(13).toUtf8().constData(), buf, sizeof buf)
            : swmm_gw2d_option_get(e, key, buf, sizeof buf);
    if (result != SWMM_OK)
        return {};
    return QString::fromUtf8(buf);
}

/**
 * @brief Dispatch one native authoring option setter by its optional transport prefix.
 * @param[in,out] e Borrowed engine accepting authoring changes; lifecycle/validation is enforced
 * by the called API.
 * @param[in] key Borrowed non-null UTF-8 NUL-terminated key; GW_TRANSPORT: is removed before
 * transport dispatch.
 * @param[in] value Borrowed native-unit/token value copied to temporary UTF-8 storage for the
 * call.
 * @return True for SWMM_OK, false otherwise; setters can mark options authored and no rollback
 * occurs here.
 */
bool setOption(SWMM_Engine e, const char *key, const QString &value)
{
    const QString name = QString::fromUtf8(key);
    return (name.startsWith("GW_TRANSPORT:")
                ? swmm_gw_transport_option_set(e, name.mid(13).toUtf8().constData(),
                                               value.toUtf8().constData())
                : swmm_gw2d_option_set(e, key, value.toUtf8().constData())) == SWMM_OK;
}

/**
 * @brief Probe lifecycle state without invoking setters or marking options authored.
 * @param[in] engine Borrowed engine, read synchronously; invalid/null handles fail the API
 * query.
 * @return True only for successful BUILDING/OPENED state; false otherwise.
 */
bool canEdit(SWMM_Engine engine)
{
    int state = SWMM_STATE_CREATED;
    return swmm_engine_get_state(engine, &state) == SWMM_OK &&
           (state == SWMM_STATE_BUILDING || state == SWMM_STATE_OPENED);
}

/**
 * @brief Probe whether the engine exposes a recognized porous-heat option value.
 * @param[in] engine Borrowed optional engine; null returns false.
 * @return porousSoilHeatOptionIsSupported() for THERMAL_MODEL getter success and trimmed text
 * from a 64-byte buffer; no authoring setter is called.
 */
bool supportsPorousThermalOptions(SWMM_Engine engine)
{
    if (!engine)
        return false;
    char value[64]{};
    const int result = swmm_gw_transport_option_get(engine, "THERMAL_MODEL", value, sizeof value);
    return porousSoilHeatOptionIsSupported(result == SWMM_OK, QString::fromUtf8(value).trimmed());
}

} // namespace

QStringList Mesh2DGroundwaterDialog::soilModelTokens()
{
    return Mesh2DAquiferModel::soilTokens();
}

QStringList Mesh2DGroundwaterDialog::closureTokens()
{
    return Mesh2DAquiferModel::closureTokens();
}

QStringList Mesh2DGroundwaterDialog::configurationOptionKeys()
{
    QStringList keys = {QStringLiteral("SOIL_CHAR"),
                        QStringLiteral("CLOSURE"),
                        QStringLiteral("M_LAYERS"),
                        QStringLiteral("SIGMA_LAYERS"),
                        QStringLiteral("CAPILLARY_DIFF"),
                        QStringLiteral("C_GW"),
                        QStringLiteral("C_COL"),
                        QStringLiteral("FORCE_CLOSED_FORM"),
                        QStringLiteral("DUNNE"),
                        QStringLiteral("MODE"),
                        QStringLiteral("GW_ET"),
                        QStringLiteral("NODE_ENROLMENT"),
                        QStringLiteral("LINK_SEEPAGE"),
                        QStringLiteral("GW_SOLVER"),
                        QStringLiteral("GW_CLOCK"),
                        QStringLiteral("GW_BASE_STEP"),
                        QStringLiteral("GW_MAX_STEP"),
                        QStringLiteral("GW_CHECK_MARGIN"),
                        QStringLiteral("ZONE_CLOCKS"),
                        QStringLiteral("GW_BUDGET_FRACTION"),
                        QStringLiteral("GW_HEAD_TOLERANCE"),
                        QStringLiteral("GW_BINDS_SURFACE_DT")};
    const QStringList transportKeys = {QStringLiteral("UNSAT_TRANSPORT"),
                                       QStringLiteral("TRANSPORT_POLLUTANTS"),
                                       QStringLiteral("TRANSPORT_MSX"),
                                       QStringLiteral("TRANSPORT_AGE"),
                                       QStringLiteral("TRANSPORT_TEMPERATURE"),
                                       QStringLiteral("DISPERSION"),
                                       QStringLiteral("THERMAL_MODEL"),
                                       QStringLiteral("CONDUCTION"),
                                       QStringLiteral("THERMAL_MIXING"),
                                       QStringLiteral("LATERAL_CONDUCTION"),
                                       QStringLiteral("SOIL_ET_HEAT"),
                                       QStringLiteral("THERMAL_LAYERS"),
                                       QStringLiteral("THERMAL_MAX_STEP"),
                                       QStringLiteral("WATER_THERMAL_CONDUCTIVITY"),
                                       QStringLiteral("AIR_THERMAL_CONDUCTIVITY"),
                                       QStringLiteral("SURFACE_THERMAL_RESISTANCE"),
                                       QStringLiteral("C_DIFF"),
                                       QStringLiteral("SURFACE_THERMAL_BC"),
                                       QStringLiteral("DEEP_THERMAL_BC")};
    for (const auto &key : transportKeys)
        keys << QStringLiteral("GW_TRANSPORT:") + key;
    return keys;
}

void Mesh2DGroundwaterDialog::showPart(Part part)
{
    m_part = part;
    for (int i = 0; i < m_tabs->count(); ++i) {
        QWidget *page = m_tabs->widget(i);
        const Part of = m_settingsPages.contains(page) ? Part::Settings
                        : page == m_statePage          ? Part::State
                                                       : Part::Tables;
        m_tabs->setTabVisible(i, of == part);
    }
    m_pageList->setVisible(part == Part::Settings);
    m_tabs->tabBar()->setVisible(part == Part::Tables);
    setWindowTitle(part == Part::Settings ? tr("Groundwater Model Settings (experimental)")
                   : part == Part::State  ? tr("Groundwater State (experimental)")
                                          : tr("Groundwater Tables (experimental)"));
    // The app remembers a window's size by its object name, and the three differ in size.
    setObjectName(part == Part::Settings ? QStringLiteral("Mesh2DGroundwaterSettings")
                  : part == Part::State  ? QStringLiteral("Mesh2DGroundwaterState")
                                         : QStringLiteral("Mesh2DGroundwaterDialog"));
    resize(part == Part::Settings ? QSize(900, 580)
           : part == Part::State  ? QSize(880, 520)
                                  : QSize(1180, 520));
    if (part == Part::Settings)
        m_modeCombo->setFocus();
    refreshFooter();
}

bool Mesh2DGroundwaterDialog::tablesDirty() const
{
    return m_aquifer->isDirty() || m_nodes->isDirty() || m_boundaries->isDirty() ||
           m_sources->isDirty() ||
           std::any_of(m_rowModels.cbegin(), m_rowModels.cend(),
                       [](const Mesh2DSectionRowModel *model) { return model->isDirty(); });
}

void Mesh2DGroundwaterDialog::refreshFooter()
{
    auto *ok = m_buttons->button(QDialogButtonBox::Ok);
    if (!ok) { // read-only: Close is the only button
        m_buttons->button(QDialogButtonBox::Close)->setDefault(true);
        return;
    }
    const bool apply = m_part == Part::Settings || (m_part == Part::Tables && tablesDirty());
    auto *cancel = m_buttons->button(QDialogButtonBox::Cancel);
    ok->setVisible(apply);
    m_buttons->button(QDialogButtonBox::Apply)->setVisible(apply);
    cancel->setText(apply ? tr("Cancel") : tr("Close"));
    (apply ? ok : cancel)->setDefault(true);
}

void Mesh2DGroundwaterDialog::applyTheme()
{
    setStyleSheet(windowSheet(ThemeManager::instance()->colors()));
    m_banner->setStyleSheet(theme::bannerStyle(theme::Banner::Info) +
                            QStringLiteral(" padding: 10px 18px;"));
}

QFormLayout *Mesh2DGroundwaterDialog::addSettingsPage(const QString &title,
                                                      const QString &subtitle)
{
    auto *content = new QWidget;
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(26, 20, 26, 20);
    layout->setSpacing(13);
    auto *heading = new QLabel(title, content);
    QFont large = heading->font();
    if (large.pointSizeF() > 0)
        large.setPointSizeF(large.pointSizeF() * 1.36);
    large.setWeight(QFont::DemiBold);
    heading->setFont(large);
    auto *head = new QVBoxLayout;
    head->setSpacing(2);
    head->addWidget(heading);
    head->addWidget(hintLabel(subtitle, content));
    layout->addLayout(head);
    auto *form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    form->setFormAlignment(Qt::AlignLeft | Qt::AlignTop);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setRowWrapPolicy(QFormLayout::DontWrapRows);
    form->setHorizontalSpacing(16);
    form->setVerticalSpacing(13);
    layout->addLayout(form);
    layout->addStretch(1);

    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(content);
    m_tabs->addTab(scroll, title);
    m_settingsPages.append(scroll);
    auto *item = new QListWidgetItem(title, m_pageList);
    item->setSizeHint(QSize(0, 30));
    return form;
}

QLabel *Mesh2DGroundwaterDialog::addSetting(QFormLayout *form, const QString &label,
                                            QWidget *field, const QString &unit, QLabel *hint,
                                            QWidget *beside)
{
    QWidget *page = form->parentWidget();
    const bool choice = qobject_cast<QComboBox *>(field);
    field->setFixedSize(choice ? 290 : 120, 28);
    if (!choice)
        field->setFont(numberFont(font()));
    if (auto *spin = qobject_cast<QAbstractSpinBox *>(field)) {
        spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
        if (auto *edit = spin->findChild<QLineEdit *>())
            edit->setTextMargins(3, 0, 0, 0);
    }
    const QString plain = QString(label).remove(QLatin1Char('&'));
    field->setAccessibleName(unit.isEmpty() ? plain : tr("%1 (%2)").arg(plain, unit));
    if (field->accessibleDescription().isEmpty())
        field->setAccessibleDescription(field->toolTip());

    auto *name = new QLabel(label, page);
    name->setBuddy(field);
    name->setFixedSize(210, 28);
    auto *unitLabel = new QLabel(unit, page);
    theme::applyHintRole(unitLabel);
    auto *cell = new QWidget(page);
    auto *column = new QVBoxLayout(cell);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(4);
    auto *line = new QHBoxLayout;
    line->setSpacing(8);
    line->addWidget(field);
    line->addWidget(unitLabel);
    if (beside)
        line->addWidget(beside);
    line->addStretch(1);
    column->addLayout(line);
    if (hint)
        column->addWidget(hint);
    form->addRow(name, cell);
    m_settingLabels.insert(field, {name, unitLabel});
    field->installEventFilter(this);
    return unitLabel;
}

bool Mesh2DGroundwaterDialog::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::EnabledChange)
        for (QWidget *label : m_settingLabels.value(watched))
            label->setEnabled(static_cast<QWidget *>(watched)->isEnabled());
    return QDialog::eventFilter(watched, event);
}

void Mesh2DGroundwaterDialog::addTableActions(QVBoxLayout *page, QTableView *view,
                                              const QList<QPushButton *> &rowActions,
                                              const QString &clipboardTip)
{
    page->setContentsMargins(18, 16, 18, 16);
    page->setSpacing(12);
    auto *bar = new QHBoxLayout;
    bar->setSpacing(8);
    rowActions.first()->setIcon(strokeIcon(gwglyph::kPlus));
    rowActions.first()->setIconSize(kButtonIcon);
    for (auto *button : rowActions) {
        button->setAutoDefault(false);
        bar->addWidget(button);
    }
    auto *show = new QPushButton(tr("Show on Map"), page->parentWidget());
    show->setObjectName(view->objectName() + QStringLiteral("ShowOnMap"));
    show->setAutoDefault(false);
    show->setToolTip(tr("Select the cells, nodes or conduits of the selected rows on the map."));
    show->setVisible(false); // until a host listens, see connectNotify()
    m_showOnMap.append({show, view});
    bar->addWidget(show);
    bar->addStretch(1);
    auto *clipboard = new QLabel(tr("Copy and paste work with Excel"), page->parentWidget());
    clipboard->setObjectName(view->objectName() + QStringLiteral("ClipboardHint"));
    clipboard->setToolTip(clipboardTip);
    clipboard->setMinimumWidth(1); // gives way in a narrow window
    theme::applyHintRole(clipboard);
    m_clipboardHints.append(clipboard);
    bar->addWidget(clipboard);
    page->insertLayout(0, bar);

    styleTable(view);
    page->setStretchFactor(view, 0);
    page->insertStretch(page->indexOf(view) + 1);
    connect(show, &QPushButton::clicked, this, [this, view] { showRowsOnMap(view); });
    connect(view->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            &Mesh2DGroundwaterDialog::refreshShowOnMap);
}

void Mesh2DGroundwaterDialog::refreshShowOnMap()
{
    for (const auto &[button, view] : m_showOnMap)
        button->setEnabled(m_engine && view->selectionModel()->hasSelection());
}

void Mesh2DGroundwaterDialog::connectNotify(const QMetaMethod &signal)
{
    if (signal == QMetaMethod::fromSignal(&Mesh2DGroundwaterDialog::showOnMapRequested))
        for (const auto &entry : m_showOnMap)
            entry.first->setVisible(true);
    QDialog::connectNotify(signal);
}

void Mesh2DGroundwaterDialog::showRowsOnMap(const QTableView *view)
{
    bool everyCell = false;
    QSet<int> cells;
    QSet<QString> tags;
    QStringList nodes, conduits;
    for (const QModelIndex &row : view->selectionModel()->selectedRows()) {
        const auto text = [&row](int column) {
            return row.siblingAtColumn(column).data().toString();
        };
        if (view->model() == m_nodes) {
            nodes << text(Mesh2DAquiferNodeModel::ColNode);
            cells.insert(text(Mesh2DAquiferNodeModel::ColCell).toInt() - 1); // AUTO gives -1
            continue;
        }
        if (view->model() == m_boundaries) {
            cells.insert(text(Mesh2DAquiferBoundaryModel::Cell).toInt() - 1);
            continue;
        }
        if (const auto *rows = qobject_cast<const Mesh2DSectionRowModel *>(view->model());
            rows && rows->section() == Mesh2DSectionRowModel::Section::AquiferLinks) {
            conduits << text(0);
            continue;
        }
        // Scope then target, in the engine's scope order. A source placed by XY shows the cell
        // it lands in.
        const int column = view->model() == m_sources ? int(Mesh2DGwSourceModel::ColScope) : 0;
        const QModelIndex scopeCell = row.siblingAtColumn(column);
        const QVariant scope = scopeCell.data(Qt::EditRole);
        const int code = scope.typeId() == QMetaType::Int
                             ? scope.toInt()
                             : int(scopeCell.data(Mesh2DSectionRowModel::ChoicesRole)
                                       .toStringList()
                                       .indexOf(scope.toString()));
        static const QRegularExpression digits(QStringLiteral("\\d+"));
        if (code == SWMM_GW_SCOPE_GLOBAL)
            everyCell = true;
        else if (code == SWMM_GW_SCOPE_TAG)
            tags.insert(text(column + 1));
        else
            cells.insert(digits.match(text(column + 1)).captured().toInt() - 1);
    }
    int count = 0;
    if (!m_engine || swmm_2d_cell_count(m_engine, &count) != SWMM_OK)
        count = 0;
    QList<int> covered;
    for (int cell = 0; cell < count; ++cell) {
        char tag[1024]{};
        if (everyCell || cells.contains(cell) ||
            (!tags.isEmpty() &&
             swmm_2d_get_triangle_tag(m_engine, cell, tag, sizeof tag) == SWMM_OK &&
             tags.contains(QString::fromUtf8(tag))))
            covered.append(cell);
    }
    emit showOnMapRequested(covered, nodes, conduits);
}

Mesh2DGroundwaterDialog::Mesh2DGroundwaterDialog(SWMM_Engine engine, QWidget *parent,
                                                 Page initialPage, const UnitSystem *units)
    : QDialog(parent), m_engine(engine), m_units(units),
      m_porousThermalOptionsSupported(supportsPorousThermalOptions(engine))
{
    m_clockOptionsSupported = !optionText(engine, "GW_CLOCK").isEmpty();
    m_baseStepAutoSupported = !optionText(engine, "GW_BASE_STEP_EFFECTIVE").isEmpty();
    m_checkMarginSupported = !optionText(engine, "GW_CHECK_MARGIN").isEmpty();
    buildUi(initialPage);
    loadFromEngine();
    if (parent) {
        if (parent->metaObject()->indexOfSignal("engineAboutToClose()") >= 0)
            connect(parent, SIGNAL(engineAboutToClose()), this, SLOT(invalidateContext()));
        connect(parent, &QObject::destroyed, this, &Mesh2DGroundwaterDialog::invalidateContext);
    }
    if (units) {
        connect(units, &UnitSystem::unitsChanged, this,
                &Mesh2DGroundwaterDialog::invalidateContext);
        connect(units, &QObject::destroyed, this, &Mesh2DGroundwaterDialog::invalidateContext);
    }
}
void Mesh2DGroundwaterDialog::invalidateContext()
{
    m_engine = nullptr;
    m_editable = false;
    setEnabled(false);
    QDialog::reject();
}

void Mesh2DGroundwaterDialog::buildUi(Page initialPage)
{
    m_footerTimer = new QTimer(this);
    m_footerTimer->setSingleShot(true);
    connect(m_footerTimer, &QTimer::timeout, this, &Mesh2DGroundwaterDialog::refreshFooter);
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    m_banner = new QLabel(this);
    m_banner->setWordWrap(true);
    m_banner->hide();
    outer->addWidget(m_banner);
    applyTheme(); // before the buttons are made: the sheet sets their order
    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this,
            &Mesh2DGroundwaterDialog::applyTheme);

    auto *body = new QHBoxLayout;
    body->setSpacing(0);
    m_pageList = new QListWidget(this);
    m_pageList->setObjectName("gwSettingsPages");
    m_pageList->setAccessibleName(tr("Settings pages"));
    m_pageList->setFixedWidth(190);
    m_pageList->setSpacing(1);
    m_pageList->setFocusPolicy(Qt::TabFocus); // a click keeps the focus in the page
    m_pageList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    body->addWidget(m_pageList);
    m_tabs = new QTabWidget(this);
    m_tabs->setDocumentMode(true);
    m_tabs->setUsesScrollButtons(true);
    m_tabs->tabBar()->setDrawBase(false);
    m_tabs->tabBar()->setAttribute(Qt::WA_StyledBackground); // the strip spans the window
    QFont semibold = font();
    semibold.setWeight(QFont::DemiBold);
    m_tabs->tabBar()->setFont(semibold);
    buildOptionsPage();
    buildTransportPage();
    m_statePage = buildStatePage();
    m_tabs->addTab(m_statePage, tr("State"));
    using Section = Mesh2DSectionRowModel::Section;
    const QString scopes = tr("Rows apply to all cells (<b>*</b>), every cell with a <b>tag</b>, "
                              "or one <b>cell</b>; the most specific row wins.");
    const struct {
        Section section;
        const char *name;
        QString title, hint;
    } rowPages[] = {
        {Section::GwInitialQuality, "gwInitialQuality", tr("Concentrations"),
         tr("Starting concentration, water age or temperature in the saturated (SAT) or "
            "unsaturated (UNSAT) zone. %1 Assign Groundwater sets per-cell rows from a "
            "selection.")
             .arg(scopes)},
        {Section::AquiferLinks, "gwAquiferLinks", tr("Conduit links"),
         tr("Per-conduit overrides of seepage exchange with the aquifer. KC and DC apply with "
            "LINK_SEEPAGE TWO_WAY; clear Exchange to keep a conduit's seepage a system loss.")},
        {Section::GwSorption, "gwSorption", tr("Sorption and decay"),
         tr("Linear sorption and first-order decay of an aquifer species. Leave the decay blank "
            "to use the pollutant's own decay. %1")
             .arg(scopes)},
        {Section::GwParams, "gwTransportParams", tr("Transport parameters"),
         tr("Porous-media properties in SI units. The running kernel uses grain density for "
            "sorption retardation and the dispersivities and molecular diffusivity for "
            "dispersion; the thermal and vapor columns are kept for the thermal model. %1")
             .arg(scopes)},
    };
    const auto addRowTab = [&](const auto &page) {
        auto *model = new Mesh2DSectionRowModel(page.section, this);
        model->setObjectName(QString::fromLatin1(page.name));
        m_tabs->addTab(addRowPage(model, page.hint), page.title);
    };
    m_tabs->addTab(buildAquiferPage(), tr("Zones"));
    addRowTab(rowPages[0]);
    m_tabs->addTab(buildSourcesPage(), tr("Wells"));
    m_tabs->addTab(buildBoundaryPage(), tr("Edge boundaries"));
    m_nodeBedPage = buildNodeBedPage();
    m_tabs->addTab(m_nodeBedPage, tr("Node beds"));
    for (int i = 1; i < int(std::size(rowPages)); ++i)
        addRowTab(rowPages[i]);
    body->addWidget(m_tabs, 1);
    outer->addLayout(body, 1);

    // The settings list and the (hidden) settings tabs are two views of the current page.
    connect(m_pageList, &QListWidget::currentRowChanged, this, [this](int current) {
        for (int i = 0; i < m_pageList->count(); ++i) {
            QFont face = m_pageList->font();
            face.setWeight(i == current ? QFont::DemiBold : QFont::Normal);
            m_pageList->item(i)->setFont(face);
        }
        if (current >= 0)
            m_tabs->setCurrentWidget(m_settingsPages[current]);
    });
    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int index) {
        if (const int at = int(m_settingsPages.indexOf(m_tabs->widget(index))); at >= 0)
            m_pageList->setCurrentRow(at);
    });
    m_pageList->setCurrentRow(0);

    auto *footer = new QWidget(this);
    footer->setObjectName("gwFooter");
    footer->setAttribute(Qt::WA_StyledBackground);
    auto *footerLayout = new QVBoxLayout(footer);
    footerLayout->setContentsMargins(16, 14, 16, 14);
    m_buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply, footer);
    connect(m_buttons->button(QDialogButtonBox::Ok), &QPushButton::clicked, this, [this] {
        if (applyChanges())
            accept();
    });
    connect(m_buttons, &QDialogButtonBox::rejected, this, [this] {
        // Close with nothing staged: a value still being typed is staged first, not lost.
        if (m_editable && m_part == Part::Tables && !tablesDirty()) {
            if (auto *focus = focusWidget())
                focus->clearFocus();
            if (tablesDirty()) {
                refreshFooter();
                return;
            }
        }
        reject();
    });
    connect(m_buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this,
            &Mesh2DGroundwaterDialog::onApply);
    footerLayout->addWidget(m_buttons);
    outer->addWidget(footer);

    QList<QAbstractItemModel *> tables{m_aquifer, m_nodes, m_boundaries, m_sources, m_sourceTerms};
    for (auto *model : m_rowModels)
        tables.append(model);
    const auto edited = [this] { m_footerTimer->start(); };
    for (auto *model : tables) {
        connect(model, &QAbstractItemModel::dataChanged, this, edited);
        connect(model, &QAbstractItemModel::rowsInserted, this, edited);
        connect(model, &QAbstractItemModel::rowsRemoved, this, edited);
        connect(model, &QAbstractItemModel::modelReset, this, edited);
    }
    showPart(initialPage == Page::Options ? Part::Settings
             : initialPage == Page::State ? Part::State
                                          : Part::Tables); // opens on its first page
    if (initialPage == Page::NodeBeds)
        m_tabs->setCurrentWidget(m_nodeBedPage);
    else if (initialPage == Page::EdgeBoundaries)
        m_tabs->setCurrentWidget(m_boundaryPage);
}

// ---------------------------------------------------------------------------
// GG1 — [2D_AQUIFER_OPTIONS]
// ---------------------------------------------------------------------------

void Mesh2DGroundwaterDialog::buildOptionsPage()
{
    auto *form = addSettingsPage(tr("Soil and flow"),
                                 tr("Used by every zone set to Model default."));
    auto *page = form->parentWidget();
    // A choice shows its name and keeps the INP token as its data.
    const auto choices = [](QComboBox *combo, const QStringList &names,
                            const QStringList &tokens) {
        for (int i = 0; i < tokens.size(); ++i)
            combo->addItem(names.value(i, tokens[i]), tokens[i]);
    };

    m_modeCombo = new PanelComboBox(page, 28);
    m_modeCombo->setObjectName("gwMode");
    choices(m_modeCombo, {tr("One under each mesh cell"), tr("One under each subcatchment")},
            {QStringLiteral("MESH"), QStringLiteral("PER_SUBCATCH")});
    m_modeCombo->setToolTip(tr("Under each mesh cell (MESH), neighboring cells exchange water by "
                               "lateral Darcy flow. Under each subcatchment (PER_SUBCATCH), one "
                               "cell per subcatchment has no lateral flow — the same kernel, as a "
                               "drop-in for the legacy subcatchment aquifer."));
    addSetting(form, tr("Aquifer &cells"), m_modeCombo);

    m_soilCombo = new PanelComboBox(page, 28);
    m_soilCombo->setObjectName("gwSoilLaw");
    choices(m_soilCombo,
            Mesh2DAquiferModel::soilNames(), soilModelTokens());
    m_soilCombo->setToolTip(tr("Default soil characteristic law. Gardner is the only one whose "
                               "quasi-steady recharge is a published closed form; the other three "
                               "reproduce the right equilibrium and sign, but their relaxation "
                               "rate is this engine's modeling choice. Prefer Soil layers where "
                               "the answer matters."));
    addSetting(form, tr("&Soil law"), m_soilCombo);

    m_closureCombo = new PanelComboBox(page, 28);
    m_closureCombo->setObjectName("gwClosure");
    choices(m_closureCombo,
            Mesh2DAquiferModel::closureNames(), closureTokens());
    m_closureCombo->setToolTip(
        tr("Default unsaturated-zone closure. Automatic chooses per cell from αL: "
           "below 1 the column tracks the table closely enough to be dropped "
           "(Enslaved), above 5 the quasi-steady assumption fails and the "
           "cell gets a column of soil layers."));
    addSetting(form, tr("&Unsaturated zone"), m_closureCombo, {},
               hintLabel(tr("Automatic picks a method for each cell from its soil and depth."),
                         page));

    m_layersSpin = new QSpinBox(page);
    m_layersSpin->setObjectName("gwSoilLayers");
    m_layersSpin->setRange(2, 128);
    m_layersSpin->setToolTip(tr("Layers in each σ column. Fixed for the run: the layers stretch "
                                "and compress with the water table instead of being regridded."));
    addSetting(form, tr("Soil &layers"), m_layersSpin, tr("layers"));
    if (!optionText(m_engine, "SIGMA_LAYERS").isEmpty()) {
        m_layerSpacingCombo = new PanelComboBox(page, 28);
        m_layerSpacingCombo->setObjectName("gwLayerSpacing");
        m_layerSpacingCombo->addItem(tr("Equal"), "EQUAL");
        m_layerSpacingCombo->addItem(tr("Thinner near the ground"), "GRADED");
        m_layerSpacingCombo->addItem(tr("Moving with the water"), "MOVING");
        m_layerSpacingCombo->setToolTip(
            tr("How the layers share the column. Moving layers gather where the water content "
               "changes fastest, which gives accurate infiltration with 8 layers. The last two "
               "need Independent or implicit groundwater steps."));
        addSetting(form, tr("Layer spac&ing"), m_layerSpacingCombo);
    }

    m_capillaryCheck = new QCheckBox(tr("Capillary flow in the column"), page);
    m_capillaryCheck->setObjectName("gwCapillaryColumn");
    m_capillaryCheck->setToolTip(tr("On by default. The column solves capillary (Darcy) flow "
                                    "implicitly, so a column at rest stays at rest. Off: the "
                                    "explicit gravity-only column, the default before November "
                                    "2026."));
    form->addRow(m_capillaryCheck);

    m_cgwSpin = new NumberField;
    m_cgwSpin->setRange(0.01, 1.0);
    m_cgwSpin->setDecimals(3);
    m_cgwSpin->setSingleStep(0.05);
    m_cgwSpin->setToolTip(tr("Safety factor on the saturated zone's explicit "
                             "stability step."));

    m_ccolSpin = new NumberField;
    m_ccolSpin->setRange(0.01, 1.0);
    m_ccolSpin->setDecimals(3);
    m_ccolSpin->setSingleStep(0.05);
    m_ccolSpin->setToolTip(tr("Safety factor on the unsaturated column's "
                              "explicit stability step."));

    m_dunneCheck = new QCheckBox(tr("Return saturation excess to the surface"), page);
    m_dunneCheck->setObjectName("gwDunne");
    m_dunneCheck->setToolTip(tr("On by default, and it is not an option in the usual sense: with "
                                "it off, water that reaches a saturated table has nowhere to go "
                                "and leaves the continuity balance. Turn it off only to compare "
                                "against a model that also loses it."));
    form->addRow(m_dunneCheck);

    m_forceCfCheck = new QCheckBox(
        tr("Keep the closed form even where Automatic would use soil layers"), page);
    m_forceCfCheck->setObjectName("gwForceClosedForm");
    m_forceCfCheck->setToolTip(
        tr("For like-for-like comparisons against a closed-form run. It does "
           "not make the closed form valid at large αL — it makes it "
           "reachable."));
    form->addRow(m_forceCfCheck);

    m_gwEtCombo = new PanelComboBox(page, 28);
    m_gwEtCombo->setObjectName("gwDetailedEt");
    m_gwEtCombo->addItem(tr("Automatic"), "AUTO");
    m_gwEtCombo->addItem(tr("None"), "NONE");
    m_gwEtCombo->addItem(tr("Capillary rise"), "CAPILLARY_RISE");
    m_gwEtCombo->addItem(tr("Boundary ET"), "BOUNDARY_ET");
    m_gwEtCombo->addItem(tr("Both"), "BOTH");
    m_gwEtCombo->setToolTip(tr("Whether the subsurface meets evaporative demand at the top of "
                               "the unsaturated column: BOUNDARY_ET and BOTH take it with a "
                               "smooth Feddes stress rather than an on/off gate; NONE and "
                               "CAPILLARY_RISE do not. Capillary rise is part of the recharge "
                               "law: every closure's water-table face runs both ways under "
                               "every choice (engine 2026-11-29), so CAPILLARY_RISE is accepted "
                               "and means NONE."));
    auto *etStatus = hintLabel(QString(), page);
    etStatus->setObjectName("gwDetailedEtStatus");
    addSetting(form, tr("&Evaporation from the soil"), m_gwEtCombo, {}, etStatus);
    auto refreshEt = [this, etStatus, tip = m_gwEtCombo->toolTip()] {
        char configured[64]{}, enabled[64]{};
        if (m_engine) {
            swmm_gw2d_option_get(m_engine, "CONFIGURED", configured, sizeof configured);
            swmm_options_get_ext(m_engine, "GROUNDWATER", enabled, sizeof enabled);
        }
        const auto state = groundwaterEtState(m_gwEtCombo->currentData().toString(),
                                              m_modeCombo->currentData().toString(),
                                              QString::fromUtf8(enabled) != "NO",
                                              QString::fromUtf8(configured) == "YES");
        etStatus->setText(state.reason); // in sight when the choice has no effect, else in the tip
        etStatus->setVisible(!state.active);
        m_gwEtCombo->setToolTip(tip + "\n\n" + state.reason);
    };
    connect(m_gwEtCombo, &QComboBox::currentIndexChanged, this, refreshEt);
    connect(m_modeCombo, &QComboBox::currentIndexChanged, this, refreshEt);
    refreshEt();

    auto *pipesForm = addSettingsPage(tr("Pipes and nodes"),
                                      tr("How the 1D network trades water with the aquifer."));
    auto *pipes = pipesForm->parentWidget();
    m_linkSeepageCombo = new PanelComboBox(pipes, 28);
    m_linkSeepageCombo->setObjectName("gwLinkSeepage");
    m_linkSeepageCombo->addItem(tr("Automatic"), "DEFAULT");
    m_linkSeepageCombo->addItem(tr("None"), "NONE");
    m_linkSeepageCombo->addItem(tr("One-way"), "ONE_WAY");
    m_linkSeepageCombo->addItem(tr("Two-way"), "TWO_WAY");
    m_linkSeepageCombo->setToolTip(tr("One-way sends conduit seepage to the aquifer. Two-way also "
                                      "lets groundwater enter a conduit below the water table."));
    addSetting(pipesForm, tr("Conduit see&page"), m_linkSeepageCombo, {},
               hintLabel(tr("Automatic is two-way where the mesh has an active aquifer. One-way "
                            "sends conduit seepage to the aquifer. Two-way also lets groundwater "
                            "enter a conduit below the water table."),
                         pipes));
    m_enrolmentCombo = new PanelComboBox(pipes, 28);
    m_enrolmentCombo->setObjectName("gwNodeEnrolment");
    m_enrolmentCombo->addItem(tr("Automatic"), "AUTO");
    m_enrolmentCombo->addItem(tr("Node beds only"), "ROWS");
    m_enrolmentCombo->setToolTip(
        tr("Automatic connects every node inside the mesh (outfalls excepted) to the aquifer under "
           "it; a node bed overrides or opts a node out. Node beds only connects the nodes that "
           "have a bed."));
    addSetting(pipesForm, tr("Nodes conn&ected"), m_enrolmentCombo, {},
               hintLabel(tr("Automatic connects every node inside the mesh except outfalls."),
                         pipes));

    auto *clockForm =
        addSettingsPage(tr("Time stepping"), tr("How often the aquifer is solved."));
    auto *clock = clockForm->parentWidget();
    m_clockCombo = new PanelComboBox(clock, 28);
    m_clockCombo->setObjectName("gwClock");
    m_clockCombo->addItem(tr("Shared with surface"), "SHARED");
    m_clockCombo->addItem(tr("Independent (experimental)"), "INDEPENDENT");
    if (!optionText(m_engine, "GW_SOLVER").isEmpty()) // GW_SOLVER, not a value of GW_CLOCK
        m_clockCombo->addItem(tr("One implicit step (experimental)"), "IMPLICIT");
    m_clockCombo->setToolTip(tr("Shared is the default. Independent updates aquifer cells on their "
                                "own time steps and requires first-order CPU integration."));
    m_clockStatus = hintLabel(QString(), clock);
    m_clockStatus->setObjectName("gwClockStatus");
    addSetting(clockForm, tr("&Groundwater step"), m_clockCombo, {}, m_clockStatus);
    const struct {
        const char *key;
        QString label, unit, help;
        double maximum, initial;
    } clockFields[] = {
        {"GW_BASE_STEP", tr("&Base check interval"), tr("s"),
         tr("Base check interval, in seconds. Automatic uses 1 s, and 0.125 s for the cells that "
            "exchange with 1D nodes. Physical stability can require shorter steps."),
         1e9, 1.},
        {"GW_MAX_STEP", tr("Lo&ngest groundwater step"), tr("s"),
         tr("Maximum elapsed groundwater step, in seconds. It may be shorter than the base "
            "interval; a fine maximum also refines producer checks."),
         1e9, 3600.},
        {"GW_CHECK_MARGIN", tr("Chec&k margin"), tr("s"),
         tr("How long a cell may wait for a groundwater check after its accuracy limit asks for "
            "one, in seconds. A smaller margin lets cells take longer steps, which is usually "
            "faster. Automatic uses the surface Max time step, and larger values count as it."),
         1e9, 5.},
        {"GW_BUDGET_FRACTION", tr("Storage &used per step"), tr("of what is available"),
         tr("Fraction of available storage or head room used before requesting an update. "
            "Must be greater than zero and at most one."),
         1., .5},
        {"GW_HEAD_TOLERANCE", tr("&Head change per step"), tr("relative"),
         tr("Scheduling budget for relative head change, with a 0.01 m head floor. "
            "This is not a global error guarantee. Must be greater than zero and less than one."),
         .999999999, .05},
    };
    for (const auto &field : clockFields) {
        const QString key = QString::fromLatin1(field.key);
        const bool margin = key == QLatin1String("GW_CHECK_MARGIN");
        if (margin && !m_checkMarginSupported)
            continue;
        auto *spin = new NumberField(clock);
        spin->setObjectName(QStringLiteral("gwClock_") + key);
        spin->setDecimals(9);
        spin->setRange(1e-9, field.maximum);
        spin->setValue(field.initial);
        spin->setToolTip(field.help);
        m_clockNumbers.insert(key, spin);
        if (!margin && key != QLatin1String("GW_BASE_STEP")) {
            addSetting(clockForm, field.label, spin, field.unit);
            continue;
        }
        // AUTO lets the engine choose. Base interval: 0.125 s for cells with exchanging node
        // beds, else 1 s. Check margin: the surface MAX_TIMESTEP.
        auto *box = new QCheckBox(margin ? tr("Auto&matic") : tr("&Automatic"), clock);
        box->setObjectName(spin->objectName() + QStringLiteral("_auto"));
        box->setToolTip(margin ? tr("Use the surface Max time step as the margin.")
                               : tr("Let the engine choose the base interval: 0.125 s for "
                                    "the cells that exchange with 1D nodes, 1 s elsewhere."));
        box->setAccessibleDescription(box->toolTip());
        box->setVisible(margin || m_baseStepAutoSupported);
        m_clockAuto.insert(key, box);
        m_clockManual.insert(key, field.initial);
        addSetting(clockForm, field.label, spin, field.unit, nullptr, box);
        connect(box, &QCheckBox::toggled, this, [this, spin, key](bool automatic) {
            if (automatic) {
                if (spin->value() > spin->minimum())
                    m_clockManual[key] = spin->value();
                spin->setSpecialValueText(tr("Automatic"));
                spin->setValue(spin->minimum());
            } else {
                spin->setSpecialValueText(QString());
                spin->setValue(m_clockManual.value(key));
            }
            refreshClockGates();
        });
    }
    if (!optionText(m_engine, "ZONE_CLOCKS").isEmpty()) {
        m_splitZonesCheck =
            new QCheckBox(tr("Update the soil column and the saturated &zone separately"), clock);
        m_splitZonesCheck->setObjectName("gwSplitZones");
        m_splitZonesCheck->setToolTip(
            tr("Applies to independent stepping with the layered soil column. Each cell's column and "
               "its saturated zone take steps of their own. Faster for fine cells in permeable "
               "soil; other models can run slightly slower. Cells with a node bed always update "
               "both together."));
        m_splitZonesCheck->setAccessibleDescription(m_splitZonesCheck->toolTip());
        clockForm->addRow(m_splitZonesCheck);
    }
    m_bindsSurfaceCheck =
        new QCheckBox(tr("Also let groundwater limit the surface step"), clock);
    m_bindsSurfaceCheck->setObjectName("gwBindsSurfaceDt");
    m_bindsSurfaceCheck->setToolTip(tr("Applies to independent stepping. Off keeps a stiff "
                                       "groundwater column from shortening the surface base step. "
                                       "Shared stepping always includes the groundwater limit."));
    clockForm->addRow(m_bindsSurfaceCheck);
    addSetting(clockForm, tr("Safety factor, &saturated soil"), m_cgwSpin);
    addSetting(clockForm, tr("Safety factor, soil &column"), m_ccolSpin);
    connect(m_clockCombo, &QComboBox::currentIndexChanged, this, [this] {
        // The engine's longest step is 300 s for the implicit step and 3600 s for the clocks.
        const bool implicit = m_clockCombo->currentData() == QStringLiteral("IMPLICIT");
        if (auto *longest = m_clockNumbers.value("GW_MAX_STEP");
            longest->value() == (implicit ? 3600. : 300.))
            longest->setValue(implicit ? 300. : 3600.);
        refreshClockGates();
    });
    refreshClockGates();
}

bool Mesh2DGroundwaterDialog::clockAutomatic(const QString &key) const
{
    const auto *box = m_clockAuto.value(key);
    return box && box->isChecked();
}

void Mesh2DGroundwaterDialog::refreshClockGates()
{
    const bool independent = m_clockCombo->currentData() == QStringLiteral("INDEPENDENT");
    const bool implicit = m_clockCombo->currentData() == QStringLiteral("IMPLICIT");
    m_clockCombo->setEnabled(m_editable && m_clockOptionsSupported);
    for (auto it = m_clockNumbers.cbegin(); it != m_clockNumbers.cend(); ++it)
        it.value()->setEnabled(
            m_editable && m_clockOptionsSupported &&
            (independent || (implicit && it.key() == QLatin1String("GW_MAX_STEP"))) &&
            !clockAutomatic(it.key()));
    for (auto it = m_clockAuto.cbegin(); it != m_clockAuto.cend(); ++it)
        it.value()->setEnabled(
            m_editable && m_clockOptionsSupported && independent &&
            (m_baseStepAutoSupported || it.key() != QLatin1String("GW_BASE_STEP")));
    m_bindsSurfaceCheck->setEnabled(m_editable && m_clockOptionsSupported && independent);
    if (m_splitZonesCheck)
        m_splitZonesCheck->setEnabled(m_editable && independent);
    m_clockStatus->setText(
        !m_clockOptionsSupported
            ? tr("This engine does not provide independent groundwater stepping.")
        : implicit
            ? tr("All cells take one step together, with the flow between them solved implicitly. "
                 "Set Layer spacing to Moving with the water for layered soil. Aquifer boundaries, "
                 "sources, water quality and heat are not supported yet.")
        : independent
            ? tr("Experimental independent stepping requires first-order CPU integration. "
                 "The automatic base interval is 1 s, and 0.125 s for the cells that "
                 "exchange with 1D nodes.")
            : tr("Groundwater follows the surface clock. Shared stepping always includes "
                 "the groundwater stability limit in the surface step."));
    m_clockStatus->setAccessibleDescription(m_clockStatus->text());
}

// ---------------------------------------------------------------------------
// GG2 — [2D_AQUIFER]
// ---------------------------------------------------------------------------

QWidget *Mesh2DGroundwaterDialog::buildAquiferPage()
{
    auto *page = new QWidget(this);
    auto *v = new QVBoxLayout(page);

    m_aquifer = new Mesh2DAquiferModel(this);
    m_aquiferView = new QTableView(page);
    m_aquiferView->setObjectName("gwZonesTable");
    m_aquiferView->setModel(m_aquifer);
    m_aquiferView->setAccessibleName(tr("Aquifer properties and initial conditions"));
    m_aquiferView->setAccessibleDescription(
        tr("Select a row with the arrow keys. Press F2 to edit the current cell."));
    m_aquiferView->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_aquiferView->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_aquiferView->horizontalHeader()->setStretchLastSection(true);
    // The starting water table reads with the other numbers, before the choices.
    m_aquiferView->horizontalHeader()->moveSection(Mesh2DAquiferModel::ColHg0,
                                                   Mesh2DAquiferModel::ColSoil);
    m_aquiferView->setItemDelegateForColumn(
        Mesh2DAquiferModel::ColScope,
        new ComboDelegate({tr("All cells"), tr("Tag"), tr("Cell")}, this));
    m_aquiferView->setItemDelegateForColumn(Mesh2DAquiferModel::ColSoil,
                                            new ComboDelegate(Mesh2DAquiferModel::soilNames(), this, true));
    m_aquiferView->setItemDelegateForColumn(Mesh2DAquiferModel::ColClosure,
                                            new ComboDelegate(Mesh2DAquiferModel::closureNames(), this, true));
    openswmmvis::ui::TableClipboardOptions aquiferClip;
    aquiferClip.appendRow = [this] { return m_aquifer->appendRow() >= 0; };
    openswmmvis::ui::TableClipboard::install(m_aquiferView, aquiferClip);
    v->addWidget(m_aquiferView, 1);

    m_addRowBtn = new QPushButton(tr("Add Row"), page);
    m_delRowBtn = new QPushButton(tr("Remove Rows"), page);
    connect(m_addRowBtn, &QPushButton::clicked, this, &Mesh2DGroundwaterDialog::onAddAquiferRow);
    connect(m_delRowBtn, &QPushButton::clicked, this, &Mesh2DGroundwaterDialog::onRemoveAquiferRow);
    addTableActions(v, m_aquiferView, {m_addRowBtn, m_delRowBtn});
    v->addWidget(hintLabel(tr("Rows resolve least-specific first: <b>*</b> then <b>Tag</b> then "
                              "<b>Cell</b>, and within one scope the lower row wins. Leave the "
                              "soil law and the unsaturated zone blank to follow Groundwater Model "
                              "Settings."),
                           page));

    return page;
}

// ---------------------------------------------------------------------------
// GG3 — [2D_AQUIFER_NODE]
// ---------------------------------------------------------------------------

QWidget *Mesh2DGroundwaterDialog::buildNodeBedPage()
{
    auto *page = new QWidget(this);
    auto *v = new QVBoxLayout(page);

    m_nodes = new Mesh2DAquiferNodeModel(this);
    m_nodeView = new QTableView(page);
    m_nodeView->setObjectName("gwNodeBedsTable");
    m_nodeView->setModel(m_nodes);
    m_nodeView->setItemDelegateForColumn(
        Mesh2DAquiferNodeModel::ColBottom,
        new ComboDelegate(Mesh2DAquiferNodeModel::bottomLabels(), m_nodeView));
    m_nodeView->setAccessibleName(tr("Groundwater node beds"));
    m_nodeView->setAccessibleDescription(tr(
        "Select a row with the arrow keys. Press F2 to edit the current cell. Press Space to toggle aquifer exchange."));
    m_nodeView->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_nodeView->horizontalHeader()->setStretchLastSection(true);
    m_nodeView->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_nodeView->horizontalHeader()->moveSection(Mesh2DAquiferNodeModel::ColExchange, 2);
    openswmmvis::ui::TableClipboardOptions bedClip;
    bedClip.appendRow = [this] { return m_nodes->appendRow(tr("<node>"), 0) >= 0; };
    openswmmvis::ui::TableClipboard::install(m_nodeView, bedClip);
    v->addWidget(m_nodeView, 1);

    m_addBedBtn = new QPushButton(tr("Add Row"), page);
    m_delBedBtn = new QPushButton(tr("Remove Rows"), page);
    connect(m_addBedBtn, &QPushButton::clicked, this, &Mesh2DGroundwaterDialog::onAddNodeBed);
    connect(m_delBedBtn, &QPushButton::clicked, this, &Mesh2DGroundwaterDialog::onRemoveNodeBed);
    addTableActions(v, m_nodeView, {m_addBedBtn, m_delBedBtn});
    v->addWidget(hintLabel(tr("Each row lets one 1D node exchange with the aquifer under one "
                              "mesh cell — infiltration into a leaky pipe, or exfiltration out "
                              "of a surcharged one. A node may have at most one bed."),
                           page));

    auto *form = new QFormLayout;
    m_bottomNode = new QComboBox(page);
    m_bottomNode->setObjectName("lidBottomNode");
    m_bottomNode->setAccessibleName(tr("Storage LID node"));
    m_bottomDestination = new QComboBox(page);
    m_bottomDestination->setObjectName("lidBottomDestination");
    m_bottomDestination->setAccessibleName(tr("Bottom destination"));
    m_bottomDestination->addItems(Mesh2DAquiferNodeModel::bottomLabels());
    m_useFootprint = new QPushButton(tr("Use current LID footprint"), page);
    m_useFootprint->setObjectName("lidUseFootprint");
    m_useFootprint->setAutoDefault(false);
    form->addRow(tr("Storage LID &node"), m_bottomNode);
    form->addRow(tr("Bottom &destination"), m_bottomDestination);
    form->addRow(QString{}, m_useFootprint);
    v->addLayout(form);
    m_bottomSummary = new QLabel(page);
    m_bottomSummary->setObjectName("lidBottomPreview");
    m_bottomSummary->setWordWrap(true);
    v->addWidget(m_bottomSummary);
    connect(m_bottomNode, qOverload<int>(&QComboBox::currentIndexChanged), this,
            &Mesh2DGroundwaterDialog::updateBottomConnection);
    connect(m_bottomDestination, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int mode) {
                m_nodes->setBottomDestination(m_bottomNode->currentText(), mode);
                updateBottomConnection();
            });
    connect(m_useFootprint, &QPushButton::clicked, this, [this] {
        const auto error = m_nodes->useLidFootprint(m_bottomNode->currentText());
        updateBottomConnection();
        if (!error.isEmpty())
            m_bottomSummary->setText(error);
    });
    connect(m_nodeView->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
            [this](const QModelIndex &index) {
                const QString name =
                    m_nodes->data(m_nodes->index(index.row(), 0), Qt::DisplayRole).toString();
                const int at = m_bottomNode->findText(name);
                if (at >= 0)
                    m_bottomNode->setCurrentIndex(at);
            });
    connect(m_nodes, &QAbstractItemModel::dataChanged, this, [this] { updateBottomConnection(); });

    return page;
}

// ---------------------------------------------------------------------------
// GG4 + GG6 — live state and diagnostics
// ---------------------------------------------------------------------------

QWidget *Mesh2DGroundwaterDialog::buildStatePage()
{
    auto *page = new QWidget(this);
    auto *v = new QVBoxLayout(page);
    v->setContentsMargins(18, 16, 18, 16);
    v->setSpacing(12);

    auto *hint = new QLabel(tr("Read-only. Everything here is in SI (meters, seconds, m³), which "
                               "is what the kernel holds — it is not converted, so a number "
                               "quoted from here means the same thing on any project."),
                            page);
    hint->setWordWrap(true);
    v->addWidget(hint);

    m_stateText = new QPlainTextEdit(page);
    m_stateText->setReadOnly(true);
    m_stateText->setAccessibleName(tr("Groundwater state and water balance"));
    m_stateText->setLineWrapMode(QPlainTextEdit::NoWrap);
    QFont mono = m_stateText->font();
    mono.setStyleHint(QFont::Monospace);
    mono.setFamily(QStringLiteral("Monospace"));
    m_stateText->setFont(mono);
    v->addWidget(m_stateText, 1);

    auto *row = new QHBoxLayout;
    m_refreshBtn = new QPushButton(tr("Refresh"), page);
    m_refreshBtn->setAutoDefault(false);
    connect(m_refreshBtn, &QPushButton::clicked, this, &Mesh2DGroundwaterDialog::refreshState);
    row->addStretch(1);
    row->addWidget(m_refreshBtn);
    v->addLayout(row);

    // V4: the saved run's ledgers — still here after the run and after a
    // reopen, unlike the live text above; the comparison plot reads the
    // same model (results::GwLedgerModel).
    auto *saved = new QGroupBox(tr("Saved run ledgers (2D results file)"), page);
    auto *sv = new QVBoxLayout(saved);
    m_ledgerStatus = new QLabel(saved);
    m_ledgerStatus->setWordWrap(true);
    sv->addWidget(m_ledgerStatus);
    m_ledger = new results::GwLedgerModel(this);
    m_ledgerView = new QTableView(saved);
    openswmmvis::ui::TableClipboard::install(m_ledgerView, {.copyOnly = true});
    m_ledgerView->setModel(m_ledger);
    m_ledgerView->setAccessibleName(tr("Saved groundwater ledgers"));
    m_ledgerView->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_ledgerView->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_ledgerView->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_ledgerView->verticalHeader()->setVisible(false);
    m_ledgerView->horizontalHeader()->setStretchLastSection(true);
    sv->addWidget(m_ledgerView, 1);
    auto *plotRow = new QHBoxLayout;
    m_plotLedgerBtn = new QPushButton(tr("Plot Selected in Comparison Plot"), saved);
    m_plotLedgerBtn->setAutoDefault(false);
    m_plotLedgerBtn->setToolTip(
        tr("Plot the selected terms as cumulative time series on the 2D results run."));
    // Rows in table order; unavailable rows have no series and are skipped.
    const auto selectedTerms = [this] {
        QList<int> rows;
        for (const QModelIndex &index : m_ledgerView->selectionModel()->selectedRows())
            rows.append(index.row());
        std::sort(rows.begin(), rows.end());
        QVector<plot::ResultDescriptor> terms;
        for (int r : rows)
            if (const auto d = m_ledger->descriptor(r); d.isValid())
                terms.append(d);
        return terms;
    };
    connect(m_plotLedgerBtn, &QPushButton::clicked, this, [this, selectedTerms] {
        if (const auto terms = selectedTerms(); !terms.isEmpty())
            emit plotLedgerRequested(terms);
    });
    connect(m_ledgerView->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            [this, selectedTerms] { m_plotLedgerBtn->setEnabled(!selectedTerms().isEmpty()); });
    plotRow->addStretch(1);
    plotRow->addWidget(m_plotLedgerBtn);
    sv->addLayout(plotRow);
    v->addWidget(saved, 1);
    setSavedResultsFile(QString());

    return page;
}

void Mesh2DGroundwaterDialog::setSavedResultsFile(const QString &h5Path)
{
    if (!m_ledger)
        return;
    m_ledger->load(h5Path);
    m_ledgerStatus->setText(m_ledger->status());
    m_ledgerView->resizeColumnsToContents();
    m_plotLedgerBtn->setEnabled(false);
}

// ---------------------------------------------------------------------------
// Load / apply
// ---------------------------------------------------------------------------

void Mesh2DGroundwaterDialog::loadFromEngine()
{
    if (!m_engine) {
        setEditable(false, tr("No model is open."));
        refreshState();
        return;
    }

    const QString lengthLabel = m_units ? m_units->lengthLabel() : QStringLiteral("m");
    const bool si = lengthLabel == QStringLiteral("m");
    const QString rateLabel = si ? QStringLiteral("mm/hr") : QStringLiteral("in/hr");
    const QString areaLabel = si ? QStringLiteral("m²") : QStringLiteral("ft²");
    m_aquifer->setUnitLabels(lengthLabel, rateLabel);
    m_nodes->setUnitLabels(lengthLabel, rateLabel, areaLabel);

    auto pick = [](QComboBox *cb, const QString &token) {
        int i = cb->findData(token);
        if (i < 0)
            i = cb->findText(token, Qt::MatchFixedString);
        if (i >= 0)
            cb->setCurrentIndex(i);
    };
    pick(m_soilCombo, optionText(m_engine, "SOIL_CHAR"));
    pick(m_closureCombo, optionText(m_engine, "CLOSURE"));
    pick(m_modeCombo, optionText(m_engine, "MODE"));
    pick(m_gwEtCombo, optionText(m_engine, "GW_ET"));
    pick(m_enrolmentCombo, optionText(m_engine, "NODE_ENROLMENT"));
    pick(m_linkSeepageCombo, optionText(m_engine, "LINK_SEEPAGE"));
    if (m_clockOptionsSupported) {
        pick(m_clockCombo, optionText(m_engine, "GW_SOLVER") == QLatin1String("IMPLICIT")
                               ? QStringLiteral("IMPLICIT")
                               : optionText(m_engine, "GW_CLOCK"));
        for (auto it = m_clockNumbers.cbegin(); it != m_clockNumbers.cend(); ++it) {
            const QString text = optionText(m_engine, it.key().toUtf8().constData());
            if (auto *box = m_clockAuto.value(it.key())) {
                box->setChecked(text == QLatin1String("AUTO"));
                if (box->isChecked())
                    continue;
            }
            it.value()->setValue(text.toDouble());
        }
        m_bindsSurfaceCheck->setChecked(
            optionText(m_engine, "GW_CLOCK") == QLatin1String("INDEPENDENT") &&
            optionText(m_engine, "GW_BINDS_SURFACE_DT") == QLatin1String("YES"));
        if (m_splitZonesCheck)
            m_splitZonesCheck->setChecked(optionText(m_engine, "ZONE_CLOCKS") ==
                                          QLatin1String("SPLIT"));
    }
    m_layersSpin->setValue(optionText(m_engine, "M_LAYERS").toInt());
    if (m_layerSpacingCombo)
        pick(m_layerSpacingCombo, optionText(m_engine, "SIGMA_LAYERS"));
    m_capillaryCheck->setChecked(optionText(m_engine, "CAPILLARY_DIFF") == QLatin1String("YES"));
    m_forceCfCheck->setChecked(optionText(m_engine, "FORCE_CLOSED_FORM") == QLatin1String("YES"));
    m_dunneCheck->setChecked(optionText(m_engine, "DUNNE") == QLatin1String("YES"));
    m_cgwSpin->setValue(optionText(m_engine, "C_GW").toDouble());
    m_ccolSpin->setValue(optionText(m_engine, "C_COL").toDouble());

    for (auto it = m_transportOptions.cbegin(); it != m_transportOptions.cend(); ++it) {
        const auto value = optionText(m_engine, ("GW_TRANSPORT:" + it.key()).toUtf8().constData());
        if (auto *box = qobject_cast<QCheckBox *>(it.value()))
            box->setChecked(value == "YES");
        else if (auto *combo = qobject_cast<QComboBox *>(it.value())) {
            int index = combo->findData(value);
            if (index < 0)
                index = combo->findText(value, Qt::MatchFixedString);
            if (index >= 0)
                combo->setCurrentIndex(index);
        } else if (auto *integer = qobject_cast<QSpinBox *>(it.value()))
            integer->setValue(value.toInt());
        else if (auto *number = qobject_cast<QDoubleSpinBox *>(it.value()))
            number->setValue(value.toDouble());
        else if (auto *text = qobject_cast<QLineEdit *>(it.value()))
            text->setText(value);
    }
    auto loadBoundary = [&](const QString &key, QComboBox *kind, QLineEdit *argument,
                            QDoubleSpinBox *depth) {
        const auto tokens = optionText(m_engine, ("GW_TRANSPORT:" + key).toUtf8().constData())
                                .split(QLatin1Char(' '), Qt::SkipEmptyParts);
        if (tokens.isEmpty())
            return;
        const int index = kind->findData(tokens.first());
        if (index >= 0)
            kind->setCurrentIndex(index);
        argument->clear();
        if (depth)
            depth->setValue(0);
        if (tokens.size() > 1 && tokens[1] != QLatin1String("DEPTH"))
            argument->setText(tokens[1]);
        if (depth)
            for (int i = 2; i + 1 < tokens.size(); ++i)
                if (tokens[i] == QLatin1String("DEPTH")) {
                    depth->setValue(tokens[i + 1].toDouble());
                    break;
                }
    };
    loadBoundary("SURFACE_THERMAL_BC", m_surfaceThermalKind, m_surfaceThermalValue, nullptr);
    loadBoundary("DEEP_THERMAL_BC", m_deepThermalKind, m_deepThermalValue, m_deepThermalDepth);
    m_loadedOptions = readOptions();
    m_displayedOptions = optionDraft();
    m_aquifer->load(m_engine);
    m_nodes->load(m_engine);
    const QStringList tags = meshCellTags(m_engine);
    for (int i = 0; i < m_rowModels.size(); ++i) {
        auto *model = m_rowModels[i];
        model->setProjectUnits(si);
        model->load(m_engine);
        model->setTagChoices(tags);
        if (!model->fileReference().isEmpty()) // [GW_INITIAL_QUALITY] FILE, shown read-only
            m_rowEditors[i]->setNote(tr("Also seeded from FILE %1 (%2 rows); edit that file to "
                                        "change them.")
                                         .arg(model->fileReference())
                                         .arg(model->fileRowCount()));
    }
    m_sources->setTagChoices(tags);
    m_sources->load(m_engine);
    {
        QSignalBlocker block(m_bottomNode);
        m_bottomNode->clear();
        m_bottomNode->addItems(m_nodes->lidNodes());
    }
    updateBottomConnection();
    refreshState();

    // The setter also marks options authored; querying lifecycle avoids a
    // hidden model change when this dialog is only inspected or canceled.
    // Switched off, the aquifer stays inspectable but read-only (plan §5).
    const bool editable = canEdit(m_engine);
    const QString locked = processLockReason(m_engine, LockableProcess::Groundwater2D);
    setEditable(editable && locked.isEmpty(),
                !editable ? tr("A simulation is running. The aquifer rows seed "
                               "the kernel when it starts, so they cannot be "
                               "changed now — reset the run to edit them. The "
                               "Groundwater State window still updates.")
                          : locked);
}

void Mesh2DGroundwaterDialog::setEditable(bool on, const QString &whyNot)
{
    m_editable = on;
    updateBottomConnection();
    if (!on)
        m_buttons->setStandardButtons(QDialogButtonBox::Close);
    m_refreshBtn->setEnabled(m_engine != nullptr);
    for (auto *field : m_transportOptions)
        field->setEnabled(on);
    if (m_boundaries)
        m_boundaries->setEditable(on);
    if (m_boundaryPage) {
        m_boundaryPage->setEnabled(on);
        for (auto *view : m_boundaryPage->findChildren<QTableView *>())
            view->setEditTriggers(on ? QAbstractItemView::AllEditTriggers
                                     : QAbstractItemView::NoEditTriggers);
    }
    for (QWidget *w : std::initializer_list<QWidget *>{
             m_soilCombo,           m_closureCombo,    m_layersSpin,       m_layerSpacingCombo,
             m_capillaryCheck,      m_cgwSpin,         m_ccolSpin,         m_forceCfCheck,
             m_dunneCheck,          m_modeCombo,       m_gwEtCombo,        m_addRowBtn,
             m_delRowBtn,           m_addBedBtn,       m_delBedBtn,        m_surfaceThermalKind,
             m_surfaceThermalValue, m_deepThermalKind, m_deepThermalValue, m_deepThermalDepth,
             m_enrolmentCombo,      m_linkSeepageCombo})
        if (w)
            w->setEnabled(on);
    refreshThermalGates();
    refreshClockGates();
    if (m_aquiferView)
        m_aquiferView->setEditTriggers(on ? QAbstractItemView::AllEditTriggers
                                          : QAbstractItemView::NoEditTriggers);
    if (m_nodeView)
        m_nodeView->setEditTriggers(on ? QAbstractItemView::AllEditTriggers
                                       : QAbstractItemView::NoEditTriggers);
    for (auto *editor : m_rowEditors)
        editor->setEditable(on);
    if (m_sourcePage) {
        for (auto *button : m_sourcePage->findChildren<QPushButton *>())
            button->setEnabled(on);
        for (auto *view : {m_sourceView, m_termView})
            view->setEditTriggers(on ? QAbstractItemView::AllEditTriggers
                                     : QAbstractItemView::NoEditTriggers);
    }
    for (auto *hint : m_clipboardHints) // a locked table only copies
        hint->setVisible(on);
    refreshShowOnMap();
    refreshFooter();
    if (!whyNot.isEmpty()) {
        m_banner->setText(whyNot);
        m_banner->show();
    } else {
        m_banner->hide();
    }
}

QWidget *Mesh2DGroundwaterDialog::buildBoundaryPage()
{
    m_boundaryPage = new QWidget;
    auto *layout = new QVBoxLayout(m_boundaryPage);
    m_boundaries = new Mesh2DAquiferBoundaryModel(this);
    m_boundaries->setObjectName("gwBoundaryModel");
    auto *view = new QTableView(m_boundaryPage);
    view->setObjectName("gwBoundaryTable");
    view->setAccessibleName(tr("Groundwater hydraulic and chemistry boundaries"));
    view->setModel(m_boundaries);
    view->setSelectionBehavior(QAbstractItemView::SelectRows);
    view->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    view->horizontalHeader()->setStretchLastSection(true);
    // Rows are added by kind (hydraulic edge / species row), so a paste
    // only fills existing rows.
    openswmmvis::ui::TableClipboard::install(view);
    layout->addWidget(view, 1);
    auto *water = new QPushButton(tr("Add Row"), m_boundaryPage);
    auto *chemistry = new QPushButton(tr("Add Species Row"), m_boundaryPage);
    auto *remove = new QPushButton(tr("Remove Rows"), m_boundaryPage);
    water->setObjectName("gwBoundaryAddWater");
    water->setToolTip(tr("Add the hydraulic (Water) row of one exterior edge."));
    chemistry->setObjectName("gwBoundaryAddSpecies");
    remove->setObjectName("gwBoundaryRemove");
    addTableActions(layout, view, {water, chemistry, remove},
                    tr("Pasting here fills existing rows; add the rows first."));
    layout->addWidget(hintLabel(
        tr("Add one Water row for each exterior groundwater edge, then its species rows. HEAD is a water-table elevation in project units; FLOW is total m³/s, positive inward. Potential inflow needs a concentration for every enabled groundwater species. Imposed MASSFLUX and HEATFLUX rows may accompany a concentration."),
        m_boundaryPage));
    connect(water, &QPushButton::clicked, m_boundaries, &Mesh2DAquiferBoundaryModel::addHydraulic);
    connect(chemistry, &QPushButton::clicked, m_boundaries,
            &Mesh2DAquiferBoundaryModel::addChemistry);
    connect(remove, &QPushButton::clicked, this, [this, view] {
        for (int row : selectedRows(view))
            m_boundaries->remove(row);
    });
    m_boundaries->load(m_engine);
    return m_boundaryPage;
}

QWidget *Mesh2DGroundwaterDialog::addRowPage(Mesh2DSectionRowModel *model, const QString &hint)
{
    auto *editor = new Mesh2DSectionRowEditor(model, hint, this);
    // The surface-quality window shows this editor as it is built; here its buttons go above the
    // table and its hint below, as on the other pages.
    auto *layout = static_cast<QVBoxLayout *>(editor->layout());
    auto *text = static_cast<QLabel *>(layout->itemAt(0)->widget());
    auto *add = editor->findChild<QPushButton *>(model->objectName() + QStringLiteral("Add"));
    auto *remove = editor->findChild<QPushButton *>(model->objectName() + QStringLiteral("Remove"));
    add->setText(tr("Add Row"));
    remove->setText(tr("Remove Rows"));
    layout->removeWidget(text);
    addTableActions(layout, editor->view(), {add, remove});
    delete layout->takeAt(layout->count() - 1); // the emptied button row
    theme::applyHintRole(text);
    layout->addWidget(text);
    editor->view()->horizontalHeader()->setStretchLastSection(true);
    m_rowModels.append(model);
    m_rowEditors.append(editor);
    return editor;
}

QWidget *Mesh2DGroundwaterDialog::buildSourcesPage()
{
    m_sourcePage = new QWidget(this);
    auto *layout = new QVBoxLayout(m_sourcePage);
    auto table = [](QTableView *view, QAbstractItemModel *model, const QString &name) {
        view->setModel(model);
        view->setAccessibleName(name);
        view->setAccessibleDescription(
            tr("Select a row with the arrow keys. Press F2 to edit the current cell."));
        view->setSelectionBehavior(QAbstractItemView::SelectRows);
        view->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
        view->horizontalHeader()->setStretchLastSection(true);
    };
    auto button = [](const QString &text, const char *name, QWidget *parent) {
        auto *b = new QPushButton(text, parent);
        b->setObjectName(QString::fromLatin1(name));
        b->setAutoDefault(false);
        return b;
    };

    m_sources = new Mesh2DGwSourceModel(this);
    m_sources->setObjectName(QStringLiteral("gwSources"));
    m_sourceView = new QTableView(m_sourcePage);
    m_sourceView->setObjectName(QStringLiteral("gwSourcesTable"));
    table(m_sourceView, m_sources, tr("Groundwater sources"));
    openswmmvis::ui::TableClipboardOptions sourceClip;
    sourceClip.appendRow = [this] { return m_sources->appendSource() >= 0; };
    openswmmvis::ui::TableClipboard::install(m_sourceView, sourceClip);
    layout->addWidget(m_sourceView, 1);

    auto *add = button(tr("Add Row"), "gwSourceAdd", m_sourcePage);
    auto *remove = button(tr("Remove Rows"), "gwSourceRemove", m_sourcePage);
    addTableActions(layout, m_sourceView, {add, remove});
    layout->addWidget(hintLabel(
        tr("Named wells, injections and extractions. Flow is total m³/s, positive into the "
           "aquifer; a source on all cells (*) or a tag is shared among its active cells by "
           "area. An XY source is placed in the cell whose centroid is nearest; choose XY in "
           "Scope to locate one by coordinates. Species terms inject a concentration (CONC) or "
           "add mass per second (MASS)."),
        m_sourcePage));

    auto *termsBox = new QGroupBox(tr("Species terms of the selected source"), m_sourcePage);
    auto *termsLayout = new QVBoxLayout(termsBox);
    m_sourceTerms = new Mesh2DGwSourceTermModel(m_sources, this);
    m_sourceTerms->setObjectName(QStringLiteral("gwSourceTerms"));
    m_termView = new QTableView(termsBox);
    m_termView->setObjectName(QStringLiteral("gwSourceTermsTable"));
    table(m_termView, m_sourceTerms, tr("Species terms of the selected groundwater source"));
    openswmmvis::ui::TableClipboardOptions termClip;
    termClip.appendRow = [this] { return m_sourceTerms->appendTerm() >= 0; };
    openswmmvis::ui::TableClipboard::install(m_termView, termClip);
    styleTable(m_termView);
    auto *termRow = new QHBoxLayout;
    termRow->setSpacing(8);
    auto *addTerm = button(tr("Add Term"), "gwSourceTermAdd", termsBox);
    auto *removeTerm = button(tr("Remove Terms"), "gwSourceTermRemove", termsBox);
    addTerm->setIcon(strokeIcon(gwglyph::kPlus));
    addTerm->setIconSize(kButtonIcon);
    termRow->addWidget(addTerm);
    termRow->addWidget(removeTerm);
    termRow->addStretch(1);
    termsLayout->addLayout(termRow);
    termsLayout->addWidget(m_termView);
    termsLayout->addStretch(1);
    layout->addWidget(termsBox, 1);

    const auto updateSelection = [this] {
        m_sourceTerms->setSourceRow(m_sourceView->currentIndex().row());
    };
    connect(m_sourceView->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
            updateSelection);
    connect(m_sources, &QAbstractItemModel::modelReset, this, updateSelection);
    connect(add, &QPushButton::clicked, this, [this] {
        const int at = m_sources->appendSource();
        m_sourceView->selectRow(at);
        m_sourceView->scrollTo(m_sources->index(at, 0));
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        for (int row : selectedRows(m_sourceView))
            m_sources->removeRow(row);
    });
    connect(addTerm, &QPushButton::clicked, this, [this] {
        const int at = m_sourceTerms->appendTerm();
        if (at >= 0)
            m_termView->selectRow(at);
    });
    connect(removeTerm, &QPushButton::clicked, this, [this] {
        for (int row : selectedRows(m_termView))
            m_sourceTerms->removeTerm(row);
    });
    return m_sourcePage;
}

void Mesh2DGroundwaterDialog::buildTransportPage()
{
    auto *form =
        addSettingsPage(tr("Transport"),
                        tr("What groundwater carries. Amounts for each zone are in Chemistry."));
    auto *content = form->parentWidget();
    const QStringList keys = {"TRANSPORT_POLLUTANTS", "TRANSPORT_MSX", "TRANSPORT_AGE",
                              "TRANSPORT_TEMPERATURE", "DISPERSION"};
    const QStringList labels = {tr("Pollutants"), tr("Reaction species"), tr("Water age"),
                                tr("Temperature"), tr("Solute dispersion")};
    for (int i = 0; i < keys.size(); ++i) {
        auto *box = new QCheckBox(labels[i], content);
        box->setObjectName("gwTransport_" + keys[i]);
        m_transportOptions[keys[i]] = box;
        if (keys[i] != QLatin1String("TRANSPORT_MSX")) {
            form->addRow(box);
            continue;
        }
        auto *cell = new QWidget(content);
        auto *column = new QVBoxLayout(cell);
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(4);
        column->addWidget(box);
        auto *hint = hintLabel(tr("Groundwater uses its own reactions. Without any, species are "
                                  "carried but do not react."),
                               cell);
        hint->setIndent(22); // under the text of the box
        column->addWidget(hint);
        form->addRow(cell);
    }
    auto *chemistry = new PanelComboBox(content, 28);
    chemistry->setObjectName("gwTransport_UNSAT_TRANSPORT");
    chemistry->addItem(tr("Well-mixed column"), "BULK");
    chemistry->addItem(tr("Separate soil layers"), "LAYERED");
    chemistry->setToolTip(tr(
        "Separate chemistry follows the soil layers of the water column. This profile currently uses water-only temperature storage."));
    m_transportOptions["UNSAT_TRANSPORT"] = chemistry;
    addSetting(form, tr("Unsaturated &chemistry"), chemistry, {},
               hintLabel(tr("Separate soil layers needs Unsaturated zone set to Soil layers."),
                         content));
    auto *diffusion = new NumberField(content);
    diffusion->setObjectName("gwTransport_C_DIFF");
    diffusion->setRange(1e-6, 1);
    diffusion->setDecimals(6);
    diffusion->setKeyboardTracking(false);
    diffusion->setToolTip(tr(
        "Controls the explicit solute diffusion timestep and the porous thermal diffusion bound."));
    m_transportOptions["C_DIFF"] = diffusion;
    addSetting(form, tr("Diffusion safety &factor"), diffusion);
    form->addRow(hintLabel(tr("These settings stay saved while groundwater, or the project process "
                              "they carry, is switched off."),
                           content));
    connect(qobject_cast<QCheckBox *>(m_transportOptions.value("DISPERSION")), &QCheckBox::toggled,
            this, &Mesh2DGroundwaterDialog::refreshThermalGates);

    auto *heatForm =
        addSettingsPage(tr("Soil heat"), tr("Needs groundwater temperature transport."));
    auto *heat = heatForm->parentWidget();
    auto addCombo = [&](const QString &key, const QString &label, const QStringList &names,
                        const QStringList &values, QLabel *hint = nullptr) {
        auto *combo = new PanelComboBox(heat, 28);
        combo->setObjectName("gwTransport_" + key);
        for (int i = 0; i < names.size(); ++i)
            combo->addItem(names[i], values[i]);
        m_transportOptions[key] = combo;
        m_thermalFields.push_back(combo);
        addSetting(heatForm, label, combo, {}, hint);
        return combo;
    };
    auto addDouble = [&](const QString &key, const QString &label, double minimum, double maximum,
                         int decimals, const QString &unit) {
        auto *spin = new NumberField(heat);
        spin->setObjectName("gwTransport_" + key);
        spin->setRange(minimum, maximum);
        spin->setDecimals(decimals);
        spin->setKeyboardTracking(false);
        m_transportOptions[key] = spin;
        m_thermalFields.push_back(spin);
        addSetting(heatForm, label, spin, unit);
        return spin;
    };
    m_thermalStatus = hintLabel(QString(), heat);
    m_thermalStatus->setObjectName("gwThermalActivationStatus");
    m_thermalStatus->setAccessibleName(tr("Porous soil heat run status"));
    addCombo("THERMAL_MODEL", tr("Soil heat &model"),
             {tr("Water temperature only"), tr("Porous soil heat storage")},
             {"WATER_ONLY", "POROUS_EQUILIBRIUM"}, m_thermalStatus);
    addCombo("CONDUCTION", tr("&Vertical soil conduction"), {tr("On"), tr("Off")}, {"YES", "NO"});
    addCombo("THERMAL_MIXING", tr("Conductivity mi&xing"), {tr("Arithmetic"), tr("Geometric")},
             {"ARITHMETIC", "GEOMETRIC"});
    auto *layers = new QSpinBox(heat);
    layers->setObjectName("gwTransport_THERMAL_LAYERS");
    layers->setRange(1, 128);
    layers->setToolTip(
        tr("Number of fixed thermal cells from the surface to the bottom of the soil profile."));
    m_transportOptions["THERMAL_LAYERS"] = layers;
    m_thermalFields.push_back(layers);
    addSetting(heatForm, tr("Vertical &resolution"), layers, tr("layers"));
    addDouble("THERMAL_MAX_STEP", tr("Longest heat &step"), 1e-6, 1e9, 6, tr("s"));

    auto *surfaceKind = new PanelComboBox(heat, 28);
    surfaceKind->setObjectName("gwTransport_SURFACE_THERMAL_BC_KIND");
    const QStringList surfaceModes = {"ADIABATIC",  "AIR",       "SURFACE_WATER",  "FIXED",
                                      "TIMESERIES", "HEAT_FLUX", "FLUX_TIMESERIES"};
    const QStringList surfaceNames = {tr("Insulated"),
                                      tr("Air temperature"),
                                      tr("Surface-water temperature"),
                                      tr("Fixed temperature"),
                                      tr("Temperature time series"),
                                      tr("Fixed heat flux"),
                                      tr("Heat-flux time series")};
    for (int i = 0; i < surfaceModes.size(); ++i)
        surfaceKind->addItem(surfaceNames[i], surfaceModes[i]);
    m_surfaceThermalKind = surfaceKind;
    m_thermalFields.push_back(surfaceKind);
    addSetting(heatForm, tr("Surface &boundary"), surfaceKind);
    m_surfaceThermalValue = new QLineEdit(heat);
    m_surfaceThermalValue->setObjectName("gwTransport_SURFACE_THERMAL_BC_VALUE");
    m_surfaceThermalValue->setToolTip(tr(
        "Temperature in °C or heat flux in W/m² for numeric modes; otherwise enter a time-series name."));
    m_thermalFields.push_back(m_surfaceThermalValue);
    auto *surfaceUnit =
        addSetting(heatForm, tr("Surface val&ue or series"), m_surfaceThermalValue);

    auto *deepKind = new PanelComboBox(heat, 28);
    deepKind->setObjectName("gwTransport_DEEP_THERMAL_BC_KIND");
    const QStringList deepModes = {"ADIABATIC", "GEOTHERMAL_FLUX", "FIXED_TEMP", "TIMESERIES",
                                   "FLUX_TIMESERIES"};
    const QStringList deepNames = {tr("Insulated"), tr("Geothermal heat flux"),
                                   tr("Fixed temperature"), tr("Temperature time series"),
                                   tr("Heat-flux time series")};
    for (int i = 0; i < deepModes.size(); ++i)
        deepKind->addItem(deepNames[i], deepModes[i]);
    m_deepThermalKind = deepKind;
    m_thermalFields.push_back(deepKind);
    addSetting(heatForm, tr("&Deep boundary"), deepKind);
    m_deepThermalValue = new QLineEdit(heat);
    m_deepThermalValue->setObjectName("gwTransport_DEEP_THERMAL_BC_VALUE");
    m_deepThermalValue->setToolTip(tr(
        "Temperature in °C or flux in W/m² for numeric modes; otherwise enter a time-series name."));
    m_thermalFields.push_back(m_deepThermalValue);
    auto *deepUnit = addSetting(heatForm, tr("Deep va&lue or series"), m_deepThermalValue);
    m_deepThermalDepth = new NumberField(heat);
    m_deepThermalDepth->setObjectName("gwTransport_DEEP_THERMAL_BC_DEPTH");
    m_deepThermalDepth->setRange(0, 1e9);
    m_deepThermalDepth->setDecimals(6);
    m_deepThermalDepth->setSpecialValueText(QStringLiteral(" ")); // 0 shows as an empty field
    m_thermalFields.push_back(m_deepThermalDepth);
    auto *depthHint = hintLabel(tr("Empty uses the base of the aquifer."), heat);
    m_deepThermalDepth->setAccessibleDescription(depthHint->text());
    addSetting(heatForm, tr("Deep boundary de&pth"), m_deepThermalDepth, tr("m"), depthHint);

    auto *soilEt = addCombo("SOIL_ET_HEAT", tr("Heat lost to soil &evaporation"),
                            {tr("Latent heat at the surface"), tr("Sensible heat only")},
                            {"LATENT_SURFACE", "SENSIBLE_ONLY"});
    soilEt->setToolTip(tr(
        "Latent heat at the surface (LATENT_SURFACE) debits the latent heat of accepted soil ET from the surface boundary. Sensible heat only (SENSIBLE_ONLY) carries water sensible heat without that latent debit."));
    soilEt->setAccessibleDescription(soilEt->toolTip());
    auto *lateral =
        new QCheckBox(tr("Conduct heat between neighboring saturated cells"), heat);
    lateral->setObjectName("gwTransport_LATERAL_CONDUCTION");
    lateral->setAccessibleName(lateral->text());
    m_transportOptions["LATERAL_CONDUCTION"] = lateral;
    m_thermalFields.push_back(lateral);
    heatForm->addRow(lateral);
    addDouble("WATER_THERMAL_CONDUCTIVITY", tr("&Water conductivity"), 1e-9, 1e6, 8, tr("W/m/K"));
    addDouble("AIR_THERMAL_CONDUCTIVITY", tr("&Air conductivity"), 1e-9, 1e6, 8, tr("W/m/K"));
    addDouble("SURFACE_THERMAL_RESISTANCE", tr("Surface resis&tance"), 1e-9, 1e12, 8,
              tr("m² K/W"));

    // A value's unit follows its boundary; a series is named instead.
    const auto showArgument = [](QLineEdit *field, QLabel *unit, const QString &mode) {
        const bool series = mode.endsWith(QLatin1String("TIMESERIES"));
        field->setPlaceholderText(series ? tr("Series name") : QString());
        unit->setText(series || mode == QLatin1String("ADIABATIC") || mode == QLatin1String("AIR") ||
                              mode == QLatin1String("SURFACE_WATER")
                          ? QString()
                      : mode.contains(QLatin1String("FLUX")) ? tr("W/m²")
                                                             : tr("°C"));
    };
    auto updateBoundaryArguments = [this, surfaceUnit, deepUnit, showArgument] {
        const auto surface = m_surfaceThermalKind->currentData().toString();
        const bool surfaceArg = surface == "FIXED" || surface == "TIMESERIES" ||
                                surface == "HEAT_FLUX" || surface == "FLUX_TIMESERIES";
        const auto model = qobject_cast<QComboBox *>(m_transportOptions.value("THERMAL_MODEL"));
        const bool porous = model && model->currentData().toString() == "POROUS_EQUILIBRIUM";
        m_surfaceThermalValue->setEnabled(m_editable && m_porousThermalOptionsSupported && porous &&
                                          surfaceArg);
        showArgument(m_surfaceThermalValue, surfaceUnit, surface);
        const auto deep = m_deepThermalKind->currentData().toString();
        const bool deepArg = deep != "ADIABATIC";
        m_deepThermalValue->setEnabled(m_editable && m_porousThermalOptionsSupported && porous &&
                                       deepArg);
        m_deepThermalDepth->setEnabled(m_editable && m_porousThermalOptionsSupported && porous &&
                                       deepArg);
        showArgument(m_deepThermalValue, deepUnit, deep);
    };
    connect(surfaceKind, &QComboBox::currentIndexChanged, this, updateBoundaryArguments);
    connect(deepKind, &QComboBox::currentIndexChanged, this, updateBoundaryArguments);
    updateBoundaryArguments();
    connect(static_cast<QComboBox *>(m_transportOptions.value("THERMAL_MODEL")),
            &QComboBox::currentIndexChanged, this, &Mesh2DGroundwaterDialog::refreshThermalGates);
    connect(static_cast<QComboBox *>(m_transportOptions.value("CONDUCTION")),
            &QComboBox::currentIndexChanged, this, &Mesh2DGroundwaterDialog::refreshThermalGates);
    connect(static_cast<QCheckBox *>(m_transportOptions.value("TRANSPORT_TEMPERATURE")),
            &QCheckBox::toggled, this, &Mesh2DGroundwaterDialog::refreshThermalGates);
}

void Mesh2DGroundwaterDialog::refreshThermalGates()
{
    auto *model = qobject_cast<QComboBox *>(m_transportOptions.value("THERMAL_MODEL"));
    if (!model || !m_thermalStatus)
        return;
    const bool porous = model->currentData().toString() == "POROUS_EQUILIBRIUM";
    const auto *dispersion = qobject_cast<QCheckBox *>(m_transportOptions.value("DISPERSION"));
    if (auto *factor = m_transportOptions.value("C_DIFF"))
        factor->setEnabled(m_editable && (porous || (dispersion && dispersion->isChecked())));
    const auto setStatus = [this](const QString &text) {
        m_thermalStatus->setText(text);
        m_thermalStatus->setAccessibleDescription(text);
    };
    for (auto *field : m_thermalFields)
        if (field)
            field->setEnabled(m_editable && m_porousThermalOptionsSupported);
    if (!m_engine) {
        setStatus(tr("Unavailable until a model is open."));
        return;
    }
    if (!m_porousThermalOptionsSupported) {
        setStatus(tr(
            "Unavailable: this engine does not expose the porous-soil heat option. These controls are disabled because this engine cannot validate or apply them."));
        return;
    }
    for (auto it = m_transportOptions.cbegin(); it != m_transportOptions.cend(); ++it) {
        if (it.key() == "THERMAL_MODEL" || it.key().startsWith("TRANSPORT_") ||
            it.key() == "DISPERSION" || it.key() == "UNSAT_TRANSPORT" || it.key() == "C_DIFF")
            continue;
        it.value()->setEnabled(m_editable && porous);
    }
    const auto surface = m_surfaceThermalKind->currentData().toString();
    const auto deep = m_deepThermalKind->currentData().toString();
    const bool surfaceArg = surface == "FIXED" || surface == "TIMESERIES" ||
                            surface == "HEAT_FLUX" || surface == "FLUX_TIMESERIES";
    m_surfaceThermalKind->setEnabled(m_editable && porous);
    m_surfaceThermalValue->setEnabled(m_editable && porous && surfaceArg);
    m_deepThermalKind->setEnabled(m_editable && porous);
    m_deepThermalValue->setEnabled(m_editable && porous && deep != "ADIABATIC");
    m_deepThermalDepth->setEnabled(m_editable && porous && deep != "ADIABATIC");
    if (!porous) {
        setStatus(tr(
            "Inactive: Water temperature only is selected. Porous heat settings are retained for later use."));
        return;
    }
    QStringList inactive;
    char groundwater[64]{};
    if (swmm_options_get_ext(m_engine, "GROUNDWATER", groundwater, sizeof groundwater) != SWMM_OK ||
        QString::fromUtf8(groundwater).compare("NO", Qt::CaseInsensitive) == 0)
        inactive.append(tr("2D groundwater is off"));
    int heat = 0;
    if (swmm_heat_get_enabled(m_engine, &heat) != SWMM_OK || !heat)
        inactive.append(tr("heat transport is off"));
    const auto *temperature =
        qobject_cast<QCheckBox *>(m_transportOptions.value("TRANSPORT_TEMPERATURE"));
    if (!temperature || !temperature->isChecked())
        inactive.append(tr("groundwater temperature transport is off"));
    if (!inactive.isEmpty())
        setStatus(
            tr("Inactive until %1. These settings are saved and do not activate a disabled parent process.")
                .arg(inactive.join(tr("; "))));
    else {
        const auto *conduction = qobject_cast<QComboBox *>(m_transportOptions.value("CONDUCTION"));
        if (!conduction || conduction->currentData().toString() == "NO")
            setStatus(tr(
                "Porous heat transport is ready for covered aquifer cells; vertical conduction is turned off."));
        else
            setStatus(tr(
                "Ready for covered aquifer cells. Actual activation still depends on mesh-to-aquifer coverage and valid material rows."));
    }
}

QMap<QString, QString> Mesh2DGroundwaterDialog::optionDraft() const
{
    QMap<QString, QString> values{{"SOIL_CHAR", m_soilCombo->currentData().toString()},
                                  {"CLOSURE", m_closureCombo->currentData().toString()},
                                  {"M_LAYERS", QString::number(m_layersSpin->value())},
                                  {"CAPILLARY_DIFF", m_capillaryCheck->isChecked() ? "YES" : "NO"},
                                  {"C_GW", QString::number(m_cgwSpin->value(), 'g', 17)},
                                  {"C_COL", QString::number(m_ccolSpin->value(), 'g', 17)},
                                  {"FORCE_CLOSED_FORM", m_forceCfCheck->isChecked() ? "YES" : "NO"},
                                  {"DUNNE", m_dunneCheck->isChecked() ? "YES" : "NO"},
                                  {"MODE", m_modeCombo->currentData().toString()},
                                  {"GW_ET", m_gwEtCombo->currentData().toString()},
                                  {"NODE_ENROLMENT", m_enrolmentCombo->currentData().toString()},
                                  {"LINK_SEEPAGE", m_linkSeepageCombo->currentData().toString()}};
    if (m_clockOptionsSupported) {
        // The implicit step has no clock: the model keeps the one it names.
        const bool implicit = m_clockCombo->currentData() == QStringLiteral("IMPLICIT");
        const QString clock =
            implicit ? optionText(m_engine, "GW_CLOCK") : m_clockCombo->currentData().toString();
        values["GW_CLOCK"] = clock;
        if (m_clockCombo->findData("IMPLICIT") >= 0)
            values["GW_SOLVER"] = implicit ? "IMPLICIT" : "CLOCK";
        for (auto it = m_clockNumbers.cbegin(); it != m_clockNumbers.cend(); ++it)
            values[it.key()] = clockAutomatic(it.key())
                                   ? QStringLiteral("AUTO")
                                   : QString::number(it.value()->value(), 'g', 17);
        values["GW_BINDS_SURFACE_DT"] =
            clock == QStringLiteral("SHARED") || m_bindsSurfaceCheck->isChecked() ? "YES" : "NO";
        if (m_splitZonesCheck)
            values["ZONE_CLOCKS"] = m_splitZonesCheck->isChecked() ? "SPLIT" : "SHARED";
    }
    if (m_layerSpacingCombo)
        values["SIGMA_LAYERS"] = m_layerSpacingCombo->currentData().toString();
    for (auto it = m_transportOptions.cbegin(); it != m_transportOptions.cend(); ++it) {
        QString value;
        if (auto *box = qobject_cast<QCheckBox *>(it.value()))
            value = box->isChecked() ? "YES" : "NO";
        else if (auto *combo = qobject_cast<QComboBox *>(it.value()))
            value = combo->currentData().toString();
        else if (auto *integer = qobject_cast<QSpinBox *>(it.value()))
            value = QString::number(integer->value());
        else if (auto *number = qobject_cast<QDoubleSpinBox *>(it.value()))
            value = QString::number(number->value(), 'g', 17);
        else if (auto *text = qobject_cast<QLineEdit *>(it.value()))
            value = text->text().trimmed();
        values["GW_TRANSPORT:" + it.key()] = value;
    }
    auto surface = m_surfaceThermalKind->currentData().toString();
    const auto surfaceArg = m_surfaceThermalValue->text().trimmed();
    if ((surface == "FIXED" || surface == "TIMESERIES" || surface == "HEAT_FLUX" ||
         surface == "FLUX_TIMESERIES") &&
        !surfaceArg.isEmpty())
        surface += QLatin1Char(' ') + surfaceArg;
    values["GW_TRANSPORT:SURFACE_THERMAL_BC"] = surface;
    auto deep = m_deepThermalKind->currentData().toString();
    const auto deepArg = m_deepThermalValue->text().trimmed();
    if (deep != "ADIABATIC" && !deepArg.isEmpty())
        deep += QLatin1Char(' ') + deepArg;
    if (deep != "ADIABATIC" && m_deepThermalDepth->value() > 0)
        deep += QStringLiteral(" DEPTH ") + QString::number(m_deepThermalDepth->value(), 'g', 17);
    values["GW_TRANSPORT:DEEP_THERMAL_BC"] = deep;
    return values;
}
QMap<QString, QString> Mesh2DGroundwaterDialog::readOptions() const
{
    QMap<QString, QString> values;
    for (const auto &key : optionDraft().keys())
        values[key] = optionText(m_engine, key.toUtf8().constData());
    return values;
}
QString Mesh2DGroundwaterDialog::applyOptions()
{
    const auto draft = optionDraft();
    const bool clockChanged = draft.value("GW_CLOCK") != m_displayedOptions.value("GW_CLOCK");
    for (auto it = draft.cbegin(); it != draft.cend(); ++it)
        // SHARED reports an effective YES even when its stored binding is NO.
        // Publish the staged binding on a clock transition as well.
        if (it.value() != m_displayedOptions.value(it.key()) ||
            (clockChanged && it.key() == QLatin1String("GW_BINDS_SURFACE_DT")))
            if (!setOption(m_engine, it.key().toUtf8().constData(), it.value()))
                return tr("The engine refused %1 = %2.").arg(it.key(), it.value());
    return {};
}

void Mesh2DGroundwaterDialog::onApply()
{
    applyChanges();
}

bool Mesh2DGroundwaterDialog::applyChanges()
{
    if (!m_engine || !m_editable)
        return false;
    if (!canEdit(m_engine)) {
        QMessageBox::warning(
            this, windowTitle(),
            tr("Reset the simulation before applying edits. Your draft remains here."));
        return false;
    }
    if (const QString locked = processLockReason(m_engine, LockableProcess::Groundwater2D);
        !locked.isEmpty()) {
        QMessageBox::warning(this, windowTitle(),
                             locked + QLatin1Char(' ') + tr("Your draft remains here."));
        return false;
    }
    if (auto *focus = focusWidget())
        focus->clearFocus();
    const auto draft = optionDraft();
    const bool optionsChanged = draft != m_displayedOptions, aqChanged = m_aquifer->isDirty(),
               nodesChanged = m_nodes->isDirty(), edgesChanged = m_boundaries->isDirty();
    QList<Mesh2DSectionRowModel *> rowsChanged;
    for (auto *model : m_rowModels)
        if (model->isDirty())
            rowsChanged.append(model);
    const bool sourcesChanged = m_sources->isDirty();
    if (!optionsChanged && !aqChanged && !nodesChanged && !edgesChanged && rowsChanged.isEmpty() &&
        !sourcesChanged)
        return true;
    // Sources and the transport/link rows are independent of the aquifer rows, so they are
    // checked against the live engine like the edge table.
    const auto validateRows = [&] {
        QString problem = sourcesChanged ? m_sources->validateCommit(m_engine) : QString();
        for (auto *model : rowsChanged)
            if (problem.isEmpty())
                problem = model->validateCommit(m_engine);
        return problem;
    };
    QString error;
    if (draft.value("GW_TRANSPORT:UNSAT_TRANSPORT") == "LAYERED") {
        if (draft.value("CLOSURE") != "SIGMA")
            error = tr("Set Unsaturated zone to Soil layers for separate soil-layer chemistry.");
    }
    if (readOptions() != m_loadedOptions)
        error = tr(
            "Groundwater options changed outside this editor. Reopen it to preserve newer edits.");
    if (error.isEmpty())
        error = m_aquifer->validateCommit(m_engine);
    if (error.isEmpty())
        error = m_nodes->validateCommit(m_engine, !optionsChanged && !aqChanged);
    if (error.isEmpty() && edgesChanged)
        error = m_boundaries->validateCommit(m_engine, !optionsChanged && !aqChanged);
    if (error.isEmpty())
        error = validateRows();
    if (error.isEmpty() && optionsChanged) {
        SWMM_Engine check = swmm_engine_new();
        if (!check)
            error = tr("Cannot allocate option validation model.");
        else {
            for (auto it = draft.cbegin(); it != draft.cend(); ++it)
                if (it.value() != m_displayedOptions.value(it.key()) &&
                    !setOption(check, it.key().toUtf8().constData(), it.value())) {
                    error = tr("Invalid groundwater option %1.").arg(it.key());
                    break;
                }
            swmm_engine_destroy(check);
        }
    }
    if (!error.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), error);
        return false;
    }
    QPointer<Mesh2DGroundwaterDialog> self = this;
    emit changesMayHaveBeenApplied();
    if (!self || !m_engine || !canEdit(m_engine))
        return false;
    // Dirty observers may close or modify a model synchronously. Recheck after
    // that signal, before the first write, without restoring over their edits.
    if (readOptions() != m_loadedOptions)
        error = tr("Groundwater options changed before commit.");
    if (error.isEmpty())
        error = m_aquifer->validateCommit(m_engine);
    if (error.isEmpty())
        error = m_nodes->validateCommit(m_engine, !optionsChanged && !aqChanged);
    if (error.isEmpty() && edgesChanged)
        error = m_boundaries->validateCommit(m_engine, !optionsChanged && !aqChanged);
    if (error.isEmpty())
        error = validateRows();
    if (!error.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), error);
        return false;
    }
    error = applyOptions();
    if (error.isEmpty())
        error = m_aquifer->commit(m_engine, false);
    if (error.isEmpty())
        error = m_nodes->commit(m_engine, false);
    if (error.isEmpty() && edgesChanged)
        error = m_boundaries->commit(m_engine, false);
    if (error.isEmpty() && sourcesChanged)
        error = m_sources->commit(m_engine, false);
    for (auto *model : rowsChanged)
        if (error.isEmpty())
            error = model->commit(m_engine, false);
    if (!error.isEmpty()) {
        QStringList failed;
        for (auto *model : rowsChanged) {
            auto e = model->restoreLoaded(m_engine);
            if (!e.isEmpty())
                failed.append(e);
        }
        if (sourcesChanged) {
            auto e = m_sources->restoreLoaded(m_engine);
            if (!e.isEmpty())
                failed.append(e);
        }
        if (edgesChanged) {
            auto e = m_boundaries->restoreLoaded(m_engine);
            if (!e.isEmpty())
                failed.append(e);
        }
        if (aqChanged) {
            auto e = m_aquifer->restoreLoaded(m_engine);
            if (!e.isEmpty())
                failed.append(e);
        }
        if (nodesChanged) {
            auto e = m_nodes->restoreLoaded(m_engine);
            if (!e.isEmpty())
                failed.append(e);
        }
        for (auto it = m_loadedOptions.cbegin(); it != m_loadedOptions.cend(); ++it)
            if (draft.value(it.key()) != m_displayedOptions.value(it.key()) &&
                !setOption(m_engine, it.key().toUtf8().constData(), it.value()))
                failed.append(it.key());
        error +=
            failed.isEmpty()
                ? tr(" Previous values restored; your draft remains available.")
                : tr(" Rollback incomplete: %1. Reload the saved model before further editing.")
                      .arg(failed.join(", "));
        QMessageBox::warning(this, windowTitle(), error);
        return false;
    }
    if (nodesChanged && m_nodeUndo)
        m_nodeUndo->push(new NodeConnectionUndo(m_nodes->transactionCopy(), m_engine, m_undoCurrent,
                                                m_undoEdited));
    if (edgesChanged && m_nodeUndo)
        m_nodeUndo->push(new BoundaryUndo(m_boundaries->transactionCopy(), m_engine, m_undoCurrent,
                                          m_undoEdited));
    m_boundaries->acceptChanges();
    m_aquifer->acceptChanges();
    m_nodes->acceptChanges();
    if (sourcesChanged)
        m_sources->acceptChanges();
    for (auto *model : rowsChanged)
        model->acceptChanges();
    m_loadedOptions = readOptions();
    m_displayedOptions = draft;
    refreshState();
    refreshFooter();
    emit applied();
    return true;
}

void Mesh2DGroundwaterDialog::setNodeUndoStack(QUndoStack *stack, std::function<bool()> current,
                                               std::function<void()> edited)
{
    m_nodeUndo = stack;
    m_undoCurrent = std::move(current);
    m_undoEdited = std::move(edited);
}
void Mesh2DGroundwaterDialog::focusNode(const QString &node)
{
    m_tabs->setCurrentWidget(m_nodeBedPage);
    const int at = m_bottomNode->findText(node);
    if (at >= 0)
        m_bottomNode->setCurrentIndex(at);
    const int row = m_nodes->bedRow(node);
    if (row >= 0)
        m_nodeView->selectRow(row);
    updateBottomConnection();
}
void Mesh2DGroundwaterDialog::setTargetEdges(const QList<QPair<int, int>> &edges)
{
    m_targetEdges = edges;
    if (edges.isEmpty() || !m_boundaryPage)
        return;
    m_tabs->setCurrentWidget(m_boundaryPage);
    if (!m_targetSummary) {
        auto *bar = new QHBoxLayout;
        m_targetSummary = new QLabel(m_boundaryPage);
        m_targetSummary->setObjectName("gwBoundaryTargetSummary");
        m_targetSummary->setWordWrap(true);
        m_setForTargets = new QPushButton(tr("Set for Eligible Edges…"), m_boundaryPage);
        m_setForTargets->setObjectName("gwBoundarySetForTargets");
        m_setForTargets->setAutoDefault(false);
        bar->addWidget(m_targetSummary, 1);
        bar->addWidget(m_setForTargets);
        static_cast<QVBoxLayout *>(m_boundaryPage->layout())->insertLayout(1, bar);
        connect(m_setForTargets, &QPushButton::clicked, this,
                &Mesh2DGroundwaterDialog::setForTargetEdges);
    }
    refreshTargetEdges();
}

void Mesh2DGroundwaterDialog::refreshTargetEdges()
{
    if (!m_targetSummary || !m_engine)
        return;
    const auto judged = Mesh2DAquiferBoundaryModel::eligibility(m_engine, m_targetEdges);
    QStringList reasons;
    if (judged.interior)
        reasons << tr("%1 interior").arg(judged.interior);
    if (judged.uncovered)
        reasons << tr("%1 not under an active aquifer row").arg(judged.uncovered);
    if (judged.invalid)
        reasons << tr("%1 not in this mesh").arg(judged.invalid);
    QString text = !judged.error.isEmpty()
                       ? judged.error
                       : tr("Selected edges: %1. Can take an aquifer boundary: %2.")
                             .arg(m_targetEdges.size())
                             .arg(judged.eligible.size());
    if (judged.error.isEmpty() && !reasons.isEmpty())
        text += QLatin1Char(' ') + tr("Excluded: %1.").arg(reasons.join(QStringLiteral(", ")));
    m_targetSummary->setText(text);
    m_setForTargets->setEnabled(m_editable && !judged.eligible.isEmpty());
    m_setForTargets->setToolTip(
        judged.eligible.isEmpty()
            ? tr("None of the selected edges is an exterior edge under an active aquifer row.")
            : tr("Stage one boundary on the eligible edges (%1); Apply writes it.")
                  .arg(judged.eligible.size()));
    // Show the target's records: select every row on a target edge.
    auto *view = m_boundaryPage->findChild<QTableView *>("gwBoundaryTable");
    if (!view || !view->selectionModel())
        return;
    QItemSelection rows;
    for (int row = 0; row < m_boundaries->rowCount(); ++row) {
        const QPair<int, int> edge{
            m_boundaries->index(row, Mesh2DAquiferBoundaryModel::Cell).data(Qt::EditRole).toInt() - 1,
            m_boundaries->index(row, Mesh2DAquiferBoundaryModel::Edge).data(Qt::EditRole).toInt()};
        if (m_targetEdges.contains(edge))
            rows.select(m_boundaries->index(row, 0),
                        m_boundaries->index(row, Mesh2DAquiferBoundaryModel::Columns - 1));
    }
    view->selectionModel()->select(rows, QItemSelectionModel::ClearAndSelect);
}

void Mesh2DGroundwaterDialog::setForTargetEdges()
{
    if (!m_engine || !m_editable)
        return;
    const auto judged = Mesh2DAquiferBoundaryModel::eligibility(m_engine, m_targetEdges);
    if (judged.eligible.isEmpty())
        return;
    QString speciesError;
    const QStringList species = Mesh2DAquiferBoundaryModel::inflowSpecies(m_engine, &speciesError);
    QStringList series;
    for (int t = 0; t < swmm_table_count(m_engine); ++t) {
        int type = -1;
        if (const char *id = swmm_table_id(m_engine, t);
            id && swmm_table_get_type(m_engine, t, &type) == SWMM_OK && type == 0)
            series << QString::fromUtf8(id);
    }
    // Edge lengths, for a total flow split by length (mesh units; only ratios matter).
    QList<double> lengths;
    for (const auto &edge : judged.eligible) {
        int v[4]{}, nv = 0;
        double ax = 0, ay = 0, az = 0, bx = 0, by = 0, bz = 0;
        if (swmm_2d_cell_get_vertices(m_engine, edge.first, v, &nv) != SWMM_OK || nv < 3 ||
            swmm_2d_vertex_get_xyz(m_engine, v[(edge.second + 1) % nv], &ax, &ay, &az) != SWMM_OK ||
            swmm_2d_vertex_get_xyz(m_engine, v[(edge.second + 2) % nv], &bx, &by, &bz) != SWMM_OK)
            lengths << 0.0;
        else
            lengths << std::hypot(bx - ax, by - ay);
    }
    double totalLength = 0;
    for (double length : lengths)
        totalLength += length;

    QDialog ask(this);
    ask.setObjectName("gwBoundarySetDialog");
    ask.setWindowTitle(tr("Aquifer Boundary for Eligible Edges (%1)").arg(judged.eligible.size()));
    auto *form = new QFormLayout(&ask);
    auto *kind = new QComboBox(&ask);
    kind->setObjectName("gwBoundarySetKind");
    kind->addItem(tr("Head (water-table elevation)"), QStringLiteral("HEAD"));
    kind->addItem(tr("Flow (positive into the aquifer)"), QStringLiteral("FLOW"));
    form->addRow(tr("Boundary:"), kind);
    auto *source = new QComboBox(&ask);
    source->setObjectName("gwBoundarySetSeries");
    source->addItem(tr("Constant value"), QString());
    for (const QString &name : series)
        source->addItem(tr("Time series %1").arg(name), name);
    form->addRow(tr("Value from:"), source);
    auto *value = new QDoubleSpinBox(&ask);
    value->setObjectName("gwBoundarySetValue");
    value->setRange(-1.0e9, 1.0e9);
    value->setDecimals(6);
    form->addRow(tr("Head:"), value); // relabeled by update()
    auto *distribution = new QComboBox(&ask);
    distribution->setObjectName("gwBoundarySetDistribution");
    distribution->addItem(tr("The same flow on each edge"), QStringLiteral("EACH"));
    distribution->addItem(tr("One total, split over the edges by length"), QStringLiteral("SPLIT"));
    form->addRow(tr("Distribution:"), distribution);
    QMap<QString, QLineEdit *> concentrations;
    auto *chemistry = new QLabel(
        species.isEmpty() ? QString()
                          : tr("Water flowing in carries these concentrations (native units; "
                               "temperature in °C). Each must be entered."),
        &ask);
    chemistry->setWordWrap(true);
    form->addRow(chemistry);
    for (const QString &name : species) {
        auto *edit = new QLineEdit(&ask);
        edit->setObjectName(QStringLiteral("gwBoundarySetConc:") + name);
        edit->setValidator(new QDoubleValidator(edit));
        concentrations.insert(name, edit);
        form->addRow(name == "__TEMPERATURE__" ? tr("Temperature:")
                     : name == "__WATER_AGE__" ? tr("Water age:")
                                               : name + QLatin1Char(':'),
                     edit);
    }
    auto *preview = new QLabel(&ask);
    preview->setObjectName("gwBoundarySetPreview");
    preview->setWordWrap(true);
    form->addRow(preview);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &ask);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &ask, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &ask, &QDialog::reject);

    const int n = int(judged.eligible.size());
    const QString length = m_units ? m_units->lengthLabel() : QStringLiteral("project units");
    // One value per eligible edge, in the record's native units.
    const auto perEdge = [&] {
        QList<double> values;
        const bool split = kind->currentData() == "FLOW" && source->currentData().toString().isEmpty() &&
                           distribution->currentData() == "SPLIT" && totalLength > 0;
        for (int i = 0; i < n; ++i)
            values << (split ? value->value() * lengths[i] / totalLength : value->value());
        return values;
    };
    const auto inflow = [&] {
        return kind->currentData() == "HEAD" || !source->currentData().toString().isEmpty() ||
               value->value() > 0;
    };
    const auto update = [&] {
        const bool flow = kind->currentData() == "FLOW";
        const bool constant = source->currentData().toString().isEmpty();
        auto *label = qobject_cast<QLabel *>(form->labelForField(value));
        if (label)
            label->setText(flow ? tr("Flow (m³/s):") : tr("Head (%1):").arg(length));
        value->setEnabled(constant);
        distribution->setEnabled(flow && constant);
        const bool needsChemistry = inflow();
        chemistry->setVisible(needsChemistry && !species.isEmpty());
        bool complete = speciesError.isEmpty();
        for (auto *edit : concentrations) {
            edit->setEnabled(needsChemistry);
            if (auto *row = form->labelForField(edit))
                row->setVisible(needsChemistry);
            edit->setVisible(needsChemistry);
            int pos = 0;
            QString text = edit->text();
            if (needsChemistry &&
                edit->validator()->validate(text, pos) != QValidator::Acceptable)
                complete = false;
        }
        QString summary;
        if (!speciesError.isEmpty())
            summary = speciesError;
        else if (!constant)
            summary = tr("Each edge follows time series %1.")
                          .arg(source->currentData().toString());
        else if (!flow)
            summary = tr("Head %1 %2 on each edge.").arg(value->value()).arg(length);
        else {
            const QList<double> values = perEdge();
            double total = 0;
            for (double v : values)
                total += v;
            QStringList parts;
            for (int i = 0; i < n && i < 6; ++i)
                parts << tr("cell %1 edge %2: %3")
                             .arg(judged.eligible[i].first + 1)
                             .arg(judged.eligible[i].second)
                             .arg(values[i], 0, 'g', 6);
            if (n > 6)
                parts << tr("…");
            summary = tr("Flow per edge (m³/s) — %1. Total %2 m³/s.")
                          .arg(parts.join(QStringLiteral("; ")))
                          .arg(total, 0, 'g', 6);
        }
        if (judged.interior || judged.uncovered || judged.invalid)
            summary += QLatin1Char(' ') +
                       tr("Excluded edges: %1.")
                           .arg(judged.interior + judged.uncovered + judged.invalid);
        preview->setText(summary);
        buttons->button(QDialogButtonBox::Ok)->setEnabled(complete);
    };
    connect(kind, &QComboBox::currentIndexChanged, &ask, update);
    connect(source, &QComboBox::currentIndexChanged, &ask, update);
    connect(distribution, &QComboBox::currentIndexChanged, &ask, update);
    connect(value, &QDoubleSpinBox::valueChanged, &ask, update);
    for (auto *edit : concentrations)
        connect(edit, &QLineEdit::textChanged, &ask, update);
    update();
    if (ask.exec() != QDialog::Accepted)
        return;

    QList<Mesh2DAquiferBoundaryModel::Row> rows;
    const QList<double> values = perEdge();
    const QString seriesName = source->currentData().toString();
    for (int i = 0; i < n; ++i) {
        Mesh2DAquiferBoundaryModel::Row water;
        water.cell = judged.eligible[i].first;
        water.edge = judged.eligible[i].second;
        water.kind = kind->currentData().toString();
        water.series = seriesName;
        water.value = seriesName.isEmpty() ? values[i] : 0.0;
        rows << water;
        if (!inflow())
            continue;
        for (auto it = concentrations.cbegin(); it != concentrations.cend(); ++it) {
            Mesh2DAquiferBoundaryModel::Row term = water;
            term.species = it.key();
            term.kind = QStringLiteral("CONC");
            term.series.clear();
            term.value = it.value()->locale().toDouble(it.value()->text());
            rows << term;
        }
    }
    m_boundaries->stageEdges(rows);
    refreshTargetEdges();
    m_targetSummary->setText(m_targetSummary->text() + QLatin1Char(' ') +
                             tr("Staged on %1 edges; Apply writes them.").arg(n));
}

void Mesh2DGroundwaterDialog::updateBottomConnection()
{
    if (!m_bottomDestination)
        return;
    m_bottomNode->setEnabled(m_engine && !m_nodes->lidNodes().isEmpty());
    const auto node = m_bottomNode->currentText();
    const int mode = m_nodes->bottomDestination(node);
    {
        QSignalBlocker block(m_bottomDestination);
        m_bottomDestination->setCurrentIndex(std::max(0, mode));
    }
    m_bottomDestination->setEnabled(m_editable && mode >= 0);
    m_useFootprint->setEnabled(m_editable && mode >= 0);
    m_footerTimer->start(); // a bottom destination is staged without a table signal
    m_bottomSummary->setText(m_nodes->connectionSummary(node));
}

void Mesh2DGroundwaterDialog::onAddAquiferRow()
{
    const int at = m_aquifer->appendRow();
    m_aquiferView->selectRow(at);
    m_aquiferView->scrollTo(m_aquifer->index(at, 0));
}

void Mesh2DGroundwaterDialog::onRemoveAquiferRow()
{
    const auto sel = m_aquiferView->selectionModel()->selectedRows();
    QList<int> rows;
    for (const auto &i : sel)
        rows.append(i.row());
    std::sort(rows.begin(), rows.end(), std::greater<int>());
    for (int row : rows)
        m_aquifer->removeRow(row);
}

void Mesh2DGroundwaterDialog::onAddNodeBed()
{
    const int at = m_nodes->appendRow(tr("<node>"), 0);
    m_nodeView->selectRow(at);
    m_nodeView->edit(m_nodes->index(at, Mesh2DAquiferNodeModel::ColNode));
}

void Mesh2DGroundwaterDialog::onRemoveNodeBed()
{
    const auto sel = m_nodeView->selectionModel()->selectedRows();
    QList<int> rows;
    for (const auto &i : sel)
        rows.append(i.row());
    std::sort(rows.begin(), rows.end(), std::greater<int>());
    for (int row : rows)
        m_nodes->removeRow(row);
}

void Mesh2DGroundwaterDialog::refreshState()
{
    if (!m_stateText)
        return;
    if (!m_engine) {
        m_stateText->setPlainText(tr("No model is open."));
        return;
    }
    int active = 0;
    swmm_gw2d_is_active(m_engine, &active);
    if (!active) {
        m_stateText->setPlainText(tr("The groundwater kernel is not running.\n\n"
                                     "It starts when a [2D_AQUIFER] row resolves onto the mesh and "
                                     "the simulation begins. Add a row on the Zones tab, then "
                                     "run."));
        return;
    }

    int nCells = 0, mLayers = 0;
    swmm_gw2d_get_dimensions(m_engine, &nCells, &mLayers);

    QString s;
    s += tr("Cells: %1    σ layers: %2\n\n").arg(nCells).arg(mLayers);

    double residual = 0.0;
    if (swmm_gw2d_get_continuity_error(m_engine, &residual) == SWMM_OK) {
        double storage = 0.0;
        swmm_gw2d_get_ledger(m_engine, SWMM_GW2D_LED_STORAGE, &storage);
        s += tr("Continuity residual: %1 m³").arg(residual, 0, 'e', 3);
        if (storage > 0.0)
            s += tr("   (%1 of storage)").arg(std::abs(residual) / storage, 0, 'e', 2);
        s += QStringLiteral("\n\n");
    }

    struct Term {
        int code;
        const char *label;
    };
    const Term terms[] = {
        {SWMM_GW2D_LED_INIT_STORAGE, "Initial storage"},
        {SWMM_GW2D_LED_STORAGE, "Storage now"},
        {SWMM_GW2D_LED_INFIL_IN, "Infiltration in"},
        {SWMM_GW2D_LED_RECHARGE, "Recharge (internal)"},
        {SWMM_GW2D_LED_CAPRISE, "Capillary rise (internal)"},
        {SWMM_GW2D_LED_LATERAL, "Lateral net in (includes edges)"},
        {SWMM_GW2D_LED_BOUNDARY_IN, "Boundary in (within lateral)"},
        {SWMM_GW2D_LED_BOUNDARY_OUT, "Boundary out (within lateral)"},
        {SWMM_GW2D_LED_DEEP, "Deep percolation out"},
        {SWMM_GW2D_LED_NODE, "Node exchange out"},
        {SWMM_GW2D_LED_ET, "Subsurface ET out"},
        {SWMM_GW2D_LED_DUNNE, "Saturation excess to surface"},
    };
    s += tr("Water balance (m³, cumulative)\n");
    for (const Term &t : terms) {
        double v = 0.0;
        if (swmm_gw2d_get_ledger(m_engine, t.code, &v) != SWMM_OK)
            continue;
        s += QStringLiteral("  %1 %2\n")
                 .arg(QString::fromLatin1(t.label).leftJustified(32, ' '))
                 .arg(v, 14, 'g', 8);
    }

    const int boundaries = swmm_gw2d_boundary_count(m_engine);
    if (boundaries > 0) {
        double requestedIn = 0, requestedOut = 0, acceptedIn = 0, acceptedOut = 0;
        bool valid = true;
        for (int edge = 0; edge < boundaries; ++edge) {
            double ri = 0, ro = 0, ai = 0, ao = 0;
            if (swmm_gw2d_boundary_water(m_engine, edge, &ri, &ro, &ai, &ao) != SWMM_OK) {
                valid = false;
                break;
            }
            requestedIn += ri;
            requestedOut += ro;
            acceptedIn += ai;
            acceptedOut += ao;
        }
        if (valid)
            s +=
                tr("\nHydraulic edges (gross m³, cumulative)\n  In: requested %1, accepted %2\n  Out: requested %3, accepted %4\n")
                    .arg(requestedIn, 0, 'g', 8)
                    .arg(acceptedIn, 0, 'g', 8)
                    .arg(requestedOut, 0, 'g', 8)
                    .arg(acceptedOut, 0, 'g', 8);
    }
    int species = 0;
    if (swmm_gw2d_species_count(m_engine, &species) == SWMM_OK && species > 0) {
        s += tr("\nSpecies balance (native concentration × m³; reaction loss may be negative)\n");
        for (int row = 0; row < species; ++row) {
            char name[4096]{};
            double loss = 0, residual = 0, in = 0, out = 0, fluxIn = 0, fluxOut = 0;
            if (swmm_gw2d_species_name(m_engine, row, name, sizeof name) != SWMM_OK)
                continue;
            const auto term = [&](int code, double &value) {
                return swmm_gw2d_get_species_ledger(m_engine, row, code, &value) == SWMM_OK;
            };
            if (!term(SWMM_GW2D_SPL_REACTED, loss) || !term(SWMM_GW2D_SPL_RESIDUAL, residual))
                continue;
            term(SWMM_GW2D_SPL_BOUNDARY_IN, in);
            term(SWMM_GW2D_SPL_BOUNDARY_OUT, out);
            term(SWMM_GW2D_SPL_BOUNDARY_FLUX_IN, fluxIn);
            term(SWMM_GW2D_SPL_BOUNDARY_FLUX_OUT, fluxOut);
            s +=
                tr("  %1: advective edge in %2, out %3; imposed in %4, out %5; reaction loss %6; residual %7\n")
                    .arg(QString::fromUtf8(name))
                    .arg(in, 0, 'g', 8)
                    .arg(out, 0, 'g', 8)
                    .arg(fluxIn, 0, 'g', 8)
                    .arg(fluxOut, 0, 'g', 8)
                    .arg(loss, 0, 'g', 8)
                    .arg(residual, 0, 'g', 8);
        }
    }

    long hist[8] = {0};
    int written = 0;
    if (swmm_gw2d_get_tier_histogram(m_engine, hist, 8, &written) == SWMM_OK && written > 0) {
        s += tr("\nLTS firings per tier (tier k fires every 2^k substeps)\n");
        for (int i = 0; i < written; ++i)
            s += QStringLiteral("  tier %1: %2\n").arg(i).arg(hist[i]);
    }

    // A short census rather than every cell: a mesh has too many to read, and
    // the numbers that matter are the extremes and the closure mix.
    if (nCells > 0) {
        QVector<double> hg(nCells), tier(nCells), closure(nCells);
        int got = 0;
        const bool ok = swmm_gw2d_get_cell_bulk(m_engine, SWMM_GW2D_VAR_HG, hg.data(), nCells,
                                                &got) == SWMM_OK &&
                        swmm_gw2d_get_cell_bulk(m_engine, SWMM_GW2D_VAR_TIER, tier.data(), nCells,
                                                &got) == SWMM_OK &&
                        swmm_gw2d_get_cell_bulk(m_engine, SWMM_GW2D_VAR_CLOSURE, closure.data(),
                                                nCells, &got) == SWMM_OK;
        if (ok) {
            double lo = hg.at(0), hi = hg.at(0), sum = 0.0;
            int nEns = 0, nCf = 0, nSig = 0;
            for (int i = 0; i < nCells; ++i) {
                lo = std::min(lo, hg.at(i));
                hi = std::max(hi, hg.at(i));
                sum += hg.at(i);
                switch (static_cast<int>(closure.at(i))) {
                case SWMM_GW2D_CLOSURE_ENSLAVED:
                    ++nEns;
                    break;
                case SWMM_GW2D_CLOSURE_SIGMA:
                    ++nSig;
                    break;
                default:
                    ++nCf;
                    break;
                }
            }
            s += tr("\nSaturated thickness (m): min %1  mean %2  max %3\n")
                     .arg(lo, 0, 'g', 6)
                     .arg(sum / nCells, 0, 'g', 6)
                     .arg(hi, 0, 'g', 6);
            s += tr("Closures resolved: %1 ENSLAVED, %2 CLOSED_FORM, %3 SIGMA\n")
                     .arg(nEns)
                     .arg(nCf)
                     .arg(nSig);
        }
    }

    m_stateText->setPlainText(s);
}

} // namespace openswmmvis::ui
