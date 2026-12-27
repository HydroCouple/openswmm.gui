/**
 * @file      groundwaterchemistrypage.cpp
 * @brief     Reactions, starting values, sorption and dispersion of one aquifer zone.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/panels/groundwaterchemistrypage.h"

#include "assignment/groundwatertransportassignment.h"
#include "layers/speciesattributes.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "map/mapundostack.h"
#include "ui/panels/groundwaterpanelwidgets.h"
#include "ui/panels/groundwaterundo.h"
#include "ui/theme/themehelpers.h"
#include "ui/theme/thememanager.h"
#include "ui/widgets/flowlayout.h"
#include "ui/widgets/overlaychrome.h"
#include "ui/widgets/reactionexpressionedit.h"

#include <openswmm/engine/openswmm_gw_transport.h>
#include <openswmm/engine/openswmm_reactions.h>

#include <QApplication>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <vector>

namespace openswmmvis::ui
{
using OpenSWMMVis::Species::speciesDisplayLabel;
using assignment::SubsurfaceLaw;
using assignment::subsurfaceLaws;
using assignment::withSubsurfaceLaws;

namespace
{
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

QString reactionText(SWMM_Engine e)
{
    int need = 0;
    if (swmm_reactions_serialize(e, nullptr, 0, &need) != SWMM_OK || need <= 1)
        return {};
    std::vector<char> buffer(static_cast<std::size_t>(need));
    return swmm_reactions_serialize(e, buffer.data(), need, &need) == SWMM_OK
               ? QString::fromUtf8(buffer.data())
               : QString();
}

QString applyReactionText(SWMM_Engine e, const QString &text)
{
    char error[1024]{};
    if (swmm_reactions_apply_text(e, text.toUtf8().constData(), error, sizeof error) == SWMM_OK)
        return {};
    return error[0] ? QString::fromUtf8(error)
                    : GroundwaterChemistryPage::tr("The engine refused the reaction laws.");
}

bool transportReacts(SWMM_Engine e)
{
    char value[32]{};
    return swmm_gw_transport_option_get(e, "TRANSPORT_MSX", value, sizeof value) == SWMM_OK &&
           QString::fromUtf8(value).trimmed().compare(QLatin1String("YES"), Qt::CaseInsensitive) == 0;
}

QString numberText(double v)
{
    return std::isfinite(v) ? QString::number(v, 'g', 10) : QString();
}

/*! The two bands of soil under a line of ground, with rounded corners. */
class SoilBox final : public QWidget
{
public:
    SoilBox(PanelButton *unsaturated, PanelButton *saturated)
    {
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 3, 0, 0);
        layout->setSpacing(0);
        layout->addWidget(unsaturated);
        layout->addWidget(saturated);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(ThemeManager::instance()->colors().success);
        p.drawRoundedRect(rect(), 8, 8);
    }
};

/*! Species declared as bulk reaction species; a pollutant or a wall species has no soil law. */
QSet<QString> bulkReactionSpecies(SWMM_Engine e)
{
    QSet<QString> names;
    const int count = swmm_reaction_species_count(e);
    for (int i = 0; i < count; ++i) {
        char name[256]{}, units[64]{};
        int wall = 0;
        double atol = 0, rtol = 0;
        if (swmm_reaction_species_get(e, i, name, sizeof name, &wall, units, sizeof units, &atol,
                                      &rtol) == SWMM_OK &&
            !wall)
            names.insert(QString::fromUtf8(name));
    }
    return names;
}

/*! What the tables start a new row from. */
QVector<double> startValues(GroundwaterChemistryPage::Section section)
{
    if (section == GroundwaterChemistryPage::Section::GwParams)
        return {2650.0, 880.0, 2.0, 0.0, 1.0, 0.1, 1.0e-9, 1.0e-9, 0.065};
    if (section == GroundwaterChemistryPage::Section::GwSorption)
        return {0.0, kNaN};
    return {0.0};
}

/*! The expression editor framed like the number fields beside it. */
QString expressionStyle()
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    return QStringLiteral("QTextEdit { background: %1; color: %4; border: 1px solid %2; "
                          "border-radius: 6px; "
                          "padding: 0px 4px; } QTextEdit:focus { border: 2px solid %3; "
                          "padding: 0px 3px; }")
        .arg(c.surfaceRaised.name(), c.controlBorder.name(), c.focusRing.name(), c.text.name());
}
} // namespace

