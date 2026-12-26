#include <QRegularExpression>
/**
 * @file      reactionsystemeditordialog.cpp
 * @brief     Implementation of the reaction-system editor (G-B2 + G-C1 + G-D1).
 * @see include/ui/dialogs/reactionsystemeditordialog.h
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/dialogs/reactionsystemeditordialog.h"
#include "ui/precisenumericvalue.h"

#include "ui/panels/groundwaterpanelwidgets.h"
#include "ui/theme/themehelpers.h"
#include "ui/widgets/overlaychrome.h"
#include "ui/widgets/reactionexpressionedit.h"
#include "ui/util/tableclipboard.h"

#include <openswmm/engine/openswmm_2d.h>
#include <openswmm/engine/openswmm_gw2d.h>
#include <openswmm/engine/openswmm_gw_transport.h>
#include <openswmm/engine/openswmm_process_components.h>
#include <openswmm/engine/openswmm_reactions.h>

#include <QButtonGroup>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <vector>

namespace OpenSWMMVis
{

using openswmmvis::assignment::SubsurfaceLaw;

namespace
{

/// Columns of the groundwater law table.
enum LawColumn { LawSpecies, LawZone, LawSoil, LawForm, LawExpression, LawColumns };

constexpr const char *kReactionsId = "org.hydrocouple.openswmm.reactions";

/**
 * @brief Copy current serialized .rxn text using the native size-query protocol.
 * @param[in] e Borrowed engine queried synchronously; never owned or retained.
 * @return Owned UTF-8 string on both successful native calls, otherwise empty (also when
 * required size is <=1). Allocates the reported buffer size once; no retry on a changing
 * required size and no file I/O.
 */
QString engineText(SWMM_Engine e)
{
    int need = 0;
    if (swmm_reactions_serialize(e, nullptr, 0, &need) != SWMM_OK || need <= 1)
        return {};
    std::vector<char> buf(static_cast<std::size_t>(need));
    if (swmm_reactions_serialize(e, buf.data(), need, &need) != SWMM_OK)
        return {};
    return QString::fromUtf8(buf.data());
}

/*! Whole-file .rxn highlighter (G-C1): comments, section headers, row
 *  keywords, numbers; palette-role themed like the expression stack. */
class RxnFileHighlighter : public QSyntaxHighlighter
{
public:
    /**
     * @brief Attach a palette-themed .rxn syntax highlighter to a text document.
     * @param[in,out] doc Borrowed document to attach to and own this highlighter through
     * QSyntaxHighlighter.
     * @param[in] pal Borrowed palette copied into section/keyword/comment/number formats; not
     * retained.
     * @details Uses active palette roles with literal fallback colors; does not parse or
     * validate reaction semantics.
     */
    explicit RxnFileHighlighter(QTextDocument *doc, const QPalette &pal) : QSyntaxHighlighter(doc)
    {
        const QColor link = pal.color(QPalette::Active, QPalette::Link);
        const QColor lv = pal.color(QPalette::Active, QPalette::LinkVisited);
        const QColor ph = pal.color(QPalette::Active, QPalette::PlaceholderText);
        const QColor text = pal.color(QPalette::Active, QPalette::Text);
        m_fmtSection.setForeground(lv.isValid() ? lv : QColor("#6A1B9A"));
        m_fmtSection.setFontWeight(QFont::Bold);
        m_fmtKeyword.setForeground(link.isValid() ? link : QColor("#00695C"));
        m_fmtKeyword.setFontWeight(QFont::Bold);
        m_fmtComment.setForeground(ph.isValid() ? ph : QColor("#9E9E9E"));
        m_fmtComment.setFontItalic(true);
        m_fmtNumber.setForeground(text.isValid() ? text : QColor("#37474F"));
    }

protected:
    /**
     * @brief Format one document block using lexical .rxn patterns.
     * @param[in] line Borrowed block text; semicolon starts a comment, section headers
     * short-circuit keyword/number formatting.
     * @details Uses case-insensitive keyword lookup and unsigned-looking numeric regex spans
     * before the comment. No multiline state, engine access or text mutation.
     */
    void highlightBlock(const QString &line) override
    {
        // Comment from ';' to end of line.
        const int semi = static_cast<int>(line.indexOf(QLatin1Char(';')));
        const int end = (semi >= 0) ? semi : static_cast<int>(line.size());
        if (semi >= 0)
            setFormat(semi, static_cast<int>(line.size()) - semi, m_fmtComment);

        // Section header.
        static const QRegularExpression kSection(QStringLiteral("^\\s*\\[[A-Za-z0-9_]+\\]"));
        const auto sm = kSection.match(line.left(end));
        if (sm.hasMatch()) {
            setFormat(static_cast<int>(sm.capturedStart(0)), static_cast<int>(sm.capturedLength(0)),
                      m_fmtSection);
            return;
        }

        // Row keywords + numbers.
        static const QSet<QString> kKeywords = {
            QStringLiteral("GLOBAL"),     QStringLiteral("NODE"),
            QStringLiteral("LINK"),       QStringLiteral("BULK"),
            QStringLiteral("WALL"),       QStringLiteral("RATE"),
            QStringLiteral("EQUIL"),      QStringLiteral("FORMULA"),
            QStringLiteral("PARAMETER"),  QStringLiteral("CONSTANT"),
            QStringLiteral("SOLVER"),     QStringLiteral("COUPLING"),
            QStringLiteral("RATE_UNITS"), QStringLiteral("AREA_UNITS"),
            QStringLiteral("TIMESTEP"),   QStringLiteral("ATOL"),
            QStringLiteral("RTOL"),       QStringLiteral("PATTERN_TIMESTEP"),
            QStringLiteral("CONC"),       QStringLiteral("MASS"),
            QStringLiteral("SPECIES"),    QStringLiteral("ALL"),
            QStringLiteral("YES"),        QStringLiteral("NO"),
        };
        static const QRegularExpression kWord(QStringLiteral("[A-Za-z_][A-Za-z0-9_]*"));
        auto it = kWord.globalMatch(line.left(end));
        while (it.hasNext()) {
            const auto m = it.next();
            if (kKeywords.contains(m.captured(0).toUpper()))
                setFormat(static_cast<int>(m.capturedStart(0)),
                          static_cast<int>(m.capturedLength(0)), m_fmtKeyword);
        }
        static const QRegularExpression kNum(
            QStringLiteral("\\b[0-9]+(?:\\.[0-9]*)?(?:[eE][+-]?[0-9]+)?\\b"));
        auto nt = kNum.globalMatch(line.left(end));
        while (nt.hasNext()) {
            const auto m = nt.next();
            setFormat(static_cast<int>(m.capturedStart(0)), static_cast<int>(m.capturedLength(0)),
                      m_fmtNumber);
        }
    }

private:
    QTextCharFormat m_fmtSection, m_fmtKeyword, m_fmtComment, m_fmtNumber;
};

/**
 * @brief Allocate a numeric editor with the requested range and decimal count.
 * @param[in] parent Optional Qt parent owning the returned widget.
 * @param[in] lo Inclusive minimum in the caller's numeric convention.
 * @param[in] hi Inclusive maximum, expected not below lo.
 * @param[in] decimals Fractional decimal digits passed to QDoubleSpinBox, whose supported
 * bounds/clamping apply.
 * @return Newly allocated spin box; caller/parent owns it. Does not set units, bind signals or
 * publish engine state.
 */
QDoubleSpinBox *makeValueSpin(QWidget *parent, double lo = 0.0, double hi = 1.0e9, int decimals = 6)
{
    auto *s = new QDoubleSpinBox(parent);
    s->setRange(lo, hi);
    s->setDecimals(decimals);
    return s;
}

/*! Plain text at rest, a combo box of the column's current choices while edited. */
class ChoiceDelegate final : public QStyledItemDelegate
{
public:
    /// \p typed also takes text that is not in the list; the table then judges it.
    ChoiceDelegate(std::function<QStringList()> choices, bool typed, QObject *parent)
        : QStyledItemDelegate(parent), m_choices(std::move(choices)), m_typed(typed)
    {
    }
    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &,
                          const QModelIndex &) const override
    {
        auto *combo = new QComboBox(parent); // its text is the cell's text
        combo->setEditable(m_typed);
        combo->addItems(m_choices());
        return combo;
    }

private:
    std::function<QStringList()> m_choices;
    bool m_typed;
};

/// A groundwater law's cells, zone and soil layer as the table names them.
QString zoneText(const SubsurfaceLaw &law)
{
    return law.scope == 1   ? law.tag
           : law.scope == 2 ? ReactionSystemEditorDialog::tr("Cell %1").arg(law.cell + 1)
                            : ReactionSystemEditorDialog::tr("All cells");
}
QString layerText(int layer)
{
    return ReactionSystemEditorDialog::tr("Soil layer %1").arg(layer);
}
QString soilText(const SubsurfaceLaw &law)
{
    return law.zone == SubsurfaceLaw::Layer         ? layerText(law.layer)
           : law.zone == SubsurfaceLaw::Unsaturated ? ReactionSystemEditorDialog::tr("Unsaturated")
                                                    : ReactionSystemEditorDialog::tr("Saturated");
}
const QStringList &formTokens()
{
    static const QStringList tokens{QStringLiteral("RATE"), QStringLiteral("EQUIL"),
                                    QStringLiteral("FORMULA")};
    return tokens;
}
QStringList formNames()
{
    return {ReactionSystemEditorDialog::tr("Rate"), ReactionSystemEditorDialog::tr("Equilibrium"),
            ReactionSystemEditorDialog::tr("Formula")};
}

/// Dissolved species, the only ones the engine lets react in groundwater.
QStringList bulkSpecies(SWMM_Engine engine)
{
    QStringList names;
    for (int i = 0; engine && i < swmm_reaction_species_count(engine); ++i) {
        char name[128]{}, units[32]{};
        int wall = 0;
        double atol = 0, rtol = 0;
        if (swmm_reaction_species_get(engine, i, name, sizeof name, &wall, units, sizeof units,
                                      &atol, &rtol) == SWMM_OK &&
            !wall)
            names << QString::fromUtf8(name);
    }
    return names;
}

/// Selected rows, last first, so each can be removed without moving the rest.
QList<int> selectedRows(const QTableWidget *table)
{
    QList<int> rows;
    for (const QModelIndex &index : table->selectionModel()->selectedRows())
        rows.append(index.row());
    std::sort(rows.begin(), rows.end(), std::greater<int>());
    return rows;
}

/*! The window's look in the theme's tokens, matching the groundwater windows: a raised tab strip,
 *  tables as rounded cards with a sunken header, the scope switch, variable chips and footer. */
