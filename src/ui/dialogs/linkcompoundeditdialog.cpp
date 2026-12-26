/**
 * @file      linkcompoundeditdialog.cpp
 * @brief     One modal dialog with a stacked-widget body, one page per compound link attribute
 *            (XSection / Inlet Usage).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/dialogs/linkcompoundeditdialog.h"
#include <QKeyEvent>
#include <QLineEdit>
#include "ui/panels/usagetablemodel.h"
#include "ui/theme/themehelpers.h"

#include "curve/curveregistry.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "sectiongeometry/sectionconversion.h"
#include "sectiongeometry/sectiongeometryregistry.h"
#include "transect/transectprovider.h"
#include "transect/transectregistry.h"
#include "ui/dialogs/transecteditordialog.h"
#include "street/streetprovider.h"
#include "street/streetregistry.h"
#include "ui/dialogs/streeteditordialog.h"
#include "inlet/inletregistry.h"
#include "ui/dialogs/inleteditordialog.h"
#include "ui/editors/dataobjectdraftsession.h"
#include "ui/editors/dataobjectstructureedit.h" // stepTarget
#include "ui/models/transectstationtablemodel.h"
#include "ui/panels/curvepointtablemodel.h"
#include "ui/properties/xsectshapegeom.h" // shared shape/geom metadata
#include "ui/sectionview/parametricsection.h"
#include "ui/sectionview/sectiongeometrycanvas.h"
#include "ui/sectionview/sectiongeometryeditor.h"
#include "ui/sectionview/sectionmodelbuilders.h"
#include "ui/sectionview/sectionpreviewwidget.h"
#include "ui/sectionview/shapepoints.h"
#include "ui/sectionview/streetsection.h"
#include "ui/sectionview/transectpoints.h"
#include "ui/sectionview/xsectdimensionhandles.h"
#include "ui/sectionview/xsecticonrenderer.h"
#include "ui/sectionview/xsectsampler.h"
#include "ui/widgets/labeledcontrols.h"
#include "ui/uiscrollhelpers.h"
#include "core/unitsystem.h"

#include <openswmm/engine/openswmm_edit.h> // swmm_table_delete
#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_infrastructure.h>
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <openswmm/engine/openswmm_tables.h>

#include <algorithm>
#include <cmath>
#include <utility>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFontMetrics>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPalette>
#include <QPointer>
#include <QPushButton>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QToolButton>
#include <QUndoStack>
#include <QVBoxLayout>

namespace
{

// SWMM_XSectShape labels + geom applicability now live in the shared
// header ui/properties/xsectshapegeom.h (single source of truth, also
// consumed by the Property Browser + Attribute Table). Thin local aliases
// keep the existing dialog code below unchanged.
using ShapeRow = openswmmvis::XsectShapeRow;
constexpr const auto &kShapes = openswmmvis::kXsectShapes;

/**
 * @param[in] engineId Raw engine SWMM_XSECT enum value, no validation.
 * @return Borrowed immutable shared metadata row, CIRCULAR fallback for unknown; never null/free.
 *   No source read/write or enum renumbering.
 */
inline const ShapeRow *findShapeRow(int engineId)
{
    return openswmmvis::findXsectShapeRow(engineId);
}

// Slice SP.3 — palette thumbnails are now rendered from engine geometry by
// `sectionview::xsectShapeIcon`, replacing the 26 hand-drawn
// `:/swmmvis/xsects/*.svg` assets. That keeps a tile and the live preview
// beside it from ever disagreeing, themes the artwork with the palette, and
// gives the five shapes that never had art (BASKETHANDLE / SEMICIRCULAR /
// CUSTOM / FORCE_MAIN / DUMMY) correct tiles for free.
/**
 * @param[in] engineId Raw shape enum forwarded to shared engine-geometry icon builder.
 * @param[in] size Requested logical-pixel thumbnail size forwarded unchanged.
 * @param[in] palette Borrowed drawing colors copied/used by shared renderer.
 * @return Owned icon value from xsectShapeIcon; placeholder/failure handling delegated there. No
 *   model link geometry writes or callback ownership. GUI-thread rendering.
 */
QIcon makeShapeIcon(int engineId, const QSize &size, const QPalette &palette)
{
    return openswmmvis::sectionview::xsectShapeIcon(engineId, size, palette);
}

//! Unit context for the preview, from the active project's UnitSystem.
/**
 * @return Diagram-unit defaults updated from current global UnitSystem SI flag/length label when
 *   available. Label/context only, no numeric conversion or bound-layer lookup.
 */
openswmmvis::sectionview::DiagramUnits previewUnits()
{
    openswmmvis::sectionview::DiagramUnits u;
    if (auto *us = UnitSystem::instance()) {
        u.si = us->isSI();
        u.lengthLabel = us->lengthLabel();
    }
    return u;
}

//! Two drafts describe the same section (exact values: both are read from the same widgets).
bool sameSection(const openswmmvis::XsectRecord &a, const openswmmvis::XsectRecord &b)
{
    return a.shape == b.shape && a.barrels == b.barrels && a.profileName == b.profileName &&
           std::equal(a.geom, a.geom + 4, b.geom);
}

//! True when a table of the model (a curve of any type, a time series) is named \p name.
bool tableNamed(SWMM_Engine engine, const QString &name)
{
    for (int i = 0, n = engine ? swmm_table_count(engine) : 0; i < n; ++i)
        if (const char *id = swmm_table_id(engine, i);
            id && name.compare(QString::fromUtf8(id), Qt::CaseInsensitive) == 0)
            return true;
    return false;
}

constexpr int kShapeCurveType = 4; // swmm_table_get_type's CURVE_SHAPE

//! The SHAPE curve named \p name (a curve of another type may share the name), or -1.
int shapeCurveIndex(SWMM_Engine engine, const QString &name)
{
    for (int i = 0, n = engine && !name.isEmpty() ? swmm_table_count(engine) : 0; i < n; ++i) {
        int type = -1;
        if (const char *id = swmm_table_id(engine, i);
            id && name.compare(QString::fromUtf8(id), Qt::CaseInsensitive) == 0 &&
            swmm_table_get_type(engine, i, &type) == SWMM_OK && type == kShapeCurveType)
            return i;
    }
    return -1;
}

//! The points of the SHAPE curve at table index \p curve as the engine holds them; none when one
//! cannot be read.
QVector<openswmmvis::curve::CurvePoint> shapeCurvePoints(SWMM_Engine engine, int curve)
{
    int n = 0;
    if (curve < 0 || swmm_table_get_point_count(engine, curve, &n) != SWMM_OK)
        return {};
    QVector<openswmmvis::curve::CurvePoint> points(n);
    for (int i = 0; i < n; ++i)
        if (swmm_table_get_point(engine, curve, i, &points[i].x, &points[i].y) != SWMM_OK)
            return {};
    return points;
}

//! A CUSTOM section \p depth deep drawn from shape-curve \p points (depth / full depth against
//! width / full depth); invalid when they cannot form a section.
openswmmvis::sectionview::XsectSampler
curveSampler(const QVector<openswmmvis::curve::CurvePoint> &points, double depth, bool si)
{
    QVector<double> y, w;
    for (const auto &point : points) {
        y << point.x;
        w << point.y;
    }
    return openswmmvis::sectionview::XsectSampler::fromCurve(depth, y, w, si);
}

//! A CUSTOM section \p depth deep drawn from the SHAPE curve \p name; invalid when there is no
//! such curve or it cannot form a section.
openswmmvis::sectionview::XsectSampler customSampler(SWMM_Engine engine, const QString &name,
                                                     double depth, bool si)
{
    const int curve = shapeCurveIndex(engine, name);
    return curve < 0 ? openswmmvis::sectionview::XsectSampler{}
                     : curveSampler(shapeCurvePoints(engine, curve), depth, si);
}

//! The CUSTOM links drawn from the SHAPE curve at table index \p curve.
QVector<int> customLinksOn(SWMM_Engine engine, int curve)
{
    QVector<int> links;
    for (int i = 0, n = curve >= 0 ? swmm_link_count(engine) : 0; i < n; ++i) {
        int shape = -1;
        double g[4]{};
        if (swmm_link_get_xsect(engine, i, &shape, &g[0], &g[1], &g[2], &g[3]) == SWMM_OK &&
            shape == SWMM_XSECT_CUSTOM && std::isfinite(g[1]) && std::lround(g[1]) == curve)
            links << i;
    }
    return links;
}

//! The engine's section for transect \p t: its stations and banks times its station multiplier,
//! 0 meaning 1, as the engine reads the transect.
openswmmvis::sectionview::XsectSampler
transectSampler(const openswmmvis::transect::TransectProvider &t, bool si)
{
    const double m = t.stationMultiplier() == 0.0 ? 1.0 : t.stationMultiplier();
    QVector<double> stations, elevations;
    for (const auto &pt : t.allPoints()) {
        stations << pt.first * m;
        elevations << pt.second;
    }
    return openswmmvis::sectionview::XsectSampler::fromTransect(
        stations, elevations, t.xLeftBank() * m, t.xRightBank() * m, t.nLeftBank(), t.nChannel(),
        t.nRightBank(), t.meanderFactor(), si);
}

//! One drag of a dimension handle: the geom box it set, from and to.
class SetGeomBoxCommand : public QUndoCommand
{
public:
    SetGeomBoxCommand(QDoubleSpinBox *box, double from, double to, const QString &text)
        : QUndoCommand(text), m_box(box), m_from(from), m_to(to)
    {
    }
    void undo() override
    {
        if (m_box)
            m_box->setValue(m_from);
    }
    void redo() override
    {
        if (m_box)
            m_box->setValue(m_to);
    }

private:
    QPointer<QDoubleSpinBox> m_box;
    double m_from;
    double m_to;
};

//! A shape the engine builds from its four geom values alone, which the editor draws.
bool isParametricShape(int shape)
{
    return shape >= 0 && shape != SWMM_XSECT_POLYGON && shape != SWMM_XSECT_CUSTOM &&
           shape != SWMM_XSECT_DUMMY && shape != openswmmvis::kXsectIrregularId &&
           shape != openswmmvis::kXsectStreetId;
}

//! Write \p vertices to the XPOLYGON curve \p name and rebuild the links drawn from it: through
//! the layer's registry when there is a layer (its views follow), a one-curve registry otherwise.
//! A curve the model does not have is added; no vertices removes the curve (a converted shape's
//! new curve, undone).
bool writeCurveVertices(SWMMModelLayer *layer, SWMM_Engine engine, const QString &name,
                        const QVector<openswmmvis::sectiongeometry::SectionVertex> &vertices)
{
    namespace sg = openswmmvis::sectiongeometry;
    if (layer) {
        auto *reg =
            qobject_cast<sg::SectionGeometryRegistry *>(layer->ensureSectionGeometryRegistry());
        if (!reg)
            return false;
        if (!reg->findByName(name))
            reg->loadFromEngine(engine); // a curve added since the registry was made
        sg::SectionGeometryProvider *p = reg->findByName(name);
        if (vertices.isEmpty()) {
            if (p)
                reg->remove(p);
            return sg::SectionGeometryRegistry::engineCurveIndex(engine, name) < 0;
        }
        if (!p)
            p = reg->create(name);
        return p && p->setAllVertices(vertices) && reg->saveToEngine(engine, name) == 1;
    }
    if (vertices.isEmpty()) {
        const int idx = sg::SectionGeometryRegistry::engineCurveIndex(engine, name);
        return idx < 0 || swmm_table_delete(engine, idx, nullptr) == SWMM_OK;
    }
    sg::SectionGeometryRegistry reg;
    sg::SectionGeometryProvider *p = reg.create(name);
    return p && p->setAllVertices(vertices) && reg.saveToEngine(engine, name) == 1;
}

//! Write \p points to the SHAPE curve \p name and set each CUSTOM link drawn from it again: the
//! engine builds a CUSTOM section when its link is set, not when its curve changes. Through the
//! layer's curve registry when there is a layer (its views follow), to the engine otherwise.
bool writeShapeCurve(SWMMModelLayer *layer, SWMM_Engine engine, const QString &name,
                     const QVector<openswmmvis::curve::CurvePoint> &points)
{
    using openswmmvis::curve::CurveProvider;
    using openswmmvis::curve::CurveRegistry;
    const int curve = shapeCurveIndex(engine, name);
    if (curve < 0)
        return false;
    auto *registry = layer ? qobject_cast<CurveRegistry *>(layer->ensureCurveRegistry()) : nullptr;
    // Mirrored to the engine at once, its CUSTOM conduits built again and announced.
    if (CurveProvider *live = registry ? registry->findByName(name) : nullptr)
        return live->setAllPoints(points);
    QVector<double> x, y;
    for (const auto &point : points) {
        x << point.x;
        y << point.y;
    }
    if (swmm_table_replace_points(engine, curve, x.constData(), y.constData(), int(x.size()), 0,
                                  0.0, nullptr) != SWMM_OK)
        return false;
    for (const int link : customLinksOn(engine, curve)) {
        int shape = -1;
        double g[4]{};
        if (swmm_link_get_xsect(engine, link, &shape, &g[0], &g[1], &g[2], &g[3]) != SWMM_OK ||
            swmm_link_set_xsect(engine, link, shape, g[0], g[1], g[2], g[3]) != SWMM_OK)
            return false;
        if (layer)
            emit layer->attributeChanged(QString::fromUtf8(swmm_link_id(engine, link)));
    }
    return true;
}

} // namespace