GroundwaterChemistryPage::GroundwaterChemistryPage(QWidget *parent) : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);
    m_chips = new QWidget;
    m_chips->setObjectName("gwChemZones");
    new FlowLayout(m_chips, 5);
    layout->addWidget(m_chips);

    auto *speciesRow = new QHBoxLayout;
    speciesRow->setSpacing(10);
    auto *speciesLabel = captionLabel(tr("&Species"));
    m_species = new PanelComboBox;
    m_species->setObjectName("gwChemSpecies");
    speciesLabel->setBuddy(m_species);
    speciesRow->addWidget(speciesLabel);
    speciesRow->addWidget(m_species, 1);
    layout->addLayout(speciesRow);

    // The soil itself is the choice of what the reactions below are for.
    m_unsaturated = new PanelButton(PanelButton::Soil, tr("Unsaturated soil"));
    m_unsaturated->setObjectName("gwChemUnsaturated");
    m_unsaturated->setColor(QColor(0xE8, 0xC9, 0x8F));
    m_saturated = new PanelButton(PanelButton::Soil, tr("Saturated soil"));
    m_saturated->setObjectName("gwChemSaturated");
    m_saturated->setColor(QColor(0x8C, 0xC0, 0xE6));
    layout->addWidget(new SoilBox(m_unsaturated, m_saturated));

    m_layerRow = new QWidget;
    auto *layerRow = new QHBoxLayout(m_layerRow);
    layerRow->setContentsMargins(0, 0, 0, 0);
    layerRow->setSpacing(10);
    auto *layerLabel = captionLabel(tr("Soil la&yer"));
    m_layer = new PanelComboBox;
    m_layer->setObjectName("gwChemLayer");
    layerLabel->setBuddy(m_layer);
    layerRow->addWidget(layerLabel);
    layerRow->addWidget(m_layer, 1);
    layout->addWidget(m_layerRow);

    auto *lawHead = new QHBoxLayout;
    lawHead->setSpacing(8);
    m_lawTitle = headingLabel("gwChemTitle");
    m_lawTitle->setWordWrap(true); // gives way to the buttons
    auto *system = new QPushButton(tr("&Reaction System"));
    system->setObjectName("gwChemSystem");
    system->setToolTip(tr("Species, coefficients and terms that every reaction shares."));
    m_addLaw = new QPushButton(strokeIcon(gwglyph::kPlus), tr("&Add"));
    m_addLaw->setObjectName("gwChemSetLaw");
    m_addLaw->setIconSize(kButtonIcon);
    m_addLaw->setToolTip(tr("Add a reaction of the chosen species to this part of the soil."));
    lawHead->addWidget(m_lawTitle, 1);
    for (QPushButton *b : {system, m_addLaw}) {
        b->setAutoDefault(false);
        b->setStyleSheet("QPushButton { padding-left: 8px; padding-right: 8px; }");
        lawHead->addWidget(b);
    }
    layout->addLayout(lawHead);
    m_lawHost = new QWidget;
    m_lawRows = new QVBoxLayout(m_lawHost);
    m_lawRows->setContentsMargins(0, 0, 0, 0);
    m_lawRows->setSpacing(6);
    layout->addWidget(m_lawHost);
    m_noLaws = new QLabel(tr("Species are carried through this soil but do not react. Pipe and "
                             "tank reactions are not used here."));
    m_noLaws->setObjectName("gwChemNoLaws");
    m_noLaws->setWordWrap(true);
    theme::applyHintRole(m_noLaws);
    layout->addWidget(m_noLaws);

    layout->addWidget(ruleLine());
    auto *grid = new FieldGrid(2, 8);
    layout->addWidget(grid);
    addField(grid, Section::GwInitialQuality, 0, SubsurfaceLaw::Unsaturated,
             tr("Unsaturated start"), tr("Concentration at the start of the run."));
    addField(grid, Section::GwInitialQuality, 0, SubsurfaceLaw::Saturated, tr("Saturated start"),
             tr("Concentration at the start of the run."));
    addField(grid, Section::GwSorption, 0, -1, tr("Sorption Kd (L/kg)"),
             tr("Linear partition coefficient."));
    addField(grid, Section::GwSorption, 1, -1, tr("Decay (1/day)"),
             tr("First-order decay. Blank uses the pollutant's decay."));
    addField(grid, Section::GwParams, 4, -1, tr("Dispersivity along (m)"),
             tr("Spreading along the flow, for every species."));
    addField(grid, Section::GwParams, 5, -1, tr("Dispersivity across (m)"),
             tr("Spreading across the flow, for every species."));
    m_inherited = new QLabel;
    m_inherited->setObjectName("gwChemInherited");
    m_inherited->setWordWrap(true);
    theme::applyHintRole(m_inherited);
    layout->addWidget(m_inherited);
    m_note = new QLabel;
    m_note->setObjectName("gwChemNote");
    m_note->setWordWrap(true);
    theme::applyHintRole(m_note);
    layout->addWidget(m_note);

    auto *more = new PanelButton(PanelButton::Disclosure, tr("Soil solids, diffusion and heat"));
    more->setObjectName("gwChemMore");
    layout->addWidget(more);
    auto *solids = new FieldGrid(2, 8);
    layout->addWidget(solids);
    addField(solids, Section::GwParams, 0, -1, tr("Grain density (kg/m³)"), {});
    addField(solids, Section::GwParams, 1, -1, tr("Grain heat capacity (J/kg/K)"), {});
    addField(solids, Section::GwParams, 2, -1, tr("Grain conductivity (W/m/K)"), {});
    addField(solids, Section::GwParams, 3, -1, tr("Grain surface area (m²/kg)"), {});
    addField(solids, Section::GwParams, 6, -1, tr("Molecular diffusion (m²/s)"), {});
    addField(solids, Section::GwParams, 7, -1, tr("Vapor diffusion (m²/s)"), {});
    addField(solids, Section::GwParams, 8, -1, tr("Geothermal flux (W/m²)"),
             tr("The deep temperature in °C when the deep boundary is a fixed temperature."));
    solids->hide();
    connect(more, &QAbstractButton::toggled, solids, &QWidget::setVisible);

    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] {
        for (auto *edit : m_lawHost->findChildren<ReactionExpressionEdit *>())
            edit->setStyleSheet(expressionStyle());
    });
    connect(m_species, &QComboBox::currentIndexChanged, this, [this] {
        m_draft.clear();
        syncAll();
    });
    connect(m_unsaturated, &QAbstractButton::clicked, this, [this] {
        setPart(m_layer->currentIndex() > 0 ? SubsurfaceLaw::Layer : SubsurfaceLaw::Unsaturated,
                std::max(1, m_layer->currentIndex()));
    });
    connect(m_saturated, &QAbstractButton::clicked, this,
            [this] { setPart(SubsurfaceLaw::Saturated); });
    connect(m_layer, &QComboBox::activated, this, [this](int index) {
        setPart(index > 0 ? SubsurfaceLaw::Layer : SubsurfaceLaw::Unsaturated, std::max(1, index));
    });
    connect(m_addLaw, &QPushButton::clicked, this, &GroundwaterChemistryPage::addLaw);
    connect(system, &QPushButton::clicked, this,
            &GroundwaterChemistryPage::reactionSystemRequested);
}