QString windowSheet(const openswmmvis::ui::ThemeColors &c)
{
    const auto hex = [](const QColor &color) { return color.name(QColor::HexRgb); };
    return QStringLiteral(
               "QTabWidget#rx_tabs::pane { border: none; }\n"
               "QTabWidget#rx_tabs > QTabBar { background: %1; border-bottom: 1px solid %2;"
               " font-weight: 600; }\n"
               "QTabWidget#rx_tabs > QTabBar::tab { background: transparent; color: %5;"
               " border: none; border-bottom: 2px solid transparent; padding: 0px 4px;"
               " margin-right: 22px; min-height: 32px; }\n"
               "QTabWidget#rx_tabs > QTabBar::tab:first { margin-left: 18px; }\n"
               "QTabWidget#rx_tabs > QTabBar::tab:hover:!selected { color: %4; }\n"
               "QTabWidget#rx_tabs > QTabBar::tab:selected { color: %6;"
               " border-bottom: 2px solid %7; }\n"
               "QTableView { background: %1; border: 1px solid %2; border-radius: 8px;"
               " gridline-color: %2; }\n"
               "QTableView::item { padding: 0px 7px; }\n"
               "QTableView QHeaderView { background: transparent; }\n"
               "QTableView QHeaderView::section:horizontal { background: %3; color: %4;"
               " font-weight: 600; border: none; border-right: 1px solid %2;"
               " border-bottom: 1px solid %2; padding: 0px 10px; min-height: 31px; }\n"
               "QTableView QHeaderView::section:horizontal:first"
               " { border-top-left-radius: 7px; }\n"
               "QTableView QHeaderView::section:horizontal:last { border-right: none;"
               " border-top-right-radius: 7px; }\n"
               "QWidget#rx_scopeSwitch { background: %3; border-radius: 8px; }\n"
               "QWidget#rx_scopeSwitch QPushButton { background: transparent; color: %5;"
               " border: none; border-radius: 6px; padding: 0px 16px; min-height: 28px; }\n"
               "QWidget#rx_scopeSwitch QPushButton:checked { background: %1; color: %6; }\n"
               "QWidget#rx_scopeSwitch QPushButton:focus { border: 2px solid %8;"
               " padding: 0px 14px; min-height: 24px; }\n"
               "QLabel#rx_variable { background: %3; border-radius: 6px; padding: 3px 8px; }\n"
               "QWidget#rx_footer { background: %1; border-top: 1px solid %2; }\n"
               "QPushButton { padding-left: 11px; padding-right: 11px; }\n"
               "QPushButton::menu-indicator { image: none; width: 0px; }\n"
               "QWidget#rx_footer QPushButton { min-width: 54px; }\n")
        .arg(hex(c.surfaceRaised), hex(c.border), hex(c.surfaceSunken), hex(c.text),
             hex(c.hintText), hex(c.accentInk), hex(c.accent), hex(c.focusRing));
}

} // namespace

ReactionSystemEditorDialog::ReactionSystemEditorDialog(SWMM_Engine engine, QWidget *parent)
    : QDialog(parent), m_engine(engine)
{
    setWindowTitle(tr("Reaction System"));
    setObjectName(QStringLiteral("reactionSystemEditorDialog"));
    setAttribute(Qt::WA_DeleteOnClose, false);
    resize(1000, 520);
    buildUi();
    reloadAll();
    refreshBinding();
}

// ─────────────────────────────────────────────────────────────────────────────
// UI construction
// ─────────────────────────────────────────────────────────────────────────────

void ReactionSystemEditorDialog::invalidateEngine()
{
    m_engine = nullptr;
    for (auto *editor : findChildren<openswmmvis::ui::ReactionExpressionEdit *>())
        editor->invalidateEngine();
    for (auto *delegate : findChildren<openswmmvis::ui::ReactionExpressionDelegate *>())
        delegate->invalidateEngine();
    for (auto *timer : findChildren<QTimer *>())
        timer->stop();
    setEnabled(false);
    reject();
}

void ReactionSystemEditorDialog::buildUi()
{
    auto *vlay = new QVBoxLayout(this);
    vlay->setContentsMargins(0, 0, 0, 0);
    vlay->setSpacing(0);

    m_tabs = new QTabWidget(this);
    m_tabs->setObjectName(QStringLiteral("rx_tabs"));
    m_tabs->setDocumentMode(true);
    m_tabs->tabBar()->setDrawBase(false);
    m_tabs->tabBar()->setAttribute(Qt::WA_StyledBackground); // the strip spans the window
    QFont semibold = font();
    semibold.setWeight(QFont::DemiBold);
    m_tabs->tabBar()->setFont(semibold);
    m_tabs->addTab(buildOptionsTab(), tr("Options"));
    m_tabs->addTab(buildSpeciesTab(), tr("Species"));
    m_tabs->addTab(buildCoefficientsTab(), tr("Coefficients"));
    m_tabs->addTab(buildTermsTab(), tr("Terms"));
    m_tabs->addTab(buildExpressionsTab(), tr("Expressions"));
    m_tabs->addTab(buildInitialQualityTab(), tr("Initial Quality"));
    m_fileTabIndex = m_tabs->addTab(buildFileTab(), tr("File"));
    const int srcIdx = m_sourcesTabIndex =
        m_tabs->addTab(buildSourcesPlaceholderTab(), tr("Sources"));
    m_tabs->setTabToolTip(
        srcIdx,
        tr("Edit sources, patterns, parameter overrides, wall areas and output selection."));
    connect(m_tabs, &QTabWidget::currentChanged, this, &ReactionSystemEditorDialog::onTabChanged);
    for (int i = 0; i < m_tabs->count(); ++i)
        m_tabs->widget(i)->layout()->setContentsMargins(18, 16, 18, 16);
    vlay->addWidget(m_tabs, 1);

    auto *footer = new QWidget(this);
    footer->setObjectName(QStringLiteral("rx_footer"));
    footer->setAttribute(Qt::WA_StyledBackground);
    auto *btnRow = new QHBoxLayout(footer);
    btnRow->setContentsMargins(16, 14, 16, 14);
    btnRow->setSpacing(8);
    m_statusLabel = new QLabel(footer);
    m_statusLabel->setObjectName(QStringLiteral("rx_status"));
    m_statusLabel->setWordWrap(true);
    btnRow->addWidget(m_statusLabel, 1);
    auto *closeBtn = new QPushButton(tr("&Close"), footer);
    closeBtn->setObjectName(QStringLiteral("rx_closeBtn"));
    connect(closeBtn, &QPushButton::clicked, this, [this]() {
        if (m_tabs->currentIndex() == m_fileTabIndex && !applyFileTab())
            return; // bad text gates the close
        if (m_tabs->currentIndex() == m_sourcesTabIndex && !applyConfigurationTables())
            return;
        accept();
    });
    btnRow->addWidget(closeBtn);
    m_saveBtn = new QPushButton(tr("&Save to File"), footer);
    m_saveBtn->setObjectName(QStringLiteral("rx_saveBtn"));
    m_saveBtn->setProperty("chromePrimary", true);
    connect(m_saveBtn, &QPushButton::clicked, this, &ReactionSystemEditorDialog::onSave);
    btnRow->addWidget(m_saveBtn);
    vlay->addWidget(footer);

    // Enter in a name field adds that name. No button takes Enter from the rest of the window:
    // Save writes a file.
    for (auto *button : findChildren<QPushButton *>())
        button->setAutoDefault(false);
    connect(m_newSpeciesName, &QLineEdit::returnPressed, this,
            &ReactionSystemEditorDialog::onAddSpecies);
    connect(m_newCoeffName, &QLineEdit::returnPressed, this,
            &ReactionSystemEditorDialog::onAddCoefficient);
    connect(m_newTermName, &QLineEdit::returnPressed, this,
            &ReactionSystemEditorDialog::onAddTerm);

    applyTheme();
    connect(openswmmvis::ui::ThemeManager::instance(), &openswmmvis::ui::ThemeManager::themeChanged,
            this, &ReactionSystemEditorDialog::applyTheme);
}

void ReactionSystemEditorDialog::applyTheme()
{
    setStyleSheet(windowSheet(openswmmvis::ui::ThemeManager::instance()->colors()));
}

QWidget *ReactionSystemEditorDialog::buildOptionsTab()
{
    auto *w = new QWidget(this);
    auto *lay = new QVBoxLayout(w);

    auto addCombo = [&](const char *objName, const QString &label, const QStringList &items,
                        const char *key) -> QComboBox * {
        auto *row = new QHBoxLayout;
        row->addWidget(new QLabel(label, w));
        auto *c = new QComboBox(w);
        c->setObjectName(QLatin1String(objName));
        c->addItems(items);
        row->addWidget(c, 1);
        lay->addLayout(row);
        connect(c, &QComboBox::currentTextChanged, this, [this, key](const QString &v) {
            if (m_loading || !m_engine)
                return;
            if (swmm_reaction_option_set(m_engine, key, v.toUtf8().constData()) == SWMM_OK) {
                bumpWrites();
                setStatus(QString(), false);
            } else {
                setStatus(
                    tr("Option rejected by the engine. Check the dependent reaction laws in File."),
                    true);
                const bool loading = m_loading;
                m_loading = true;
                loadOptions();
                m_loading = loading;
            }
        });
        return c;
    };
    m_solverCombo = addCombo("rx_solver", tr("Solver:"),
                             {QStringLiteral("EUL"), QStringLiteral("RK5"), QStringLiteral("ROS2"),
                              QStringLiteral("BDF2")},
                             "SOLVER");
    m_couplingCombo = addCombo("rx_coupling", tr("Coupling:"),
                               {QStringLiteral("NONE"), QStringLiteral("FULL")}, "COUPLING");
    m_rateUnitsCombo = addCombo(
        "rx_rateUnits", tr("Rate units:"),
        {QStringLiteral("SEC"), QStringLiteral("MIN"), QStringLiteral("HR"), QStringLiteral("DAY")},
        "RATE_UNITS");
    m_areaUnitsCombo = addCombo(
        "rx_areaUnits", tr("Area units:"),
        {QStringLiteral("FT2"), QStringLiteral("M2"), QStringLiteral("CM2")}, "AREA_UNITS");

    m_wallGeometryCombo =
        addCombo("rx_wallGeometry", tr("Use wall geometry:"), {"NO", "YES"}, "WALL_GEOMETRY");

    auto addSpin = [&](const char *objName, const QString &label, const char *key, double lo,
                       int dec) -> QDoubleSpinBox * {
        auto *row = new QHBoxLayout;
        row->addWidget(new QLabel(label, w));
        auto *s = makeValueSpin(w, lo, 1.0e9, dec);
        s->setObjectName(QLatin1String(objName));
        row->addWidget(s, 1);
        lay->addLayout(row);
        connect(s, &QDoubleSpinBox::valueChanged, this, [this, key](double v) {
            if (m_loading || !m_engine)
                return;
            if (swmm_reaction_option_set(
                    m_engine, key, QString::number(v, 'g', 16).toUtf8().constData()) == SWMM_OK)
                bumpWrites();
        });
        return s;
    };
    m_patternStepSpin =
        addSpin("rx_patternStep", tr("Source pattern interval (s):"), "PATTERN_TIMESTEP", .001, 3);
    m_timestepSpin =
        addSpin("rx_timestep", tr("Reaction step (s, 0 = quality step):"), "TIMESTEP", 0.0, 3);
    m_atolSpin = addSpin("rx_atol", tr("Absolute tolerance:"), "ATOL", 1.0e-14, 14);
    m_rtolSpin = addSpin("rx_rtol", tr("Relative tolerance:"), "RTOL", 1.0e-14, 14);
    lay->addStretch();
    return w;
}

