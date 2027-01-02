/**
 * @file      groundwaterpanel.cpp
 * @brief     The Groundwater dock: aquifer zones edited beside the map.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/panels/groundwaterpanel.h"

#include "assignment/spatialassignment.h"
#include "core/unitsystem.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "map/mapoverlay.h"
#include "map/mapundostack.h"
#include "map/meshcommands.h"
#include "map/tools/maptool.h"
#include "render/colorramp.h"
#include "render/sublayers/meshfillsublayer.h"
#include "mesh/meshobjectref.h"
#include "selection/selectionmanager.h"
#include "ui/panels/groundwaterchemistrypage.h"
#include "ui/panels/groundwaterfeaturespage.h"
#include "ui/panels/groundwaterpanelwidgets.h"
#include "ui/processlock.h"
#include "ui/sectionview/aquifercolumnview.h"
#include "ui/theme/themehelpers.h"
#include "ui/theme/thememanager.h"
#include "ui/widgets/overlaychrome.h"

#include <openswmm/engine/openswmm_gw2d.h>
#include <openswmm/engine/openswmm_gw_transport.h>

#include <QApplication>
#include <QButtonGroup>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmapCache>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QShortcut>
#include <QSignalBlocker>
#include <QTimer>
#include <QUndoCommand>
#include <QVBoxLayout>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace openswmmvis::ui
{
using namespace assignment;
using sectionview::AquiferColumnView;

namespace
{
const QString kColorRow = QStringLiteral("mesh.cell.groundwater");
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

bool engineEditable(SWMM_Engine engine)
{
    int state = SWMM_STATE_CREATED;
    return engine && swmm_engine_get_state(engine, &state) == SWMM_OK &&
           (state == SWMM_STATE_BUILDING || state == SWMM_STATE_OPENED);
}

QString numberText(double v)
{
    return std::isfinite(v) ? QString::number(v, 'g', 10) : QString();
}

const QString kCellTool = QStringLiteral("pick-2d-cells");

QString cellCount(int n)
{
    return n == 1 ? GroundwaterPanel::tr("1 cell")
                  : GroundwaterPanel::tr("%1 cells").arg(QLocale().toString(n));
}

/*! The color of a zone by its place in the list: the mockup's, then hues spread apart. */
QColor zonePaletteColor(const QVector<AquiferZone> &zones, int zone)
{
    static const std::array<QColor, 5> kColors{
        QColor(0xF0, 0xBE, 0x5A), QColor(0x2F, 0x8F, 0x83), QColor(0xA2, 0x8B, 0xD0),
        QColor(0xE0, 0x8A, 0x6D), QColor(0x5C, 0x6F, 0xB8)};
    if (zone < 0 || zone >= zones.size() || zones[zone].scope == AquiferZone::NoRow)
        return {205, 205, 205, 120};
    if (zones[zone].scope == AquiferZone::AllCells)
        return {0xB4, 0xC2, 0xCF};
    const auto before = std::count_if(zones.cbegin(), zones.cbegin() + zone, [](const auto &z) {
        return z.scope == AquiferZone::Tag || z.scope == AquiferZone::Cells;
    });
    return before < int(kColors.size()) ? kColors[before]
                                        : QColor::fromHslF(std::fmod(before * 0.618, 1), 0.45, 0.6);
}

/*! Copy engine-side tag changes into the mesh layer, which owns the tags for saving. */
void installTags(SWMM2DMeshLayer *layer, const QStringList &from, const QStringList &to)
{
    if (from == to)
        return;
    mesh::AttributeEditBatch batch(layer, to.size());
    for (int c = 0; c < to.size() && c < layer->mesh().triangles.size(); ++c)
        if (from[c] != to[c])
            layer->applyMeshTriangleTag(c, to[c]);
}

/*! The record the 2D Groundwater table starts a new row from. */
AquiferRow defaultRow()
{
    AquiferRow r;
    r.ks = 0.5;
    r.zs = 5;
    r.thetaS = 0.45;
    r.thetaR = 0.10;
    r.alpha = 2;
    r.optional = {{"PSI_B", 0.20},  {"LAMBDA", 0.40},    {"N", 1.6},
                  {"L", 0.5},       {"C_LOSS", 0},       {"HG0", -1},
                  {"SOIL_CHAR", 0}, {"CLOSURE", -1},     {"M_LAYERS", -1},
                  {"SOIL_CHAR_SET", 0}, {"CLOSURE_SET", 0}};
    return r;
}

/*! One zone edit on the map's undo stack; already applied when it is pushed. */
class ZoneUndo final : public QObject, public QUndoCommand
{
public:
    ZoneUndo(SWMMModelLayer *model, SWMM2DMeshLayer *mesh, AquiferRowsEdit edit)
        : m_model(model), m_mesh(mesh), m_engine(model->engine()), m_geometry(mesh->geomRevision()),
          m_edit(std::move(edit))
    {
        setText(m_edit.text);
        connect(model, &SWMMModelLayer::engineAboutToClose, this, [this] { m_engine = nullptr; });
    }
    void undo() override { install(m_edit.after, &m_edit.before, m_edit.tagsAfter, m_edit.tagsBefore); }
    void redo() override
    {
        if (!std::exchange(m_first, false))
            install(m_edit.before, &m_edit.after, m_edit.tagsBefore, m_edit.tagsAfter);
    }

private:
    void install(const QVector<AquiferRow> &from, QVector<AquiferRow> *to,
                 const QStringList &tagsFrom, const QStringList &tagsTo)
    {
        QString error;
        if (!m_engine || !m_model || !m_mesh || m_model->engine() != m_engine ||
            m_mesh->geomRevision() != m_geometry ||
            !replaceAquiferRows(m_engine, from, to, tagsFrom, tagsTo, &error)) {
            setObsolete(true);
            QMessageBox::warning(QApplication::activeWindow(), GroundwaterPanel::tr("Groundwater"),
                                 error.isEmpty() ? GroundwaterPanel::tr("The model or mesh changed.")
                                                 : error);
            return;
        }
        installTags(m_mesh, tagsFrom, tagsTo);
        m_model->markEdited();
    }
    QPointer<SWMMModelLayer> m_model;
    QPointer<SWMM2DMeshLayer> m_mesh;
    SWMM_Engine m_engine;
    quint64 m_geometry;
    AquiferRowsEdit m_edit;
    bool m_first = true;
};
} // namespace

/*! What the panel draws over the map: the current zone's outline, the edges with a boundary, a
 *  marker on every feature and a line that says what a click does. */
class GroundwaterPanel::MapMarks final : public MapOverlay
{
public:
    static constexpr double kMarker = 30;
    QVector<QLineF> outline, boundary;
    bool outlined = true;
    QVector<GroundwaterFeaturesPage::Mark> marks;
    int chosen = -1; ///< index into marks
    QString hint;
    std::function<bool()> in3D; ///< whether the 3D view, with its controls, is the one shown