void GroundwaterChemistryPage::addField(FieldGrid *grid, Section section, int index, int zone,
                                        const QString &caption, const QString &tip)
{
    auto *edit = new QLineEdit;
    edit->setObjectName(QStringLiteral("gwChem_%1_%2").arg(int(section)).arg(index) +
                        (zone == SubsurfaceLaw::Unsaturated ? "_unsat" : ""));
    edit->setFont(overlayFixedFont(12.5));
    edit->setAccessibleName(caption);
    edit->setProperty("gwTip", tip);
    m_fields.append({section, index, zone, caption, grid->add(caption, edit), edit});
    connect(edit, &QLineEdit::editingFinished, this, [this, section, index, zone, edit] {
        if (!edit->isModified())
            return;
        edit->setModified(false);
        const QString text = edit->text().trimmed();
        bool ok = false;
        const double v = text.toDouble(&ok);
        if (!text.isEmpty() && (!ok || !std::isfinite(v))) {
            syncFields(); // the stored value comes back
            emit message(tr("\"%1\" is not a number. The value was not changed.").arg(text), true);
            return;
        }
        setValue(section, index, text.isEmpty() ? kNaN : v, zone);
    });
}

void GroundwaterChemistryPage::setContext(SWMMModelLayer *model, MapCanvas *canvas,
                                          SWMM2DMeshLayer *mesh)
{
    if (model != m_model) { // the expression editors check against one engine
        m_lawContent.clear();
        qDeleteAll(m_lawHost->findChildren<QWidget *>(Qt::FindDirectChildrenOnly));
    }
    m_model = model;
    m_canvas = canvas;
    m_mesh = mesh;
}

void GroundwaterChemistryPage::setZones(const QVector<Zone> &zones, int current)
{
    QStringList content;
    for (const Zone &zone : zones)
        content << zone.name << zone.color.name(QColor::HexArgb);
    if (content != m_zoneContent) {
        m_zoneContent = content;
        qDeleteAll(m_chips->findChildren<PanelButton *>());
        for (int i = 0; i < zones.size(); ++i) {
            auto *chip = new PanelButton(PanelButton::Chip);
            chip->setText(QString(zones[i].name).replace('&', "&&"));
            chip->setObjectName(QStringLiteral("gwChemZone_%1").arg(i));
            chip->setColor(zones[i].color);
            m_chips->layout()->addWidget(chip);
            chip->show();
            connect(chip, &QAbstractButton::clicked, this, [this, i] {
                emit zoneChosen(i);
            });
        }
    }
    const auto chips = m_chips->findChildren<PanelButton *>();
    for (PanelButton *chip : chips)
        chip->setChecked(chip->objectName() == QStringLiteral("gwChemZone_%1").arg(current));
}

void GroundwaterChemistryPage::setTarget(const Target &target)
{
    if (target.name != m_target.name)
        m_draft.clear();
    m_target = target;
    const int listed = target.layers > 1 ? target.layered ? target.layers + 1 : 1 : 0;
    if (listed != m_layer->count() || target.layers != m_layer->property("gwLayers").toInt()) {
        const QSignalBlocker block(m_layer);
        m_layer->clear();
        m_layer->setProperty("gwLayers", target.layers);
        // The engine takes values for one layer only when it also carries species by layer.
        m_layer->setEnabled(target.layered);
        m_layer->setToolTip(target.layered
                                ? QString()
                                : tr("To set one layer, choose Separate soil layers for the "
                                     "unsaturated chemistry in Model Settings."));
        if (target.layers > 1) {
            m_layer->addItem(tr("All %1 layers").arg(target.layers));
            for (int i = 1; target.layered && i <= target.layers; ++i)
                m_layer->addItem(i == 1               ? tr("Layer 1, at the surface")
                                 : i == target.layers ? tr("Layer %1, at the water table").arg(i)
                                                      : tr("Layer %1").arg(i));
        }
    }
    if (m_part == SubsurfaceLaw::Layer && (!target.layered || m_layerNumber > target.layers))
        m_part = SubsurfaceLaw::Unsaturated;
    syncAll();
}