QWidget *ReactionSystemEditorDialog::buildSpeciesTab()
{
    auto *w = new QWidget(this);
    auto *lay = new QVBoxLayout(w);

    m_speciesTable = new QTableWidget(0, 5, w);
    openswmmvis::ui::TableClipboard::install(m_speciesTable, {.copyOnly = true});
    m_speciesTable->setObjectName(QStringLiteral("rx_speciesTable"));
    m_speciesTable->setHorizontalHeaderLabels(
        {tr("Kind"), tr("Name"), tr("Units"), tr("Atol"), tr("Rtol")});
    m_speciesTable->verticalHeader()->setVisible(false);
    m_speciesTable->horizontalHeader()->setStretchLastSection(false);
    m_speciesTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    lay->addWidget(m_speciesTable, 1);

    auto *addRow = new QHBoxLayout;
    m_newSpeciesKind = new QComboBox(w);
    m_newSpeciesKind->setObjectName(QStringLiteral("rx_newSpeciesKind"));
    m_newSpeciesKind->addItem(QStringLiteral("BULK"), 0);
    m_newSpeciesKind->addItem(QStringLiteral("WALL"), 1);
    m_newSpeciesName = new QLineEdit(w);
    m_newSpeciesName->setObjectName(QStringLiteral("rx_newSpeciesName"));
    m_newSpeciesName->setPlaceholderText(tr("Name"));
    m_newSpeciesUnits = new QLineEdit(QStringLiteral("MG"), w);
    m_newSpeciesUnits->setObjectName(QStringLiteral("rx_newSpeciesUnits"));
    auto *addBtn = new QPushButton(tr("&Add"), w);
    addBtn->setObjectName(QStringLiteral("rx_addSpeciesBtn"));
    auto *remBtn = new QPushButton(tr("&Remove"), w);
    remBtn->setObjectName(QStringLiteral("rx_removeSpeciesBtn"));
    addRow->addWidget(m_newSpeciesKind);
    addRow->addWidget(m_newSpeciesName, 1);
    addRow->addWidget(m_newSpeciesUnits);
    addRow->addWidget(addBtn);
    addRow->addWidget(remBtn);
    lay->addLayout(addRow);
    connect(addBtn, &QPushButton::clicked, this, &ReactionSystemEditorDialog::onAddSpecies);
    connect(remBtn, &QPushButton::clicked, this, &ReactionSystemEditorDialog::onRemoveSpecies);
    return w;
}

QWidget *ReactionSystemEditorDialog::buildCoefficientsTab()
{
    auto *w = new QWidget(this);
    auto *lay = new QVBoxLayout(w);

    m_coeffTable = new QTableWidget(0, 3, w);
    m_coeffTable->setObjectName(QStringLiteral("rx_coeffTable"));
    m_coeffTable->setHorizontalHeaderLabels({tr("Kind"), tr("Name"), tr("Value")});
    m_coeffTable->verticalHeader()->setVisible(false);
    m_coeffTable->horizontalHeader()->setStretchLastSection(false);
    m_coeffTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    openswmmvis::ui::TableClipboard::install(m_coeffTable);
    lay->addWidget(m_coeffTable, 1);

    auto *addRow = new QHBoxLayout;
    m_newCoeffKind = new QComboBox(w);
    m_newCoeffKind->setObjectName(QStringLiteral("rx_newCoeffKind"));
    m_newCoeffKind->addItem(QStringLiteral("PARAMETER"), 1);
    m_newCoeffKind->addItem(QStringLiteral("CONSTANT"), 0);
    m_newCoeffName = new QLineEdit(w);
    m_newCoeffName->setObjectName(QStringLiteral("rx_newCoeffName"));
    m_newCoeffName->setPlaceholderText(tr("Name"));
    m_newCoeffValue = makeValueSpin(w, -1.0e9, 1.0e9, 8);
    m_newCoeffValue->setObjectName(QStringLiteral("rx_newCoeffValue"));
    auto *addBtn = new QPushButton(tr("&Add"), w);
    addBtn->setObjectName(QStringLiteral("rx_addCoeffBtn"));
    auto *remBtn = new QPushButton(tr("&Remove"), w);
    remBtn->setObjectName(QStringLiteral("rx_removeCoeffBtn"));
    addRow->addWidget(m_newCoeffKind);
    addRow->addWidget(m_newCoeffName, 1);
    addRow->addWidget(m_newCoeffValue);
    addRow->addWidget(addBtn);
    addRow->addWidget(remBtn);
    lay->addLayout(addRow);
    connect(addBtn, &QPushButton::clicked, this, &ReactionSystemEditorDialog::onAddCoefficient);
    connect(remBtn, &QPushButton::clicked, this, &ReactionSystemEditorDialog::onRemoveCoefficient);
    return w;
}

QWidget *ReactionSystemEditorDialog::buildTermsTab()
{
    auto *w = new QWidget(this);
    auto *lay = new QVBoxLayout(w);

    m_termTable = new QTableWidget(0, 2, w);
    m_termTable->setObjectName(QStringLiteral("rx_termTable"));
    m_termTable->setHorizontalHeaderLabels({tr("Name"), tr("Expression")});
    m_termTable->verticalHeader()->setVisible(false);
    m_termTable->horizontalHeader()->setStretchLastSection(false);
    auto *del =
        new openswmmvis::ui::ReactionExpressionDelegate(m_engine, SWMM_RXN_SCOPE_TERM, m_termTable);
    m_termTable->setItemDelegateForColumn(1, del);
    connect(del, &openswmmvis::ui::ReactionExpressionDelegate::validationChanged, this,
            [this](bool ok, const QString &msg, int) { setStatus(ok ? QString() : msg, !ok); });
    connect(m_termTable, &QTableWidget::cellChanged, this, [this](int row, int col) {
        if (m_loading || col != 1 || !m_engine)
            return;
        const QString expr = m_termTable->item(row, col)->text().trimmed();
        if (swmm_reaction_term_set_expr(m_engine, row, expr.toUtf8().constData()) == SWMM_OK) {
            bumpWrites();
            setStatus(QString(), false);
        } else {
            setStatus(tr("Expression rejected — the previous one is "
                         "kept."),
                      true);
            loadTerms();
        }
    });
    openswmmvis::ui::TableClipboard::install(m_termTable);
    lay->addWidget(m_termTable, 1);

    auto *addRow = new QHBoxLayout;
    m_newTermName = new QLineEdit(w);
    m_newTermName->setObjectName(QStringLiteral("rx_newTermName"));
    m_newTermName->setPlaceholderText(tr("Name"));
    auto *addBtn = new QPushButton(tr("&Add"), w);
    addBtn->setObjectName(QStringLiteral("rx_addTermBtn"));
    auto *remBtn = new QPushButton(tr("&Remove"), w);
    remBtn->setObjectName(QStringLiteral("rx_removeTermBtn"));
    addRow->addWidget(m_newTermName, 1);
    addRow->addWidget(addBtn);
    addRow->addWidget(remBtn);
    lay->addLayout(addRow);
    connect(addBtn, &QPushButton::clicked, this, &ReactionSystemEditorDialog::onAddTerm);
    connect(remBtn, &QPushButton::clicked, this, &ReactionSystemEditorDialog::onRemoveTerm);
    return w;
}