    void paintOverlay(QPainter &p, const SceneToPixel &toPixel) const override
    {
        // An image counts device pixels where a widget counts logical ones.
        const bool image = p.device()->devType() == QInternal::Image;
        const double scale = image ? p.device()->devicePixelRatioF() : 1;
        const QRectF view(0, 0, p.device()->width() / scale, p.device()->height() / scale);
        const ThemeColors &c = ThemeManager::instance()->colors();
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        const auto draw = [&](const QVector<QLineF> &lines, const QPen &pen) {
            QVector<QLineF> pixels;
            pixels.reserve(lines.size());
            // Where the 3D view puts a point behind the eye (GlobeView::toPixelCoords).
            static constexpr QPointF behind(-100000, -100000);
            for (const QLineF &l : lines) {
                const QLineF q(toPixel(l.p1()), toPixel(l.p2()));
                if (q.p1() == behind || q.p2() == behind)
                    continue;
                if (QRectF(q.p1(), q.p2()).normalized().adjusted(-4, -4, 5, 5).intersects(view))
                    pixels.append(q);
            }
            p.setPen(pen);
            p.drawLines(pixels);
        };
        if (outlined)
            draw(outline, QPen(c.text, 2.6, Qt::SolidLine, Qt::RoundCap));
        draw(boundary, QPen(QColor(0xB4, 0x23, 0x18), 5, Qt::SolidLine, Qt::RoundCap));
        for (int i = 0; i < marks.size(); ++i)
            if (i != chosen)
                drawMark(p, toPixel(marks[i].scene), view, marks[i].kind, false);
        if (chosen >= 0 && chosen < marks.size())
            drawMark(p, toPixel(marks[chosen].scene), view, marks[chosen].kind, true);
        if (!hint.isEmpty()) {
            p.setFont(overlayFont(12.5));
            // Clear of the 3D view's compass and row of controls in the corner.
            const bool controls = in3D && in3D();
            const QRectF most(0, 0, std::max(80., view.width() - (controls ? 202 : 56)),
                              view.height());
            QRectF text = p.fontMetrics().boundingRect(most.toRect(),
                                                       Qt::AlignCenter | Qt::TextWordWrap, hint);
            QRectF pill(0, 0, text.width() + 26, text.height() + 14);
            pill.moveCenter({view.center().x(), 0});
            pill.moveBottom(view.bottom() - (controls ? 58 : 14));
            p.setPen(Qt::NoPen);
            p.setBrush(c.barSurface);
            p.drawRoundedRect(pill, 8, 8);
            p.setPen(Qt::white);
            p.drawText(pill, Qt::AlignCenter | Qt::TextWordWrap, hint);
        }
        p.restore();
    }

private:
    static void drawMark(QPainter &p, const QPointF &at, const QRectF &view, int kind, bool chosen)
    {
        const QRectF box(at.x() - kMarker / 2, at.y() - kMarker / 2, kMarker, kMarker);
        if (!box.intersects(view))
            return;
        static constexpr const char *glyphs[] = {gwglyph::kWell, gwglyph::kEdge, gwglyph::kBed,
                                                 gwglyph::kLink};
        const ThemeColors &c = ThemeManager::instance()->colors();
        const QColor fill = chosen ? c.accent : c.surfaceRaised;
        const QColor ink = chosen ? c.accentText : c.text;
        const double ratio = p.device()->devicePixelRatioF();
        const QString key = QStringLiteral("gwmark/%1/%2/%3/%4/%5")
                                .arg(kind)
                                .arg(fill.rgba())
                                .arg(ink.rgba())
                                .arg(c.text.rgba())
                                .arg(ratio);
        QPixmap pixmap;
        if (!QPixmapCache::find(key, &pixmap)) {
            pixmap = QPixmap(QSize(kMarker, kMarker) * ratio);
            pixmap.setDevicePixelRatio(ratio);
            pixmap.fill(Qt::transparent);
            QPainter painter(&pixmap);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(QPen(c.text, 1.5));
            painter.setBrush(fill);
            painter.drawEllipse(QRectF(0.75, 0.75, kMarker - 1.5, kMarker - 1.5));
            paintStroke(painter, QRectF(6, 6, 18, 18), glyphs[kind], ink, 1.8);
            painter.end();
            QPixmapCache::insert(key, pixmap);
        }
        p.drawPixmap(box.topLeft(), pixmap);
    }
};

GroundwaterPanel::GroundwaterPanel(QWidget *parent)
    : QDockWidget(tr("Groundwater (experimental)"), parent), m_marks(std::make_unique<MapMarks>())
{
    setObjectName(QStringLiteral("dockWidgetGroundwater"));
    buildUi();
    styleStrips();
    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] {
        styleStrips();
        syncMap();
    });
    // Not visibilityChanged: that also fires when another tab of the dock area is in front, and
    // the map must keep its coloring then.
    connect(toggleViewAction(), &QAction::toggled, this, &GroundwaterPanel::syncOpen);
    refresh();
}

GroundwaterPanel::~GroundwaterPanel()
{
    if (m_canvas)
        m_canvas->removeOverlay(m_marks.get());
}

void GroundwaterPanel::styleStrips()
{
    m_message->setStyleSheet(messageStripStyle(true));
    m_banner->setStyleSheet(messageStripStyle(false));
}