QString GroundwaterChemistryPage::species() const
{
    return m_species->currentData().toString();
}

void GroundwaterChemistryPage::setSpecies(const QString &species)
{
    m_species->setCurrentIndex(m_species->findData(species));
}

void GroundwaterChemistryPage::setPart(int zone, int layer)
{
    m_part = zone;
    m_layerNumber = layer;
    m_draft.clear();
    syncAll();
}

QString GroundwaterChemistryPage::blocked() const
{
    if (!m_lock.isEmpty())
        return m_lock;
    if (!m_model || !m_model->engine() || !m_mesh)
        return tr("No 2D mesh is active.");
    return m_target.scope < 0 ? tr("Choose a zone that has an aquifer row.") : QString();
}

void GroundwaterChemistryPage::refresh(const QString &lockReason)
{
    m_lock = lockReason;
    SWMM_Engine engine = m_model ? m_model->engine() : nullptr;
    m_params.clear();
    m_sorption.clear();
    m_start.clear();
    m_laws.clear();
    m_lawError.clear();
    m_units.clear();
    m_reactionSpecies.clear();
    QStringList names;
    if (engine) {
        const auto read = [engine](Section section, QList<Row> *rows) {
            Mesh2DSectionRowModel model(section);
            if (model.load(engine).isEmpty())
                *rows = model.loadedRows();
            return model.names();
        };
        read(Section::GwParams, &m_params);
        read(Section::GwSorption, &m_sorption);
        names = read(Section::GwInitialQuality, &m_start);
        m_laws = subsurfaceLaws(reactionText(engine), &m_lawError);
        m_reactionSpecies = bulkReactionSpecies(engine);
        for (const auto &s : assignment::groundwaterTransportSpecies(engine))
            m_units.insert(s.id, concentrationUnit(s.id, s.nativeConcUnits));
    }
    {
        const QSignalBlocker block(m_species);
        const QString current = species();
        m_species->clear();
        for (const QString &name : std::as_const(names)) {
            const QString label = speciesDisplayLabel(name);
            m_species->addItem(label != name                      ? label
                               : m_reactionSpecies.contains(name) ? tr("%1 (reaction species)").arg(name)
                                                                  : tr("%1 (pollutant)").arg(name),
                               name);
        }
        m_species->setCurrentIndex(std::max(0, m_species->findData(current)));
    }
    syncAll();
}

void GroundwaterChemistryPage::syncAll()
{
    SWMM_Engine engine = m_model ? m_model->engine() : nullptr;
    QString note = !m_lawError.isEmpty() ? m_lawError
                   : m_species->count() == 0
                       ? tr("No species is carried in groundwater. Add a pollutant or a reaction "
                            "species, then turn on groundwater transport in Model Settings.")
                   : engine && !transportReacts(engine) && !m_laws.isEmpty()
                       ? tr("Groundwater reactions are off, so these laws do not run. Turn them "
                            "on in Model Settings.")
                       : QString();
    if (m_target.others > 0)
        note += (note.isEmpty() ? "" : "\n") +
                tr("These values also reach cells with tag %1 that have a zone of their own: %2.")
                    .arg(m_target.tag, locale().toString(m_target.others));
    m_note->setText(note);
    m_note->setVisible(!note.isEmpty());
    syncSoil();
    syncLaws();
    syncFields();
}

/*! A starting value of the unsaturated soil is for the chosen layer when there is one. */
QPair<int, int> GroundwaterChemistryPage::startPart(int zone) const
{
    static_assert(SubsurfaceLaw::Saturated == SWMM_GW_ZONE_SAT &&
                  SubsurfaceLaw::Unsaturated == SWMM_GW_ZONE_UNSAT &&
                  SubsurfaceLaw::Layer == SWMM_GW_ZONE_LAYER);
    if (zone < 0)
        zone = m_part;
    if (zone != SubsurfaceLaw::Saturated && m_part == SubsurfaceLaw::Layer)
        return {SubsurfaceLaw::Layer, m_layerNumber};
    return {zone, -1};
}

/*! Whether \p row is for the current species and that part of the soil, whatever its cells. */
bool GroundwaterChemistryPage::matches(const Row &row, Section section, int zone) const
{
    if (section == Section::GwParams)
        return true;
    if (row.name.compare(species(), Qt::CaseInsensitive) != 0)
        return false;
    if (section != Section::GwInitialQuality)
        return true;
    const auto [part, layer] = startPart(zone);
    return row.zone == part && (part != SubsurfaceLaw::Layer || row.layer == layer);
}

QString GroundwaterChemistryPage::commonTag() const
{
    const QStringList &tags = m_target.cellTags;
    return tags.isEmpty() || tags.count(tags.front()) != tags.size() ? QString() : tags.front();
}

/*! The engine takes a cell's row before its tag's and that before the one for all cells, and at
 *  each of them a layer's row before the one for all layers. */