QWidget *ReactionSystemEditorDialog::buildExpressionsTab()
{
    auto *w = new QWidget(this);
    auto *lay = new QVBoxLayout(w);
    lay->setSpacing(12);

    auto *track = new QWidget(w);
    track->setObjectName(QStringLiteral("rx_scopeSwitch"));
    track->setAttribute(Qt::WA_StyledBackground);
    auto *segments = new QHBoxLayout(track);
    segments->setContentsMargins(2, 2, 2, 2);
    segments->setSpacing(2);
    m_scopeButtons = new QButtonGroup(this);
    const struct {
        int scope;
        const char *name;
        QString text;
    } scopes[] = {{SWMM_RXN_SCOPE_PIPE, "rx_scopePipe", tr("Pipes and 2D surface")},
                  {SWMM_RXN_SCOPE_TANK, "rx_scopeTank", tr("Tanks")},
                  {SWMM_RXN_SCOPE_SUBSURFACE, "rx_scopeGroundwater", tr("Groundwater")}};
    for (const auto &scope : scopes) {
        auto *button = new QPushButton(scope.text, track);
        button->setObjectName(QString::fromLatin1(scope.name));
        button->setCheckable(true);
        m_scopeButtons->addButton(button, scope.scope);
        segments->addWidget(button);
    }
    m_scopeButtons->button(SWMM_RXN_SCOPE_PIPE)->setChecked(true);
    auto *switchRow = new QHBoxLayout;
    switchRow->addWidget(track);
    switchRow->addStretch(1);
    lay->addLayout(switchRow);

    m_scopeText = new QLabel(w);
    m_scopeText->setObjectName(QStringLiteral("rx_scopeText"));
    m_scopeText->setWordWrap(true);
    lay->addWidget(m_scopeText);

    m_exprTable = new QTableWidget(0, 4, w);
    m_exprTable->setObjectName(QStringLiteral("rx_exprTable"));
    m_exprTable->setHorizontalHeaderLabels(
        {tr("Species"), tr("Scope"), tr("Form"), tr("Expression")});
    m_exprTable->verticalHeader()->setVisible(false);
    const QString formTip = tr("Rate integrates dφ/dt = expression; Equilibrium solves "
                               "0 = expression; Formula assigns φ = expression.");
    m_exprTable->horizontalHeaderItem(2)->setToolTip(formTip);
    m_exprTable->setColumnHidden(1, true); // the switch above names the scope
    m_exprTable->setColumnWidth(0, 174);
    m_exprTable->setColumnWidth(2, 154);
    auto *del =
        new openswmmvis::ui::ReactionExpressionDelegate(m_engine, SWMM_RXN_SCOPE_PIPE, m_exprTable);
    m_exprTable->setItemDelegateForColumn(3, del);
    connect(del, &openswmmvis::ui::ReactionExpressionDelegate::validationChanged, this,
            [this](bool ok, const QString &msg, int) { setStatus(ok ? QString() : msg, !ok); });
    connect(m_exprTable, &QTableWidget::cellChanged, this, [this](int row, int col) {
        if (m_loading || col != 3 || !m_engine)
            return;
        const int species = row / 2;
        const int scope = (row % 2 == 0) ? SWMM_RXN_SCOPE_PIPE : SWMM_RXN_SCOPE_TANK;
        auto *formCombo = qobject_cast<QComboBox *>(m_exprTable->cellWidget(row, 2));
        const QString expr = m_exprTable->item(row, col)->text().trimmed();
        int form = formCombo ? formCombo->currentData().toInt() : SWMM_RXN_FORM_RATE;
        if (expr.isEmpty())
            form = SWMM_RXN_FORM_NONE;
        else if (form == SWMM_RXN_FORM_NONE)
            form = SWMM_RXN_FORM_RATE;
        if (swmm_reaction_expr_set(m_engine, scope, species, form, expr.toUtf8().constData()) ==
            SWMM_OK) {
            bumpWrites();
            setStatus(QString(), false);
            if (formCombo) {
                const int fi = formCombo->findData(form);
                if (fi >= 0)
                    formCombo->setCurrentIndex(fi);
            }
        } else {
            setStatus(tr("Expression rejected — the previous one is "
                         "kept."),
                      true);
            loadExpressions();
        }
    });
    openswmmvis::ui::TableClipboard::install(m_exprTable);
    lay->addWidget(m_exprTable);

    m_groundwaterTable = new QTableWidget(0, LawColumns, w);
    m_groundwaterTable->setObjectName(QStringLiteral("rx_groundwaterTable"));
    m_groundwaterTable->setHorizontalHeaderLabels(
        {tr("Species"), tr("Zone"), tr("Soil"), tr("Form"), tr("Expression")});
    m_groundwaterTable->horizontalHeaderItem(LawForm)->setToolTip(formTip);
    m_groundwaterTable->verticalHeader()->setVisible(false);
    m_groundwaterTable->setColumnWidth(LawSpecies, 116);
    m_groundwaterTable->setColumnWidth(LawZone, 174);
    m_groundwaterTable->setColumnWidth(LawSoil, 174);
    m_groundwaterTable->setColumnWidth(LawForm, 106);
    m_groundwaterTable->horizontalHeaderItem(LawZone)->setToolTip(
        tr("All cells, a cell tag of the mesh, or one cell typed as Cell 12."));
    for (int column = LawSpecies; column <= LawForm; ++column)
        m_groundwaterTable->setItemDelegateForColumn(
            column, new ChoiceDelegate([this, column] { return groundwaterChoices(column); },
                                       column == LawZone, m_groundwaterTable));
    auto *lawDelegate = new openswmmvis::ui::ReactionExpressionDelegate(
        m_engine, SWMM_RXN_SCOPE_SUBSURFACE, m_groundwaterTable);
    m_groundwaterTable->setItemDelegateForColumn(LawExpression, lawDelegate);
    connect(lawDelegate, &openswmmvis::ui::ReactionExpressionDelegate::validationChanged, this,
            [this](bool ok, const QString &msg, int) { setStatus(ok ? QString() : msg, !ok); });
    connect(m_groundwaterTable, &QTableWidget::cellChanged, this,
            &ReactionSystemEditorDialog::editGroundwaterLaw);
    openswmmvis::ui::TableClipboardOptions lawClip;
    lawClip.appendRow = [this] { return appendGroundwaterLaw(); };
    openswmmvis::ui::TableClipboard::install(m_groundwaterTable, lawClip);
    lay->addWidget(m_groundwaterTable);

    for (auto *table : {m_exprTable, m_groundwaterTable}) {
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setAccessibleName(tr("Reaction expressions"));
        table->verticalHeader()->setDefaultSectionSize(28);
        table->horizontalHeader()->setStretchLastSection(true);
        table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        // The card ends with its last row, as long as that fits.
        table->setSizeAdjustPolicy(QAbstractScrollArea::AdjustToContents);
        table->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);
        table->setMinimumHeight(34); // the header alone
    }

    auto *actions = new QHBoxLayout;
    actions->setSpacing(8);
    m_addExpression = new QPushButton(
        openswmmvis::ui::strokeIcon(openswmmvis::ui::gwglyph::kPlus), tr("Add Row"), w);
    m_addExpression->setIconSize(openswmmvis::ui::kButtonIcon);
    m_addExpression->setObjectName(QStringLiteral("rx_addExpression"));
    m_removeExpressions = new QPushButton(tr("Remove Rows"), w);
    m_removeExpressions->setObjectName(QStringLiteral("rx_removeExpressions"));
    m_speciesMenu = new QMenu(m_addExpression);
    actions->addWidget(m_addExpression);
    actions->addWidget(m_removeExpressions);
    actions->addStretch(1);
    lay->addLayout(actions);
    connect(m_addExpression, &QPushButton::clicked, this, [this] {
        if (m_scopeButtons->checkedId() == SWMM_RXN_SCOPE_SUBSURFACE)
            addExpressionRow(-1);
    });
    connect(m_removeExpressions, &QPushButton::clicked, this,
            &ReactionSystemEditorDialog::removeExpressionRows);

    m_variables = new QHBoxLayout;
    m_variables->setSpacing(6);
    lay->addLayout(m_variables);
    lay->addStretch(1);
    connect(m_scopeButtons, &QButtonGroup::idToggled, this, [this](int, bool on) {
        if (on)
            showExpressionScope();
    });
    return w;
}

QWidget *ReactionSystemEditorDialog::buildInitialQualityTab()
{
    auto *w = new QWidget(this);
    auto *lay = new QVBoxLayout(w);

    lay->addWidget(new QLabel(tr("Global initial values:"), w));
    m_initGlobalTable = new QTableWidget(0, 2, w);
    m_initGlobalTable->setObjectName(QStringLiteral("rx_initGlobalTable"));
    m_initGlobalTable->setAccessibleName(tr("Global reaction initial values"));
    m_initGlobalTable->setHorizontalHeaderLabels({tr("Species"), tr("Value")});
    m_initGlobalTable->verticalHeader()->setVisible(false);
    m_initGlobalTable->horizontalHeader()->setStretchLastSection(false);
    m_initGlobalTable->setSelectionMode(QAbstractItemView::NoSelection);
    openswmmvis::ui::TableClipboard::install(m_initGlobalTable);
    lay->addWidget(m_initGlobalTable);

    lay->addWidget(
        new QLabel(tr("Per-node / per-link overrides ([REACTION_QUALITY] NODE|LINK):"), w));
    m_initOverrideTable = new QTableWidget(0, 4, w);
    m_initOverrideTable->setObjectName(QStringLiteral("rx_initOverrideTable"));
    m_initOverrideTable->setAccessibleName(tr("Reaction initial value overrides"));
    m_initOverrideTable->setHorizontalHeaderLabels(
        {tr("Scope"), tr("Element"), tr("Species"), tr("Value")});
    m_initOverrideTable->verticalHeader()->setVisible(false);
    m_initOverrideTable->horizontalHeader()->setStretchLastSection(false);
    openswmmvis::ui::TableClipboardOptions overrideClip;
    overrideClip.appendRow = [this] {
        onAddInitOverride();
        return true;
    };
    openswmmvis::ui::TableClipboard::install(m_initOverrideTable, overrideClip);
    lay->addWidget(m_initOverrideTable, 1);

    auto *btnRow = new QHBoxLayout;
    auto *addBtn = new QPushButton(tr("&Add"), w);
    addBtn->setObjectName(QStringLiteral("rx_addInitBtn"));
    auto *remBtn = new QPushButton(tr("&Remove"), w);
    remBtn->setObjectName(QStringLiteral("rx_removeInitBtn"));
    addBtn->setAutoDefault(false);
    remBtn->setAutoDefault(false);
    btnRow->addWidget(addBtn);
    btnRow->addWidget(remBtn);
    btnRow->addStretch();
    lay->addLayout(btnRow);
    connect(addBtn, &QPushButton::clicked, this, &ReactionSystemEditorDialog::onAddInitOverride);
    connect(remBtn, &QPushButton::clicked, this, &ReactionSystemEditorDialog::onRemoveInitOverride);
    return w;
}

QWidget *ReactionSystemEditorDialog::buildFileTab()
{
    auto *w = new QWidget(this);
    auto *lay = new QVBoxLayout(w);

    m_fileStatus = new QLabel(w);
    m_fileStatus->setObjectName(QStringLiteral("rx_fileStatus"));
    m_fileStatus->setWordWrap(true);
    lay->addWidget(m_fileStatus);

    m_fileEdit = new QPlainTextEdit(w);
    m_fileEdit->setObjectName(QStringLiteral("rx_fileEdit"));
    m_fileEdit->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_fileEdit->setLineWrapMode(QPlainTextEdit::NoWrap);
    new RxnFileHighlighter(m_fileEdit->document(), palette());
    lay->addWidget(m_fileEdit, 1);

    // Debounced dry-run validation while typing (D-GC1).
    auto *debounce = new QTimer(m_fileEdit);
    debounce->setSingleShot(true);
    debounce->setInterval(300);
    connect(debounce, &QTimer::timeout, this, [this]() {
        if (!m_engine || m_loading)
            return;
        const QString text = m_fileEdit->toPlainText();
        if (text.trimmed().isEmpty() || text == m_fileBaseline) {
            m_fileStatus->clear();
            return;
        }
        char err[512] = {};
        if (swmm_reactions_check_text(m_engine, text.toUtf8().constData(), err, 512) == SWMM_OK)
            m_fileStatus->setText(tr("Valid."));
        else
            m_fileStatus->setText(QString::fromUtf8(err));
    });
    connect(m_fileEdit, &QPlainTextEdit::textChanged, this, [this, debounce]() {
        if (!m_loading)
            debounce->start();
    });

    auto *discardBtn = new QPushButton(tr("&Discard text edits"), w);
    discardBtn->setObjectName(QStringLiteral("rx_discardTextBtn"));
    connect(discardBtn, &QPushButton::clicked, this, [this]() { loadFileTab(); });
    lay->addWidget(discardBtn);
    return w;
}

QWidget *ReactionSystemEditorDialog::buildSourcesPlaceholderTab()
{
    auto *w = new QWidget(this);
    auto *lay = new QVBoxLayout(w);
    auto *note = new QLabel(
        tr("MASS uses species mass units/second. CONC uses external water; FLOWPACED adds to arriving water; SETPOINT raises the mixed concentration. Patterns are cyclic; empty pattern means none. Changes apply together when leaving this tab or saving."),
        w);
    note->setObjectName(QStringLiteral("rx_sourcesNote"));
    note->setWordWrap(true);
    lay->addWidget(note);
    auto *pages = new QTabWidget(w);
    lay->addWidget(pages, 1);
    const QList<QPair<QString, QStringList>> specs = {
        {"REACTION_SOURCES", {tr("Type"), tr("Node"), tr("Species"), tr("Value"), tr("Pattern")}},
        {"REACTION_PATTERNS", {tr("Name"), tr("Factors")}},
        {"REACTION_PARAMETERS", {tr("NODE / LINK"), tr("Element"), tr("Parameter"), tr("Value")}},
        {"REACTION_REPORT", {tr("SPECIES"), tr("Name / ALL"), tr("YES / NO")}},
        {"REACTION_WALLS", {tr("NODE / LINK"), tr("Element"), tr("Area (AREA_UNITS)")}}};
    for (const auto &spec : specs) {
        auto *page = new QWidget(pages);
        auto *box = new QVBoxLayout(page);
        auto *table = new QTableWidget(0, spec.second.size(), page);
        table->setObjectName("rx_" + spec.first.toLower() + "Table");
        table->setHorizontalHeaderLabels(spec.second);
        table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        openswmmvis::ui::TableClipboardOptions clip;
        clip.appendRow = [this, table] {
            table->insertRow(table->rowCount());
            m_configurationDirty = true;
            return true;
        };
        openswmmvis::ui::TableClipboard::install(table, clip);
        box->addWidget(table);
        m_configurationTables.insert(spec.first, table);
        connect(table, &QTableWidget::itemChanged, this, [this] {
            if (!m_loading)
                m_configurationDirty = true;
        });
        auto *buttons = new QHBoxLayout;
        auto *add = new QPushButton(tr("Add row"), page);
        auto *remove = new QPushButton(tr("Remove selected"), page);
        add->setObjectName("rx_" + spec.first.toLower() + "Add");
        remove->setObjectName("rx_" + spec.first.toLower() + "Remove");
        connect(add, &QPushButton::clicked, this, [this, table] {
            table->insertRow(table->rowCount());
            m_configurationDirty = true;
        });
        connect(remove, &QPushButton::clicked, this, [this, table] {
            for (int row = table->rowCount() - 1; row >= 0; --row)
                if (table->selectionModel()->isRowSelected(row, QModelIndex())) {
                    table->removeRow(row);
                    m_configurationDirty = true;
                }
        });
        buttons->addWidget(add);
        buttons->addWidget(remove);
        buttons->addStretch();
        box->addLayout(buttons);
        pages->addTab(page, spec.first.mid(9).toLower());
    }
    auto *edit = new QPushButton(tr("Edit configuration"), w);
    edit->setObjectName(QStringLiteral("rx_editSourcesBtn"));
    connect(edit, &QPushButton::clicked, this,
            [this]() { m_tabs->setCurrentIndex(m_fileTabIndex); });
    lay->addWidget(edit);
    return w;
}