void GroundwaterPanel::buildUi()
{
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setMinimumWidth(330);
    auto *page = new QWidget;
    for (QWidget *surface : {scroll->viewport(), page}) {
        surface->setBackgroundRole(QPalette::Base);
        surface->setAutoFillBackground(true);
    }
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(14, 10, 14, 14);
    layout->setSpacing(10);
    scroll->setWidget(page);
    setWidget(scroll);

    m_banner = new QLabel;
    m_banner->setObjectName("gwPanelBanner");
    m_banner->setWordWrap(true);
    layout->addWidget(m_banner);

    m_body = new QWidget;
    auto *body = new QVBoxLayout(m_body);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(10);
    layout->addWidget(m_body);
    layout->addStretch(1);

    m_body->setStyleSheet(
        QStringLiteral("QPushButton { padding-left: 11px; padding-right: 11px; }"));

    auto *track = new SegmentTrack;
    m_parts = new QButtonGroup(this);
    const QPair<QString, const char *> parts[] = {{tr("&Zones"), "gwPanelPartZones"},
                                                  {tr("&Features"), "gwPanelPartFeatures"},
                                                  {tr("&Chemistry"), "gwPanelPartChemistry"}};
    for (int i = 0; i < 3; ++i) {
        auto *button = new PanelButton(PanelButton::Segment, parts[i].first);
        button->setObjectName(QLatin1String(parts[i].second));
        button->setChecked(i == 0);
        m_parts->addButton(button, i);
        track->addSegment(button);
    }
    body->addWidget(track);
    connect(m_parts, &QButtonGroup::idClicked, this, [this](int id) { showPart(Part(id)); });

    m_message = new QLabel;
    m_message->setObjectName("gwPanelMessage");
    m_message->setWordWrap(true);
    m_message->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_message->hide();
    body->addWidget(m_message);

    m_zonesPart = new QWidget;
    auto *zones = new QVBoxLayout(m_zonesPart);
    zones->setContentsMargins(0, 0, 0, 0);
    zones->setSpacing(8);
    body->addWidget(m_zonesPart);

    auto *colorRow = new QHBoxLayout;
    colorRow->setSpacing(10);
    QLabel *colorLabel = captionLabel(tr("Color map b&y"));
    m_colorBy = new PanelComboBox;
    m_colorBy->setObjectName("gwPanelColorBy");
    m_marks->in3D = [this] { return mapView() != m_canvas.data(); };
    m_colorBy->addItem(tr("Zone"), QByteArray("gw.zone"));
    m_colorBy->addItem(tr("Conductivity Ks"), QByteArray("gw.Ks"));
    m_colorBy->addItem(tr("Thickness"), QByteArray("gw.zs"));
    m_colorBy->addItem(tr("Porosity"), QByteArray("gw.thetaS"));
    m_colorBy->addItem(tr("Initial water table"), QByteArray("gw.hg0"));
    m_colorBy->addItem(tr("Nothing"), QByteArray());
    m_colorBy->setToolTip(tr("Color the mesh cells while this panel is open."));
    colorLabel->setBuddy(m_colorBy);
    colorRow->addWidget(colorLabel);
    colorRow->addWidget(m_colorBy, 1);
    zones->addLayout(colorRow);
    connect(m_colorBy, &QComboBox::currentIndexChanged, this, [this] {
        syncColorRow();
        syncZoneList();
    });

    m_zones = new PanelRowList(3);
    m_zones->setObjectName("gwPanelZones");
    m_zones->setAccessibleName(tr("Aquifer zones"));
    zones->addWidget(m_zones);
    connect(m_zones, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item) {
        if (!m_syncing && item)
            setCurrentZone(m_zones->indexOfTopLevelItem(item));
    });
    m_empty = new QLabel;
    m_empty->setObjectName("gwPanelSelected");
    m_empty->setWordWrap(true);
    theme::applyHintRole(m_empty);
    zones->addWidget(m_empty);

    buildNewZoneCard();
    zones->addWidget(m_newZoneCard);

    m_zoneButtons = new QWidget;
    auto *buttons = new QHBoxLayout(m_zoneButtons);
    buttons->setContentsMargins(0, 0, 0, 0);
    buttons->setSpacing(6);
    m_newZone = new QPushButton(strokeIcon(gwglyph::kPlus), tr("&New Zone"));
    m_newZone->setObjectName("gwPanelNewZone");
    m_addCells = new QPushButton(tr("&Add Cells"));
    m_addCells->setObjectName("gwPanelAddCells");
    m_addCells->setToolTip(tr("Move the cells selected on the map to the chosen zone."));
    auto *tables = new QPushButton(strokeIcon(gwglyph::kTable), tr("Edit as &Table"));
    tables->setObjectName("gwPanelTables");
    for (QPushButton *b : {m_newZone, m_addCells, tables}) {
        b->setAutoDefault(false);
        b->setIconSize(kButtonIcon);
        buttons->addWidget(b);
    }
    buttons->addStretch(1);
    zones->addWidget(m_zoneButtons);
    connect(m_newZone, &QPushButton::clicked, this, &GroundwaterPanel::openNewZone);
    connect(m_addCells, &QPushButton::clicked, this, &GroundwaterPanel::addSelectedCells);
    connect(tables, &QPushButton::clicked, this, &GroundwaterPanel::tablesRequested);

    m_zoneBody = new QWidget;
    m_zoneBody->setObjectName("gwPanelZoneBody");
    auto *zone = new QVBoxLayout(m_zoneBody);
    zone->setContentsMargins(0, 0, 0, 0);
    zone->setSpacing(8);
    zones->addWidget(m_zoneBody);
    zone->addWidget(ruleLine());
    auto *head = new QHBoxLayout;
    head->setSpacing(8);
    m_zoneSwatch = new QLabel;
    m_zoneSwatch->setFixedSize(13, 13);
    m_zoneTitle = headingLabel("gwPanelZoneTitle");
    m_deleteZone = new QPushButton(tr("&Delete"));
    m_deleteZone->setObjectName("gwPanelDeleteZone");
    m_deleteZone->setAutoDefault(false);
    m_deleteZone->setToolTip(tr("Delete this zone. Its cells use their tag's zone or the "
                                "all-cells zone instead."));
    head->addWidget(m_zoneSwatch);
    head->addWidget(m_zoneTitle, 1);
    head->addWidget(m_deleteZone);
    zone->addLayout(head);
    connect(m_deleteZone, &QPushButton::clicked, this, &GroundwaterPanel::deleteZone);

    m_column = new AquiferColumnView;
    m_column->setObjectName("gwPanelColumn");
    m_column->setToolTip(tr("Drag the water table or the base."));
    m_column->setAccessibleName(tr("Soil column of the chosen zone"));
    m_column->setAccessibleDescription(tr("The fields below set the same values."));
    zone->addWidget(m_column);
    connect(m_column, &AquiferColumnView::dragged, this, [this](double thickness, double water) {
        for (const Field &f : m_fields)
            if (f.key == "ZS")
                f.edit->setText(numberText(thickness));
            else if (f.key == "HG0" && (water > 0 || !f.edit->text().isEmpty()))
                f.edit->setText(numberText(water));
    });
    connect(m_column, &AquiferColumnView::edited, this,
            [this](AquiferColumnView::Handle handle, double thickness, double water) {
                if (handle == AquiferColumnView::Handle::Base)
                    setZoneValue(QStringLiteral("ZS"), thickness);
                else
                    setZoneValue(QStringLiteral("HG0"), water);
            });

    auto *values = new FieldGrid(3, 7);
    zone->addWidget(values);
    addField(values, "KS", tr("Ks"), "rate", tr("Saturated hydraulic conductivity."));
    addField(values, "ZS", tr("Thickness"), "length",
             tr("From the aquifer base to the ground surface."));
    addField(values, "HG0", tr("Water table"), "length",
             tr("Height above the base at the start of the run. Blank starts the column dry."));
    addField(values, "THETA_S", tr("Porosity"), "", tr("Water content when saturated."));
    addField(values, "THETA_R", tr("Residual water"), "",
             tr("Water content that does not drain. Must be less than the porosity."));
    addField(values, "C_LOSS", tr("Deep loss"), "rate",
             tr("Percolation out of the model when the column is full. This water leaves the "
                "water balance."));

    m_soil = new PanelComboBox;
    m_soil->setObjectName("gwPanelSoil");
    m_soil->addItem(tr("Model default"), kNaN);
    m_soil->addItem(tr("Russo"), double(SWMM_GW2D_SOIL_RUSSO));
    m_soil->addItem(tr("Gardner"), double(SWMM_GW2D_SOIL_GARDNER));
    m_soil->addItem(tr("Brooks-Corey"), double(SWMM_GW2D_SOIL_BROOKS_COREY));
    m_soil->addItem(tr("van Genuchten"), double(SWMM_GW2D_SOIL_VAN_GENUCHTEN));
    m_closure = new PanelComboBox;
    m_closure->setObjectName("gwPanelClosure");
    m_closure->addItem(tr("Model default"), kNaN);
    m_closure->addItem(tr("Automatic"), double(SWMM_GW2D_CLOSURE_AUTO));
    m_closure->addItem(tr("Closed form"), double(SWMM_GW2D_CLOSURE_CLOSED_FORM));
    m_closure->addItem(tr("Enslaved"), double(SWMM_GW2D_CLOSURE_ENSLAVED));
    m_closure->addItem(tr("Soil layers"), double(SWMM_GW2D_CLOSURE_SIGMA));
    auto *choices = new FieldGrid(2, 7);
    choices->add(tr("Soil law"), m_soil);
    choices->add(tr("Unsaturated zone"), m_closure);
    zone->addWidget(choices);
    const auto choice = [this](QComboBox *combo, const QString &key) {
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        combo->setMinimumContentsLength(6);
        connect(combo, &QComboBox::activated, this,
                [this, combo, key] { setZoneValue(key, combo->currentData().toDouble()); });
    };
    choice(m_soil, QStringLiteral("SOIL_CHAR"));
    choice(m_closure, QStringLiteral("CLOSURE"));

    m_soilGrid = new FieldGrid(4, 7);
    zone->addWidget(m_soilGrid);
    addField(m_soilGrid, "ALPHA", tr("α"), "inverse-length",
             tr("Sorptive number. With the thickness it also decides what Automatic picks."));
    addField(m_soilGrid, "PSI_B", tr("Air entry"), "length", tr("Brooks-Corey air-entry head."));
    addField(m_soilGrid, "LAMBDA", tr("Pore size λ"), "", tr("Brooks-Corey shape."));
    addField(m_soilGrid, "N", tr("Shape n"), "", tr("van Genuchten n, above 1."));
    addField(m_soilGrid, "L", tr("Mualem l"), "", tr("van Genuchten-Mualem exponent."));
    addField(m_soilGrid, "M_LAYERS", tr("Layers"), "",
             tr("Layers of unsaturated soil. Blank uses the model's count."));

    m_features = new GroundwaterFeaturesPage;
    m_chemistry = new GroundwaterChemistryPage;
    body->addWidget(m_features);
    body->addWidget(m_chemistry);
    connect(m_features, &GroundwaterFeaturesPage::message, this, &GroundwaterPanel::showMessage);
    connect(m_features, &GroundwaterFeaturesPage::mapChanged, this, &GroundwaterPanel::syncMap);
    connect(m_features, &GroundwaterFeaturesPage::tablesRequested, this,
            &GroundwaterPanel::tablesRequested);
    connect(m_chemistry, &GroundwaterChemistryPage::message, this, &GroundwaterPanel::showMessage);
    connect(m_chemistry, &GroundwaterChemistryPage::zoneChosen, this,
            &GroundwaterPanel::setCurrentZone);
    connect(m_chemistry, &GroundwaterChemistryPage::reactionSystemRequested, this,
            &GroundwaterPanel::reactionSystemRequested);
}