GroundwaterChemistryPage::Shown GroundwaterChemistryPage::shown(Section section, int index,
                                                                int zone) const
{
    const QList<Row> &rows = section == Section::GwParams     ? m_params
                             : section == Section::GwSorption ? m_sorption
                                                              : m_start;
    const bool layered = section == Section::GwInitialQuality &&
                         startPart(zone).first == SubsurfaceLaw::Layer;
    const QString tag = commonTag();
    Shown out;
    QVector<double> own;
    const Row *inherited = nullptr;
    int rank = -1;
    bool someTag = false; // a tag row reaches some of the zone's cells, not all
    for (const Row &row : rows) {
        const bool exact = matches(row, section, zone);
        const bool allLayers = layered && row.zone == SubsurfaceLaw::Unsaturated &&
                               row.name.compare(species(), Qt::CaseInsensitive) == 0;
        if ((!exact && !allLayers) || index >= row.values.size())
            continue;
        const bool mine = row.scope == m_target.scope &&
                          (row.scope == 0 || (row.scope == 1 && row.tag == m_target.tag) ||
                           (row.scope == 2 && m_target.cells.contains(row.cell)));
        const bool tagged = row.scope == 1 && !tag.isEmpty() && row.tag == tag;
        if (mine && exact)
            own << row.values[index];
        else if (mine || tagged || row.scope == 0) {
            const int at = 2 * row.scope + exact;
            if (at >= rank) {
                rank = at;
                inherited = &row;
            }
        } else if (row.scope == 1)
            someTag = someTag || m_target.cellTags.contains(row.tag);
    }
    if (own.isEmpty()) {
        out.varies = someTag && !(inherited && inherited->scope == 2);
        out.inherited = inherited && !out.varies;
        if (out.inherited) {
            out.value = inherited->values[index];
            out.from = layered && inherited->zone == SubsurfaceLaw::Unsaturated
                           ? tr("From all layers")
                       : inherited->scope == 1 ? tr("From tag %1").arg(inherited->tag)
                                               : tr("From All cells");
        }
        return out;
    }
    const bool every = m_target.scope != 2 || own.size() == m_target.cells.size();
    const bool equal = std::all_of(own.cbegin(), own.cend(), [&](double v) {
        return v == own.front() || (std::isnan(v) && std::isnan(own.front()));
    });
    out.own = every && equal;
    out.varies = !out.own;
    out.value = own.front();
    return out;
}

void GroundwaterChemistryPage::syncFields()
{
    const bool editable = blocked().isEmpty();
    const QString unit = m_units.value(species());
    bool gray = false, fromTag = false;
    for (const Field &f : std::as_const(m_fields)) {
        const Shown s = shown(f.section, f.index, f.zone);
        if (f.zone >= 0) {
            const QString name = f.zone == SubsurfaceLaw::Unsaturated && m_part == SubsurfaceLaw::Layer
                                     ? tr("Layer %1 start").arg(m_layerNumber)
                                     : f.caption;
            f.label->setText(unit.isEmpty() ? name : tr("%1 (%2)").arg(name, unit));
        }
        if (f.edit->hasFocus() && f.edit->isModified())
            continue;
        f.edit->setText(s.own ? numberText(s.value) : QString());
        f.edit->setModified(false);
        f.edit->setCursorPosition(0);
        // The gray value is the one in effect; the tooltip says where it comes from.
        const bool decay = f.section == Section::GwSorption && f.index == 1;
        const double standard = startValues(f.section)[f.index];
        const bool known = s.inherited && std::isfinite(s.value);
        gray = gray || known;
        fromTag = fromTag || (known && s.from != tr("From All cells"));
        f.edit->setPlaceholderText(s.varies ? tr("Varies")
                                   : known  ? numberText(s.value)
                                   : decay  ? tr("Pollutant's")
                                   : s.own  ? QString()
                                            : numberText(standard));
        const QString source = known ? s.from : s.own || s.varies ? QString() : tr("The default");
        const QString tip = f.edit->property("gwTip").toString();
        f.edit->setToolTip(tip + (tip.isEmpty() || source.isEmpty() ? "" : "\n") + source);
        f.edit->setReadOnly(!editable);
        f.edit->setEnabled(f.section == Section::GwParams || m_species->count() > 0);
    }
    m_inherited->setText(
        fromTag ? tr("Grey values come from All cells, from a cell tag or from all layers. Type "
                     "over one to set it for this zone only.")
                : tr("Grey values come from All cells. Type over one to set it for this zone "
                     "only."));
    m_inherited->setVisible(m_target.scope > 0 && (gray || m_target.scope == 2));
}

/*! The species that have a law anywhere, in the order of the file. */
QStringList GroundwaterChemistryPage::lawSpecies() const
{
    QStringList names;
    for (const SubsurfaceLaw &law : m_laws)
        if (!names.contains(law.species))
            names << law.species;
    return names;
}