LinkCompoundEditDialog::LinkCompoundEditDialog(LinkCompoundEditRef ref, QWidget *parent)
    : QDialog(parent), m_ref(std::move(ref))
{
    // Iteration 2 (D2) — naming wires the app-wide layout persistence.
    setObjectName(QStringLiteral("LinkCompoundEditDialog"));
    setWindowTitle(tr("Edit Link Attribute — %1").arg(m_ref.linkName));

    if (m_ref.layer && m_ref.kind == LinkCompoundEditRef::InletUsage) {
        buildUsageEditor(this, usageRef(m_ref));
        connect(m_ref.layer, &SWMMModelLayer::engineAboutToClose, this,
                &LinkCompoundEditDialog::invalidateContext);
        connect(m_ref.layer, &QObject::destroyed, this, &LinkCompoundEditDialog::invalidateContext);
        return;
    }

    m_stack = new QStackedWidget(this);
    buildXSectionPage();
    buildInletUsagePage();

    switch (m_ref.kind) {
    case LinkCompoundEditRef::XSection:
        m_stack->setCurrentIndex(0);
        break;
    case LinkCompoundEditRef::InletUsage:
        m_stack->setCurrentIndex(1);
        break;
    }

    auto *root = new QVBoxLayout(this);
    root->addWidget(m_stack);
    if (m_ref.kind == LinkCompoundEditRef::XSection && !ownedRegulator()) {
        // A conduit's section is a draft: Apply writes it as one Undo step.
        using openswmmvis::ui::DataObjectDraftFooter;
        using openswmmvis::ui::DataObjectDraftSession;
        m_xsSession = new DataObjectDraftSession(
            {[this] {
                 if (m_xsEditor)
                     m_xsEditor->commitOpenEditor();
             },
             [this] {
                 openswmmvis::XsectRecord draft;
                 xsectDraft(draft);
                 return (sameSection(draft, m_xsBase) ? 0 : 1) + editedSharedCount();
             },
             [this](QString *why) { return applyXsectDraft(why); },
             [this] { loadXsectFromEngine(); }},
            this);
        m_xsSession->setModel(m_ref.layer); // Save / Run ask about an unapplied section
        auto *footer = new DataObjectDraftFooter(m_xsSession, this);
        footer->setObjectName(QStringLiteral("xsectDraftFooter"));
        connect(footer, &DataObjectDraftFooter::closeRequested, this, &QDialog::close);
        root->addWidget(footer);
        // The link changed elsewhere (Undo after Apply, the Attribute Table): follow the model,
        // or flag the draft so Apply asks before overwriting.
        if (m_ref.layer)
            connect(m_ref.layer, &SWMMModelLayer::attributeChanged, this,
                    [this](const QString &name) {
                        if (m_xsApplying || !m_ref.engine || name != m_ref.linkName)
                            return;
                        if (m_xsSession->hasDraft())
                            m_xsSession->noteExternalChange();
                        else
                            loadXsectFromEngine();
                    });
        // Curves added or removed elsewhere join or leave the curve pickers, the pick kept.
        // Queued: a registry announces a removal before the engine deletes the curve.
        if (m_ref.layer)
            connect(
                m_ref.layer, &SWMMModelLayer::dataObjectsChanged, this,
                [this] {
                    if (!m_ref.engine)
                        return;
                    const QString polygon = m_xsCurvePicker->currentText();
                    const QString shape = m_xsShapeCurvePicker->currentText();
                    refreshCurvePickerItems(polygon);
                    refreshShapeCurvePickerItems(shape);
                    if (m_xsCurvePicker->currentText() != polygon ||
                        m_xsShapeCurvePicker->currentText() != shape)
                        refreshXsectPreview(); // the picked curve was removed
                },
                Qt::QueuedConnection);
    } else {
        m_buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
        connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(m_buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        root->addWidget(m_buttons);
    }
    // The cross-section page's scroll area caps its size hint, so the dialog opened at about
    // 530x370 with the page scrolling. Open as wide as the page's panes ask (three columns of
    // shape tiles, the dimensions, the preview); a size the user picks is restored instead.
    if (m_ref.kind == LinkCompoundEditRef::XSection) {
        const QMargins margins = root->contentsMargins();
        resize(m_xsPanesWidth + margins.left() + margins.right(), 720);
    }
    setAccessibleDescription(
        m_xsSession
            ? tr("Changes are held until Apply; each Apply is one step of Undo.")
            : tr("Changes are applied immediately. Closing this editor does not undo changes."));
    if (ownedRegulator()) {
        m_linkCount = swmm_link_count(m_ref.engine);
        swmm_link_get_type(m_ref.engine, linkIdx(), &m_linkType);
        connect(m_ref.layer, &SWMMModelLayer::attributeChanged, this,
                [this](const QString &name) { if (name == m_ref.linkName) reloadRegulatorSection(); });
        connect(m_ref.layer, &SWMMModelLayer::objectRenamed, this,
                [this](const QString &from, const QString &to, int kind) {
                    if ((kind & SWMMModelLayer::kKindLink) && m_ref.linkName == from)
                        m_ref.linkName = to;
                });
    }
    if (m_ref.layer) {
        connect(m_ref.layer, &QObject::destroyed, this, &LinkCompoundEditDialog::invalidateContext);
        connect(m_ref.layer, SIGNAL(engineAboutToClose()), this, SLOT(invalidateContext()));
        connect(m_ref.layer, SIGNAL(geometryChanged()), this, SLOT(checkContext()));
    }
}

void LinkCompoundEditDialog::done(int result)
{
    if (m_xsSession && m_ref.engine && !m_xsSession->resolveBeforeClose())
        return;
    QDialog::done(result);
}

void LinkCompoundEditDialog::invalidateContext()
{
    m_ref.engine = nullptr;
    m_ref.layer = nullptr;
    setEnabled(false);
    reject();
}

void LinkCompoundEditDialog::checkContext()
{
    if (!m_ref.engine) return;
    if (!m_linkCount) {
        if (linkIdx() < 0) invalidateContext();
        return;
    }
    const int count = swmm_link_count(m_ref.engine), link = linkIdx();
    int type = -1;
    if ((link < 0 && count < m_linkCount) ||
        (link >= 0 && (swmm_link_get_type(m_ref.engine, link, &type) != SWMM_OK || type != m_linkType)))
        invalidateContext();
    m_linkCount = count;
}

LinkCompoundEditDialog::~LinkCompoundEditDialog()
{
    invalidateUsageEditor(this);
}

int LinkCompoundEditDialog::linkIdx() const
{
    if (!m_ref.engine || m_ref.linkName.isEmpty())
        return -1;
    return swmm_link_index(m_ref.engine, m_ref.linkName.toUtf8().constData());
}

// ---------------------------------------------------------------------------
// XSection page
// ---------------------------------------------------------------------------

void LinkCompoundEditDialog::buildXSectionPage()
{
    auto *page = new QWidget(m_stack);

    // Slice SC.1 extended — filter shape list by the link's engine type
    // so orifice cells only offer CIRCULAR / RECT_CLOSED and weirs only
    // offer the four legal weir cross-sections. Conduits get the full
    // 20-shape list. Look up the link type once and gate via lambdas.
    int linkType = 0; // 0 = Conduit, 2 = Orifice, 3 = Weir
    {
        const int idx = linkIdx();
        if (idx >= 0)
            swmm_link_get_type(m_ref.engine, idx, &linkType);
    }
    // Slice SP.3 — bare integers replaced with the SWMM_XSECT_* constants.
    // The old literals predated the 6.0 renumbering and were the same class of
    // drift XsectShapeRow warns about (see the IRREGULAR fix below).
    auto shapeAllowed = [linkType](int shape) {
        return openswmmvis::regulatorXsectAllowed(linkType, shape);
    };

    // §S.SC.1.a — horizontal QSplitter replaces the single QComboBox.
    // Left pane: QListWidget(IconMode) shape palette. Right pane: the
    // existing per-shape params form.
    m_xsSplitter = new QSplitter(Qt::Horizontal, page);
    m_xsSplitter->setObjectName(QStringLiteral("xsectionShapeSplitter"));
    m_xsSplitter->setChildrenCollapsible(false);

    // ---- Left: thumbnail palette ---------------------------------------
    m_xsShapeList = new QListWidget(m_xsSplitter);
    m_xsShapeList->setAccessibleName(tr("Cross-section shapes"));
    m_xsShapeList->setObjectName(QStringLiteral("xsectionShapeList"));
    m_xsShapeList->setViewMode(QListView::IconMode);
    m_xsShapeList->setFlow(QListView::LeftToRight);
    m_xsShapeList->setWrapping(true);
    m_xsShapeList->setResizeMode(QListView::Adjust);
    m_xsShapeList->setMovement(QListView::Static);
    m_xsShapeList->setSelectionMode(QAbstractItemView::SingleSelection);
    // Tile sized so the widest engine shape names fit on a single line
    // without truncation. The names contain underscores (e.g.
    // MOD_BASKETHANDLE, FILLED_CIRCULAR) which are not word-wrap break
    // points, so the cell must be as wide as the widest label rather than
    // relying on wrapping. Derive the width from the actual list font.
    const QSize kIconSize(112, 84);
    m_xsShapeList->setIconSize(kIconSize);
    const QFontMetrics fm(m_xsShapeList->font());
    int maxTextW = 0;
    for (const auto &row : kShapes)
        maxTextW = qMax(maxTextW, fm.horizontalAdvance(QString::fromLatin1(row.name)));
    const int kCellPad = 16;
    const int gridW = qMax(kIconSize.width(), maxTextW) + kCellPad;
    const int gridH = kIconSize.height() + fm.height() + kCellPad;
    m_xsShapeList->setGridSize(QSize(gridW, gridH));
    m_xsShapeList->setSpacing(6);
    // Each tile sizes to its own label: uniform item sizes gave every tile the first one's
    // (CIRCULAR), which elided the longer names (RECT_TRIANGULAR, MOD_BASKETHANDLE).
    m_xsShapeList->setWordWrap(true);
    m_xsShapeList->setMinimumWidth(2 * (gridW + 12) + 24);

    for (const auto &row : kShapes) {
        if (!shapeAllowed(row.engineId))
            continue;
        auto *item =
            new QListWidgetItem(makeShapeIcon(row.engineId, kIconSize, m_xsShapeList->palette()),
                                QString::fromLatin1(row.name), m_xsShapeList);
        item->setData(Qt::UserRole, row.engineId);
        item->setTextAlignment(Qt::AlignHCenter | Qt::AlignTop);
    }
    // The palette lays its tiles out again a moment after every resize (a size restored on
    // show, the user's resizing) and keeps its scroll offset, which can leave the conduit's
    // shape out of view. Its scroll range changes with each new layout: bring the current tile
    // back into view once that layout is done.
    connect(
        m_xsShapeList->verticalScrollBar(), &QScrollBar::rangeChanged, m_xsShapeList,
        [list = m_xsShapeList] {
            if (QListWidgetItem *current = list->currentItem())
                list->scrollToItem(current);
        },
        Qt::QueuedConnection);

    // ---- Middle: per-shape params form ---------------------------------
    auto *paramsPane = new QWidget(m_xsSplitter);
    auto *form = new QFormLayout(paramsPane);

    m_xsGeom1Spin = new QDoubleSpinBox(paramsPane);
    m_xsGeom2Spin = new QDoubleSpinBox(paramsPane);
    m_xsGeom3Spin = new QDoubleSpinBox(paramsPane);
    m_xsGeom4Spin = new QDoubleSpinBox(paramsPane);
    for (QDoubleSpinBox *s : {m_xsGeom1Spin, m_xsGeom2Spin, m_xsGeom3Spin, m_xsGeom4Spin}) {
        s->setRange(0.0, 1.0e9);
        s->setDecimals(4);
        s->setSingleStep(0.1);
    }
    for (int i = 0; auto *spin : {m_xsGeom1Spin, m_xsGeom2Spin, m_xsGeom3Spin, m_xsGeom4Spin}) {
        spin->setObjectName(QStringLiteral("xsectGeom%1").arg(++i));
        if (ownedRegulator()) {
            spin->setKeyboardTracking(false);
            spin->findChild<QLineEdit *>()->installEventFilter(this);
        }
    }
    m_xsBarrelsSpin = new QSpinBox(paramsPane);
    m_xsBarrelsSpin->setObjectName(QStringLiteral("xsectBarrels"));
    m_xsBarrelsSpin->setRange(1, 100);

    m_xsGeom1Label = new QLabel(tr("Geom 1"), paramsPane);
    m_xsGeom2Label = new QLabel(tr("Geom 2"), paramsPane);
    m_xsGeom3Label = new QLabel(tr("Geom 3"), paramsPane);
    m_xsGeom4Label = new QLabel(tr("Geom 4"), paramsPane);

    form->addRow(m_xsGeom1Label, m_xsGeom1Spin);
    form->addRow(m_xsGeom2Label, m_xsGeom2Spin);
    form->addRow(m_xsGeom3Label, m_xsGeom3Spin);
    form->addRow(m_xsGeom4Label, m_xsGeom4Spin);

    // §S.SC.1.b — Transect picker row (visible only for IRREGULAR).
    // Empty label arg → LabeledPickerCombo uses the form's left column
    // for its name, matching the rest of the rows.
    m_xsTransectLabel = new QLabel(tr("Transect"), paramsPane);
    m_xsTransectPicker = new LabeledPickerCombo(QString(), paramsPane);
    m_xsTransectPicker->setObjectName(QStringLiteral("xsectTransectPicker"));
    form->addRow(m_xsTransectLabel, m_xsTransectPicker);

    // Street picker row (visible only for STREET). Same pattern as transect.
    m_xsStreetLabel = new QLabel(tr("Street"), paramsPane);
    m_xsStreetPicker = new LabeledPickerCombo(QString(), paramsPane);
    m_xsStreetPicker->setObjectName(QStringLiteral("xsectStreetPicker"));
    form->addRow(m_xsStreetLabel, m_xsStreetPicker);

    // CUSTOM: the SHAPE curve that draws the section, picked by name. No curve editor opens from
    // here yet, so the picker has no "..." button.
    m_xsShapeCurveLabel = new QLabel(tr("Shape curve"), paramsPane);
    m_xsShapeCurvePicker = new LabeledPickerCombo(QString(), paramsPane);
    m_xsShapeCurvePicker->setObjectName(QStringLiteral("xsectShapeCurvePicker"));
    m_xsShapeCurvePicker->combo()->setAccessibleName(tr("Shape curve"));
    m_xsShapeCurvePicker->button()->hide();
    form->addRow(m_xsShapeCurveLabel, m_xsShapeCurvePicker);

    // Convert to POLYGON (conduits, which have the geometry editor): the draft's shape becomes a
    // new XPOLYGON curve to edit vertex by vertex.
    if (m_ref.kind == LinkCompoundEditRef::XSection && !ownedRegulator()) {
        m_xsConvertButton = new QPushButton(tr("Convert to POLYGON"), paramsPane);
        m_xsConvertButton->setObjectName(QStringLiteral("xsectConvertToPolygon"));
        m_xsConvertButton->setAutoDefault(false);
        m_xsConvertButton->setToolTip(
            tr("Freeze this shape into a new XPOLYGON curve that you can edit vertex by vertex. "
               "Apply adds the curve to the model."));
        form->addRow(m_xsConvertButton);
    }

    // POLYGON: the XPOLYGON curve that draws the section, picked by name, and the open flag.
    // No XPOLYGON curve editor to open from here yet, so the picker has no "..." button.
    m_xsCurveLabel = new QLabel(tr("Curve"), paramsPane);
    m_xsCurvePicker = new LabeledPickerCombo(QString(), paramsPane);
    m_xsCurvePicker->setObjectName(QStringLiteral("xsectCurvePicker"));
    m_xsCurvePicker->combo()->setAccessibleName(tr("XPOLYGON curve"));
    m_xsCurvePicker->button()->hide();
    form->addRow(m_xsCurveLabel, m_xsCurvePicker);
    m_xsOpenCheck = new QCheckBox(tr("Open channel"), paramsPane);
    m_xsOpenCheck->setObjectName(QStringLiteral("xsectOpenChannel"));
    form->addRow(m_xsOpenCheck);
    m_xsCurveUsers = new QLabel(paramsPane);
    m_xsCurveUsers->setObjectName(QStringLiteral("xsectCurveUsers"));
    m_xsCurveUsers->setWordWrap(true);
    m_xsCurveUsers->setStyleSheet(openswmmvis::ui::theme::hintStyle());
    m_xsCurveUsers->hide();
    form->addRow(m_xsCurveUsers);
    m_xsConvertNote = new QLabel(paramsPane);
    m_xsConvertNote->setObjectName(QStringLiteral("xsectConvertNote"));
    m_xsConvertNote->setWordWrap(true);
    m_xsConvertNote->setStyleSheet(openswmmvis::ui::theme::hintStyle());
    m_xsConvertNote->hide();
    form->addRow(m_xsConvertNote);

    form->addRow(tr("B&arrels"), m_xsBarrelsSpin);
    if (ownedRegulator()) {
        m_xsBarrelsSpin->hide();
        form->labelForField(m_xsBarrelsSpin)->hide();
    }

    m_xsSummaryLabel = new QLabel(paramsPane);
    m_xsSummaryLabel->setObjectName(QStringLiteral("xsectSummary"));
    m_xsSummaryLabel->setStyleSheet(openswmmvis::ui::theme::hintStyle());
    form->addRow(QString{}, m_xsSummaryLabel);

    // ---- Right: live preview -------------------------------------------
    // Slice SP.3 — the section is drawn from the same engine geometry the
    // solver uses (sampled via swmm_xsect_width_of_depth), so what the user
    // sees while typing IS the section they are about to store.
    m_xsViewStack = new QStackedWidget(m_xsSplitter);
    m_xsPreview = new openswmmvis::sectionview::SectionPreviewWidget(m_xsViewStack);
    m_xsPreview->setObjectName(QStringLiteral("xsectionPreview"));
    m_xsPreview->setPlaceholderText(tr("Pick a shape to preview its section."));
    m_xsViewStack->addWidget(m_xsPreview);
    // A POLYGON conduit's curve is edited here, on a draft copy, with its own Undo until Apply;
    // a parametric shape is drawn here from the geom boxes.
    if (m_ref.kind == LinkCompoundEditRef::XSection && !ownedRegulator()) {
        m_xsParametric = new openswmmvis::sectionview::ParametricSection(this);
        m_xsGeometryUndo = new QUndoStack(this);
        m_xsGeometryUndo->setObjectName(QStringLiteral("xsectGeometryUndo"));
        m_xsDimensionUndo = new QUndoStack(this);
        m_xsDimensionUndo->setObjectName(QStringLiteral("xsectDimensionUndo"));
        // An IRREGULAR conduit's transect: its stations on the drawing and in this table, each
        // edit one step of the transect's own Undo.
        m_xsTransectUndo = new QUndoStack(this);
        m_xsTransectUndo->setObjectName(QStringLiteral("xsectTransectUndo"));
        m_xsStationTable = new openswmmvis::ui::TransectStationTableModel(this);
        m_xsStationTable->setUndoStack(m_xsTransectUndo);
        const QString length = previewUnits().lengthLabel;
        m_xsStationTable->setUnitsSuffix(length.isEmpty() ? QString()
                                                          : QStringLiteral("(%1)").arg(length));
        // A CUSTOM conduit's shape curve: its points on the drawing and in this table, each edit
        // one step of the curve's own Undo.
        m_xsShapeCurveUndo = new QUndoStack(this);
        m_xsShapeCurveUndo->setObjectName(QStringLiteral("xsectShapeCurveUndo"));
        m_xsShapeTable = new openswmmvis::ui::CurvePointTableModel(this);
        m_xsShapeTable->setUndoStack(m_xsShapeCurveUndo);
        // A STREET conduit's street: its dimensions on the drawing, each drag one step of the
        // street's own Undo.
        m_xsStreetUndo = new QUndoStack(this);
        m_xsStreetUndo->setObjectName(QStringLiteral("xsectStreetUndo"));
        m_xsEditor = new openswmmvis::sectionview::SectionGeometryEditor(m_xsViewStack);
        m_xsEditor->setObjectName(QStringLiteral("xsectGeometryEditor"));
        m_xsEditor->setUndoStack(m_xsGeometryUndo);
        m_xsEditor->setUnitsSuffix(previewUnits().lengthLabel);
        m_xsViewStack->addWidget(m_xsEditor);

        // A dimension handle dragged on the drawing sets its geom box, the draft; one drag is one
        // step of the editor's Undo. The focused box accents its handle.
        const auto box = [this](int slot) {
            return slot == 1   ? m_xsGeom1Spin
                   : slot == 2 ? m_xsGeom2Spin
                   : slot == 3 ? m_xsGeom3Spin
                               : m_xsGeom4Spin;
        };
        const auto label = [this](int slot) {
            return slot == 1   ? m_xsGeom1Label
                   : slot == 2 ? m_xsGeom2Label
                   : slot == 3 ? m_xsGeom3Label
                               : m_xsGeom4Label;
        };
        auto *drawing = m_xsEditor->canvas();
        connect(drawing, &openswmmvis::sectionview::SectionGeometryCanvas::dimensionDragged, this,
                [this, box](int slot, double value) {
                    // The box holds a few places: the nearest value it holds that the engine
                    // takes.
                    QDoubleSpinBox *b = box(slot);
                    b->setValue(openswmmvis::sectionview::xsectDimensionRounded(
                        m_xsParametric->shape(), slot, m_xsParametric->geometry(), value,
                        b->decimals(), m_xsParametric->si()));
                });
        connect(drawing, &openswmmvis::sectionview::SectionGeometryCanvas::dimensionDragFinished,
                this, [this, box, label](int slot, double from) {
                    QDoubleSpinBox *b = box(slot);
                    if (b->value() != from)
                        m_xsDimensionUndo->push(new SetGeomBoxCommand(
                            b, from, b->value(), tr("Change %1").arg(label(slot)->text())));
                });
        // The drawing is the context: no focus change reaches it once it is gone.
        connect(qApp, &QApplication::focusChanged, drawing,
                [drawing, box](QWidget *, QWidget *now) {
                    int slot = 0;
                    for (int i = 1; i <= 4 && now; ++i)
                        if (box(i) == now || box(i)->isAncestorOf(now))
                            slot = i;
                    drawing->setAccentedSlot(slot);
                });
    }

    m_xsSplitter->addWidget(m_xsShapeList);
    m_xsSplitter->addWidget(paramsPane);
    m_xsSplitter->addWidget(m_xsViewStack);
    m_xsSplitter->setStretchFactor(0, 1);
    m_xsSplitter->setStretchFactor(1, 1);
    m_xsSplitter->setStretchFactor(2, 2);
    // The palette opens three tiles wide (the minimum above is two).
    const QList<int> paneWidths{3 * (gridW + 12) + 24, 280, 360};
    m_xsSplitter->setSizes(paneWidths);
    m_xsPanesWidth = 2 * m_xsSplitter->handleWidth();
    for (const int width : paneWidths)
        m_xsPanesWidth += width;

    auto *pageLay = new QVBoxLayout(page);
    pageLay->setContentsMargins(0, 0, 0, 0);
    pageLay->addWidget(m_xsSplitter);

    loadXsectFromEngine();

    // Conduit edits go to the draft (Apply writes it); regulator fields commit through their
    // checked path.
    connect(m_xsShapeList, &QListWidget::currentItemChanged, this,
            [this](QListWidgetItem *cur, QListWidgetItem *prev) {
                if (m_xsSuppressApply || !cur)
                    return;
                // A dimension drag's step sets a box of the shape it was made on.
                if (m_xsDimensionUndo)
                    m_xsDimensionUndo->clear();
                // A polygon starts at scale 1, closed, with no curve: the old diameter is not a
                // scale, and nothing is written until a curve is picked.
                const auto polygon = [](QListWidgetItem *item) {
                    return item && item->data(Qt::UserRole).toInt() == SWMM_XSECT_POLYGON;
                };
                if (polygon(cur) && !polygon(prev)) {
                    m_xsSuppressApply = true;
                    m_xsGeom1Spin->setValue(1.0);
                    m_xsOpenCheck->setChecked(false);
                    m_xsCurvePicker->setCurrentText(QString());
                    m_xsSuppressApply = false;
                }
                updateXsectFieldVisibility();
                if (ownedRegulator())
                    applyRegulatorField("link_xsect_shape", cur->data(Qt::UserRole));
                else
                    xsectEdited();
                refreshXsectPreview();
                // A different shape is a different drawing; geom edits below
                // deliberately keep whatever zoom the user has set.
                if (m_xsPreview)
                    m_xsPreview->zoomToExtents();
            });
    // Slice SP.3 — the preview redraws on every keystroke, ahead of (and
    // independently of) the engine write, so an intermediate value that the
    // engine rejects still shows the user what they are typing.
    auto applyOnChange = [this](int ordinal) {
        return [this, ordinal](double) {
            if (m_xsSuppressApply)
                return;
            if (ownedRegulator()) {
                const auto *spin = ordinal == 1 ? m_xsGeom1Spin : ordinal == 2 ? m_xsGeom2Spin :
                                   ordinal == 3 ? m_xsGeom3Spin : m_xsGeom4Spin;
                applyRegulatorField(QStringLiteral("link_xsect_geom%1").arg(ordinal), spin->value());
            } else
                xsectEdited();
            refreshXsectPreview(ordinal);
        };
    };
    connect(m_xsGeom1Spin, &QDoubleSpinBox::valueChanged, this, applyOnChange(1));
    connect(m_xsGeom2Spin, &QDoubleSpinBox::valueChanged, this, applyOnChange(2));
    connect(m_xsGeom3Spin, &QDoubleSpinBox::valueChanged, this, applyOnChange(3));
    connect(m_xsGeom4Spin, &QDoubleSpinBox::valueChanged, this, applyOnChange(4));
    connect(m_xsBarrelsSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) {
        if (!m_xsSuppressApply)
            xsectEdited();
    });

    // §S.SC.1.b — Transect picker wiring. The combo's name selection
    // goes to the draft, which Apply writes (the name is mapped to the
    // transect's index then). The "..." button opens the
    // TransectEditorDialog CRUD modal so the user can create / edit /
    // delete transects without leaving the cross-section dialog.
    connect(m_xsTransectPicker, &LabeledPickerCombo::currentTextChanged, this,
            [this](const QString &) {
                if (m_xsSuppressApply)
                    return;
                xsectEdited();
                refreshXsectPreview();
            });
    connect(m_xsTransectPicker, &LabeledPickerCombo::pickerClicked, this,
            &LinkCompoundEditDialog::onTransectPickerClicked);

    // Street picker wiring — same contract as the transect picker.
    connect(m_xsStreetPicker, &LabeledPickerCombo::currentTextChanged, this,
            [this](const QString &) {
                if (m_xsSuppressApply)
                    return;
                xsectEdited();
                refreshXsectPreview();
            });
    connect(m_xsStreetPicker, &LabeledPickerCombo::pickerClicked, this,
            &LinkCompoundEditDialog::onStreetPickerClicked);

    // CUSTOM shape curve — same contract: Apply maps the name to the curve index.
    connect(m_xsShapeCurvePicker, &LabeledPickerCombo::currentTextChanged, this,
            [this](const QString &) {
                if (m_xsSuppressApply)
                    return;
                xsectEdited();
                refreshXsectPreview();
            });

    // POLYGON curve and open flag — same contract: Apply maps the name to the curve index.
    connect(m_xsCurvePicker, &LabeledPickerCombo::currentTextChanged, this,
            [this](const QString &) {
                if (m_xsSuppressApply)
                    return;
                xsectEdited();
                refreshXsectPreview();
            });
    connect(m_xsOpenCheck, &QCheckBox::toggled, this, [this](bool) {
        if (m_xsSuppressApply)
            return;
        xsectEdited();
        refreshXsectPreview();
    });
    if (m_xsConvertButton)
        connect(m_xsConvertButton, &QPushButton::clicked, this,
                &LinkCompoundEditDialog::convertToPolygon);

    m_stack->addWidget(OpenSWMM::Ui::wrapInScrollArea(page, m_stack));
}