/*! The card that takes the place of the zone buttons while a new zone is named. */
void GroundwaterPanel::buildNewZoneCard()
{
    m_newZoneCard = new PanelCard;
    m_newZoneCard->setObjectName("gwNewZone");
    auto *card = new QVBoxLayout(m_newZoneCard);
    card->setContentsMargins(11, 11, 11, 11);
    card->setSpacing(8);
    auto *name = new QVBoxLayout;
    name->setSpacing(2);
    m_newZoneCaption = captionLabel({});
    m_newZoneName = new QLineEdit;
    m_newZoneName->setObjectName("gwNewZoneName");
    m_newZoneCaption->setBuddy(m_newZoneName);
    name->addWidget(m_newZoneCaption);
    name->addWidget(m_newZoneName);
    card->addLayout(name);
    const auto option = [card](const QString &text, const char *objectName, QLabel **note) {
        auto *stack = new QVBoxLayout;
        stack->setSpacing(1);
        auto *radio = new QRadioButton(text);
        radio->setObjectName(QLatin1String(objectName));
        *note = new QLabel;
        (*note)->setWordWrap(true);
        (*note)->setIndent(radio->style()->pixelMetric(QStyle::PM_ExclusiveIndicatorWidth) +
                           radio->style()->pixelMetric(QStyle::PM_RadioButtonLabelSpacing));
        theme::applyHintRole(*note);
        stack->addWidget(radio);
        stack->addWidget(*note);
        card->addLayout(stack);
        return radio;
    };
    QLabel *cellNote = nullptr;
    m_byCell = option(tr("&Keep the cells' tags"), "gwNewZoneByCell", &cellNote);
    cellNote->setText(tr("One row per cell. Infiltration and land use stay as they are."));
    m_byTag = option(tr("&Give them a new tag"), "gwNewZoneByTag", &m_tagNote);
    auto *actions = new QHBoxLayout;
    actions->setSpacing(8);
    auto *create = new QPushButton(tr("C&reate Zone"));
    create->setObjectName("gwNewZoneCreate");
    create->setProperty("chromePrimary", true);
    auto *cancel = new QPushButton(tr("Cancel"));
    cancel->setObjectName("gwNewZoneCancel");
    for (QPushButton *b : {create, cancel}) {
        b->setAutoDefault(false);
        actions->addWidget(b);
    }
    actions->addStretch(1);
    card->addLayout(actions);
    m_newZoneCard->hide();
    // Cell rows have nowhere to keep a name; the list then names the zone by its cells.
    connect(m_byTag, &QRadioButton::toggled, this, [this](bool byTag) {
        m_newZoneName->setEnabled(byTag);
        m_newZoneName->setToolTip(byTag ? tr("The new tag. Spaces become underscores.")
                                        : tr("A zone of cell rows is listed by its cells."));
    });
    connect(create, &QPushButton::clicked, this, &GroundwaterPanel::createFromCard);
    connect(m_newZoneName, &QLineEdit::returnPressed, this, &GroundwaterPanel::createFromCard);
    connect(cancel, &QPushButton::clicked, this, &GroundwaterPanel::closeNewZone);
    auto *escape = new QShortcut(QKeySequence(Qt::Key_Escape), m_newZoneCard);
    escape->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escape, &QShortcut::activated, this, &GroundwaterPanel::closeNewZone);
}

void GroundwaterPanel::addField(FieldGrid *grid, const QString &key, const QString &label,
                                const QString &unitKind, const QString &tip)
{
    Field f;
    f.key = key;
    f.unitKind = unitKind;
    f.edit = new QLineEdit;
    f.edit->setObjectName("gwPanel_" + key);
    f.edit->setFont(overlayFixedFont(12.5));
    f.edit->setToolTip(tip);
    f.label = grid->add(label, f.edit);
    f.label->setProperty("gwText", label);
    f.label->setToolTip(tip);
    connect(f.edit, &QLineEdit::editingFinished, this, [this, key, edit = f.edit] {
        if (!edit->isModified())
            return;
        edit->setModified(false);
        const QString text = edit->text().trimmed();
        bool ok = false;
        double v = text.toDouble(&ok);
        if (text.isEmpty() && (key == "HG0" || key == "M_LAYERS"))
            v = kNaN;
        else if (!ok || !std::isfinite(v) || ((key == "HG0" || key == "M_LAYERS") && v < 0)) {
            syncZoneFields(); // the stored value comes back
            showMessage(tr("\"%1\" is not a value this field takes. The value was not changed.")
                            .arg(text),
                        true);
            return;
        }
        setZoneValue(key, v);
    });
    m_fields.append(f);
}

void GroundwaterPanel::setProject(SWMMModelLayer *model, MapCanvas *canvas,
                                  SelectionManager *selection, UnitSystem *units)
{
    if (m_model)
        disconnect(m_model, nullptr, this, nullptr);
    if (m_selection)
        disconnect(m_selection, nullptr, this, nullptr);
    if (m_units)
        disconnect(m_units, nullptr, this, nullptr);
    if (m_canvas) {
        disconnect(m_canvas, nullptr, this, nullptr);
        m_canvas->removeEventFilter(this);
        m_canvas->removeOverlay(m_marks.get());
    }
    // The tab left behind keeps no coloring of a panel that no longer shows it.
    if (m_mesh) {
        m_mesh->removeMeshSublayer(kColorRow);
        disconnect(m_mesh, nullptr, this, nullptr);
    }
    m_mesh = nullptr;
    m_model = model;
    m_canvas = canvas;
    m_selection = selection;
    m_units = units;
    m_zone = -1;
    showMessage({}, false);
    if (model) {
        connect(model, &SWMMModelLayer::modelEdited, this, &GroundwaterPanel::scheduleRefresh);
        connect(model, &SWMMModelLayer::optionsChanged, this, &GroundwaterPanel::scheduleRefresh);
        connect(model, &SWMMModelLayer::engineAboutToClose, this,
                &GroundwaterPanel::scheduleRefresh);
    }
    if (selection)
        connect(selection, &SelectionManager::selectionChanged, this,
                &GroundwaterPanel::syncSelection);
    if (units)
        connect(units, &UnitSystem::unitsChanged, this, &GroundwaterPanel::scheduleRefresh);
    if (canvas) {
        connect(canvas, &MapCanvas::layerAdded, this, &GroundwaterPanel::scheduleRefresh);
        connect(canvas, &MapCanvas::layerRemoved, this, &GroundwaterPanel::scheduleRefresh);
        connect(canvas, &MapCanvas::activeToolChanged, this, &GroundwaterPanel::syncMap);
        if (m_open) {
            canvas->addOverlay(m_marks.get());
            canvas->installEventFilter(this);
        }
    }
    refresh();
}

/*! Follow the mesh the project's active flag is on. */
void GroundwaterPanel::attachMesh()
{
    SWMM2DMeshLayer *active = nullptr;
    if (m_canvas && m_model)
        for (auto *layer : m_canvas->layers())
            if (auto *mesh = qobject_cast<SWMM2DMeshLayer *>(layer)) {
                // Every mesh, not only the active one: the flag may move to another later.
                connect(mesh, &SWMM2DMeshLayer::activeMeshChanged, this,
                        &GroundwaterPanel::scheduleRefresh, Qt::UniqueConnection);
                if (mesh->isActiveMesh())
                    active = mesh;
            }
    if (active == m_mesh)
        return;
    if (m_mesh) {
        m_mesh->removeMeshSublayer(kColorRow);
        disconnect(m_mesh, nullptr, this, nullptr);
    }
    m_mesh = active;
    m_zone = -1;
    m_assigned.clear();
    closeNewZone();
    if (m_mesh) {
        connect(m_mesh, &SWMM2DMeshLayer::activeMeshChanged, this,
                &GroundwaterPanel::scheduleRefresh, Qt::UniqueConnection);
        connect(m_mesh, &SWMM2DMeshLayer::meshEditsChanged, this,
                &GroundwaterPanel::scheduleRefresh, Qt::UniqueConnection);
        connect(m_mesh, &SWMM2DMeshLayer::sceneGeometryReady, this,
                &GroundwaterPanel::scheduleRefresh, Qt::UniqueConnection);
    }
}