GroundwaterChemistryPage::LawInEffect GroundwaterChemistryPage::lawOf(const QString &species,
                                                                       int zone, int layer) const
{
    LawInEffect best;
    int rank = -1, own = 0;
    bool differ = false;
    const SubsurfaceLaw *first = nullptr;
    for (const SubsurfaceLaw &law : m_laws) {
        const bool exact = law.zone == zone && (zone != SubsurfaceLaw::Layer || law.layer == layer);
        const bool allLayers = zone == SubsurfaceLaw::Layer && law.zone == SubsurfaceLaw::Unsaturated;
        if (law.species != species || (!exact && !allLayers))
            continue;
        const bool mine = law.scope == m_target.scope &&
                          (law.scope == 0 || (law.scope == 1 && law.tag == m_target.tag) ||
                           (law.scope == 2 && m_target.cells.contains(law.cell)));
        const bool tagged = law.scope == 1 && m_target.cellTags.contains(law.tag);
        if (!mine && !tagged && law.scope != 0)
            continue;
        if (mine && exact) {
            ++own;
            if (!first)
                first = &law;
            differ = differ || law.form != first->form || law.expression != first->expression;
        }
        const int at = 2 * law.scope + exact;
        if (at < rank)
            continue;
        rank = at;
        best.law = &law;
        best.own = mine && exact;
        best.from = best.own ? zone == SubsurfaceLaw::Layer ? tr("This layer")
                               : law.scope == 0             ? tr("All cells")
                                                            : tr("This zone")
                    : allLayers                    ? tr("All layers")
                    : law.scope == 0               ? tr("All cells")
                    : law.tag == commonTag()       ? tr("Tag %1").arg(law.tag)
                                                   : tr("Some cells");
    }
    if (best.own && m_target.scope == 2 && (differ || own < m_target.cells.size()))
        best.from = tr("Some cells");
    return best;
}

void GroundwaterChemistryPage::syncSoil()
{
    const QString name = speciesDisplayLabel(species()), unit = m_units.value(species());
    const auto start = [&](int zone) {
        if (name.isEmpty())
            return QString();
        const Shown s = shown(Section::GwInitialQuality, 0, zone);
        if (s.varies)
            return tr("%1 starts at values that vary").arg(name);
        const QString value = s.own || s.inherited ? numberText(s.value) : QStringLiteral("0");
        return tr("%1 starts at %2").arg(name, unit.isEmpty() ? value : value + ' ' + unit);
    };
    const auto count = [this](bool unsaturated) {
        int n = 0;
        for (const QString &species : lawSpecies()) {
            bool reacts = lawOf(species, unsaturated ? SubsurfaceLaw::Unsaturated
                                                     : SubsurfaceLaw::Saturated, -1).law;
            for (int layer = 1; unsaturated && !reacts && layer <= m_target.layers; ++layer)
                reacts = lawOf(species, SubsurfaceLaw::Layer, layer).law;
            n += reacts;
        }
        return n == 0 ? tr("No reactions")
               : n == 1 ? tr("1 reaction")
                        : tr("%1 reactions").arg(n);
    };
    m_unsaturated->setSubtitle(start(SubsurfaceLaw::Unsaturated));
    m_unsaturated->setDetail(count(true));
    m_unsaturated->setChecked(m_part != SubsurfaceLaw::Saturated);
    m_saturated->setSubtitle(start(SubsurfaceLaw::Saturated));
    m_saturated->setDetail(count(false));
    m_saturated->setChecked(m_part == SubsurfaceLaw::Saturated);
    m_layerRow->setVisible(m_part != SubsurfaceLaw::Saturated && m_target.layers > 1);
    m_layer->setCurrentIndex(m_part == SubsurfaceLaw::Layer ? m_layerNumber
                             : m_layer->count()             ? 0
                                                            : -1);
    m_lawTitle->setText(m_part == SubsurfaceLaw::Saturated     ? tr("Reactions in saturated soil")
                        : m_part == SubsurfaceLaw::Unsaturated ? tr("Reactions in unsaturated soil")
                                                               : tr("Reactions in soil layer %1")
                                                                     .arg(m_layerNumber));
}