// Slice SP.3 — live preview, built from the widgets rather than the engine.
void LinkCompoundEditDialog::refreshXsectPreview(int highlightOrdinal)
{
    if (!m_xsPreview)
        return;
    syncXsectEditor();

    namespace sv = openswmmvis::sectionview;

    QListWidgetItem *cur = m_xsShapeList ? m_xsShapeList->currentItem() : nullptr;
    if (!cur) {
        m_xsPreview->setModel(sv::SectionDiagramModel{});
        return;
    }
    const int shape = cur->data(Qt::UserRole).toInt();
    const sv::DiagramUnits units = previewUnits();
    const QString title = m_ref.linkName;

    // IRREGULAR / STREET geometry comes from the picked provider, not from
    // geom1 (an index).
    //
    // NB this deliberately differs from the Section View dock, which resolves
    // the same shapes from the ENGINE's transect / street tables. Here the
    // registry is the right source precisely because it is the uncommitted
    // one: the user may have just edited station-elevation pairs in the
    // transect editor and not yet flushed them, and the preview beside the
    // picker has to show what they just drew, not what the engine still holds.
    if (shape == openswmmvis::kXsectIrregularId) {
        const QString name = m_xsTransectPicker ? m_xsTransectPicker->currentText() : QString();
        openswmmvis::transect::TransectProvider *prov = nullptr;
        if (m_ref.layer && !name.isEmpty()) {
            if (auto *reg = qobject_cast<openswmmvis::transect::TransectRegistry *>(
                    m_ref.layer->ensureTransectRegistry())) {
                for (auto *p : reg->providers())
                    if (p && p->name() == name) {
                        prov = p;
                        break;
                    }
            }
        }
        if (!prov) {
            sv::SectionDiagramModel m;
            m.title = title;
            m.subtitle = QStringLiteral("IRREGULAR");
            m.emptyText = tr("Pick a transect to preview its section.");
            m_xsPreview->setModel(m);
            return;
        }

        m_xsPreview->setModel(sv::buildSamplerPreview(transectSampler(*prov, units.si), title,
                                                      tr("IRREGULAR — %1").arg(name), units));
        return;
    }

    if (shape == openswmmvis::kXsectStreetId) {
        const QString name = m_xsStreetPicker ? m_xsStreetPicker->currentText() : QString();
        openswmmvis::street::StreetProvider *prov = nullptr;
        if (m_ref.layer && !name.isEmpty()) {
            if (auto *reg = qobject_cast<openswmmvis::street::StreetRegistry *>(
                    m_ref.layer->ensureStreetRegistry())) {
                for (auto *p : reg->providers())
                    if (p && p->name() == name) {
                        prov = p;
                        break;
                    }
            }
        }
        if (!prov) {
            sv::SectionDiagramModel m;
            m.title = title;
            m.subtitle = QStringLiteral("STREET");
            m.emptyText = tr("Pick a street to preview its section.");
            m_xsPreview->setModel(m);
            return;
        }

        sv::XsectSampler s = sv::XsectSampler::fromStreet(
            prov->crownWidth(), prov->curbHeight(), prov->crossSlope(), prov->roadRoughness(),
            prov->gutterDepression(), prov->gutterWidth(), prov->sides(), prov->backingWidth(),
            prov->backingSlope(), prov->backingRoughness(), units.si);
        m_xsPreview->setModel(
            sv::buildSamplerPreview(s, title, tr("STREET — %1").arg(name), units));
        return;
    }

    // POLYGON: the picked curve at the link's scale, from the engine.
    if (shape == SWMM_XSECT_POLYGON) {
        const QString name = m_xsCurvePicker ? m_xsCurvePicker->currentText() : QString();
        auto vertices = openswmmvis::sectiongeometry::SectionGeometryRegistry::engineCurveVertices(
            m_ref.engine, name);
        const double scale = m_xsGeom1Spin->value();
        for (auto &v : vertices) {
            v.x *= scale;
            v.y *= scale;
        }
        m_xsPreview->setModel(sv::buildBoundaryPreview(
            vertices, m_xsOpenCheck->isChecked(), title,
            name.isEmpty() ? QStringLiteral("POLYGON") : tr("POLYGON — %1").arg(name), units));
        return;
    }

    // CUSTOM: the picked SHAPE curve at the draft's depth, from the engine.
    if (shape == SWMM_XSECT_CUSTOM) {
        const QString name = m_xsShapeCurvePicker->currentText();
        const sv::XsectSampler s =
            customSampler(m_ref.engine, name, m_xsGeom1Spin->value(), units.si);
        if (!s.isValid()) {
            sv::SectionDiagramModel m;
            m.title = title;
            m.subtitle = QStringLiteral("CUSTOM");
            m.emptyText = name.isEmpty() ? tr("Pick a shape curve to preview its section.")
                                         : tr("%1 cannot form a section at this depth.").arg(name);
            m_xsPreview->setModel(m);
            return;
        }
        m_xsPreview->setModel(
            sv::buildSamplerPreview(s, title, tr("CUSTOM — %1").arg(name), units));
        return;
    }

    sv::SectionDiagramModel m = sv::buildXsectEditorPreview(
        shape, m_xsGeom1Spin->value(), m_xsGeom2Spin->value(), m_xsGeom3Spin->value(),
        m_xsGeom4Spin->value(), units, highlightOrdinal);
    m.title = title;
    m_xsPreview->setModel(std::move(m));
}