// ─────────────────────────────────────────────────────────────────────────────
// Loading
// ─────────────────────────────────────────────────────────────────────────────

QStringList ReactionSystemEditorDialog::speciesNames() const
{
    QStringList out;
    if (!m_engine)
        return out;
    const int n = swmm_reaction_species_count(m_engine);
    for (int i = 0; i < n; ++i) {
        char name[128], units[32];
        int wall = 0;
        double a = 0, r = 0;
        if (swmm_reaction_species_get(m_engine, i, name, 128, &wall, units, 32, &a, &r) == SWMM_OK)
            out << QString::fromUtf8(name);
    }
    return out;
}

void ReactionSystemEditorDialog::reloadAll()
{
    m_loading = true;
    loadOptions();
    loadSpecies();
    loadCoefficients();
    loadTerms();
    loadGroundwaterLaws();
    loadExpressions();
    loadInitialQuality();
    loadFileTab();
    loadConfigurationTables();
    m_loading = false;
}

void ReactionSystemEditorDialog::loadOptions()
{
    if (!m_engine)
        return;
    char v[64];
    auto setCombo = [&](QComboBox *c, const char *key) {
        if (swmm_reaction_option_get(m_engine, key, v, 64) == SWMM_OK) {
            const int i = c->findText(QString::fromUtf8(v));
            if (i >= 0)
                c->setCurrentIndex(i);
        }
    };
    setCombo(m_solverCombo, "SOLVER");
    setCombo(m_couplingCombo, "COUPLING");
    setCombo(m_rateUnitsCombo, "RATE_UNITS");
    setCombo(m_areaUnitsCombo, "AREA_UNITS");
    setCombo(m_wallGeometryCombo, "WALL_GEOMETRY");
    auto setSpin = [&](QDoubleSpinBox *s, const char *key) {
        if (swmm_reaction_option_get(m_engine, key, v, 64) == SWMM_OK)
            s->setValue(QString::fromUtf8(v).toDouble());
    };
    setSpin(m_timestepSpin, "TIMESTEP");
    setSpin(m_patternStepSpin, "PATTERN_TIMESTEP");
    setSpin(m_atolSpin, "ATOL");
    setSpin(m_rtolSpin, "RTOL");
}

void ReactionSystemEditorDialog::loadSpecies()
{
    if (!m_engine)
        return;
    const int n = swmm_reaction_species_count(m_engine);
    m_speciesTable->setRowCount(0);
    for (int i = 0; i < n; ++i) {
        char name[128], units[32];
        int wall = 0;
        double a = 0, r = 0;
        if (swmm_reaction_species_get(m_engine, i, name, 128, &wall, units, 32, &a, &r) != SWMM_OK)
            continue;
        const int row = m_speciesTable->rowCount();
        m_speciesTable->insertRow(row);
        m_speciesTable->setItem(
            row, 0, new QTableWidgetItem(wall ? QStringLiteral("WALL") : QStringLiteral("BULK")));
        m_speciesTable->setItem(row, 1, new QTableWidgetItem(QString::fromUtf8(name)));
        m_speciesTable->setItem(row, 2, new QTableWidgetItem(QString::fromUtf8(units)));
        m_speciesTable->setItem(row, 3, new QTableWidgetItem(QString::number(a)));
        m_speciesTable->setItem(row, 4, new QTableWidgetItem(QString::number(r)));
    }
}

void ReactionSystemEditorDialog::loadCoefficients()
{
    if (!m_engine)
        return;
    const int n = swmm_reaction_coeff_count(m_engine);
    m_coeffTable->setRowCount(0);
    for (int i = 0; i < n; ++i) {
        char name[128];
        int is_param = 0;
        double v = 0;
        if (swmm_reaction_coeff_get(m_engine, i, name, 128, &is_param, &v) != SWMM_OK)
            continue;
        const int row = m_coeffTable->rowCount();
        m_coeffTable->insertRow(row);
        m_coeffTable->setItem(row, 0,
                              new QTableWidgetItem(is_param ? QStringLiteral("PARAMETER")
                                                            : QStringLiteral("CONSTANT")));
        m_coeffTable->setItem(row, 1, new QTableWidgetItem(QString::fromUtf8(name)));
        auto *spin = makeValueSpin(m_coeffTable, -1.0e9, 1.0e9, 8);
        spin->setObjectName(QStringLiteral("rx_coeffValue_%1").arg(i));
        spin->setValue(v);
        connect(spin, &QDoubleSpinBox::valueChanged, this, [this, i](double nv) {
            if (m_loading || !m_engine)
                return;
            if (swmm_reaction_coeff_set_value(m_engine, i, nv) == SWMM_OK)
                bumpWrites();
        });
        m_coeffTable->setCellWidget(row, 2, spin);
    }
}

void ReactionSystemEditorDialog::loadTerms()
{
    if (!m_engine)
        return;
    m_loading = true;
    const int n = swmm_reaction_term_count(m_engine);
    m_termTable->setRowCount(0);
    for (int i = 0; i < n; ++i) {
        char name[128], expr[512];
        if (swmm_reaction_term_get(m_engine, i, name, 128, expr, 512) != SWMM_OK)
            continue;
        const int row = m_termTable->rowCount();
        m_termTable->insertRow(row);
        auto *nameItem = new QTableWidgetItem(QString::fromUtf8(name));
        nameItem->setFlags(nameItem->flags() & ~Qt::ItemIsEditable);
        m_termTable->setItem(row, 0, nameItem);
        m_termTable->setItem(row, 1, new QTableWidgetItem(QString::fromUtf8(expr)));
    }
    m_loading = false;
}

void ReactionSystemEditorDialog::loadExpressions()
{
    if (!m_engine)
        return;
    m_loading = true;
    const QStringList names = speciesNames();
    m_exprTable->setRowCount(0);
    for (int s = 0; s < names.size(); ++s) {
        for (int half = 0; half < 2; ++half) {
            const int scope = (half == 0) ? SWMM_RXN_SCOPE_PIPE : SWMM_RXN_SCOPE_TANK;
            int form = SWMM_RXN_FORM_NONE;
            char expr[512] = {};
            swmm_reaction_expr_get(m_engine, scope, s, &form, expr, 512);

            const int row = m_exprTable->rowCount();
            m_exprTable->insertRow(row);
            auto *spItem = new QTableWidgetItem(names[s]);
            spItem->setFlags(spItem->flags() & ~Qt::ItemIsEditable);
            m_exprTable->setItem(row, 0, spItem);
            auto *scItem =
                new QTableWidgetItem(half == 0 ? tr("Pipes and 2D surface") : tr("Tanks"));
            scItem->setFlags(scItem->flags() & ~Qt::ItemIsEditable);
            m_exprTable->setItem(row, 1, scItem);

            auto *formCombo = new QComboBox(m_exprTable);
            formCombo->setObjectName(QStringLiteral("rx_form_%1_%2").arg(s).arg(half));
            formCombo->addItem(tr("None"), SWMM_RXN_FORM_NONE);
            formCombo->setFrame(false); // reads as the cell's text
            formCombo->addItem(tr("Rate"), SWMM_RXN_FORM_RATE);
            formCombo->addItem(tr("Equilibrium"), SWMM_RXN_FORM_EQUIL);
            formCombo->addItem(tr("Formula"), SWMM_RXN_FORM_FORMULA);
            const int fi = formCombo->findData(form);
            if (fi >= 0)
                formCombo->setCurrentIndex(fi);
            connect(formCombo, &QComboBox::currentIndexChanged, this,
                    [this, s, scope, formCombo, row]() {
                        if (m_loading || !m_engine)
                            return;
                        const int nf = formCombo->currentData().toInt();
                        auto *cell = m_exprTable->item(row, 3);
                        const QString expr = cell ? cell->text().trimmed() : QString();
                        const int rc = swmm_reaction_expr_set(m_engine, scope, s, nf,
                                                              expr.toUtf8().constData());
                        if (rc == SWMM_OK) {
                            bumpWrites();
                            setStatus(QString(), false);
                            if (nf == SWMM_RXN_FORM_NONE) { // the law is gone, and so is its row
                                const QSignalBlocker block(m_exprTable);
                                cell->setText(QString());
                                showExpressionScope();
                            }
                        } else if (nf != SWMM_RXN_FORM_NONE && expr.isEmpty()) {
                            setStatus(tr("Enter an expression for the new "
                                         "form."),
                                      true);
                        } else {
                            setStatus(tr("Form change rejected."), true);
                            loadExpressions();
                        }
                    });
            m_exprTable->setCellWidget(row, 2, formCombo);

            auto *exprItem = new QTableWidgetItem(QString::fromUtf8(expr));
            exprItem->setData(openswmmvis::ui::ReactionExpressionDelegate::ScopeRole, scope);
            exprItem->setFont(openswmmvis::ui::overlayFixedFont(12.5));
            m_exprTable->setItem(row, 3, exprItem);
        }
    }
    m_loading = false;
    showExpressionScope();
}