void GroundwaterPanel::scheduleRefresh()
{
    if (m_refreshQueued)
        return;
    m_refreshQueued = true;
    QTimer::singleShot(0, this, [this] {
        if (m_refreshQueued)
            refresh();
    });
}

void GroundwaterPanel::syncOpen()
{
    m_open = toggleViewAction()->isChecked();
    if (m_canvas) {
        if (m_open) {
            m_canvas->addOverlay(m_marks.get());
            m_canvas->installEventFilter(this);
        } else {
            m_canvas->removeOverlay(m_marks.get());
            m_canvas->removeEventFilter(this);
            m_features->endPlacing();
        }
    }
    if (m_open)
        refresh();
    else
        syncColorRow();
    if (m_canvas && m_mesh)
        emit cellToolRequested(m_open);
}

void GroundwaterPanel::refresh()
{
    m_refreshQueued = false;
    const ZoneId current = idOf(m_zone);
    attachMesh();
    if (m_mesh)
        m_mesh->refreshGroundwaterZones();
    const bool ready = m_model && m_model->engine() && m_mesh;
    const QString lock = lockReason();
    m_body->setVisible(ready);
    m_banner->setVisible(!ready || !lock.isEmpty());
    m_banner->setText(!m_model || !m_model->engine() ? tr("Open a project to set up groundwater.")
                      : !m_mesh ? tr("Groundwater zones are drawn on a 2D mesh. Add a mesh or make "
                                     "one active.")
                                : lock);
    m_zone = -1;
    if (ready) {
        const auto &map = m_mesh->groundwaterZones();
        for (int i = 0; i < map.zones.size() && m_zone < 0; ++i) {
            const AquiferZone &z = map.zones[i];
            if (z.scope == current.scope &&
                (z.scope == AquiferZone::Cells ? map.zoneOfCell.value(current.cell, -1) == i
                                               : z.name == current.name))
                m_zone = i;
        }
        if (m_zone < 0 && !map.zones.isEmpty())
            m_zone = 0;
    }
    syncColorRow();
    syncZoneList();
    syncZoneFields();
    syncActions();
    syncFeatures();
    syncPart();
    syncOutline();
    syncMap();
}

void GroundwaterPanel::showPart(Part part)
{
    m_features->endPlacing();
    m_part = part;
    m_parts->button(int(part))->setChecked(true);
    showMessage({}, false);
    syncZoneFields();
    if (part == Part::Features)
        syncFeatures();
    syncPart();
    syncMap();
}

/*! The features stand on the map whatever part is shown, so they follow every change. */
void GroundwaterPanel::syncFeatures()
{
    m_features->setContext(m_model, m_canvas, m_mesh, m_selection, m_units);
    if (m_open || m_part == Part::Features)
        m_features->refresh(lockReason());
}

/*! Unsaturated layers \p zone is solved with, 0 when it uses one store. */
int GroundwaterPanel::layersOf(const AquiferZone &zone) const
{
    const auto &rows = m_mesh->groundwaterRows();
    const auto option = [this](const char *key) {
        char text[64]{};
        return swmm_gw2d_option_get(m_model->engine(), key, text, sizeof text) == SWMM_OK
                   ? QString::fromUtf8(text).trimmed().toUpper()
                   : QString();
    };
    const bool layered = zoneValue(rows, zone, "CLOSURE_SET") != 0
                             ? zoneValue(rows, zone, "CLOSURE") == SWMM_GW2D_CLOSURE_SIGMA
                             : option("CLOSURE") == "SIGMA";
    const double layers = zoneValue(rows, zone, "M_LAYERS");
    return !layered ? 0 : layers >= 0 ? int(layers) : option("M_LAYERS").toInt();
}

void GroundwaterPanel::syncPart()
{
    m_zonesPart->setVisible(m_part == Part::Zones);
    m_features->setVisible(m_part == Part::Features);
    m_chemistry->setVisible(m_part == Part::Chemistry);
    m_chemistry->setContext(m_model, m_canvas, m_mesh);
    if (m_part != Part::Chemistry)
        return;
    GroundwaterChemistryPage::Target target;
    QVector<GroundwaterChemistryPage::Zone> chips;
    if (m_mesh) {
        const auto &zones = m_mesh->groundwaterZones().zones;
        for (int i = 0; i < zones.size(); ++i)
            chips.append({zones[i].name, zoneColor(i)});
    }
    if (m_mesh && m_zone >= 0 && m_zone < m_mesh->groundwaterZones().zones.size()) {
        const AquiferZone &zone = m_mesh->groundwaterZones().zones[m_zone];
        target.scope = zone.scope;
        target.name = zone.name;
        QStringList tags; // chemistry rows go by tag, whatever row the aquifer takes
        readAquiferCellTags(m_model->engine(), &tags);
        if (zone.scope == AquiferZone::Tag) {
            target.tag = zone.name;
            for (int c = 0; c < tags.size(); ++c)
                target.others += tags[c] == zone.name &&
                                 m_mesh->groundwaterZones().zoneOfCell.value(c, -1) != m_zone;
        }
        for (int row : zone.scope == AquiferZone::Cells ? zone.rows : QVector<int>()) {
            target.cells << m_mesh->groundwaterRows()[row].cell;
            target.cellTags << tags.value(target.cells.back());
        }
        if (!zone.rows.isEmpty())
            target.layers = layersOf(zone);
        char transport[64]{};
        target.layered = swmm_gw_transport_option_get(m_model->engine(), "UNSAT_TRANSPORT",
                                                      transport, sizeof transport) == SWMM_OK &&
                         QByteArray(transport).startsWith("LAYERED");
    }
    m_chemistry->setZones(chips, m_zone);
    m_chemistry->setTarget(target);
    m_chemistry->refresh(lockReason());
}

GroundwaterPanel::ZoneId GroundwaterPanel::idOf(int zone) const
{
    ZoneId id;
    if (!m_mesh || zone < 0 || zone >= m_mesh->groundwaterZones().zones.size())
        return id;
    const AquiferZone &z = m_mesh->groundwaterZones().zones[zone];
    id.scope = z.scope;
    id.name = z.name;
    if (z.scope == AquiferZone::Cells)
        id.cell = m_mesh->groundwaterRows()[z.rows.front()].cell;
    return id;
}

QString GroundwaterPanel::lockReason() const
{
    SWMM_Engine engine = m_model ? m_model->engine() : nullptr;
    const QString reason = processLockReason(engine, LockableProcess::Groundwater2D);
    if (!reason.isEmpty() || engineEditable(engine))
        return reason;
    return tr("Groundwater can be edited only before a run starts.");
}

QString GroundwaterPanel::unitText(const QString &kind) const
{
    const QString length = m_units ? m_units->lengthLabel() : QStringLiteral("m");
    if (kind == "length")
        return length;
    if (kind == "inverse-length")
        return "1/" + length;
    if (kind == "rate")
        return length == "m" ? QStringLiteral("mm/hr") : QStringLiteral("in/hr");
    return {};
}

void GroundwaterPanel::showMessage(const QString &text, bool error)
{
    m_message->setText(error ? text : QString());
    m_message->setVisible(error && !text.isEmpty());
    m_note = error ? QString() : text;
    syncMap();
}

QColor GroundwaterPanel::zoneColor(int zone) const
{
    auto *row = m_mesh ? qobject_cast<OpenSWMM::Render::MeshFillSublayer *>(
                             OpenSWMM::Render::ISublayerHost::findSublayer(*m_mesh, kColorRow))
                       : nullptr;
    if (row && row->fillStyle()->colorsByCategory()) // with the colors the user gave
        return row->fillStyle()->categoryColorForValue(zone);
    return m_mesh ? zonePaletteColor(m_mesh->groundwaterZones().zones, zone) : QColor();
}