// §S.SC.1.b — Refresh the picker's items from the layer's registry. We
// always feed off the layer's TransectRegistry rather than the engine's
// transect list because the registry is the editable source of truth
// and `pickTransect` mutates it inline; the engine flush happens on
// dialog close.
void LinkCompoundEditDialog::refreshTransectPickerItems(const QString &selected)
{
    if (!m_xsTransectPicker)
        return;

    QStringList names;
    if (m_ref.layer) {
        if (auto *reg = qobject_cast<openswmmvis::transect::TransectRegistry *>(
                m_ref.layer->ensureTransectRegistry())) {
            for (auto *p : reg->providers())
                if (p)
                    names << p->name();
        }
    }

    // Suppress the resulting currentTextChanged while we repopulate:
    // only a user's pick is an edit of the draft.
    const bool prevSuppress = m_xsSuppressApply;
    m_xsSuppressApply = true;
    m_xsTransectPicker->setItems(names, selected);
    m_xsSuppressApply = prevSuppress;
}

void LinkCompoundEditDialog::onTransectPickerClicked()
{
    if (!m_ref.layer)
        return;
    auto *reg = qobject_cast<openswmmvis::transect::TransectRegistry *>(
        m_ref.layer->ensureTransectRegistry());
    if (!reg)
        return;

    const QString initial = m_xsTransectPicker ? m_xsTransectPicker->currentText() : QString();
    const QString chosen = openswmmvis::ui::TransectEditorDialog::pickTransect(
        reg, m_ref.layer, /*undoStack=*/nullptr, initial, this);
    if (chosen.isEmpty()) {
        // User canceled or deleted everything — still refresh the list
        // so newly-created-but-not-chosen entries appear in the combo.
        refreshTransectPickerItems(initial);
        return;
    }

    refreshTransectPickerItems(chosen);
    // refreshTransectPickerItems suppressed the change signal; count the picked name explicitly.
    xsectEdited();
    refreshXsectPreview();
}

void LinkCompoundEditDialog::refreshStreetPickerItems(const QString &selected)
{
    if (!m_xsStreetPicker)
        return;

    QStringList names;
    if (m_ref.layer) {
        if (auto *reg = qobject_cast<openswmmvis::street::StreetRegistry *>(
                m_ref.layer->ensureStreetRegistry())) {
            for (auto *p : reg->providers())
                if (p)
                    names << p->name();
        }
    }

    const bool prevSuppress = m_xsSuppressApply;
    m_xsSuppressApply = true;
    m_xsStreetPicker->setItems(names, selected);
    m_xsSuppressApply = prevSuppress;
}

void LinkCompoundEditDialog::onStreetPickerClicked()
{
    if (!m_ref.layer)
        return;
    auto *reg =
        qobject_cast<openswmmvis::street::StreetRegistry *>(m_ref.layer->ensureStreetRegistry());
    if (!reg)
        return;

    const QString initial = m_xsStreetPicker ? m_xsStreetPicker->currentText() : QString();
    const QString chosen =
        openswmmvis::ui::StreetEditorDialog::pickStreet(reg, m_ref.layer, initial, this);
    if (chosen.isEmpty()) {
        refreshStreetPickerItems(initial);
        return;
    }

    refreshStreetPickerItems(chosen);
    xsectEdited();
    refreshXsectPreview();
}

void LinkCompoundEditDialog::refreshCurvePickerItems(const QString &selected)
{
    if (!m_xsCurvePicker)
        return;
    const bool wasSuppressed = m_xsSuppressApply;
    m_xsSuppressApply = true;
    QStringList names =
        openswmmvis::sectiongeometry::SectionGeometryRegistry::engineCurveNames(m_ref.engine);
    for (auto it = m_xsCurveDrafts.cbegin(); it != m_xsCurveDrafts.cend(); ++it)
        if (it->isNew)
            names << it.key();
    m_xsCurvePicker->setItems(names, selected);
    m_xsSuppressApply = wasSuppressed;
}

void LinkCompoundEditDialog::refreshShapeCurvePickerItems(const QString &selected)
{
    if (!m_xsShapeCurvePicker)
        return;
    QStringList names;
    for (int i = 0, n = m_ref.engine ? swmm_table_count(m_ref.engine) : 0; i < n; ++i) {
        int type = -1;
        const char *id = nullptr;
        if (swmm_table_get_type(m_ref.engine, i, &type) == SWMM_OK && type == kShapeCurveType &&
            (id = swmm_table_id(m_ref.engine, i)) && *id)
            names << QString::fromUtf8(id);
    }
    const bool wasSuppressed = m_xsSuppressApply;
    m_xsSuppressApply = true;
    m_xsShapeCurvePicker->setItems(names, selected);
    m_xsSuppressApply = wasSuppressed;
}

void LinkCompoundEditDialog::updateXsectFieldVisibility()
{
    QListWidgetItem *cur = m_xsShapeList ? m_xsShapeList->currentItem() : nullptr;
    const int shapeId = cur ? cur->data(Qt::UserRole).toInt() : 0;
    const ShapeRow *row = findShapeRow(shapeId);
    const bool isIrregular = (shapeId == openswmmvis::kXsectIrregularId);
    const bool isStreet = (shapeId == openswmmvis::kXsectStreetId);
    const bool isPolygon = (shapeId == SWMM_XSECT_POLYGON);
    const bool isCustom = (shapeId == SWMM_XSECT_CUSTOM);

    auto setRow = [](QLabel *lbl, QDoubleSpinBox *spin, const char *text) {
        const bool show = (text && *text);
        lbl->setVisible(show);
        spin->setVisible(show);
        if (show)
            lbl->setText(QString::fromLatin1(text));
    };
    // §S.SC.1.b — For IRREGULAR (and STREET) the engine's geom1 is an
    // index into the transect / street list, not a length-like geometry,
    // so hide the numeric spin and surface the name picker instead. All
    // other shapes use the spin as before.
    if (isIrregular || isStreet) {
        m_xsGeom1Label->setVisible(false);
        m_xsGeom1Spin->setVisible(false);
    } else {
        setRow(m_xsGeom1Label, m_xsGeom1Spin, row->geom1Label);
    }
    // POLYGON's geom2 and geom3 are the open check box and the curve picker; CUSTOM's geom2 is
    // the shape-curve picker.
    setRow(m_xsGeom2Label, m_xsGeom2Spin, isPolygon || isCustom ? "" : row->geom2Label);
    setRow(m_xsGeom3Label, m_xsGeom3Spin, isPolygon ? "" : row->geom3Label);
    setRow(m_xsGeom4Label, m_xsGeom4Spin, row->geom4Label);

    if (m_xsTransectLabel)
        m_xsTransectLabel->setVisible(isIrregular);
    if (m_xsTransectPicker)
        m_xsTransectPicker->setVisible(isIrregular);
    if (m_xsStreetLabel)
        m_xsStreetLabel->setVisible(isStreet);
    if (m_xsStreetPicker)
        m_xsStreetPicker->setVisible(isStreet);
    if (m_xsShapeCurveLabel)
        m_xsShapeCurveLabel->setVisible(isCustom);
    if (m_xsShapeCurvePicker)
        m_xsShapeCurvePicker->setVisible(isCustom);
    if (m_xsCurveLabel)
        m_xsCurveLabel->setVisible(isPolygon);
    if (m_xsCurvePicker)
        m_xsCurvePicker->setVisible(isPolygon);
    if (m_xsOpenCheck)
        m_xsOpenCheck->setVisible(isPolygon);
}

QString LinkCompoundEditDialog::computeXsectSummary() const
{
    const int idx = linkIdx();
    if (idx < 0)
        return tr("(no link)");
    int shape = 0;
    double g1 = 0, g2 = 0, g3 = 0, g4 = 0;
    if (swmm_link_get_xsect(m_ref.engine, idx, &shape, &g1, &g2, &g3, &g4) != SWMM_OK)
        return tr("(unknown)");
    if (shape == SWMM_XSECT_POLYGON)
        return openswmmvis::xsectPolygonSummary(m_ref.engine, g1, g3);
    const ShapeRow *row = findShapeRow(shape);
    // §S.SC.1.b — the cell label used to resolve IRREGULAR's geom1 to a
    // transect name. It is not reliably an index (see the note in
    // buildXSectionPage), so name the picked transect when the user has just
    // chosen one in this dialog and fall back to an em-dash otherwise, rather
    // than printing a name that may belong to a different transect.
    if (shape == openswmmvis::kXsectIrregularId) {
        const QString picked = m_xsTransectPicker ? m_xsTransectPicker->currentText() : QString();
        return tr("%1 (%2)").arg(QString::fromLatin1(row->name),
                                 picked.isEmpty() ? tr("—") : picked);
    }
    if (shape == SWMM_XSECT_CUSTOM)
        return openswmmvis::xsectCustomSummary(m_ref.engine, g1, g2);
    // STREET's geom1 is a street index; resolve to the street name.
    if (shape == openswmmvis::kXsectStreetId) {
        const int sIdx = static_cast<int>(std::lround(g1));
        QString stName;
        if (sIdx >= 0 && sIdx < swmm_street_count(m_ref.engine)) {
            if (const char *id = swmm_street_id(m_ref.engine, sIdx))
                stName = QString::fromUtf8(id);
        }
        return tr("%1 (%2)").arg(QString::fromLatin1(row->name),
                                 stName.isEmpty() ? tr("—") : stName);
    }
    if (g2 > 0.0)
        return tr("%1 (%2 × %3)")
            .arg(QString::fromLatin1(row->name))
            .arg(g1, 0, 'g', 4)
            .arg(g2, 0, 'g', 4);
    return tr("%1 (%2)").arg(QString::fromLatin1(row->name)).arg(g1, 0, 'g', 4);
}