/*! One row for each species that reacts in the chosen part of the soil. */
void GroundwaterChemistryPage::syncLaws()
{
    const int layer = m_part == SubsurfaceLaw::Layer ? m_layerNumber : -1;
    const bool editable = blocked().isEmpty() && m_lawError.isEmpty();
    m_addLaw->setEnabled(editable && m_species->count() > 0);
    struct LawRow {
        QString species;
        LawInEffect law;
    };
    QVector<LawRow> rows;
    for (const QString &name : lawSpecies())
        if (const LawInEffect law = lawOf(name, m_part, layer); law.law && name != m_draft)
            rows << LawRow{name, law};
    if (!m_draft.isEmpty())
        rows << LawRow{m_draft, lawOf(m_draft, m_part, layer)};
    QStringList content{QString::number(editable), m_draft, m_target.name};
    for (const LawRow &row : rows)
        content << row.species << row.law.from << QString::number(row.law.own)
                << (row.law.law ? row.law.law->form : QString())
                << (row.law.law ? row.law.law->expression : QString());
    m_noLaws->setVisible(rows.isEmpty());
    m_lawHost->setVisible(!rows.isEmpty());
    if (content == m_lawContent)
        return;
    m_lawContent = content;
    qDeleteAll(m_lawHost->findChildren<QWidget *>(Qt::FindDirectChildrenOnly));
    for (const LawRow &row : std::as_const(rows)) {
        const bool draft = row.species == m_draft;
        const QString form = row.law.law ? row.law.law->form : QStringLiteral("RATE");
        const QString expression = row.law.law ? row.law.law->expression : QString();
        auto *line = new QWidget;
        line->setObjectName("gwChemLaw_" + row.species);
        auto *layout = new QHBoxLayout(line);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(8);
        // The left side is the law's menu: its form, and Remove.
        auto *head = new QPushButton;
        head->setObjectName("gwChemForm_" + row.species);
        head->setFont(overlayFixedFont(11.5));
        head->setText(form == "EQUIL"     ? tr("0 =")
                      : form == "FORMULA" ? tr("%1 =").arg(row.species)
                                          : tr("d%1/dt =").arg(row.species));
        head->setStyleSheet(QStringLiteral(
            "QPushButton { text-align: left; padding: 2px 0px; border: none; background: none; "
            "font-weight: 400; }"
            "QPushButton::menu-indicator { image: none; width: 0px; }"));
        head->setFixedWidth(std::clamp(head->sizeHint().width(), 78, 130));
        layout->addWidget(head);
        const bool own = row.law.own || draft;
        QWidget *field = nullptr;
        if (own && m_model && m_model->engine()) {
            auto *edit = new ReactionExpressionEdit(m_model->engine(), SWMM_RXN_SCOPE_SUBSURFACE);
            edit->refreshVocabulary();
            edit->setStyleSheet(expressionStyle());
            edit->setFont(overlayFixedFont(12.5)); // size and height of the fields below
            edit->setFixedHeight(26);
            edit->setExpression(expression);
            edit->setEnabled(editable);
            // Queued: a stored law rebuilds these rows, which must not delete their sender.
            connect(edit, &ReactionExpressionEdit::editingFinished, this,
                    [this, edit, species = row.species, form, expression, draft] {
                        const QString typed = edit->expression().simplified();
                        if (typed == expression && !(draft && !typed.isEmpty()))
                            return;
                        QTimer::singleShot(0, this, [=, this] {
                            if (typed.isEmpty() && draft)
                                return;
                            setLawOf(species, form, typed);
                        });
                    });
            if (draft)
                QTimer::singleShot(0, edit, [edit] { edit->setFocus(Qt::OtherFocusReason); });
            field = edit;
        } else {
            auto *edit = new QLineEdit(expression);
            edit->setReadOnly(true);
            edit->setFont(overlayFixedFont(12.5));
            edit->setCursorPosition(0);
            QPalette gray = edit->palette();
            gray.setColor(QPalette::Text, gray.color(QPalette::PlaceholderText));
            edit->setPalette(gray);
            edit->setToolTip(tr("Choose %1 above, then Add, to set a reaction for this zone only.")
                                 .arg(row.species));
            field = edit;
        }
        field->setObjectName("gwChemExpression_" + row.species);
        field->setAccessibleName(tr("Reaction of %1").arg(row.species));
        layout->addWidget(field, 1);
        QLabel *from = captionLabel(draft ? (m_part == SubsurfaceLaw::Layer ? tr("This layer")
                                             : m_target.scope == 0          ? tr("All cells")
                                                                            : tr("This zone"))
                                          : row.law.from);
        from->setObjectName("gwChemFrom_" + row.species);
        layout->addWidget(from);
        if (own) {
            auto *menu = new QMenu(head);
            const QPair<QString, QString> forms[] = {
                {"RATE", tr("Rate: d%1/dt =").arg(row.species)},
                {"EQUIL", tr("Equilibrium: 0 =")},
                {"FORMULA", tr("Formula: %1 =").arg(row.species)}};
            for (const auto &[key, text] : forms) {
                QAction *action = menu->addAction(text);
                action->setCheckable(true);
                action->setChecked(key == form);
                action->setEnabled(editable && !draft);
                connect(action, &QAction::triggered, this,
                        [this, key = key, species = row.species, expression] {
                            QTimer::singleShot(0, this, [=, this] {
                                setLawOf(species, key, expression);
                            });
                        });
            }
            menu->addSeparator();
            QAction *remove = menu->addAction(tr("Remove"));
            remove->setObjectName("gwChemRemoveLaw");
            remove->setEnabled(editable);
            connect(remove, &QAction::triggered, this, [this, species = row.species, draft] {
                QTimer::singleShot(0, this, [=, this] {
                    m_draft.clear();
                    if (draft)
                        syncLaws();
                    else
                        setLawOf(species, {}, {});
                });
            });
            head->setMenu(menu);
            head->setToolTip(tr("Kind of reaction, or remove it"));
        }
        m_lawRows->addWidget(line);
    }
}

/*! Open an empty row for the chosen species; it is stored once a law is typed. */
void GroundwaterChemistryPage::addLaw()
{
    const QString name = species();
    const int layer = m_part == SubsurfaceLaw::Layer ? m_layerNumber : -1;
    if (!m_reactionSpecies.contains(name))
        return emit message(tr("%1 is a pollutant. Give it a decay rate below, or declare it in the "
                               "Reaction System.")
                                .arg(speciesDisplayLabel(name)),
                            true);
    if (lawOf(name, m_part, layer).own)
        return emit message(tr("%1 already has a reaction here.").arg(name), true);
    m_draft = name;
    emit message({}, false);
    syncLaws();
}