void GroundwaterPanel::syncColorRow()
{
    if (!m_mesh)
        return;
    const QByteArray key = m_colorBy->currentData().toByteArray();
    auto *row = qobject_cast<OpenSWMM::Render::MeshFillSublayer *>(
        OpenSWMM::Render::ISublayerHost::findSublayer(*m_mesh, kColorRow));
    const bool wanted = m_open && !key.isEmpty() && !m_mesh->groundwaterZones().zones.isEmpty();
    if (row && (!wanted || row->fillStyle()->colorByAttributeKey() != key)) {
        m_mesh->removeMeshSublayer(kColorRow);
        row = nullptr;
    }
    if (!wanted)
        return;
    if (!row) {
        row = m_mesh->addCellSublayer(key, kColorRow);
        if (!row)
            return;
        row->fillStyle()->setHillshadeStrength(0); // flat, as the zone list shows the colors
        if (!row->fillStyle()->colorsByCategory()) {
            RasterColorRamp ramp;
            ramp.stops = {{0, QColor(0xD9, 0xE9, 0xF6)},
                          {0.25, QColor(0xA9, 0xCD, 0xEB)},
                          {0.5, QColor(0x6A, 0xA9, 0xDB)},
                          {0.75, QColor(0x2F, 0x7F, 0xC0)},
                          {1, QColor(0x0F, 0x4C, 0x81)}};
            auto scheme = row->fillStyle()->scheme();
            scheme.setCustomRamp(ramp, tr("Groundwater"));
            scheme.setLogScale(key == "gw.Ks"); // conductivity spans orders of magnitude
            row->fillStyle()->setScheme(scheme);
        }
    }
    if (!row->fillStyle()->colorsByCategory())
        return;
    const auto &zones = m_mesh->groundwaterZones().zones;
    for (int i = 0; i < zones.size(); ++i) {
        const QColor set = row->fillStyle()->categoryColorOverride(i);
        const QColor color = zonePaletteColor(zones, i);
        if (set != color && (!set.isValid() || set == m_assigned.value(i)))
            row->fillStyle()->setCategoryColor(i, color);
        m_assigned.insert(i, color);
    }
}

void GroundwaterPanel::syncZoneList()
{
    const QSignalBlocker block(m_zones);
    m_syncing = true;
    m_zones->clear();
    if (m_mesh) {
        const auto &zones = m_mesh->groundwaterZones().zones;
        for (int i = 0; i < zones.size(); ++i) {
            const AquiferZone &z = zones[i];
            const QString scope = z.scope == AquiferZone::AllCells ? tr("Default")
                                  : z.scope == AquiferZone::Tag    ? tr("Tag")
                                  : z.scope == AquiferZone::Cells  ? tr("Cells")
                                                                   : QString();
            auto *item = new QTreeWidgetItem(m_zones, {z.name, scope, cellCount(z.cells)});
            item->setData(0, Qt::UserRole, zoneColor(i));
            item->setToolTip(0, z.name);
            if (z.cells == 0)
                item->setToolTip(2, z.scope == AquiferZone::Tag
                                        ? tr("No cell carries this tag without a row of its own.")
                                        : tr("Every cell has a tag or a row of its own."));
        }
        if (m_zone >= 0)
            m_zones->setCurrentItem(m_zones->topLevelItem(m_zone));
    }
    m_zones->fitRows();
    m_zones->setVisible(m_zones->topLevelItemCount() > 0);
    m_syncing = false;
}

void GroundwaterPanel::syncZoneFields()
{
    const bool ready = m_mesh && m_zone >= 0 && m_zone < m_mesh->groundwaterZones().zones.size() &&
                       !m_mesh->groundwaterZones().zones[m_zone].rows.isEmpty();
    m_zoneBody->setVisible(ready);
    if (!ready)
        return;
    const AquiferZone &zone = m_mesh->groundwaterZones().zones[m_zone];
    const auto &rows = m_mesh->groundwaterRows();
    const bool editable = lockReason().isEmpty();
    const auto value = [&](const char *key) {
        return zoneValue(rows, zone, QString::fromLatin1(key));
    };
    m_zoneTitle->setText(zone.name);
    QPixmap swatch(m_zoneSwatch->size() * 2);
    swatch.setDevicePixelRatio(2);
    swatch.fill(Qt::transparent);
    QPainter painter(&swatch);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(zoneColor(m_zone));
    painter.drawRoundedRect(m_zoneSwatch->rect(), 3, 3);
    painter.end();
    m_zoneSwatch->setPixmap(swatch);

    // The law and closure in effect decide which parameters apply.
    SWMM_Engine engine = m_model->engine();
    const auto option = [engine](const char *key) {
        char text[64]{};
        return swmm_gw2d_option_get(engine, key, text, sizeof text) == SWMM_OK
                   ? QString::fromUtf8(text).trimmed().toUpper()
                   : QString();
    };
    const QStringList laws{"RUSSO", "GARDNER", "BROOKS_COREY", "VAN_GENUCHTEN"};
    const QStringList closures{"AUTO", "CLOSED_FORM", "ENSLAVED", "SIGMA"}; // from -1
    const auto pick = [&](QComboBox *combo, const char *key, const char *flag, int modelIndex,
                          const QString &modelText, const QString &tip) {
        const double set = value(flag), v = value(key);
        combo->setToolTip(modelText.isEmpty() ? tip
                                              : tip + '\n' + tr("Model default: %1").arg(modelText));
        combo->setPlaceholderText(tr("Varies"));
        int index = 0; // blank row: the model's
        if (std::isnan(set) || (set != 0 && std::isnan(v)))
            index = -1;
        else if (set != 0)
            for (int i = 1; i < combo->count(); ++i)
                if (combo->itemData(i).toDouble() == v)
                    index = i;
        combo->setCurrentIndex(index);
        combo->setEnabled(editable);
        return index == 0 ? modelIndex : index > 0 ? int(v) : -2; // -2: the rows differ
    };
    const int modelLaw = int(laws.indexOf(option("SOIL_CHAR")));
    const int modelClosure = int(closures.indexOf(option("CLOSURE"))) - 1;
    const int law = pick(m_soil, "SOIL_CHAR", "SOIL_CHAR_SET", modelLaw,
                         modelLaw < 0 ? QString() : m_soil->itemText(modelLaw + 1),
                         tr("How water content and conductivity follow the suction."));
    const int closure = pick(m_closure, "CLOSURE", "CLOSURE_SET", modelClosure,
                             modelClosure < -1 ? QString() : m_closure->itemText(modelClosure + 2),
                             tr("How the unsaturated soil is solved. Soil layers solves a column "
                                "of layers; the others use one store."));
    for (const Field &f : m_fields) {
        const double v = zoneValue(rows, zone, f.key);
        const bool blank = (f.key == "HG0" || f.key == "M_LAYERS") && v < 0;
        bool varies = false;
        if (std::isnan(v))
            varies = true;
        f.edit->setText(blank || varies ? QString() : numberText(v));
        f.edit->setModified(false);
        f.edit->setCursorPosition(0);
        f.edit->setPlaceholderText(varies             ? tr("Varies")
                                   : f.key == "HG0"   ? tr("Dry")
                                   : blank            ? option("M_LAYERS")
                                                      : QString());
        f.edit->setReadOnly(!editable);
        const QString unit = unitText(f.unitKind), text = f.label->property("gwText").toString();
        f.label->setText(unit.isEmpty() ? text : tr("%1 (%2)").arg(text, unit));
        bool applies = true;
        if (f.key == "ALPHA") // Automatic reads alpha times the thickness whatever the law
            applies = law != SWMM_GW2D_SOIL_BROOKS_COREY || closure == SWMM_GW2D_CLOSURE_AUTO;
        else if (f.key == "PSI_B" || f.key == "LAMBDA")
            applies = law == SWMM_GW2D_SOIL_BROOKS_COREY || law == -2;
        else if (f.key == "N" || f.key == "L")
            applies = law == SWMM_GW2D_SOIL_VAN_GENUCHTEN || law == -2;
        else if (f.key == "M_LAYERS")
            applies = closure == SWMM_GW2D_CLOSURE_SIGMA || closure == SWMM_GW2D_CLOSURE_AUTO ||
                      closure == -2;
        if (m_soilGrid->isAncestorOf(f.edit))
            m_soilGrid->setShown(f.edit, applies);
    }
    m_column->setColumn(value("ZS"), value("HG0"), layersOf(zone), unitText("length"));
    m_column->setEditable(editable && std::isfinite(value("ZS")) && std::isfinite(value("HG0")));
}