bool LinkCompoundEditDialog::ownedRegulator() const
{
    int type = -1;
    return m_ref.layer && m_ref.engine && linkIdx() >= 0 &&
           swmm_link_get_type(m_ref.engine, linkIdx(), &type) == SWMM_OK &&
           (type == SWMM_LINK_ORIFICE || type == SWMM_LINK_WEIR);
}

void LinkCompoundEditDialog::applyRegulatorField(const QString &key, const QVariant &value)
{
    QString error;
    const bool ok = m_ref.layer && m_ref.layer->pushLinkStructureEdits(m_ref.linkName, {{key, value}}, &error);
    reloadRegulatorSection();
    if (!ok && m_xsSummaryLabel) m_xsSummaryLabel->setText(error);
}

void LinkCompoundEditDialog::reloadRegulatorSection()
{
    if (!ownedRegulator()) return;
    int shape = -1;
    double g[4];
    if (swmm_link_get_xsect(m_ref.engine, linkIdx(), &shape, &g[0], &g[1], &g[2], &g[3]) != SWMM_OK) return;
    m_xsSuppressApply = true;
    for (int i = 0; i < m_xsShapeList->count(); ++i)
        if (m_xsShapeList->item(i)->data(Qt::UserRole).toInt() == shape) m_xsShapeList->setCurrentRow(i);
    int i = 0;
    for (auto *spin : {m_xsGeom1Spin, m_xsGeom2Spin, m_xsGeom3Spin, m_xsGeom4Spin}) spin->setValue(g[i++]);
    m_xsSuppressApply = false;
    updateXsectFieldVisibility();
    refreshXsectPreview();
    m_ref.summary = computeXsectSummary();
    m_xsSummaryLabel->setText(m_ref.summary);
}

bool LinkCompoundEditDialog::eventFilter(QObject *object, QEvent *event)
{
    if (event->type() == QEvent::KeyPress &&
        static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape && ownedRegulator()) {
        reloadRegulatorSection();
        return true;
    }
    return QDialog::eventFilter(object, event);
}

void LinkCompoundEditDialog::loadXsectFromEngine()
{
    clearCurveDrafts(); // the picked curve is seeded again from the model
    clearTransectDrafts();
    clearShapeCurveDrafts();
    clearStreetDrafts();
    if (m_xsDimensionUndo)
        m_xsDimensionUndo->clear(); // its steps set the boxes the model refills
    const int idx = linkIdx();
    if (idx >= 0) {
        int shape = 0;
        double g1 = 0, g2 = 0, g3 = 0, g4 = 0;
        swmm_link_get_xsect(m_ref.engine, idx, &shape, &g1, &g2, &g3, &g4);
        int barrels = 1;
        swmm_link_get_barrels(m_ref.engine, idx, &barrels);

        m_xsSuppressApply = true;
        int listRow = 0;
        for (int i = 0; i < m_xsShapeList->count(); ++i) {
            if (m_xsShapeList->item(i)->data(Qt::UserRole).toInt() == shape) {
                listRow = i;
                break;
            }
        }
        m_xsShapeList->setCurrentRow(listRow);
        m_xsGeom1Spin->setValue(g1);
        m_xsGeom2Spin->setValue(g2);
        m_xsGeom3Spin->setValue(g3);
        m_xsGeom4Spin->setValue(g4);
        m_xsBarrelsSpin->setValue(std::max(1, barrels));

        // §S.SC.1.b — Populate the transect picker. For IRREGULAR shape
        // geom1 carries the transect index; translate that to the name
        // via the engine API. For other shapes we still seed the items
        // so the picker is ready the moment the user switches shape.
        QString currentTransectName;
        // Slice SP.3 BUGFIX — this compared against a stale literal 19, which
        // is VERT_ELLIPSE under the 6.0 numbering; SWMM_XSECT_IRREGULAR is 21.
        // The effect was that opening the dialog on an irregular conduit never
        // populated (nor showed) the transect picker. Exactly the drift the
        // XsectShapeRow comment warns about — hence the named constants here
        // and at every other former literal in this file.
        //
        // For IRREGULAR geom1 carries the transect index (the engine's
        // swmm_link_get_xsect resolves the retained transect name back to an
        // index, mirroring STREET below); -1 means unresolved, which leaves
        // the picker unselected.
        if (shape == openswmmvis::kXsectIrregularId) {
            const int tIdx = static_cast<int>(std::lround(g1));
            if (m_ref.engine && tIdx >= 0 && tIdx < swmm_transect_count(m_ref.engine)) {
                if (const char *id = swmm_transect_id(m_ref.engine, tIdx))
                    currentTransectName = QString::fromUtf8(id);
            }
        }
        refreshTransectPickerItems(currentTransectName);

        // Populate the street picker. For STREET shape geom1 carries the
        // street index; translate to the name via the engine API.
        QString currentStreetName;
        if (shape == openswmmvis::kXsectStreetId) {
            const int sIdx = static_cast<int>(std::lround(g1));
            if (m_ref.engine && sIdx >= 0 && sIdx < swmm_street_count(m_ref.engine)) {
                if (const char *id = swmm_street_id(m_ref.engine, sIdx))
                    currentStreetName = QString::fromUtf8(id);
            }
        }
        refreshStreetPickerItems(currentStreetName);

        // POLYGON: geom3 is the XPOLYGON curve's index and geom2 the open flag.
        QString currentCurveName;
        if (shape == SWMM_XSECT_POLYGON) {
            if (const char *id = std::isfinite(g3) && g3 >= 0
                                     ? swmm_table_id(m_ref.engine, int(std::lround(g3)))
                                     : nullptr)
                currentCurveName = QString::fromUtf8(id);
            m_xsOpenCheck->setChecked(g2 != 0.0);
        }
        refreshCurvePickerItems(currentCurveName);

        // CUSTOM: geom2 is the SHAPE curve's index.
        QString currentShapeCurveName;
        if (shape == SWMM_XSECT_CUSTOM) {
            if (const char *id = std::isfinite(g2) && g2 >= 0
                                     ? swmm_table_id(m_ref.engine, int(std::lround(g2)))
                                     : nullptr)
                currentShapeCurveName = QString::fromUtf8(id);
        }
        refreshShapeCurvePickerItems(currentShapeCurveName);

        m_xsSuppressApply = false;
        updateXsectFieldVisibility();
    }
    xsectDraft(m_xsBase);
    if (m_xsSummaryLabel)
        m_xsSummaryLabel->setText(computeXsectSummary());
    refreshXsectPreview();
}

bool LinkCompoundEditDialog::xsectDraft(openswmmvis::XsectRecord &record, QString *why) const
{
    const auto incomplete = [why](const QString &reason) {
        if (why)
            *why = reason;
        return false;
    };
    QListWidgetItem *cur = m_xsShapeList ? m_xsShapeList->currentItem() : nullptr;
    record.shape = cur ? cur->data(Qt::UserRole).toInt() : -1;
    record.geom[0] = m_xsGeom1Spin->value();
    record.geom[1] = m_xsGeom2Spin->value();
    record.geom[2] = m_xsGeom3Spin->value();
    record.geom[3] = m_xsGeom4Spin->value();
    record.barrels = m_xsBarrelsSpin->value();
    record.profileName.clear();
    if (!cur)
        return incomplete(tr("pick a shape"));
    // A named profile is kept by name; its index is resolved when the section is written.
    if (record.shape == openswmmvis::kXsectIrregularId) {
        record.profileName = m_xsTransectPicker->currentText();
        if (record.profileName.isEmpty())
            return incomplete(tr("pick a transect for the IRREGULAR section"));
    } else if (record.shape == openswmmvis::kXsectStreetId) {
        record.profileName = m_xsStreetPicker->currentText();
        if (record.profileName.isEmpty())
            return incomplete(tr("pick a street for the STREET section"));
    } else if (record.shape == SWMM_XSECT_POLYGON) {
        // geom1 is the scale, geom2 the open flag, geom3 the curve, geom4 unused.
        record.profileName = m_xsCurvePicker->currentText();
        record.geom[1] = m_xsOpenCheck->isChecked() ? 1.0 : 0.0;
        record.geom[2] = record.geom[3] = 0.0;
        if (record.profileName.isEmpty())
            return incomplete(tr("pick an XPOLYGON curve for the POLYGON section"));
        if (!(record.geom[0] > 0.0))
            return incomplete(tr("the scale must be greater than zero"));
    } else if (record.shape == SWMM_XSECT_CUSTOM) {
        // geom1 is the full depth, geom2 the shape curve, geom3 and geom4 unused.
        record.profileName = m_xsShapeCurvePicker->currentText();
        record.geom[1] = record.geom[2] = record.geom[3] = 0.0;
        if (record.profileName.isEmpty())
            return incomplete(tr("pick a shape curve for the CUSTOM section"));
        if (!(record.geom[0] > 0.0))
            return incomplete(tr("the depth must be greater than zero"));
    }
    return true;
}

bool LinkCompoundEditDialog::applyXsectDraft(QString *why)
{
    namespace sg = openswmmvis::sectiongeometry;
    using openswmmvis::XsectRecord;
    using openswmmvis::ui::DataObjectDraftSession;
    XsectRecord draft;
    if (!xsectDraft(draft, why))
        return false;
    // Replayed by Undo after this dialog may have closed: values and guarded pointers only.
    const QPointer<SWMMModelLayer> layer(m_ref.layer);
    const bool hadLayer = m_ref.layer != nullptr;
    const SWMM_Engine engine = m_ref.engine;
    QVector<DataObjectDraftSession::Edit> edits;

    // Edited curves first, each with the links drawn from it; a link moving onto one is then set
    // by its own record below.
    QStringList curves = m_xsCurveDrafts.keys();
    curves.sort(Qt::CaseInsensitive);
    for (const QString &curve : std::as_const(curves)) {
        const CurveDraft draftCurve = m_xsCurveDrafts.value(curve);
        // A new curve is added only when the link is drawn from it.
        if (draftCurve.isNew ? !linkDraftUses(curve)
                             : draftCurve.provider->vertices() == draftCurve.base)
            continue;
        if (!draftCurve.provider->validation().ok()) {
            *why = tr("curve %1: %2").arg(curve, draftCurve.provider->validation().message);
            return false;
        }
        if (draftCurve.isNew && tableNamed(engine, curve)) {
            *why = tr("%1 was added to the model elsewhere after Convert to POLYGON named it; "
                      "convert again")
                       .arg(curve);
            return false;
        }
        edits.push_back({[layer, hadLayer, engine, curve,
                          before = sg::SectionGeometryRegistry::engineCurveVertices(engine, curve),
                          after = draftCurve.provider->vertices()](bool forward) {
            if (hadLayer && (!layer || layer->engine() != engine))
                return false;
            return writeCurveVertices(layer, engine, curve, forward ? after : before);
        }});
    }

    // Edited transects, each with the conduits drawn from it.
    using openswmmvis::transect::TransectProvider;
    using openswmmvis::transect::TransectRegistry;
    auto *transects = m_ref.layer
                          ? qobject_cast<TransectRegistry *>(m_ref.layer->ensureTransectRegistry())
                          : nullptr;
    QStringList transectNames = m_xsTransectDrafts.keys();
    transectNames.sort(Qt::CaseInsensitive);
    for (const QString &name : std::as_const(transectNames)) {
        const TransectDraft draftTransect = m_xsTransectDrafts.value(name);
        if (draftTransect.copy->params() == draftTransect.base)
            continue;
        if (!draftTransect.points->validation().ok()) {
            *why = tr("transect %1: %2").arg(name, draftTransect.points->validation().message);
            return false;
        }
        TransectProvider *live = transects ? transects->findByName(name) : nullptr;
        if (!live) {
            *why = tr("transect %1 was removed from the model elsewhere").arg(name);
            return false;
        }
        // The transect Apply saw, or the one of that name once Undo brought it back.
        edits.push_back(
            {[registry = QPointer<TransectRegistry>(transects), layer, hadLayer,
              transectEngine = transects->engineHandle(), seen = QPointer<TransectProvider>(live),
              name, before = live->params(), after = draftTransect.copy->params()](bool forward) {
                if (!registry || (hadLayer && !layer) || registry->engineHandle() != transectEngine)
                    return false;
                TransectProvider *p = openswmmvis::ui::stepTarget(registry.data(), seen, name);
                return p && registry->writeTransect(p, forward ? after : before);
            }});
    }

    // Edited shape curves, each with the CUSTOM conduits drawn from it.
    QStringList shapeCurves = m_xsShapeCurveDrafts.keys();
    shapeCurves.sort(Qt::CaseInsensitive);
    for (const QString &name : std::as_const(shapeCurves)) {
        const ShapeCurveDraft draftCurve = m_xsShapeCurveDrafts.value(name);
        if (draftCurve.copy->params() == draftCurve.base)
            continue;
        if (!draftCurve.points->validation().ok()) {
            *why = tr("shape curve %1: %2").arg(name, draftCurve.points->validation().message);
            return false;
        }
        const int curve = shapeCurveIndex(engine, name);
        if (curve < 0) {
            *why = tr("shape curve %1 was removed from the model elsewhere").arg(name);
            return false;
        }
        edits.push_back({[layer, hadLayer, engine, name, before = shapeCurvePoints(engine, curve),
                          after = draftCurve.copy->points()](bool forward) {
            if (hadLayer && (!layer || layer->engine() != engine))
                return false;
            return writeShapeCurve(layer, engine, name, forward ? after : before);
        }});
    }

    // Edited streets, each with the STREET conduits drawn from it.
    using openswmmvis::street::StreetProvider;
    using openswmmvis::street::StreetRegistry;
    auto *streets =
        m_ref.layer ? qobject_cast<StreetRegistry *>(m_ref.layer->ensureStreetRegistry()) : nullptr;
    QStringList streetNames = m_xsStreetDrafts.keys();
    streetNames.sort(Qt::CaseInsensitive);
    for (const QString &name : std::as_const(streetNames)) {
        const StreetDraft draftStreet = m_xsStreetDrafts.value(name);
        if (draftStreet.copy->params() == draftStreet.base)
            continue;
        StreetProvider *live = streets ? streets->findByName(name) : nullptr;
        if (!live) {
            *why = tr("street %1 was removed from the model elsewhere").arg(name);
            return false;
        }
        // The street Apply saw, or the one of that name once Undo brought it back.
        edits.push_back(
            {[registry = QPointer<StreetRegistry>(streets), layer, hadLayer,
              streetEngine = streets->engineHandle(), seen = QPointer<StreetProvider>(live), name,
              before = live->params(), after = draftStreet.copy->params()](bool forward) {
                if (!registry || (hadLayer && !layer) || registry->engineHandle() != streetEngine)
                    return false;
                StreetProvider *p = openswmmvis::ui::stepTarget(registry.data(), seen, name);
                if (!p)
                    return false;
                registry->writeStreet(p, forward ? after : before);
                return true;
            }});
    }

    if (!sameSection(draft, m_xsBase)) {
        XsectRecord before;
        if (!engine || !openswmmvis::readLinkXsectRecord(engine, m_ref.linkName, before)) {
            *why = tr("the section of %1 cannot be read for Undo").arg(m_ref.linkName);
            return false;
        }
        // The spin boxes show four decimals: a slot the user did not change keeps the model's
        // value.
        XsectRecord after = before;
        after.shape = draft.shape;
        after.barrels = draft.barrels;
        after.profileName = draft.profileName;
        for (int i = 0; i < 4; ++i)
            if (draft.geom[i] != m_xsBase.geom[i])
                after.geom[i] = draft.geom[i];
        edits.push_back(
            {[layer, hadLayer, engine, name = m_ref.linkName, before, after](bool forward) {
                if (hadLayer && (!layer || layer->engine() != engine))
                    return false;
                if (!openswmmvis::writeLinkXsectRecord(engine, name, forward ? after : before))
                    return false;
                if (layer) {
                    emit layer->attributeChanged(name);
                    layer->markEdited();
                }
                return true;
            }});
    }

    MapCanvas *canvas = m_ref.layer ? m_ref.layer->editCanvas() : nullptr;
    m_xsApplying = true;
    const bool ok =
        DataObjectDraftSession::commit(edits, canvas ? canvas->undoStack() : nullptr,
                                       tr("Edit cross section of %1").arg(m_ref.linkName));
    m_xsApplying = false;
    if (!ok) {
        *why = tr("the model did not accept this section; nothing was changed");
        return false;
    }
    m_ref.summary = computeXsectSummary();
    loadXsectFromEngine(); // show what the model kept
    return true;
}