/*! Push the applied edit and tell the other views. */
bool GroundwaterChemistryPage::finish(const QString &text, std::function<QString()> redo,
                                      std::function<QString()> undo)
{
    if (m_canvas && m_canvas->undoStack())
        m_canvas->undoStack()->push(
            new GroundwaterUndo(m_model, m_mesh, text, std::move(redo), std::move(undo)));
    m_model->markEdited();
    refresh(m_lock);
    emit message({}, false);
    return true;
}

bool GroundwaterChemistryPage::setLaw(const QString &form, const QString &expression)
{
    return setLawOf(species(), form, expression);
}

bool GroundwaterChemistryPage::setLawOf(const QString &species, const QString &form,
                                        const QString &expression)
{
    QString error = blocked();
    if (error.isEmpty() && m_species->count() == 0)
        error = tr("No species is carried in groundwater.");
    SWMM_Engine engine = m_model ? m_model->engine() : nullptr;
    const QString before = error.isEmpty() ? reactionText(engine) : QString();
    QVector<SubsurfaceLaw> laws;
    if (error.isEmpty())
        laws = subsurfaceLaws(before, &error);
    if (!error.isEmpty()) {
        emit message(error, true);
        return false;
    }
    SubsurfaceLaw law;
    law.scope = m_target.scope;
    law.tag = m_target.scope == 1 ? m_target.tag : QString();
    law.zone = m_part;
    law.layer = m_part == SubsurfaceLaw::Layer ? m_layerNumber : -1;
    law.species = species;
    law.form = form;
    law.expression = expression.simplified();
    const QVector<int> cells = m_target.scope == 2 ? m_target.cells : QVector<int>{-1};
    for (int cell : cells) {
        law.cell = cell;
        laws.erase(std::remove_if(laws.begin(), laws.end(),
                                  [&](const SubsurfaceLaw &old) { return old.sameTarget(law); }),
                   laws.end());
        if (!law.expression.isEmpty())
            laws.append(law);
    }
    const QString wanted = withSubsurfaceLaws(before, laws);
    if (wanted == before)
        return true;
    error = applyReactionText(engine, wanted); // keeps the old system when it refuses
    if (!error.isEmpty()) {
        emit message(error, true);
        return false;
    }
    const QString after = reactionText(engine);
    m_draft.clear();
    const auto step = [engine](const QString &from, const QString &to) {
        return reactionText(engine) != from
                   ? tr("The reaction system changed after this edit.")
                   : applyReactionText(engine, to);
    };
    return finish(tr("Edit groundwater reaction of %1").arg(law.species),
                  [=] { return step(before, after); }, [=] { return step(after, before); });
}

bool GroundwaterChemistryPage::setValue(Section section, int index, double value, int zone)
{
    QString error = blocked();
    SWMM_Engine engine = m_model ? m_model->engine() : nullptr;
    auto model = std::make_shared<Mesh2DSectionRowModel>(section);
    if (error.isEmpty())
        error = model->load(engine);
    if (error.isEmpty()) {
        QList<Row> rows = model->loadedRows();
        // A blank decay is a value of its own; any other blank gives the zone's row up.
        const bool mayBeBlank = section == Section::GwSorption && index == 1;
        const QVector<int> cells = m_target.scope == 2 ? m_target.cells : QVector<int>{-1};
        for (int k = 0; k < cells.size(); ++k) {
            const int cell = cells[k];
            const QString cellTag = m_target.cellTags.value(k);
            const Row *inherited = nullptr; // what the cells take now: tag before all cells
            int at = -1;
            for (int i = 0; i < rows.size(); ++i) {
                if (!matches(rows[i], section, zone))
                    continue;
                if (rows[i].scope == m_target.scope &&
                    (rows[i].scope != 1 || rows[i].tag == m_target.tag) &&
                    (rows[i].scope != 2 || rows[i].cell == cell))
                    at = i;
                else if (rows[i].scope == 1 && m_target.scope == 2 && !cellTag.isEmpty() &&
                         rows[i].tag == cellTag)
                    inherited = &rows[i];
                else if (rows[i].scope == 0 && !(inherited && inherited->scope == 1))
                    inherited = &rows[i];
            }
            if (std::isnan(value) && !mayBeBlank) {
                if (at >= 0)
                    rows.removeAt(at);
                continue;
            }
            if (at < 0) {
                Row row; // the values the cells take now, so that only this one changes
                row.values = inherited ? inherited->values : startValues(section);
                row.scope = m_target.scope;
                row.tag = m_target.scope == 1 ? m_target.tag : QString();
                row.cell = cell;
                if (section != Section::GwParams)
                    row.name = species();
                if (section == Section::GwInitialQuality) {
                    const auto [part, layer] = startPart(zone);
                    row.zone = part;
                    row.layer = layer;
                }
                rows.append(row);
                at = int(rows.size()) - 1;
            }
            rows[at].values[index] = value;
        }
        model->setStagedRows(rows);
        error = model->commit(engine, false);
    }
    if (!error.isEmpty()) {
        refresh(m_lock); // the field goes back to the stored value
        emit message(error, true);
        return false;
    }
    if (!model->isDirty()) {
        syncFields();
        return true;
    }
    return finish(tr("Edit groundwater chemistry of %1").arg(m_target.name),
                  [=] { return model->commit(engine, false); },
                  [=] { return model->restoreLoaded(engine); });
}
} // namespace openswmmvis::ui