void GroundwaterPanel::syncOutline()
{
    m_marks->outline =
        m_open && m_mesh && m_zone >= 0 ? m_mesh->groundwaterZoneOutline(m_zone) : QVector<QLineF>();
}

/*! The view over the map: the 3D scene, a child of the canvas, when it is shown, or the canvas. */
IMapSurface *GroundwaterPanel::mapView() const
{
    if (m_canvas)
        for (QObject *child : m_canvas->children())
            if (auto *view = dynamic_cast<IMapSurface *>(child))
                if (!static_cast<QWidget *>(child)->isHidden())
                    return view;
    return m_canvas;
}

/*! Bring the markers and the line of text on the map up to date. */
void GroundwaterPanel::syncMap()
{
    const bool shown = m_open && m_mesh;
    m_marks->outlined = m_part != Part::Features;
    m_marks->boundary = shown ? m_features->boundaryLines() : QVector<QLineF>();
    m_marks->marks = shown ? m_features->marks() : QVector<GroundwaterFeaturesPage::Mark>();
    m_marks->chosen = -1;
    const int row = m_part == Part::Features ? m_features->currentRow() : -1;
    for (int i = 0; row >= 0 && i < m_marks->marks.size(); ++i)
        if (m_marks->marks[i].kind == m_features->kind() && m_marks->marks[i].row == row)
            m_marks->chosen = i;
    m_marks->hint = shown ? mapHint() : QString();
    if (IMapSurface *view = mapView()) {
        if (m_open)
            dynamic_cast<QWidget *>(view)->installEventFilter(this); // its clicks on the markers
        view->invalidate(IMapSurface::Overlay, QStringLiteral("groundwater-zone"));
    }
}

QString GroundwaterPanel::mapHint() const
{
    if (!m_note.isEmpty())
        return m_note;
    const QString placing = m_features->placingHint();
    if (!placing.isEmpty())
        return placing;
    const auto *tool = m_canvas ? m_canvas->activeTool() : nullptr;
    const bool picksCells = tool && tool->toolName() == kCellTool;
    const int n = int(selectedCells().size());
    if (n)
        return picksCells ? tr("%1 selected. Shift-drag to add more").arg(cellCount(n))
                          : tr("%1 selected").arg(cellCount(n));
    return picksCells ? tr("Click a cell to open its zone, or drag across cells to select them")
                      : QString();
}

/*! The marker under \p pixel of the map, the topmost first, or -1. */
int GroundwaterPanel::markAt(const QPointF &pixel) const
{
    int best = -1;
    const IMapSurface *view = mapView();
    for (int i = 0; view && i < m_marks->marks.size(); ++i) {
        int x = 0, y = 0;
        const QPointF scene = m_marks->marks[i].scene;
        view->toPixelCoords(scene.x(), -scene.y(), x, y);
        if (QLineF(pixel, QPointF(x, y)).length() <= MapMarks::kMarker / 2 &&
            (best < 0 || best != m_marks->chosen))
            best = i;
    }
    return best;
}

/*! A click on a marker opens its feature instead of reaching the map's tool. */
bool GroundwaterPanel::eventFilter(QObject *watched, QEvent *event)
{
    const auto type = event->type();
    if (type == QEvent::ChildPolished && watched == m_canvas)
        scheduleRefresh(); // the 3D scene may have come over the canvas
    if (type == QEvent::MouseButtonRelease && std::exchange(m_eatRelease, false))
        return true;
    if (type != QEvent::MouseButtonPress && type != QEvent::MouseButtonDblClick)
        return QDockWidget::eventFilter(watched, event);
    if (!m_open || !m_canvas || watched != dynamic_cast<QWidget *>(mapView()))
        return false;
    const auto *mouse = static_cast<QMouseEvent *>(event);
    const auto *tool = m_canvas->activeTool();
    const QString name = tool ? tool->toolName() : QString();
    if (mouse->button() != Qt::LeftButton || (name != "Select" && name != "Pan" && name != kCellTool))
        return false;
    const int at = markAt(mouse->position());
    if (at < 0)
        return false;
    m_eatRelease = true;
    const GroundwaterFeaturesPage::Mark mark = m_marks->marks[at];
    showPart(Part::Features);
    m_features->setKind(mark.kind);
    m_features->setCurrentRow(mark.row);
    raise();
    return true;
}

void GroundwaterPanel::syncActions()
{
    const bool editable = m_mesh && lockReason().isEmpty();
    const auto zones = m_mesh ? m_mesh->groundwaterZones().zones : QVector<AquiferZone>();
    const bool withRows = m_zone >= 0 && m_zone < zones.size() && !zones[m_zone].rows.isEmpty();
    int rowCount = 0;
    if (m_model && m_model->engine())
        swmm_gw2d_row_count(m_model->engine(), &rowCount);
    const bool unsaved = zones.isEmpty() && rowCount > 0;
    m_empty->setText(unsaved ? tr("The mesh has edits the engine does not have yet. Save the "
                                  "project to see its zones.")
                             : tr("No aquifer yet. New Zone makes one for every cell."));
    m_empty->setVisible(zones.isEmpty());
    // Without a selection these say what to do first, so they stay enabled.
    m_newZone->setEnabled(editable && !unsaved);
    m_addCells->setEnabled(editable && !zones.isEmpty());
    m_deleteZone->setEnabled(editable && withRows);
    if (!editable || zones.isEmpty())
        closeNewZone();
    const int n = int(selectedCells().size());
    m_newZoneCaption->setText(tr("Name for a zone of %1").arg(cellCount(n)));
}

QVector<int> GroundwaterPanel::selectedCells() const
{
    QVector<int> cells;
    if (!m_mesh || !m_selection)
        return cells;
    const QString key = mesh::MeshObjectRef::layerKey(m_mesh->sourcePath());
    for (const auto &ref : m_selection->selection()) {
        QString layer;
        int cell = -1;
        if (mesh::MeshObjectRef::parseCell(ref, &layer, &cell) && layer == key && cell >= 0 &&
            cell < m_mesh->mesh().triangles.size())
            cells.append(cell);
    }
    std::sort(cells.begin(), cells.end());
    return cells;
}

QList<int> GroundwaterPanel::workingCells() const
{
    QList<int> cells = selectedCells();
    if (cells.isEmpty() && m_mesh) {
        const auto &zoneOf = m_mesh->groundwaterZones().zoneOfCell;
        for (int c = 0; c < zoneOf.size(); ++c)
            if (m_zone >= 0 && zoneOf[c] == m_zone)
                cells.append(c);
    }
    return cells;
}

/*! Cells selected on the map choose their zone when they all share one. */
void GroundwaterPanel::syncSelection()
{
    if (!m_open || !m_mesh)
        return;
    showMessage({}, false);
    syncActions();
    m_features->syncSelection();
    const auto &zoneOf = m_mesh->groundwaterZones().zoneOfCell;
    int zone = -1;
    for (int cell : selectedCells()) {
        const int z = zoneOf.value(cell, -1);
        if (z < 0 || (zone >= 0 && z != zone))
            return;
        zone = z;
    }
    if (zone >= 0)
        setCurrentZone(zone);
}