void LinkCompoundEditDialog::xsectEdited()
{
    if (m_xsSession)
        m_xsSession->noteEdited();
}

void LinkCompoundEditDialog::syncXsectEditor()
{
    if (!m_xsEditor)
        return;
    namespace sg = openswmmvis::sectiongeometry;
    QListWidgetItem *cur = m_xsShapeList ? m_xsShapeList->currentItem() : nullptr;
    const int shape = cur ? cur->data(Qt::UserRole).toInt() : -1;
    // Convert needs a shape with an outline, and the transect, street or shape curve it is drawn
    // from.
    m_xsConvertButton->setVisible(cur && shape != SWMM_XSECT_POLYGON && shape != SWMM_XSECT_DUMMY);
    m_xsConvertButton->setEnabled(
        (shape != openswmmvis::kXsectIrregularId || !m_xsTransectPicker->currentText().isEmpty()) &&
        (shape != openswmmvis::kXsectStreetId || !m_xsStreetPicker->currentText().isEmpty()) &&
        (shape != SWMM_XSECT_CUSTOM || !m_xsShapeCurvePicker->currentText().isEmpty()));
    const QString name = m_xsCurvePicker->currentText();
    const int curve = sg::SectionGeometryRegistry::engineCurveIndex(m_ref.engine, name);
    const auto known = m_xsCurveDrafts.constFind(name);
    const bool isNew = known != m_xsCurveDrafts.cend() && known->isNew;
    sg::SectionGeometryProvider *draft =
        shape == SWMM_XSECT_POLYGON && (curve >= 0 || isNew) ? curveDraft(name) : nullptr;
    // An IRREGULAR conduit's picked transect is drawn from its draft.
    const QString transectName =
        shape == openswmmvis::kXsectIrregularId ? m_xsTransectPicker->currentText() : QString();
    openswmmvis::sectionview::TransectPoints *transect =
        transectName.isEmpty() ? nullptr : transectDraft(transectName);
    // A CUSTOM conduit's picked shape curve too.
    const QString shapeCurveName =
        shape == SWMM_XSECT_CUSTOM ? m_xsShapeCurvePicker->currentText() : QString();
    openswmmvis::sectionview::ShapePoints *shapeCurve =
        shapeCurveName.isEmpty() ? nullptr : shapeCurveDraft(shapeCurveName);
    // A STREET conduit's picked street too.
    const QString streetName =
        shape == openswmmvis::kXsectStreetId ? m_xsStreetPicker->currentText() : QString();
    openswmmvis::sectionview::StreetSection *street =
        streetName.isEmpty() ? nullptr : streetDraft(streetName);
    // A parametric shape is drawn in the editor at the geom boxes' values.
    const bool parametric = cur && isParametricShape(shape);
    if (parametric) {
        // Another shape is a new drawing.
        const bool shown = m_xsEditor->source() == m_xsParametric;
        const bool newShape = shown && m_xsParametric->shape() != shape;
        m_xsParametric->setGeometry(shape, m_xsGeom1Spin->value(), m_xsGeom2Spin->value(),
                                    m_xsGeom3Spin->value(), m_xsGeom4Spin->value(),
                                    previewUnits().si);
        if (!shown) {
            m_xsEditor->setParametricSection(m_xsParametric);
            m_xsEditor->setUndoStack(m_xsDimensionUndo);
        } else if (newShape) {
            m_xsEditor->canvas()->zoomToExtents();
        }
    }
    m_xsViewStack->setCurrentWidget(draft || parametric || transect || shapeCurve || street
                                        ? static_cast<QWidget *>(m_xsEditor)
                                        : m_xsPreview);
    // The conversion note stays with the curve it describes.
    const bool converted = draft && name == m_xsConversion.curve;
    m_xsConvertNote->setText(converted ? m_xsConversion.note : QString());
    m_xsConvertNote->setVisible(converted);
    if (transect) {
        if (transectName != m_xsEditorTransect || m_xsEditor->source() != transect) {
            if (transectName != m_xsEditorTransect)
                m_xsTransectUndo->clear(); // its steps edit the transect shown before
            m_xsEditorTransect = transectName;
            m_xsStationTable->setProvider(transect->transect());
            m_xsEditor->setPoints(transect, m_xsStationTable, tr("Stations"));
            m_xsEditor->setUndoStack(m_xsTransectUndo);
            m_xsEditor->propertiesChart()->setReference(QString(), {});
            // Every other IRREGULAR conduit drawn from this transect changes with it on Apply.
            QStringList users;
            const int self = linkIdx();
            const int transectCount = swmm_transect_count(m_ref.engine);
            for (int i = 0, n = swmm_link_count(m_ref.engine); i < n; ++i) {
                int shape = -1;
                double g[4]{};
                if (i == self ||
                    swmm_link_get_xsect(m_ref.engine, i, &shape, &g[0], &g[1], &g[2], &g[3]) !=
                        SWMM_OK ||
                    shape != openswmmvis::kXsectIrregularId || !std::isfinite(g[0]))
                    continue;
                const long t = std::lround(g[0]);
                const char *id =
                    t >= 0 && t < transectCount ? swmm_transect_id(m_ref.engine, int(t)) : nullptr;
                if (id && QString::fromUtf8(id) == transectName)
                    if (const char *link = swmm_link_id(m_ref.engine, i))
                        users << QString::fromUtf8(link);
            }
            m_xsCurveUsers->setText(alsoUsedBy(users));
        }
        m_xsCurveUsers->setVisible(!m_xsCurveUsers->text().isEmpty());
        return;
    }
    if (shapeCurve) {
        // The conduit's depth draws the curve; the curve's points stay as drawn.
        const double depth = m_xsGeom1Spin->value();
        if (depth > 0.0)
            shapeCurve->setFullDepth(depth);
        if (shapeCurveName != m_xsEditorShapeCurve || m_xsEditor->source() != shapeCurve) {
            if (shapeCurveName != m_xsEditorShapeCurve)
                m_xsShapeCurveUndo->clear(); // its steps edit the curve shown before
            m_xsEditorShapeCurve = shapeCurveName;
            m_xsShapeTable->setProvider(shapeCurve->curve());
            m_xsEditor->setPoints(shapeCurve, m_xsShapeTable, tr("Shape"));
            m_xsEditor->setUndoStack(m_xsShapeCurveUndo);
            m_xsEditor->propertiesChart()->setReference(QString(), {});
            // Every other CUSTOM conduit drawn from this curve changes with it on Apply.
            QStringList users;
            const int self = linkIdx();
            for (const int i :
                 customLinksOn(m_ref.engine, shapeCurveIndex(m_ref.engine, shapeCurveName)))
                if (const char *id = i != self ? swmm_link_id(m_ref.engine, i) : nullptr)
                    users << QString::fromUtf8(id);
            m_xsCurveUsers->setText(alsoUsedBy(users));
        }
        m_xsCurveUsers->setVisible(!m_xsCurveUsers->text().isEmpty());
        return;
    }
    if (street) {
        if (streetName != m_xsEditorStreet || m_xsEditor->source() != street) {
            if (streetName != m_xsEditorStreet)
                m_xsStreetUndo->clear(); // its steps edit the street shown before
            m_xsEditorStreet = streetName;
            m_xsEditor->setPoints(street, nullptr, QString());
            m_xsEditor->setUndoStack(m_xsStreetUndo);
            m_xsEditor->propertiesChart()->setReference(QString(), {});
            // Every other STREET conduit drawn from this street changes with it on Apply.
            QStringList users = qobject_cast<openswmmvis::street::StreetRegistry *>(
                                    m_ref.layer->ensureStreetRegistry())
                                    ->streetLinks(streetName);
            users.removeAll(m_ref.linkName);
            m_xsCurveUsers->setText(alsoUsedBy(users));
        }
        m_xsCurveUsers->setVisible(!m_xsCurveUsers->text().isEmpty());
        return;
    }
    if (!draft) {
        m_xsCurveUsers->hide();
        return;
    }
    // The link's scale and open flag shape the section; the curve's vertices stay as drawn.
    const double scale = m_xsGeom1Spin->value();
    const bool open = m_xsOpenCheck->isChecked();
    if (scale > 0.0 && (draft->scale() != scale || draft->isOpen() != open))
        draft->setSectionFlags(scale, open);
    if (name != m_xsEditorCurve || m_xsEditor->provider() != draft) {
        if (name != m_xsEditorCurve)
            m_xsGeometryUndo->clear(); // its steps edit the curve shown before
        m_xsEditorCurve = name;
        m_xsEditor->setProvider(draft);
        m_xsEditor->setUndoStack(m_xsGeometryUndo);
        // The section Convert replaced, dashed under the curve it made; the note names it.
        m_xsEditor->propertiesChart()->setReference(
            converted ? tr("Original") : QString(),
            converted ? m_xsConversion.reference
                      : QVector<openswmmvis::ui::SectionPropertiesChartView::ReferenceSample>{});
        // Every other POLYGON link drawn from this curve changes with it on Apply.
        QStringList users;
        const int self = linkIdx();
        for (int i = 0, n = swmm_link_count(m_ref.engine); i < n; ++i) {
            int shape = -1;
            double g[4]{};
            if (curve < 0 || i == self ||
                swmm_link_get_xsect(m_ref.engine, i, &shape, &g[0], &g[1], &g[2], &g[3]) !=
                    SWMM_OK ||
                shape != SWMM_XSECT_POLYGON || !std::isfinite(g[2]) || std::lround(g[2]) != curve)
                continue;
            if (const char *id = swmm_link_id(m_ref.engine, i))
                users << QString::fromUtf8(id);
        }
        m_xsCurveUsers->setText(alsoUsedBy(users));
    }
    m_xsCurveUsers->setVisible(!m_xsCurveUsers->text().isEmpty());
}

QString LinkCompoundEditDialog::alsoUsedBy(const QStringList &users) const
{
    if (users.isEmpty())
        return {};
    constexpr int kNamed = 5;
    QString list = users.mid(0, kNamed).join(QStringLiteral(", "));
    if (users.size() > kNamed)
        list = tr("%1 and %n more", nullptr, int(users.size()) - kNamed).arg(list);
    return tr("Also used by %1: Apply changes their sections too.").arg(list);
}

openswmmvis::sectiongeometry::SectionGeometryProvider *
LinkCompoundEditDialog::curveDraft(const QString &name)
{
    namespace sg = openswmmvis::sectiongeometry;
    const QVector<sg::SectionVertex> vertices =
        sg::SectionGeometryRegistry::engineCurveVertices(m_ref.engine, name);
    auto it = m_xsCurveDrafts.find(name);
    if (it == m_xsCurveDrafts.end()) {
        it = m_xsCurveDrafts.insert(name, {makeCurveDraft(name, vertices), vertices});
    } else if (it->provider->vertices() == it->base && it->base != vertices) {
        // Unedited, and the model's curve changed since it was seeded; an edited draft is kept
        // until Apply or Revert.
        it->base = vertices;
        const bool prevSuppress = m_xsSuppressApply;
        m_xsSuppressApply = true;
        it->provider->setAllVertices(vertices);
        m_xsSuppressApply = prevSuppress;
    }
    return it->provider;
}