void ReactionSystemEditorDialog::showExpressionScope()
{
    const int scope = m_scopeButtons->checkedId();
    const bool groundwater = scope == SWMM_RXN_SCOPE_SUBSURFACE;
    m_scopeText->setText(
        groundwater ? tr("Runs in the aquifer under the mesh. Pipe and tank reactions are never "
                         "used here.")
        : scope == SWMM_RXN_SCOPE_TANK
            ? tr("Runs in storage nodes.")
            : tr("Runs in every conduit, and in every wet cell when the 2D surface carries "
                 "reaction species."));
    m_exprTable->setVisible(!groundwater);
    m_groundwaterTable->setVisible(groundwater);

    // The table holds every species twice, pipes then tanks. Show the ones with a law here and
    // offer the rest under Add Row.
    m_speciesMenu->clear();
    for (int row = 0; row < m_exprTable->rowCount(); ++row) {
        const bool here = (row % 2 == 1) == (scope == SWMM_RXN_SCOPE_TANK);
        const auto *form = qobject_cast<QComboBox *>(m_exprTable->cellWidget(row, 2));
        const bool none = form && form->currentData().toInt() == SWMM_RXN_FORM_NONE;
        m_exprTable->setRowHidden(row, !here || none);
        if (here && none)
            m_speciesMenu->addAction( // queued: the new row's editor opens once the menu is gone
                m_exprTable->item(row, 0)->text(), this, [this, row] { addExpressionRow(row); },
                Qt::QueuedConnection);
    }
    const bool readable = m_lawError.isEmpty();
    m_addExpression->setMenu(groundwater ? nullptr : m_speciesMenu);
    m_addExpression->setEnabled(groundwater ? readable && !bulkSpecies(m_engine).isEmpty()
                                            : !m_speciesMenu->isEmpty());
    m_addExpression->setToolTip(
        m_addExpression->isEnabled() ? QString()
        : groundwater && !readable   ? m_lawError
        : groundwater                ? tr("Add a dissolved (BULK) species first.")
        : m_exprTable->rowCount()    ? tr("Every species has an expression here.")
                                     : tr("Add a species first."));
    m_removeExpressions->setEnabled(m_engine && (!groundwater || readable));
    m_groundwaterTable->setEnabled(readable);
    if (groundwater && !readable)
        setStatus(m_lawError, true);

    // The variables the engine accepts in this scope, asked of the engine itself.
    while (auto *item = m_variables->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    QWidget *page = m_scopeText->parentWidget();
    auto *caption = new QLabel(tr("Variables you can use"), page);
    openswmmvis::ui::theme::applyHintRole(caption);
    m_variables->addWidget(caption);
    QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    fixed.setPointSizeF(font().pointSizeF() > 0 ? font().pointSizeF() * 0.92 : 11.0);
    QList<QLabel *> chips;
    for (int i = 0; m_engine && i < swmm_reaction_hydvar_count(); ++i) {
        char name[32]{}, description[256]{}, error[64]{};
        int column = -1;
        if (swmm_reaction_hydvar_get(i, name, sizeof name, description, sizeof description) !=
                SWMM_OK ||
            swmm_reaction_validate_expression(m_engine, scope, name, error, sizeof error,
                                              &column) != SWMM_OK)
            continue;
        auto *chip = new QLabel(QString::fromUtf8(name), page);
        chip->setObjectName(QStringLiteral("rx_variable"));
        chip->setFont(fixed);
        chip->setToolTip(QString::fromUtf8(description));
        chips.append(chip);
    }
    // The soil variables lead; they are what only groundwater has.
    std::stable_partition(chips.begin(), chips.end(), [](const QLabel *chip) {
        return chip->text().startsWith(QLatin1String("GW_"));
    });
    for (auto *chip : chips)
        m_variables->addWidget(chip);
    if (scope == SWMM_RXN_SCOPE_PIPE) {
        // AV is offered only with wall areas on; the 2D surface has no walls.
        const bool area = std::any_of(chips.cbegin(), chips.cend(), [](const QLabel *chip) {
            return chip->text() == QLatin1String("AV");
        });
        auto *note = new QLabel(area ? tr("HRT is 0 here. AV is 0 on the 2D surface.")
                                     : tr("HRT is 0 here."),
                                page);
        openswmmvis::ui::theme::applyHintRole(note);
        m_variables->addWidget(note);
    }
    m_variables->addStretch(1);
}

void ReactionSystemEditorDialog::addExpressionRow(int row)
{
    if (row < 0) {
        if (!appendGroundwaterLaw())
            return;
        const int added = m_groundwaterTable->rowCount() - 1;
        m_groundwaterTable->selectRow(added);
        m_groundwaterTable->editItem(m_groundwaterTable->item(added, LawExpression));
    } else {
        auto *form = qobject_cast<QComboBox *>(m_exprTable->cellWidget(row, 2));
        if (!form)
            return;
        {
            const QSignalBlocker block(form); // the engine takes the form with the expression
            form->setCurrentIndex(form->findData(SWMM_RXN_FORM_RATE));
        }
        showExpressionScope();
        m_exprTable->selectRow(row);
        m_exprTable->editItem(m_exprTable->item(row, 3));
    }
    setStatus(tr("Enter an expression to add this reaction."), false);
}

void ReactionSystemEditorDialog::removeExpressionRows()
{
    if (!m_engine)
        return;
    if (m_scopeButtons->checkedId() == SWMM_RXN_SCOPE_SUBSURFACE) {
        auto laws = m_laws;
        for (int row : selectedRows(m_groundwaterTable))
            laws.removeAt(row);
        writeGroundwaterLaws(laws);
        return;
    }
    QString refused;
    for (int row : selectedRows(m_exprTable)) {
        if (m_exprTable->isRowHidden(row) || m_exprTable->item(row, 3)->text().isEmpty())
            continue;
        if (swmm_reaction_expr_set(m_engine, m_scopeButtons->checkedId(), row / 2,
                                   SWMM_RXN_FORM_NONE, "") == SWMM_OK)
            bumpWrites();
        else
            refused = tr("The engine kept the expression of %1.")
                          .arg(m_exprTable->item(row, 0)->text());
    }
    loadExpressions();
    setStatus(refused, !refused.isEmpty());
}

void ReactionSystemEditorDialog::loadGroundwaterLaws()
{
    m_laws = m_engine ? openswmmvis::assignment::subsurfaceLaws(engineText(m_engine), &m_lawError)
                      : QVector<SubsurfaceLaw>();
    fillGroundwaterTable();
}

void ReactionSystemEditorDialog::fillGroundwaterTable()
{
    const bool loading = m_loading;
    m_loading = true;
    m_groundwaterTable->setRowCount(int(m_laws.size()));
    for (int row = 0; row < m_laws.size(); ++row) {
        const SubsurfaceLaw &law = m_laws[row];
        const QString form = formNames().value(formTokens().indexOf(law.form), law.form);
        const QString texts[LawColumns] = {law.species, zoneText(law), soilText(law), form,
                                           law.expression};
        for (int column = 0; column < LawColumns; ++column) {
            auto *item = m_groundwaterTable->item(row, column);
            if (!item) {
                item = new QTableWidgetItem;
                if (column == LawExpression)
                    item->setFont(openswmmvis::ui::overlayFixedFont(12.5));
                else if (column == LawSpecies) {
                    QFont semibold = font();
                    semibold.setWeight(QFont::DemiBold);
                    item->setFont(semibold);
                }
                m_groundwaterTable->setItem(row, column, item);
            }
            item->setText(texts[column]);
        }
    }
    m_loading = loading;
}

bool ReactionSystemEditorDialog::appendGroundwaterLaw()
{
    const QStringList species = bulkSpecies(m_engine);
    if (species.isEmpty() || !m_lawError.isEmpty())
        return false;
    SubsurfaceLaw law;
    law.zone = SubsurfaceLaw::Unsaturated;
    law.species = species.first();
    m_laws.append(law);
    fillGroundwaterTable();
    return true;
}

QStringList ReactionSystemEditorDialog::groundwaterChoices(int column) const
{
    if (!m_engine)
        return {};
    switch (column) {
    case LawSpecies:
        return bulkSpecies(m_engine);
    case LawZone: {
        int cells = 0;
        if (swmm_2d_cell_count(m_engine, &cells) != SWMM_OK)
            cells = 0;
        QSet<QString> seen;
        for (int cell = 0; cell < cells; ++cell) {
            char tag[1024]{};
            if (swmm_2d_get_triangle_tag(m_engine, cell, tag, sizeof tag) == SWMM_OK && tag[0])
                seen.insert(QString::fromUtf8(tag));
        }
        for (const SubsurfaceLaw &law : m_laws) // cells and tags already used by a law
            if (law.scope != 0)
                seen.insert(zoneText(law));
        QStringList tags(seen.cbegin(), seen.cend());
        tags.sort(Qt::CaseInsensitive);
        return QStringList{zoneText({})} + tags;
    }
    case LawSoil: {
        QStringList soils{tr("Unsaturated"), tr("Saturated")};
        // Laws of one layer run only where the chemistry keeps separate soil layers.
        char chemistry[64]{}, count[64]{};
        int layers = 0;
        if (swmm_gw_transport_option_get(m_engine, "UNSAT_TRANSPORT", chemistry,
                                         sizeof chemistry) == SWMM_OK &&
            qstrcmp(chemistry, "LAYERED") == 0 &&
            swmm_gw2d_option_get(m_engine, "M_LAYERS", count, sizeof count) == SWMM_OK)
            layers = QByteArray(count).toInt();
        for (const SubsurfaceLaw &law : m_laws)
            if (law.zone == SubsurfaceLaw::Layer)
                layers = std::max(layers, law.layer);
        for (int layer = 1; layer <= layers; ++layer)
            soils << layerText(layer);
        return soils;
    }
    case LawForm:
        return formNames();
    default:
        return {};
    }
}

void ReactionSystemEditorDialog::editGroundwaterLaw(int row, int column)
{
    if (m_loading || !m_engine || row >= m_laws.size())
        return;
    const QString text = m_groundwaterTable->item(row, column)->text().trimmed();
    auto laws = m_laws;
    SubsurfaceLaw &law = laws[row];
    const auto numberIn = [&text](const QString &pattern) { // the n of "Cell n", "Soil layer n"
        const QString head = pattern.section(QLatin1String("%1"), 0, 0);
        const QString tail = pattern.section(QLatin1String("%1"), 1);
        return text.startsWith(head, Qt::CaseInsensitive) &&
                       text.endsWith(tail, Qt::CaseInsensitive)
                   ? text.mid(head.size(), text.size() - head.size() - tail.size()).toInt()
                   : 0;
    };
    bool known = true;
    switch (column) {
    case LawSpecies:
        law.species = text;
        known = bulkSpecies(m_engine).contains(text);
        break;
    case LawZone: {
        const bool tag = text != zoneText({}) && groundwaterChoices(LawZone).contains(text);
        const int cell = numberIn(tr("Cell %1"));
        law.scope = cell > 0 ? 2 : tag ? 1 : 0;
        law.cell = cell - 1;
        law.tag = law.scope == 1 ? text : QString();
        known = law.scope != 0 || text == zoneText({});
        break;
    }
    case LawSoil: {
        law.layer = numberIn(tr("Soil layer %1"));
        law.zone = law.layer > 0                ? SubsurfaceLaw::Layer
                   : text == tr("Unsaturated") ? SubsurfaceLaw::Unsaturated
                                                : SubsurfaceLaw::Saturated;
        known = law.layer > 0 || text == soilText(law);
        if (law.layer <= 0)
            law.layer = -1;
        break;
    }
    case LawForm: {
        const auto form = std::max(formNames().indexOf(text), formTokens().indexOf(text));
        known = form >= 0;
        law.form = formTokens().value(form);
        break;
    }
    default:
        law.expression = text;
        break;
    }
    if (!known) {
        setStatus(tr("\"%1\" is not a choice in this column.").arg(text), true);
        fillGroundwaterTable();
        return;
    }
    writeGroundwaterLaws(laws);
}

bool ReactionSystemEditorDialog::writeGroundwaterLaws(const QVector<SubsurfaceLaw> &laws)
{
    const auto complete = [](QVector<SubsurfaceLaw> all) {
        all.removeIf([](const SubsurfaceLaw &law) { return law.expression.isEmpty(); });
        return all;
    };
    const auto wanted = complete(laws);
    if (wanted != complete(m_laws)) {
        const QString text =
            openswmmvis::assignment::withSubsurfaceLaws(engineText(m_engine), wanted);
        char error[1024] = {};
        if (swmm_reactions_apply_text(m_engine, text.toUtf8().constData(), error, sizeof(error)) !=
            SWMM_OK) {
            setStatus(QString::fromUtf8(error), true);
            fillGroundwaterTable(); // the engine kept the old laws
            return false;
        }
        bumpWrites();
    }
    m_laws = laws;
    fillGroundwaterTable();
    setStatus(QString(), false);
    return true;
}

void ReactionSystemEditorDialog::loadInitialQuality()
{
    if (!m_engine)
        return;
    m_loading = true;
    const QStringList names = speciesNames();

    m_initGlobalTable->setRowCount(0);
    for (int s = 0; s < names.size(); ++s) {
        const int row = m_initGlobalTable->rowCount();
        m_initGlobalTable->insertRow(row);
        auto *nameItem = new QTableWidgetItem(names[s]);
        nameItem->setFlags(Qt::ItemIsEnabled);
        m_initGlobalTable->setItem(row, 0, nameItem);
        auto *spin = makeValueSpin(m_initGlobalTable);
        spin->setObjectName(QStringLiteral("rx_initGlobal_%1").arg(s));
        double v = 0;
        swmm_reaction_init_global_get(m_engine, s, &v);
        spin->setValue(v);
        connect(spin, &QDoubleSpinBox::valueChanged, this, [this, s](double nv) {
            if (m_loading || !m_engine)
                return;
            if (swmm_reaction_init_global_set(m_engine, s, nv) == SWMM_OK)
                bumpWrites();
        });
        m_initGlobalTable->setCellWidget(row, 1, spin);
    }

    m_initOverrideTable->setRowCount(0);
    const int n = swmm_reaction_init_elem_count(m_engine);
    for (int i = 0; i < n; ++i) {
        int is_link = 0, elem = -1, sp = -1;
        double v = 0;
        if (swmm_reaction_init_elem_get(m_engine, i, &is_link, &elem, &sp, &v) != SWMM_OK)
            continue;
        onAddInitOverride(); // builds the row widgets
        const int row = m_initOverrideTable->rowCount() - 1;
        if (auto *c = qobject_cast<QComboBox *>(m_initOverrideTable->cellWidget(row, 0))) {
            const int idx = c->findData(is_link);
            if (idx >= 0)
                c->setCurrentIndex(idx);
        }
        // Repopulate the element combo for the (possibly changed) scope.
        if (auto *c = qobject_cast<QComboBox *>(m_initOverrideTable->cellWidget(row, 1))) {
            const int idx = c->findData(elem);
            if (idx >= 0)
                c->setCurrentIndex(idx);
        }
        if (auto *c = qobject_cast<QComboBox *>(m_initOverrideTable->cellWidget(row, 2))) {
            const int idx = c->findData(sp);
            if (idx >= 0)
                c->setCurrentIndex(idx);
        }
        if (auto *sBox = qobject_cast<QDoubleSpinBox *>(m_initOverrideTable->cellWidget(row, 3))) {
            OpenSWMM::Ui::setHydratedValue(sBox, v);
            sBox->setProperty("committedInitialKey", QVariantList{is_link, elem, sp});
        }
    }
    m_loading = false;
}

void ReactionSystemEditorDialog::loadFileTab()
{
    if (!m_engine)
        return;
    const bool was = m_loading;
    m_loading = true;
    m_fileBaseline = engineText(m_engine);
    m_fileEdit->setPlainText(m_fileBaseline);
    m_fileStatus->clear();
    m_loading = was;
}

// ─────────────────────────────────────────────────────────────────────────────
// Mutations
// ─────────────────────────────────────────────────────────────────────────────

void ReactionSystemEditorDialog::onAddSpecies()
{
    if (!m_engine)
        return;
    const QString name = m_newSpeciesName->text().trimmed();
    if (name.isEmpty()) {
        setStatus(tr("Enter a species name."), true);
        return;
    }
    const int rc = swmm_reaction_species_add(
        m_engine, name.toUtf8().constData(), m_newSpeciesKind->currentData().toInt(),
        m_newSpeciesUnits->text().trimmed().toUtf8().constData(), 0.0, 0.0);
    if (rc != SWMM_OK) {
        setStatus(tr("Species '%1' was refused (duplicate or invalid "
                     "name).")
                      .arg(name),
                  true);
        return;
    }
    bumpWrites();
    setStatus(QString(), false);
    m_newSpeciesName->clear();
    reloadAll();
}

void ReactionSystemEditorDialog::onRemoveSpecies()
{
    if (!m_engine)
        return;
    const int row = m_speciesTable->currentRow();
    if (row < 0)
        return;
    const int rc = swmm_reaction_species_remove(m_engine, row);
    if (rc != SWMM_OK) {
        setStatus(tr("Species removal refused — an expression still "
                     "references it."),
                  true);
        return;
    }
    bumpWrites();
    setStatus(QString(), false);
    reloadAll();
}

void ReactionSystemEditorDialog::onAddCoefficient()
{
    if (!m_engine)
        return;
    const QString name = m_newCoeffName->text().trimmed();
    if (name.isEmpty()) {
        setStatus(tr("Enter a coefficient name."), true);
        return;
    }
    if (swmm_reaction_coeff_add(m_engine, name.toUtf8().constData(),
                                m_newCoeffKind->currentData().toInt(),
                                m_newCoeffValue->value()) != SWMM_OK) {
        setStatus(tr("Coefficient '%1' was refused (duplicate name).").arg(name), true);
        return;
    }
    bumpWrites();
    setStatus(QString(), false);
    m_newCoeffName->clear();
    reloadAll();
}

void ReactionSystemEditorDialog::onRemoveCoefficient()
{
    if (!m_engine)
        return;
    const int row = m_coeffTable->currentRow();
    if (row < 0)
        return;
    if (swmm_reaction_coeff_remove(m_engine, row) != SWMM_OK) {
        setStatus(tr("Coefficient removal refused — an expression still "
                     "references it."),
                  true);
        return;
    }
    bumpWrites();
    setStatus(QString(), false);
    reloadAll();
}

void ReactionSystemEditorDialog::onAddTerm()
{
    if (!m_engine)
        return;
    const QString name = m_newTermName->text().trimmed();
    if (name.isEmpty()) {
        setStatus(tr("Enter a term name."), true);
        return;
    }
    if (swmm_reaction_term_add(m_engine, name.toUtf8().constData(), "0") != SWMM_OK) {
        setStatus(tr("Term '%1' was refused (duplicate name).").arg(name), true);
        return;
    }
    bumpWrites();
    setStatus(QString(), false);
    m_newTermName->clear();
    reloadAll();
}

void ReactionSystemEditorDialog::onRemoveTerm()
{
    if (!m_engine)
        return;
    const int row = m_termTable->currentRow();
    if (row < 0)
        return;
    if (swmm_reaction_term_remove(m_engine, row) != SWMM_OK) {
        setStatus(tr("Term removal refused — an expression still references "
                     "it."),
                  true);
        return;
    }
    bumpWrites();
    setStatus(QString(), false);
    reloadAll();
}

void ReactionSystemEditorDialog::onAddInitOverride()
{
    if (!m_engine)
        return;
    const int row = m_initOverrideTable->rowCount();
    m_initOverrideTable->insertRow(row);

    auto *scopeCombo = new QComboBox(m_initOverrideTable);
    scopeCombo->addItem(tr("Node"), 0);
    scopeCombo->addItem(tr("Link"), 1);
    m_initOverrideTable->setCellWidget(row, 0, scopeCombo);

    auto *elemCombo = new QComboBox(m_initOverrideTable);
    m_initOverrideTable->setCellWidget(row, 1, elemCombo);
    auto populateElems = [this, scopeCombo, elemCombo]() {
        const QSignalBlocker blocker(elemCombo);
        const bool link = scopeCombo->currentData().toInt() == 1;
        elemCombo->clear();
        const int n = link ? swmm_link_count(m_engine) : swmm_node_count(m_engine);
        for (int i = 0; i < n; ++i) {
            const char *id = link ? swmm_link_id(m_engine, i) : swmm_node_id(m_engine, i);
            elemCombo->addItem(id ? QString::fromUtf8(id) : QStringLiteral("#%1").arg(i), i);
        }
    };
    populateElems();

    auto *spCombo = new QComboBox(m_initOverrideTable);
    const QStringList names = speciesNames();
    for (int s = 0; s < names.size(); ++s)
        spCombo->addItem(names[s], s);
    m_initOverrideTable->setCellWidget(row, 2, spCombo);

    auto *spin = makeValueSpin(m_initOverrideTable);
    m_initOverrideTable->setCellWidget(row, 3, spin);
    connect(spin, &QDoubleSpinBox::valueChanged, this,
            [this, spin]() { commitInitialOverride(spin); });
    connect(scopeCombo, &QComboBox::currentIndexChanged, this, [this, spin, populateElems]() {
        populateElems();
        commitInitialOverride(spin);
    });
    connect(elemCombo, &QComboBox::currentIndexChanged, this,
            [this, spin]() { commitInitialOverride(spin); });
    connect(spCombo, &QComboBox::currentIndexChanged, this,
            [this, spin]() { commitInitialOverride(spin); });
    refreshInitialOverrideAccessibility();
}

void ReactionSystemEditorDialog::refreshInitialOverrideAccessibility()
{
    for (int row = 0; row < m_initOverrideTable->rowCount(); ++row) {
        for (int col = 0; col < m_initOverrideTable->columnCount(); ++col) {
            auto *editor = m_initOverrideTable->cellWidget(row, col);
            if (!editor)
                continue;
            const QString label = tr("Override row %1, %2")
                                      .arg(row + 1)
                                      .arg(m_initOverrideTable->horizontalHeaderItem(col)->text());
            editor->setAccessibleName(label);
            editor->setAccessibleDescription(
                tr("%1. Each element and species combination must be unique. Changes apply immediately.")
                    .arg(label));
        }
    }
}

void ReactionSystemEditorDialog::commitInitialOverride(QDoubleSpinBox *spin)
{
    if (m_loading || !m_engine)
        return;
    int row = -1;
    for (int i = 0; i < m_initOverrideTable->rowCount(); ++i)
        if (m_initOverrideTable->cellWidget(i, 3) == spin) {
            row = i;
            break;
        }
    if (row < 0)
        return;
    auto *scope = qobject_cast<QComboBox *>(m_initOverrideTable->cellWidget(row, 0));
    auto *element = qobject_cast<QComboBox *>(m_initOverrideTable->cellWidget(row, 1));
    auto *species = qobject_cast<QComboBox *>(m_initOverrideTable->cellWidget(row, 2));
    auto refuse = [this, row](QWidget *field, const QString &message) {
        setStatus(tr("Override row %1: %2").arg(row + 1).arg(message), true);
        field->setAccessibleDescription(tr("%1. %2").arg(field->accessibleName(), message));
        field->setFocus(Qt::OtherFocusReason);
    };
    if (!scope || !element || !species || scope->currentIndex() < 0 ||
        element->currentIndex() < 0 || species->currentIndex() < 0) {
        refuse(spin, tr("Select a scope, element and species before saving the value."));
        return;
    }
    const QVariantList key{scope->currentData().toInt(), element->currentData().toInt(),
                           species->currentData().toInt()};
    for (int i = 0; i < m_initOverrideTable->rowCount(); ++i) {
        if (i == row)
            continue;
        auto *sc = qobject_cast<QComboBox *>(m_initOverrideTable->cellWidget(i, 0));
        auto *ec = qobject_cast<QComboBox *>(m_initOverrideTable->cellWidget(i, 1));
        auto *pc = qobject_cast<QComboBox *>(m_initOverrideTable->cellWidget(i, 2));
        if (sc && ec && pc && sc->currentIndex() >= 0 && ec->currentIndex() >= 0 &&
            pc->currentIndex() >= 0 &&
            QVariantList{sc->currentData(), ec->currentData(), pc->currentData()} == key) {
            refuse(element, tr("This element and species already appear in row %1.").arg(i + 1));
            return;
        }
    }
    auto findKey = [this](const QVariantList &wanted, double *value) {
        if (wanted.size() != 3)
            return -1;
        for (int i = 0; i < swmm_reaction_init_elem_count(m_engine); ++i) {
            int scope = -1, element = -1, species = -1;
            double current = 0;
            if (swmm_reaction_init_elem_get(m_engine, i, &scope, &element, &species, &current) ==
                    SWMM_OK &&
                QVariantList{scope, element, species} == wanted) {
                if (value)
                    *value = current;
                return i;
            }
        }
        return -1;
    };
    const QVariantList oldKey = spin->property("committedInitialKey").toList();
    double existing = 0;
    const int target = findKey(key, &existing);
    if (target >= 0 && oldKey != key) {
        refuse(
            element,
            tr("This element and species already have a saved override. Reopen the dialog to review it."));
        return;
    }
    const double desired = OpenSWMM::Ui::preciseValue(spin);
    if (target < 0 || existing != desired) {
        const int status = swmm_reaction_init_elem_set(m_engine, key[0].toInt(), key[1].toInt(),
                                                       key[2].toInt(), desired);
        if (status != SWMM_OK) {
            refuse(
                spin,
                tr("The engine refused this value (error %1); the draft is retained.").arg(status));
            return;
        }
        bumpWrites();
    }
    // Identity changes replace the previously committed key, never a table
    // position. Draft rows and deleted rows need not match engine ordering.
    if (!oldKey.isEmpty() && oldKey != key) {
        const int previous = findKey(oldKey, nullptr);
        if (previous >= 0) {
            const int status = swmm_reaction_init_elem_remove(m_engine, previous);
            if (status != SWMM_OK) {
                refuse(
                    element,
                    tr("The new value was saved but the previous override could not be removed (error %1). Reopen the dialog to review both entries.")
                        .arg(status));
                return;
            }
            bumpWrites();
        }
    }
    spin->setProperty("committedInitialKey", key);
    refreshInitialOverrideAccessibility();
    setStatus(QString(), false);
}

void ReactionSystemEditorDialog::onRemoveInitOverride()
{
    if (!m_engine)
        return;
    const int row = m_initOverrideTable->currentRow();
    if (row < 0)
        return;
    auto *spin = qobject_cast<QDoubleSpinBox *>(m_initOverrideTable->cellWidget(row, 3));
    const QVariantList key = spin ? spin->property("committedInitialKey").toList() : QVariantList{};
    for (int i = 0; key.size() == 3 && i < swmm_reaction_init_elem_count(m_engine); ++i) {
        int scope = -1, element = -1, species = -1;
        double value = 0;
        if (swmm_reaction_init_elem_get(m_engine, i, &scope, &element, &species, &value) !=
            SWMM_OK) {
            setStatus(tr("Could not read the saved override. The row has been retained."), true);
            return;
        }
        if (QVariantList{scope, element, species} != key)
            continue;
        if (swmm_reaction_init_elem_remove(m_engine, i) != SWMM_OK) {
            setStatus(tr("Could not remove the saved override. The row has been retained."), true);
            return;
        }
        bumpWrites();
        break;
    }
    m_initOverrideTable->removeRow(row);
    refreshInitialOverrideAccessibility();
    setStatus(QString(), false);
}

// ─────────────────────────────────────────────────────────────────────────────
// File tab sync + save + binding
// ─────────────────────────────────────────────────────────────────────────────

void ReactionSystemEditorDialog::onTabChanged(int index)
{
    if (m_loading) {
        m_lastTabIndex = index;
        return;
    }
    if (m_gatingBack)
        return;
    if (m_lastTabIndex == m_sourcesTabIndex && index != m_sourcesTabIndex) {
        if (!applyConfigurationTables()) {
            m_gatingBack = true;
            m_tabs->setCurrentIndex(m_sourcesTabIndex);
            m_gatingBack = false;
            return;
        }
        reloadAll();
    }
    if (index == m_sourcesTabIndex && m_lastTabIndex != m_fileTabIndex)
        loadConfigurationTables();
    if (index == m_fileTabIndex) {
        // Entering: regenerate from engine state so structured edits are
        // always visible (D-GC1) — unless we are bouncing back from a
        // failed apply, where reloading would destroy the user's text
        // and the diagnostic they need to fix it.
        if (!m_gatingBack)
            loadFileTab();
    } else if (m_lastTabIndex == m_fileTabIndex) {
        // Leaving: apply edits; failure gates the switch.
        if (!applyFileTab()) {
            m_gatingBack = true;
            m_tabs->setCurrentIndex(m_fileTabIndex);
            m_gatingBack = false;
            m_lastTabIndex = m_fileTabIndex;
            return;
        }
        reloadAll();
    }
    m_lastTabIndex = index;
}

void ReactionSystemEditorDialog::loadConfigurationTables()
{
    const bool loading = m_loading;
    m_loading = true;
    for (auto *table : m_configurationTables)
        table->setRowCount(0);
    QString section;
    for (QString line : engineText(m_engine).split('\n')) {
        line = line.section(';', 0, 0).trimmed();
        if (line.startsWith('[')) {
            section = line.mid(1, line.size() - 2).toUpper();
            continue;
        }
        auto *table = m_configurationTables.value(section, nullptr);
        if (!table || line.isEmpty())
            continue;
        auto fields = line.split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
        if (section == "REACTION_PATTERNS" && fields.size() > 1)
            fields = {fields[0], fields.mid(1).join(' ')};
        const int row = table->rowCount();
        table->insertRow(row);
        for (int col = 0; col < table->columnCount(); ++col)
            table->setItem(row, col, new QTableWidgetItem(fields.value(col)));
    }
    m_configurationDirty = false;
    m_loading = loading;
}

bool ReactionSystemEditorDialog::applyConfigurationTables()
{
    if (!m_engine || !m_configurationDirty)
        return true;
    QString result, section;
    for (const QString &line : engineText(m_engine).split('\n')) {
        const auto trimmed = line.trimmed();
        if (trimmed.startsWith('['))
            section = trimmed.mid(1, trimmed.size() - 2).toUpper();
        if (!m_configurationTables.contains(section))
            result += line + '\n';
    }
    for (auto it = m_configurationTables.cbegin(); it != m_configurationTables.cend(); ++it) {
        result += "\n[" + it.key() + "]\n";
        auto *table = it.value();
        for (int row = 0; row < table->rowCount(); ++row) {
            QStringList fields;
            bool any = false;
            for (int col = 0; col < table->columnCount(); ++col) {
                const auto *item = table->item(row, col);
                auto value = item ? item->text().trimmed() : QString();
                any |= !value.isEmpty();
                // Keep required empty cells visible to validation rather than shifting columns.
                if (value.isEmpty() && col < table->columnCount() - 1)
                    value = "*";
                fields << value;
            }
            if (any)
                result += fields.join(' ').trimmed() + '\n';
        }
    }
    char error[1024] = {};
    if (swmm_reactions_apply_text(m_engine, result.toUtf8().constData(), error, sizeof(error)) !=
        SWMM_OK) {
        setStatus(QString::fromUtf8(error), true);
        return false;
    }
    bumpWrites();
    m_configurationDirty = false;
    setStatus(QString(), false);
    return true;
}

bool ReactionSystemEditorDialog::applyFileTab()
{
    if (!m_engine || !m_fileEdit)
        return true;
    const QString text = m_fileEdit->toPlainText();
    if (text == m_fileBaseline)
        return true; // untouched: zero calls
    char err[512] = {};
    if (swmm_reactions_apply_text(m_engine, text.toUtf8().constData(), err, 512) != SWMM_OK) {
        m_fileStatus->setText(QString::fromUtf8(err));
        setStatus(QString::fromUtf8(err), true);
        return false;
    }
    bumpWrites();
    m_fileBaseline = engineText(m_engine);
    setStatus(QString(), false);
    return true;
}

void ReactionSystemEditorDialog::onSave()
{
    if (!m_engine)
        return;
    if (m_tabs->currentIndex() == m_fileTabIndex && !applyFileTab())
        return;
    if (m_tabs->currentIndex() == m_sourcesTabIndex && !applyConfigurationTables())
        return;

    if (swmm_process_component_find(m_engine, kReactionsId) < 0) {
        // G-D1: one-step "create component + config file".
        const auto rc =
            QMessageBox::question(this, tr("Create reactions component"),
                                  tr("No reactions component is bound to this model. Register "
                                     "one and create its config file (model.rxn beside the "
                                     "project input)?"));
        if (rc != QMessageBox::Yes)
            return;
        if (swmm_process_component_register(m_engine, kReactionsId, "model.rxn") != SWMM_OK) {
            setStatus(tr("Component registration failed."), true);
            return;
        }
        bumpWrites();
    }
    if (swmm_reactions_save(m_engine, nullptr) == SWMM_OK) {
        setStatus(tr("Saved."), false);
        bumpWrites();
        refreshBinding();
    } else {
        setStatus(tr("Save failed — is a config path bound?"), true);
    }
}

void ReactionSystemEditorDialog::refreshBinding()
{
    if (!m_engine)
        return;
    const int i = swmm_process_component_find(m_engine, kReactionsId);
    if (i >= 0) {
        char id[128], cfg[512], res[512];
        if (swmm_process_component_get(m_engine, i, id, 128, cfg, 512, res, 512) == SWMM_OK) {
            const QString path = QString::fromUtf8(*res ? res : cfg);
            setWindowTitle(tr("Reaction System: %1").arg(QFileInfo(path).fileName()));
            return;
        }
    }
    setWindowTitle(tr("Reaction System: (no file bound)"));
}

void ReactionSystemEditorDialog::setStatus(const QString &msg, bool error)
{
    m_statusLabel->setText(msg);
    m_statusLabel->setStyleSheet(error ? openswmmvis::ui::theme::errorTextStyle() : QString());
}

} // namespace OpenSWMMVis