void GroundwaterPanel::setCurrentZone(int zone)
{
    if (!m_mesh || zone == m_zone || zone < 0 || zone >= m_mesh->groundwaterZones().zones.size())
        return;
    m_zone = zone;
    showMessage({}, false);
    m_syncing = true;
    m_zones->setCurrentItem(m_zones->topLevelItem(zone));
    m_syncing = false;
    syncZoneFields();
    syncActions();
    if (m_part == Part::Chemistry)
        syncPart();
    syncOutline();
    syncMap();
}

bool GroundwaterPanel::commit(AquiferRowsEdit edit, const ZoneId &then)
{
    QString error = !m_mesh || !m_model ? tr("No 2D mesh is active.") : lockReason();
    if (error.isEmpty())
        error = edit.error;
    if (error.isEmpty() && edit.tagsBefore != edit.tagsAfter) {
        const auto &cells = m_mesh->mesh().triangles;
        bool same = cells.size() == edit.tagsBefore.size();
        for (int c = 0; same && c < cells.size(); ++c)
            same = cells[c].tag == edit.tagsBefore[c];
        if (!same)
            error = tr("Cell tags were edited on the map since the last save. Save the project, "
                       "then try again.");
    }
    if (error.isEmpty() && edit.before == edit.after && edit.tagsBefore == edit.tagsAfter) {
        syncZoneFields();
        return true;
    }
    if (error.isEmpty())
        replaceAquiferRows(m_model->engine(), edit.before, &edit.after, edit.tagsBefore,
                           edit.tagsAfter, &error);
    if (!error.isEmpty()) {
        refresh(); // fields and column go back to the stored values
        showMessage(error, true);
        return false;
    }
    installTags(m_mesh, edit.tagsBefore, edit.tagsAfter);
    const QString note = edit.note;
    if (m_canvas && m_canvas->undoStack())
        m_canvas->undoStack()->push(new ZoneUndo(m_model, m_mesh, std::move(edit)));
    m_model->markEdited();
    refresh();
    const auto &map = m_mesh->groundwaterZones();
    for (int i = 0; i < map.zones.size(); ++i)
        if (then.scope == AquiferZone::Cells
                ? map.zoneOfCell.value(then.cell, -1) == i
                : map.zones[i].scope == then.scope && map.zones[i].name == then.name)
            setCurrentZone(i);
    showMessage(note, false);
    return true;
}

bool GroundwaterPanel::setZoneValue(const QString &key, double value)
{
    if (!m_mesh || m_zone < 0 || m_zone >= m_mesh->groundwaterZones().zones.size())
        return false;
    // A drag's position carries rounding noise past the digits a field shows.
    if (std::isfinite(value))
        value = numberText(value).toDouble();
    const ZoneId id = idOf(m_zone);
    return commit(editZone(m_mesh->groundwaterRows(), m_mesh->groundwaterZones().zones[m_zone],
                           {{key, value}}),
                  id);
}

bool GroundwaterPanel::createZone(const QString &tag)
{
    if (!m_mesh || !m_model)
        return false;
    const auto &rows = m_mesh->groundwaterRows();
    const QVector<int> cells = selectedCells();
    if (rows.isEmpty()) {
        AquiferRowsEdit edit;
        edit.after = {defaultRow()};
        edit.text = tr("New groundwater zone for all cells");
        edit.note = tr("One zone made for every cell");
        return commit(edit, {AquiferZone::AllCells, QCoreApplication::translate("GroundwaterZones", "All cells"), -1});
    }
    QStringList tags;
    if (!readAquiferCellTags(m_model->engine(), &tags)) {
        showMessage(tr("The cell tags could not be read."), true);
        return false;
    }
    const auto &map = m_mesh->groundwaterZones();
    AquiferRow record = defaultRow(); // the values the first cell uses now
    const int zone = cells.isEmpty() ? -1 : map.zoneOfCell.value(cells.front(), -1);
    if (zone >= 0 && !map.zones[zone].rows.isEmpty()) {
        record = rows[map.zones[zone].rows.front()];
        for (int row : map.zones[zone].rows)
            if (rows[row].cell == cells.front())
                record = rows[row];
    }
    const QString clean = tag.simplified().replace(' ', '_');
    return commit(newZone(rows, tags, cells, record, tag, tagReferences(m_model->engine())),
                  clean.isEmpty() ? ZoneId{AquiferZone::Cells, {}, cells.value(0, -1)}
                                  : ZoneId{AquiferZone::Tag, clean, -1});
}

bool GroundwaterPanel::addSelectedCells()
{
    if (!m_mesh || !m_model || m_zone < 0)
        return false;
    if (selectedCells().isEmpty()) {
        showMessage(tr("Select cells on the map, then the zone, then Add Cells."), true);
        return false;
    }
    QStringList tags;
    if (!readAquiferCellTags(m_model->engine(), &tags)) {
        showMessage(tr("The cell tags could not be read."), true);
        return false;
    }
    const ZoneId id = idOf(m_zone);
    if (!commit(moveCellsToZone(m_mesh->groundwaterRows(), tags, selectedCells(),
                                m_mesh->groundwaterZones().zones[m_zone],
                                tagReferences(m_model->engine())),
                id))
        return false;
    releaseCells();
    return true;
}

bool GroundwaterPanel::deleteZone()
{
    if (!m_mesh || m_zone < 0)
        return false;
    return commit(removeZone(m_mesh->groundwaterRows(), m_mesh->groundwaterZones().zones[m_zone]),
                  {});
}

/*! Name a zone for the selected cells in the card. Without any row there is nothing to name yet:
 *  the first zone is the one for every cell. */
void GroundwaterPanel::openNewZone()
{
    if (!m_mesh || !m_model)
        return;
    if (m_mesh->groundwaterRows().isEmpty()) {
        createZone({});
        return;
    }
    const QVector<int> cells = selectedCells();
    if (cells.isEmpty())
        return showMessage(tr("Select cells on the map first: click or drag across them."), true);
    QStringList tags;
    readAquiferCellTags(m_model->engine(), &tags);
    const ZoneTagAdvice advice = adviseZoneTag(m_mesh->groundwaterRows(), tags, cells);
    QString name = advice.tag;
    for (int i = 1; name.isEmpty(); ++i)
        if (const QString next = tr("Zone_%1").arg(i); !tags.contains(next))
            name = next;
    m_tagNote->setText(
        !advice.byTag ? tr("One row for the zone. Infiltration and land use rows on the old tag "
                           "stop applying here.")
        : advice.tag.isEmpty()
            ? tr("One row for the zone. These cells have no tag yet, so nothing else changes.")
            : tr("One row for the zone, on the tag these cells already share. Nothing else "
                 "changes."));
    m_tagNote->setToolTip(advice.reason);
    m_newZoneName->setText(name);
    (advice.byTag ? m_byTag : m_byCell)->setChecked(true);
    m_newZoneName->setEnabled(advice.byTag);
    showMessage({}, false);
    m_zoneButtons->hide();
    m_newZoneCard->show();
    m_newZoneName->setFocus(Qt::OtherFocusReason);
    m_newZoneName->selectAll();
}

void GroundwaterPanel::closeNewZone()
{
    m_newZoneCard->hide();
    m_zoneButtons->show();
}

void GroundwaterPanel::createFromCard()
{
    const QString name = m_newZoneName->text().trimmed();
    if (selectedCells().isEmpty())
        return showMessage(tr("Select cells on the map first: click or drag across them."), true);
    if (m_byTag->isChecked() && name.isEmpty())
        return showMessage(tr("Enter a name for the zone."), true);
    if (!createZone(m_byTag->isChecked() ? name : QString()))
        return;
    closeNewZone();
    releaseCells();
}

void GroundwaterPanel::releaseCells()
{
    const QString note = m_note; // clearing the selection clears it
    if (m_selection)
        m_selection->clear();
    showMessage(note, false);
}
} // namespace openswmmvis::ui