openswmmvis::sectiongeometry::SectionGeometryProvider *LinkCompoundEditDialog::makeCurveDraft(
    const QString &name, const QVector<openswmmvis::sectiongeometry::SectionVertex> &vertices)
{
    namespace sg = openswmmvis::sectiongeometry;
    auto *provider = new sg::SectionGeometryProvider(name, this);
    int units = 0;
    if (swmm_get_unit_system(m_ref.engine, &units) == SWMM_OK)
        provider->setUnitSystem(units);
    provider->setAllVertices(vertices);
    const auto edited = [this] {
        if (!m_xsSuppressApply)
            xsectEdited();
    };
    connect(provider, &sg::SectionGeometryProvider::verticesChanged, this, edited);
    connect(provider, &sg::SectionGeometryProvider::verticesInserted, this, edited);
    connect(provider, &sg::SectionGeometryProvider::verticesRemoved, this, edited);
    // The editor can open the channel (importing a line) and Undo can close it again: the box
    // follows the curve it shows, so Apply saves what is drawn.
    connect(provider, &sg::SectionGeometryProvider::flagsChanged, this, [this, provider] {
        if (m_xsEditor && m_xsEditor->provider() == provider &&
            m_xsOpenCheck->isChecked() != provider->isOpen())
            m_xsOpenCheck->setChecked(provider->isOpen());
    });
    return provider;
}

void LinkCompoundEditDialog::clearCurveDrafts()
{
    if (!m_xsEditor)
        return;
    m_xsGeometryUndo->clear();
    m_xsEditor->setProvider(nullptr);
    m_xsEditorCurve.clear();
    for (const CurveDraft &draft : std::as_const(m_xsCurveDrafts))
        delete draft.provider;
    m_xsCurveDrafts.clear();
}

int LinkCompoundEditDialog::editedCurveCount() const
{
    int edited = 0;
    for (auto it = m_xsCurveDrafts.cbegin(); it != m_xsCurveDrafts.cend(); ++it)
        edited +=
            (it->isNew ? linkDraftUses(it.key()) : it->provider->vertices() != it->base) ? 1 : 0;
    return edited;
}

bool LinkCompoundEditDialog::linkDraftUses(const QString &name) const
{
    QListWidgetItem *cur = m_xsShapeList ? m_xsShapeList->currentItem() : nullptr;
    return cur && cur->data(Qt::UserRole).toInt() == SWMM_XSECT_POLYGON &&
           m_xsCurvePicker->currentText() == name;
}

openswmmvis::sectionview::TransectPoints *LinkCompoundEditDialog::transectDraft(const QString &name)
{
    using openswmmvis::transect::TransectProvider;
    auto *registry = m_ref.layer ? qobject_cast<openswmmvis::transect::TransectRegistry *>(
                                       m_ref.layer->ensureTransectRegistry())
                                 : nullptr;
    const TransectProvider *live = registry ? registry->findByName(name) : nullptr;
    if (!live)
        return nullptr;
    const bool prevSuppress = m_xsSuppressApply;
    auto it = m_xsTransectDrafts.find(name);
    if (it == m_xsTransectDrafts.end()) {
        auto *copy = new TransectProvider(name, this);
        m_xsSuppressApply = true;
        copy->setParams(live->params());
        m_xsSuppressApply = prevSuppress;
        auto *points = new openswmmvis::sectionview::TransectPoints(copy, previewUnits().si, copy);
        const auto edited = [this] {
            if (!m_xsSuppressApply)
                xsectEdited();
        };
        connect(copy, &TransectProvider::pointsChanged, this, edited);
        connect(copy, &TransectProvider::pointsInserted, this, edited);
        connect(copy, &TransectProvider::pointsRemoved, this, edited);
        connect(copy, &TransectProvider::bankStationsChanged, this, edited);
        it = m_xsTransectDrafts.insert(name, {copy, live->params(), points});
    } else if (it->copy->params() == it->base && !(it->base == live->params())) {
        // Unedited, and the model's transect changed since it was seeded; an edited draft is kept
        // until Apply or Revert.
        it->base = live->params();
        m_xsSuppressApply = true;
        it->copy->setParams(it->base);
        m_xsSuppressApply = prevSuppress;
        if (name == m_xsEditorTransect)
            m_xsTransectUndo->clear(); // its steps were recorded against the old stations
    }
    return it->points;
}

void LinkCompoundEditDialog::clearTransectDrafts()
{
    if (!m_xsEditor)
        return;
    m_xsTransectUndo->clear(); // the editor is off the drafts: clearCurveDrafts() runs first
    m_xsStationTable->setProvider(nullptr);
    m_xsEditorTransect.clear();
    for (const TransectDraft &draft : std::as_const(m_xsTransectDrafts))
        delete draft.copy; // and its points
    m_xsTransectDrafts.clear();
}

openswmmvis::sectionview::ShapePoints *LinkCompoundEditDialog::shapeCurveDraft(const QString &name)
{
    using openswmmvis::curve::CurveProvider;
    using openswmmvis::curve::CurveType;
    const int curve = shapeCurveIndex(m_ref.engine, name);
    if (curve < 0)
        return nullptr;
    const CurveProvider::Params model{CurveType::Shape, shapeCurvePoints(m_ref.engine, curve)};
    const bool prevSuppress = m_xsSuppressApply;
    auto it = m_xsShapeCurveDrafts.find(name);
    if (it == m_xsShapeCurveDrafts.end()) {
        auto *copy = new CurveProvider(name, CurveType::Shape, this);
        m_xsSuppressApply = true;
        copy->setParams(model);
        m_xsSuppressApply = prevSuppress;
        auto *points = new openswmmvis::sectionview::ShapePoints(copy, m_xsGeom1Spin->value(),
                                                                 previewUnits().si, copy);
        const auto edited = [this] {
            if (!m_xsSuppressApply)
                xsectEdited();
        };
        connect(copy, &CurveProvider::pointsChanged, this, edited);
        connect(copy, &CurveProvider::pointsInserted, this, edited);
        connect(copy, &CurveProvider::pointsRemoved, this, edited);
        it = m_xsShapeCurveDrafts.insert(name, {copy, model, points});
    } else if (it->copy->params() == it->base && !(it->base == model)) {
        // Unedited, and the model's curve changed since it was seeded; an edited draft is kept
        // until Apply or Revert.
        it->base = model;
        m_xsSuppressApply = true;
        it->copy->setParams(model);
        m_xsSuppressApply = prevSuppress;
        if (name == m_xsEditorShapeCurve)
            m_xsShapeCurveUndo->clear(); // its steps were recorded against the old points
    }
    return it->points;
}

void LinkCompoundEditDialog::clearShapeCurveDrafts()
{
    if (!m_xsEditor)
        return;
    m_xsShapeCurveUndo->clear(); // the editor is off the drafts: clearCurveDrafts() runs first
    m_xsShapeTable->setProvider(nullptr);
    m_xsEditorShapeCurve.clear();
    for (const ShapeCurveDraft &draft : std::as_const(m_xsShapeCurveDrafts))
        delete draft.copy; // and its points
    m_xsShapeCurveDrafts.clear();
}

openswmmvis::sectionview::StreetSection *LinkCompoundEditDialog::streetDraft(const QString &name)
{
    using openswmmvis::street::StreetProvider;
    auto *registry = m_ref.layer ? qobject_cast<openswmmvis::street::StreetRegistry *>(
                                       m_ref.layer->ensureStreetRegistry())
                                 : nullptr;
    const StreetProvider *live = registry ? registry->findByName(name) : nullptr;
    if (!live)
        return nullptr;
    const bool prevSuppress = m_xsSuppressApply;
    auto it = m_xsStreetDrafts.find(name);
    if (it == m_xsStreetDrafts.end()) {
        auto *copy = new StreetProvider(name, this);
        m_xsSuppressApply = true;
        copy->setParams(live->params());
        m_xsSuppressApply = prevSuppress;
        auto *section = new openswmmvis::sectionview::StreetSection(copy, previewUnits().si, copy);
        connect(copy, &StreetProvider::paramsChanged, this, [this] {
            if (!m_xsSuppressApply)
                xsectEdited();
        });
        it = m_xsStreetDrafts.insert(name, {copy, live->params(), section});
    } else if (it->copy->params() == it->base && !(it->base == live->params())) {
        // Unedited, and the model's street changed since it was seeded; an edited draft is kept
        // until Apply or Revert.
        it->base = live->params();
        m_xsSuppressApply = true;
        it->copy->setParams(it->base);
        m_xsSuppressApply = prevSuppress;
        if (name == m_xsEditorStreet)
            m_xsStreetUndo->clear(); // its steps were recorded against the old street
    }
    return it->section;
}

void LinkCompoundEditDialog::clearStreetDrafts()
{
    if (!m_xsEditor)
        return;
    m_xsStreetUndo->clear(); // the editor is off the drafts: clearCurveDrafts() runs first
    m_xsEditorStreet.clear();
    for (const StreetDraft &draft : std::as_const(m_xsStreetDrafts))
        delete draft.copy; // and its section
    m_xsStreetDrafts.clear();
}

int LinkCompoundEditDialog::editedSharedCount() const
{
    int edited = editedCurveCount();
    for (const TransectDraft &draft : m_xsTransectDrafts)
        edited += draft.copy->params() == draft.base ? 0 : 1;
    for (const ShapeCurveDraft &draft : m_xsShapeCurveDrafts)
        edited += draft.copy->params() == draft.base ? 0 : 1;
    for (const StreetDraft &draft : m_xsStreetDrafts)
        edited += draft.copy->params() == draft.base ? 0 : 1;
    return edited;
}

void LinkCompoundEditDialog::convertToPolygon()
{
    namespace sg = openswmmvis::sectiongeometry;
    namespace sv = openswmmvis::sectionview;
    QListWidgetItem *cur = m_xsShapeList->currentItem();
    if (!cur || !m_xsEditor)
        return;
    const int shape = cur->data(Qt::UserRole).toInt();
    QString from = cur->text();

    // The outline as the preview draws it: a transect's own points, or the engine's section.
    QVector<sg::SectionVertex> boundary;
    bool open = true;
    const bool si = previewUnits().si;
    sv::XsectSampler source; // the section being replaced, for the chart's dashed reference
    if (shape == openswmmvis::kXsectIrregularId) {
        const QString name = m_xsTransectPicker->currentText();
        auto *reg = m_ref.layer ? qobject_cast<openswmmvis::transect::TransectRegistry *>(
                                      m_ref.layer->ensureTransectRegistry())
                                : nullptr;
        // The transect as drawn: its draft, edited or not.
        const auto drawn = m_xsTransectDrafts.constFind(name);
        const openswmmvis::transect::TransectProvider *t =
            drawn != m_xsTransectDrafts.cend() ? drawn->copy
                                               : (reg ? reg->findByName(name) : nullptr);
        if (!t)
            return;
        boundary = sg::transectBoundary(t->allPoints(), t->stationMultiplier());
        source = transectSampler(*t, si);
        from = tr("%1 (%2)").arg(from, name);
    } else {
        sv::XsectSampler &sampler = source;
        if (shape == openswmmvis::kXsectStreetId) {
            const QString name = m_xsStreetPicker->currentText();
            auto *reg = m_ref.layer ? qobject_cast<openswmmvis::street::StreetRegistry *>(
                                          m_ref.layer->ensureStreetRegistry())
                                    : nullptr;
            // The street as drawn: its draft, edited or not.
            const auto drawn = m_xsStreetDrafts.constFind(name);
            const openswmmvis::street::StreetProvider *p =
                drawn != m_xsStreetDrafts.cend() ? drawn->copy
                                                 : (reg ? reg->findByName(name) : nullptr);
            if (!p)
                return;
            sampler = sv::XsectSampler::fromStreet(
                p->crownWidth(), p->curbHeight(), p->crossSlope(), p->roadRoughness(),
                p->gutterDepression(), p->gutterWidth(), p->sides(), p->backingWidth(),
                p->backingSlope(), p->backingRoughness(), si);
            from = tr("%1 (%2)").arg(from, name);
        } else if (shape == SWMM_XSECT_CUSTOM) {
            const QString name = m_xsShapeCurvePicker->currentText();
            // The curve as drawn: its draft, edited or not.
            const auto drawn = m_xsShapeCurveDrafts.constFind(name);
            sampler = drawn != m_xsShapeCurveDrafts.cend()
                          ? curveSampler(drawn->copy->points(), m_xsGeom1Spin->value(), si)
                          : customSampler(m_ref.engine, name, m_xsGeom1Spin->value(), si);
            if (!sampler.isValid())
                return;
            from = tr("%1 (%2)").arg(from, name);
        } else {
            sampler =
                sv::XsectSampler::fromShape(shape, m_xsGeom1Spin->value(), m_xsGeom2Spin->value(),
                                            m_xsGeom3Spin->value(), m_xsGeom4Spin->value(), si);
        }
        for (const QPointF &p : sampler.outline())
            boundary.push_back({p.x(), p.y(), 0.0});
        open = sampler.fullProps().open;
    }

    const sg::FittedBoundary fit = sg::fitBoundaryToEngine(boundary, open);
    if (!fit.ok()) {
        constexpr int kSelfIntersecting = 2; // swmm_xsect_validate_boundary's code
        m_xsConvertNote->setText(
            fit.code == kSelfIntersecting
                ? tr("%1 cannot become a POLYGON: its outline touches itself. A transect does "
                     "this when a point between its banks is as high as its highest point.")
                      .arg(from)
                : tr("%1 cannot become a POLYGON: the engine cannot compile its outline.")
                      .arg(from));
        m_xsConvertNote->show();
        return;
    }

    // One new curve per draft: a second Convert replaces the first.
    for (auto it = m_xsCurveDrafts.begin(); it != m_xsCurveDrafts.end();) {
        if (!it->isNew) {
            ++it;
            continue;
        }
        if (it.key() == m_xsEditorCurve) {
            m_xsGeometryUndo->clear();
            m_xsEditor->setProvider(nullptr);
            m_xsEditorCurve.clear();
        }
        delete it->provider;
        it = m_xsCurveDrafts.erase(it);
    }
    // The engine's own name for a boundary without a curve, suffixed while any table holds it.
    QString name = m_ref.linkName + QStringLiteral("_XSECT");
    for (int k = 2; tableNamed(m_ref.engine, name); ++k)
        name = QStringLiteral("%1_XSECT_%2").arg(m_ref.linkName).arg(k);
    m_xsCurveDrafts.insert(name, {makeCurveDraft(name, fit.vertices), {}, true});
    m_xsConversion.curve = name;
    m_xsConversion.reference.clear();
    const double yFull = source.fullProps().yFull;
    constexpr int kIntervals = openswmmvis::ui::SectionPropertiesChartView::kIntervals;
    for (int k = 0; yFull > 0.0 && k <= kIntervals; ++k) {
        const double y = yFull * k / kIntervals;
        double a = 0.0, w = 0.0, r = 0.0;
        if (source.propertiesAtDepth(y, &a, &w, &r))
            m_xsConversion.reference.push_back({y, a, w, r});
    }
    m_xsConversion.note = tr("Converted from %1.").arg(from);
    if (fit.simplified())
        m_xsConversion.note +=
            QLatin1Char(' ') + tr("Simplified from %1 to %2 vertices to fit the engine's limit.")
                                   .arg(fit.sourceCount)
                                   .arg(fit.vertices.size());

    // The draft becomes a POLYGON drawn from the new curve, at scale 1.
    m_xsSuppressApply = true;
    for (int i = 0; i < m_xsShapeList->count(); ++i)
        if (m_xsShapeList->item(i)->data(Qt::UserRole).toInt() == SWMM_XSECT_POLYGON)
            m_xsShapeList->setCurrentRow(i);
    m_xsGeom1Spin->setValue(1.0);
    m_xsOpenCheck->setChecked(open);
    refreshCurvePickerItems(name);
    m_xsSuppressApply = false;
    updateXsectFieldVisibility();
    xsectEdited();
    refreshXsectPreview();
}

// ---------------------------------------------------------------------------
// Inlet usage page — the legacy 8-row form (Dinletusage.pas:72-98), backed by
// swmm_inlet_usage_* through SWMMModelLayer (§2.4; closes BN-LINK-11).
// ---------------------------------------------------------------------------

void LinkCompoundEditDialog::buildInletUsagePage()
{
    auto *page = new QWidget(m_stack);
    auto *lay = new QVBoxLayout(page);

    // Capability gate: an engine without the inlet-usage surface gets the
    // explanation instead of controls that could not write anything.
    if (m_ref.layer && !m_ref.layer->engineSupportsInletJunctions()) {
        auto *info = new QLabel(tr("Requires an engine with inlet-junction support."), page);
        info->setWordWrap(true);
        lay->addWidget(info);
        lay->addStretch(1);
        m_stack->addWidget(OpenSWMM::Ui::wrapInScrollArea(page, m_stack));
        return;
    }

    auto *form = new QFormLayout();
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    auto *u = UnitSystem::instance();
    const QString L = u ? u->lengthLabel() : QStringLiteral("ft");
    const QString F = u ? u->flowUnitLabel() : QStringLiteral("CFS");

    // 1 — Inlet design. Picker + "..." into the Inlets editor, filtered by
    //     this conduit's cross-section shape (STREET for the gutter types,
    //     RECT_OPEN / TRAPEZOIDAL for the drop types, CUSTOM anywhere). The
    //     engine re-checks compatibility on write and reports rule 635.
    m_iuDesignPicker = new LabeledPickerCombo(QString(), page);
    form->addRow(tr("Inlet Design"), m_iuDesignPicker);

    // 2 — Capture node. Same node list the subcatchment-outlet picker uses,
    //     minus virtual / inlet junctions and this conduit's own end nodes
    //     (engine rule 627).
    m_iuCaptureCombo = new QComboBox(page);
    form->addRow(tr("Capture Node"), m_iuCaptureCombo);

    // 3..7 — numeric parameters.
    m_iuNumInlets = new QSpinBox(page);
    m_iuNumInlets->setRange(1, 5);
    form->addRow(tr("Number of Inlets"), m_iuNumInlets);

    m_iuPctClogged = new QDoubleSpinBox(page);
    m_iuPctClogged->setRange(0.0, 99.0);
    m_iuPctClogged->setDecimals(1);
    form->addRow(tr("% Clogged"), m_iuPctClogged);

    m_iuFlowLimit = new QDoubleSpinBox(page);
    m_iuFlowLimit->setRange(0.0, 1.0e9);
    m_iuFlowLimit->setDecimals(4);
    m_iuFlowLimit->setSpecialValueText(tr("(none)")); // 0 = unrestricted
    form->addRow(tr("Flow Restriction (%1)").arg(F), m_iuFlowLimit);

    m_iuDepressHeight = new QDoubleSpinBox(page);
    m_iuDepressHeight->setRange(0.0, 1.0e6);
    m_iuDepressHeight->setDecimals(4);
    form->addRow(tr("Local Depression Height (%1)").arg(L), m_iuDepressHeight);

    m_iuDepressWidth = new QDoubleSpinBox(page);
    m_iuDepressWidth->setRange(0.0, 1.0e6);
    m_iuDepressWidth->setDecimals(4);
    form->addRow(tr("Local Depression Width (%1)").arg(L), m_iuDepressWidth);

    // 8 — Placement. Ordinals match SWMM_InletPlacement.
    m_iuPlacement = new QComboBox(page);
    m_iuPlacement->addItem(tr("Automatic"), int(SWMM_INLET_AUTOMATIC));
    m_iuPlacement->addItem(tr("On Grade"), int(SWMM_INLET_ON_GRADE));
    m_iuPlacement->addItem(tr("On Sag"), int(SWMM_INLET_ON_SAG));
    form->addRow(tr("Placement"), m_iuPlacement);

    lay->addLayout(form);

    m_iuStatus = new QLabel(page);
    m_iuStatus->setWordWrap(true);
    lay->addWidget(m_iuStatus);

    m_iuRemoveBtn = new QPushButton(tr("Remove Inlet"), page);
    auto *btnRow = new QHBoxLayout();
    btnRow->addStretch(1);
    btnRow->addWidget(m_iuRemoveBtn);
    lay->addLayout(btnRow);
    lay->addStretch(1);

    // Apply-as-you-go, exactly like the xsection page.
    connect(m_iuDesignPicker, &LabeledPickerCombo::currentTextChanged, this,
            [this](const QString &) { applyInletUsage(); });
    connect(m_iuDesignPicker, &LabeledPickerCombo::pickerClicked, this,
            &LinkCompoundEditDialog::onInletDesignPickerClicked);
    connect(m_iuCaptureCombo, &QComboBox::currentTextChanged, this,
            [this](const QString &) { applyInletUsage(); });
    connect(m_iuNumInlets, &QSpinBox::valueChanged, this, [this](int) { applyInletUsage(); });
    for (QDoubleSpinBox *s : {m_iuPctClogged, m_iuFlowLimit, m_iuDepressHeight, m_iuDepressWidth})
        connect(s, &QDoubleSpinBox::valueChanged, this, [this](double) { applyInletUsage(); });
    connect(m_iuPlacement, &QComboBox::currentIndexChanged, this,
            [this](int) { applyInletUsage(); });
    connect(m_iuRemoveBtn, &QPushButton::clicked, this, &LinkCompoundEditDialog::removeInletUsage);

    loadInletUsage();
    m_stack->addWidget(OpenSWMM::Ui::wrapInScrollArea(page, m_stack));
}

void LinkCompoundEditDialog::refreshInletDesignItems(const QString &selected)
{
    if (!m_iuDesignPicker || !m_ref.engine)
        return;
    QStringList items;
    const int n = swmm_inlet_count(m_ref.engine);
    for (int i = 0; i < n; ++i)
        if (const char *id = swmm_inlet_id(m_ref.engine, i))
            if (*id)
                items << QString::fromUtf8(id);
    m_iuDesignPicker->setItems(items, selected);
}

void LinkCompoundEditDialog::refreshCaptureNodeItems(const QString &selected)
{
    if (!m_iuCaptureCombo || !m_ref.engine)
        return;
    const int li = linkIdx();
    int end1 = -1, end2 = -1;
    if (li >= 0) {
        swmm_link_get_from_node(m_ref.engine, li, &end1);
        swmm_link_get_to_node(m_ref.engine, li, &end2);
    }

    QStringList items;
    const int n = swmm_node_count(m_ref.engine);
    for (int i = 0; i < n; ++i) {
        if (i == end1 || i == end2)
            continue; // an inlet cannot feed its own conduit
        int isVirtual = 0;
        swmm_node_is_virtual(m_ref.engine, i, &isVirtual);
        if (isVirtual)
            continue; // rule 627: no zero-storage host
        if (const char *id = swmm_node_id(m_ref.engine, i))
            if (*id)
                items << QString::fromUtf8(id);
    }
    items.sort(Qt::CaseInsensitive);
    items.prepend(QString()); // "" = unassigned

    QSignalBlocker block(m_iuCaptureCombo);
    m_iuCaptureCombo->clear();
    m_iuCaptureCombo->addItems(items);
    const int at = m_iuCaptureCombo->findText(selected);
    m_iuCaptureCombo->setCurrentIndex(at >= 0 ? at : 0);
}

void LinkCompoundEditDialog::loadInletUsage()
{
    if (!m_iuDesignPicker || !m_ref.engine)
        return;
    const int li = linkIdx();

    SWMM_InletUsage usage{};
    bool has = false;
    if (li >= 0 && m_ref.layer)
        has = m_ref.layer->inletUsageFor(SWMM_INLET_HOST_LINK, li, &usage);

    QString design, capture;
    if (has) {
        if (const char *d = swmm_inlet_id(m_ref.engine, usage.design_idx))
            design = QString::fromUtf8(d);
        if (const char *c = swmm_node_id(m_ref.engine, usage.capture_node_idx))
            capture = QString::fromUtf8(c);
    }

    m_iuSuppressApply = true;
    refreshInletDesignItems(design);
    refreshCaptureNodeItems(capture);
    m_iuNumInlets->setValue(has ? usage.num_inlets : 1);
    m_iuPctClogged->setValue(has ? usage.pct_clogged : 0.0);
    m_iuFlowLimit->setValue(has ? usage.flow_limit : 0.0);
    m_iuDepressHeight->setValue(has ? usage.local_depress : 0.0);
    m_iuDepressWidth->setValue(has ? usage.local_width : 0.0);
    const int placeAt = m_iuPlacement->findData(has ? usage.placement : int(SWMM_INLET_AUTOMATIC));
    m_iuPlacement->setCurrentIndex(placeAt >= 0 ? placeAt : 0);
    m_iuSuppressApply = false;

    if (m_iuRemoveBtn)
        m_iuRemoveBtn->setEnabled(has);
    if (m_iuStatus)
        m_iuStatus->setText(has ? tr("This conduit has an inlet.")
                                : tr("No inlet on this conduit. Pick a design and a capture node "
                                     "to add one."));
    // Only the page the dialog was opened FOR owns m_ref.summary — both pages
    // are built in the ctor, so an xsection edit must not come back with the
    // inlet page's text in updatedSummary().
    if (m_ref.kind == LinkCompoundEditRef::InletUsage)
        m_ref.summary = has ? tr("%1 → %2").arg(design, capture) : tr("(none)");
}

void LinkCompoundEditDialog::applyInletUsage()
{
    if (m_iuSuppressApply || !m_ref.engine || !m_ref.layer)
        return;
    const int li = linkIdx();
    if (li < 0)
        return;

    const QString design = m_iuDesignPicker->currentText();
    const QString capture = m_iuCaptureCombo->currentText();
    // A partial row is rejected by the engine, so hold the edit until both
    // identity fields are set rather than surfacing an error per keystroke.
    if (design.isEmpty() || capture.isEmpty()) {
        if (m_iuStatus)
            m_iuStatus->setText(tr("Pick both an inlet design and a capture "
                                   "node to add an inlet."));
        return;
    }
    const int designIdx = swmm_inlet_index(m_ref.engine, design.toUtf8().constData());
    const int captureIdx = swmm_node_index(m_ref.engine, capture.toUtf8().constData());
    if (designIdx < 0 || captureIdx < 0)
        return;

    SWMM_InletUsage usage{};
    usage.host_kind = SWMM_INLET_HOST_LINK;
    usage.host_idx = li;
    usage.design_idx = designIdx;
    usage.capture_node_idx = captureIdx;
    usage.num_inlets = m_iuNumInlets->value();
    usage.pct_clogged = m_iuPctClogged->value();
    usage.flow_limit = m_iuFlowLimit->value();
    usage.local_depress = m_iuDepressHeight->value();
    usage.local_width = m_iuDepressWidth->value();
    usage.placement = m_iuPlacement->currentData().toInt();

    // One undoable step per edit (SetInletUsageCommand, id 24); the layer
    // emits attributeChanged so the map overlay and the attribute table follow.
    if (!m_ref.layer->pushInletUsageEdit(usage)) {
        if (m_iuStatus)
            m_iuStatus->setText(tr("The engine rejected this inlet — check the "
                                   "design's compatibility with the conduit's "
                                   "cross section."));
        return;
    }
    if (m_iuRemoveBtn)
        m_iuRemoveBtn->setEnabled(true);
    if (m_iuStatus)
        m_iuStatus->setText(tr("This conduit has an inlet."));
    m_ref.summary = tr("%1 → %2").arg(design, capture);
}

void LinkCompoundEditDialog::removeInletUsage()
{
    if (!m_ref.layer)
        return;
    const int li = linkIdx();
    if (li < 0)
        return;
    m_ref.layer->pushInletUsageRemoval(SWMM_INLET_HOST_LINK, li);
    loadInletUsage();
}

void LinkCompoundEditDialog::onInletDesignPickerClicked()
{
    if (!m_ref.layer || !m_ref.engine)
        return;
    using openswmmvis::inlet::InletRegistry;
    using openswmmvis::ui::InletEditorDialog;
    auto *reg = qobject_cast<InletRegistry *>(m_ref.layer->ensureInletRegistry());
    if (!reg)
        return;

    // Filter the editor's list by this conduit's shape so a drop-inlet design
    // is not offered for a STREET gutter (and vice versa).
    int shape = -1;
    const int li = linkIdx();
    if (li >= 0) {
        double g1 = 0, g2 = 0, g3 = 0, g4 = 0;
        if (swmm_link_get_xsect(m_ref.engine, li, &shape, &g1, &g2, &g3, &g4) != SWMM_OK)
            shape = -1;
    }

    const QString chosen =
        InletEditorDialog::pickInlet(reg, m_ref.layer, /*undoStack=*/nullptr, this, shape);
    if (chosen.isEmpty())
        return;
    m_iuSuppressApply = true;
    refreshInletDesignItems(chosen);
    m_iuSuppressApply = false;
    applyInletUsage();
}
