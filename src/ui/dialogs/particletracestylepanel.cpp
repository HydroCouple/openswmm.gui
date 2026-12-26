// GPL-3.0-or-later

/**
 * @file      particletracestylepanel.cpp
 * @brief     Symbology of a particle trace layer: rows beside the selected row's tabs.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/dialogs/particletracestylepanel.h"

#include "layers/particletracelayer.h"
#include "layers/swmm2dresultslayer.h" // complete for the trace's QPointer member
#include "ui/dialogs/editors/classificationbindings.h"
#include "ui/dialogs/editors/sizechanneleditor.h"
#include "ui/dialogs/sublayertabhelpers.h"
#include "ui/widgets/classificationeditor.h"
#include "ui/widgets/colorbutton.h"
#include "ui/widgets/dashstylecombo.h"
#include "ui/widgets/markershapecombo.h"
#include "ui/widgets/meshcategoryclasseditor.h"

#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QSplitter>
#include <QTabWidget>
#include <QVBoxLayout>

namespace openswmmvis::ui
{

using namespace OpenSWMM::Render;
using openswmmvis::particles::ConcentrationStyle;
using openswmmvis::particles::ParticleStyle;
using openswmmvis::particles::ParticleTraceLayer;
using openswmmvis::particles::ReleaseStyle;

namespace
{

/** Color by: None, then the catalog; writes the style's color attribute. */
QComboBox *colorByCombo(QWidget *parent, AttributeColoredStyle *style,
                        const QVector<MeshAttribute> &catalog)
{
    auto *combo = new QComboBox(parent);
    combo->addItem(ParticleTraceStylePanel::tr("None (one color)"), QByteArray());
    for (const MeshAttribute &a : catalog) {
        combo->addItem(a.label, a.key);
        combo->setItemData(combo->count() - 1, a.tooltip, Qt::ToolTipRole);
    }
    combo->setCurrentIndex(std::max(0, combo->findData(style->colorByAttributeKey())));
    combo->setMinimumWidth(kComboMinWidthPx);
    QPointer<AttributeColoredStyle> p = style;
    QObject::connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), combo,
                     [p, combo](int i) {
                         if (p && i >= 0)
                             p->setColorByAttributeKey(combo->itemData(i).toByteArray());
                     });
    return combo;
}

/** A marker shape combo over every canonical shape, bound to a style's shape. */
template <class S, class Get, class Set>
MarkerShapeCombo *bindShape(MarkerShapeCombo *combo, S *style, Get get, Set set)
{
    combo->populateCanonical();
    combo->setMinimumWidth(kComboMinWidthPx);
    combo->setShapeValue(int(std::invoke(get, style)));
    QPointer<S> p = style;
    QObject::connect(combo, &MarkerShapeCombo::shapeValueChanged, combo, [p, set](int v) {
        if (p && v >= 0)
            std::invoke(set, p.data(), MarkerShape(v));
    });
    QObject::connect(style, &SublayerStyle::styleChanged, combo, [combo, p, get] {
        if (p && combo->shapeValue() != int(std::invoke(get, p.data()))) {
            const QSignalBlocker block(combo);
            combo->setShapeValue(int(std::invoke(get, p.data())));
        }
    });
    return combo;
}

/** The contextual editor of a keyed row: categories, or the classes of a numeric attribute. */
QWidget *attributeEditor(AttributeColoredStyle *style, ISublayer *row,
                         const AttributeLegendInputs *inputs,
                         SublayerSchemeBinding::SampleProvider samples,
                         SublayerSchemeBinding::RangeProvider range, const QString &name,
                         QWidget *parent)
{
    if (style->colorsByCategory()) {
        auto *editor = new MeshCategoryClassEditor(row, style, inputs, parent);
        editor->setObjectName(name + QStringLiteral("CategoryEditor"));
        return editor;
    }
    QPointer<AttributeColoredStyle> p = style;
    auto *binding = new SublayerSchemeBinding(
        [p] { return p ? p->scheme() : ClassificationScheme(); },
        [p](const ClassificationScheme &s) {
            if (p)
                p->setScheme(s);
        },
        std::move(samples), std::move(range), /*supportsContinuousMode=*/true,
        /*supportsRangeModes=*/false);
    auto *editor = new ClassificationEditor(binding, /*ownBinding=*/true, parent);
    editor->setObjectName(name + QStringLiteral("ClassEditor"));
    editor->setOutsideRangeControlsVisible(true);
    return editor;
}

/** The numeric attributes of @p catalog as (key, label) pairs, for the size editors. */
QVector<QPair<QString, QString>> numericAttributes(const QVector<MeshAttribute> &catalog)
{
    QVector<QPair<QString, QString>> out;
    for (const MeshAttribute &a : catalog)
        if (a.kind == MeshAttribute::Kind::Numeric)
            out.append({QString::fromUtf8(a.key), a.label});
    return out;
}

QPair<double, double> pairOrUnit(bool ok, double lo, double hi)
{
    return ok ? qMakePair(lo, hi) : qMakePair(0.0, 1.0);
}

} // namespace

ParticleTraceStylePanel::ParticleTraceStylePanel(ParticleTraceLayer *layer, QWidget *parent)
    : QWidget(parent), m_layer(layer)
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(4, 4, 4, 4);
    if (!m_layer)
        return;
    auto *splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setChildrenCollapsible(false);
    root->addWidget(splitter, 1);
    m_rows = new QListWidget(splitter);
    m_rows->setObjectName(QStringLiteral("particleTraceRows"));
    m_rows->setMinimumWidth(150);
    m_pageHost = new QWidget(splitter);
    m_pageLayout = new QVBoxLayout(m_pageHost);
    m_pageLayout->setContentsMargins(0, 0, 0, 0);
    splitter->setStretchFactor(1, 1);
    connect(m_rows, &QListWidget::currentRowChanged, this, [this] {
        const auto *item = m_rows->currentItem();
        const QString id = item ? item->data(Qt::UserRole).toString() : QString();
        if (id != m_rowId) {
            m_rowId = id;
            rebuildPage();
        }
    });
    // A Color by change swaps the contextual editor; the release row may leave or return.
    connect(m_layer, &OpenSWMMVisLayer::childrenChanged, this,
            &ParticleTraceStylePanel::rebuildRows);
    for (AttributeColoredStyle *style :
         {static_cast<AttributeColoredStyle *>(m_layer->particleStyle()),
          static_cast<AttributeColoredStyle *>(m_layer->releaseStyle())})
        connect(style, &SublayerStyle::styleChanged, this, [this] {
            if (!m_layer)
                return;
            const AttributeColoredStyle *shown =
                m_rowId == QLatin1String("release")
                    ? static_cast<const AttributeColoredStyle *>(m_layer->releaseStyle())
                : m_rowId == QLatin1String("concentration")
                    ? static_cast<const AttributeColoredStyle *>(m_layer->concentrationStyle())
                    : m_layer->particleStyle();
            if (shown->colorByAttributeKey() != m_pageKey)
                rebuildPageLater();
        });
    rebuildRows();
}

bool ParticleTraceStylePanel::focusSublayer(const QString &id)
{
    for (int i = 0; m_rows && i < m_rows->count(); ++i)
        if (m_rows->item(i)->data(Qt::UserRole).toString() == id) {
            m_rows->setCurrentRow(i);
            return true;
        }
    return false;
}

void ParticleTraceStylePanel::rebuildRows()
{
    if (!m_layer || !m_rows)
        return;
    const QString keep = m_rowId;
    const QSignalBlocker block(m_rows);
    m_rows->clear();
    // Top of the paint stack first, as the Layers panel lists them.
    const auto parts = m_layer->sublayers();
    for (auto it = parts.crbegin(); it != parts.crend(); ++it) {
        auto *item = new QListWidgetItem((*it)->displayName(), m_rows);
        item->setData(Qt::UserRole, (*it)->id());
    }
    int row = 0;
    for (int i = 0; i < m_rows->count(); ++i)
        if (m_rows->item(i)->data(Qt::UserRole).toString() == keep)
            row = i;
    m_rows->setCurrentRow(row);
    m_rowId = m_rows->count() ? m_rows->item(row)->data(Qt::UserRole).toString() : QString();
    rebuildPage();
}

void ParticleTraceStylePanel::rebuildPageLater()
{
    if (m_rebuildQueued)
        return;
    m_rebuildQueued = true;
    QMetaObject::invokeMethod(
        this,
        [this] {
            m_rebuildQueued = false;
            rebuildPage();
        },
        Qt::QueuedConnection);
}

void ParticleTraceStylePanel::rebuildPage()
{
    if (m_tabs) {
        if (auto *shown = m_tabs->currentWidget())
            m_lastTab = shown->objectName();
        delete m_tabs;
        m_tabs = nullptr;
    }
    m_pageKey.clear();
    if (!m_layer || m_rowId.isEmpty())
        return;
    m_tabs = new QTabWidget(m_pageHost);
    m_tabs->setObjectName(QStringLiteral("particleTraceTabs"));
    m_pageLayout->addWidget(m_tabs);
    if (m_rowId == QLatin1String("release"))
        buildReleaseTabs(m_tabs);
    else if (m_rowId == QLatin1String("concentration"))
        buildConcentrationTabs(m_tabs);
    else
        buildParticleTabs(m_tabs);
    for (int i = 0; i < m_tabs->count(); ++i)
        if (m_tabs->widget(i)->objectName() == m_lastTab)
            m_tabs->setCurrentIndex(i);
}

void ParticleTraceStylePanel::buildParticleTabs(QTabWidget *tabs)
{
    QPointer<ParticleTraceLayer> layer = m_layer;
    ParticleStyle *style = m_layer->particleStyle();
    auto *row = m_layer->particleSublayer();
    m_pageKey = style->colorByAttributeKey();
    const QByteArray key = m_pageKey;

    auto *page = new QWidget(tabs);
    auto *lay = new QVBoxLayout(page);
    lay->addWidget(passHeader(page, row, tr("Show particles")));
    auto *colorBox = new QGroupBox(tr("Color"), page);
    auto *colorForm = new QFormLayout(colorBox);
    auto *colorBy = colorByCombo(colorBox, style, openswmmvis::particles::particleAttributes());
    colorBy->setObjectName(QStringLiteral("particleColorBy"));
    colorForm->addRow(tr("Color &by:"), colorBy);
    if (style->colorsByAttribute()) {
        auto *noData = bindColor(new ColorButton(colorBox), style, &ParticleStyle::noDataColor,
                                 &ParticleStyle::setNoDataColor);
        noData->setObjectName(QStringLiteral("particleNoDataColor"));
        noData->setToolTip(tr("Color of particles without a value."));
        colorForm->addRow(tr("No-data color:"), noData);
    } else {
        auto *color = bindColor(new ColorButton(colorBox), style, &ParticleStyle::color,
                                &ParticleStyle::setColor);
        color->setObjectName(QStringLiteral("particleColor"));
        colorForm->addRow(tr("Color:"), color);
    }
    lay->addWidget(colorBox);
    if (style->colorsByAttribute())
        lay->addWidget(attributeEditor(
            style, row, &row->legendInputs(),
            [layer, key] { return layer ? layer->particleSamples(key) : QVector<double>(); },
            [layer, key] {
                double lo = 0, hi = 1;
                return pairOrUnit(layer && layer->particleRange(key, &lo, &hi), lo, hi);
            },
            QStringLiteral("particle"), page));

    auto *markerBox = new QGroupBox(tr("Marker"), page);
    auto *markerForm = new QFormLayout(markerBox);
    auto *shape = bindShape(new MarkerShapeCombo(markerBox), style, &ParticleStyle::shape,
                            &ParticleStyle::setShape);
    shape->setObjectName(QStringLiteral("particleShape"));
    markerForm->addRow(tr("S&hape:"), shape);
    auto *size = bindDouble(makeDSpin(markerBox, 1, 40, .5, 1, style->sizePx(), tr(" px")), style,
                            &ParticleStyle::sizePx, &ParticleStyle::setSizePx);
    size->setObjectName(QStringLiteral("particleSize"));
    size->setToolTip(tr("Size of every marker, unless the Size tab sizes them by a value."));
    markerForm->addRow(tr("&Size:"), size);
    auto *outlineColor = bindColor(new ColorButton(markerBox), style, &ParticleStyle::outlineColor,
                                   &ParticleStyle::setOutlineColor);
    outlineColor->setObjectName(QStringLiteral("particleOutlineColor"));
    markerForm->addRow(tr("Outline color:"), outlineColor);
    auto *outlineWidth =
        bindDouble(makeDSpin(markerBox, 0, 10, .25, 2, style->outlineWidthPx(), tr(" px")), style,
                   &ParticleStyle::outlineWidthPx, &ParticleStyle::setOutlineWidthPx);
    outlineWidth->setObjectName(QStringLiteral("particleOutlineWidth"));
    outlineWidth->setToolTip(tr("0 draws no outline."));
    markerForm->addRow(tr("Outline width:"), outlineWidth);
    auto *stranded = bindCheck(new QCheckBox(tr("Show stranded particles"), markerBox), style,
                               &ParticleStyle::showStranded, &ParticleStyle::setShowStranded);
    stranded->setObjectName(QStringLiteral("particleShowStranded"));
    stranded->setToolTip(tr("Particles held on a dry cell until it wets again."));
    markerForm->addRow(QString(), stranded);
    lay->addWidget(markerBox);
    lay->addStretch();
    auto *symbology = wrapScroll(page, tabs);
    symbology->setObjectName(QStringLiteral("particleSymbologyTab"));
    tabs->addTab(symbology, tr("Symbology"));

    QPointer<ParticleStyle> guarded = style;
    auto *sizeEditor = new SizeChannelEditor(
        style, [guarded] { return guarded ? guarded->sizeChannel() : SizeChannel(); },
        [guarded](const SizeChannel &c) {
            if (guarded)
                guarded->setSizeChannel(c);
        },
        numericAttributes(openswmmvis::particles::particleAttributes()), /*point=*/true,
        [guarded] { return guarded ? guarded->sizePx() : 4.0; }, tabs);
    sizeEditor->setObjectName(QStringLiteral("particleSizeChannel"));
    auto *sizeTab = wrapScroll(sizeEditor, tabs);
    sizeTab->setObjectName(QStringLiteral("particleSizeTab"));
    tabs->addTab(sizeTab, tr("Size"));

    auto *page3D = new QWidget(tabs);
    auto *form3D = new QFormLayout(page3D);
    auto *surface = new QComboBox(page3D);
    surface->addItem(tr("Water surface"), int(ParticleStyle::Surface3D::WaterSurface));
    surface->addItem(tr("Terrain"), int(ParticleStyle::Surface3D::Terrain));
    surface->setMinimumWidth(kComboMinWidthPx);
    bindCombo(surface, style, &ParticleStyle::surface3D, &ParticleStyle::setSurface3D);
    surface->setObjectName(QStringLiteral("particleSurface3D"));
    surface->setToolTip(tr("The water at its true level where the 3D view draws it, else the "
                           "2D mesh as drawn; or always the mesh as drawn."));
    form3D->addRow(tr("Stands &on:"), surface);
    auto *offset =
        bindDouble(makeDSpin(page3D, -100, 100, .1, 2, style->heightOffset3D(), tr(" m")), style,
                   &ParticleStyle::heightOffset3D, &ParticleStyle::setHeightOffset3D);
    offset->setObjectName(QStringLiteral("particleHeightOffset3D"));
    form3D->addRow(tr("Height &offset:"), offset);
    auto *tab3D = wrapScroll(page3D, tabs);
    tab3D->setObjectName(QStringLiteral("particle3DTab"));
    tabs->addTab(tab3D, tr("3D"));
}

void ParticleTraceStylePanel::buildReleaseTabs(QTabWidget *tabs)
{
    QPointer<ParticleTraceLayer> layer = m_layer;
    ReleaseStyle *style = m_layer->releaseStyle();
    auto *row = m_layer->releaseSublayer();
    if (!row)
        return;
    m_pageKey = style->colorByAttributeKey();
    const QByteArray key = m_pageKey;

    auto *page = new QWidget(tabs);
    auto *lay = new QVBoxLayout(page);
    lay->addWidget(passHeader(page, row, tr("Show release geometry")));
    auto *colorBox = new QGroupBox(tr("Color"), page);
    auto *colorForm = new QFormLayout(colorBox);
    auto *colorBy = colorByCombo(colorBox, style, openswmmvis::particles::releaseAttributes());
    colorBy->setObjectName(QStringLiteral("releaseColorBy"));
    colorForm->addRow(tr("Color &by:"), colorBy);
    if (style->colorsByAttribute()) {
        auto *noData = bindColor(new ColorButton(colorBox), style, &ReleaseStyle::noDataColor,
                                 &ReleaseStyle::setNoDataColor);
        noData->setObjectName(QStringLiteral("releaseNoDataColor"));
        noData->setToolTip(tr("Color of sources without a value (a trace computed before the "
                              "released totals were stored has none)."));
        colorForm->addRow(tr("No-data color:"), noData);
    } else {
        auto *color = bindColor(new ColorButton(colorBox), style, &ReleaseStyle::color,
                                &ReleaseStyle::setColor);
        color->setObjectName(QStringLiteral("releaseColor"));
        colorForm->addRow(tr("Color:"), color);
    }
    lay->addWidget(colorBox);
    if (style->colorsByAttribute())
        lay->addWidget(attributeEditor(
            style, row, &row->legendInputs(),
            [layer, key] { return layer ? layer->releaseSamples(key) : QVector<double>(); },
            [layer, key] {
                double lo = 0, hi = 1;
                return pairOrUnit(layer && layer->releaseRange(key, &lo, &hi), lo, hi);
            },
            QStringLiteral("release"), page));

    auto *lineBox = new QGroupBox(tr("Lines and areas"), page);
    auto *lineForm = new QFormLayout(lineBox);
    auto *width = bindDouble(makeDSpin(lineBox, .5, 20, .25, 2, style->lineWidthPx(), tr(" px")),
                             style, &ReleaseStyle::lineWidthPx, &ReleaseStyle::setLineWidthPx);
    width->setObjectName(QStringLiteral("releaseLineWidth"));
    lineForm->addRow(tr("&Width:"), width);
    auto *dash = bindDash(new DashStyleCombo(lineBox), style, &ReleaseStyle::lineStyle,
                          &ReleaseStyle::setLineStyle);
    dash->setObjectName(QStringLiteral("releaseLineStyle"));
    lineForm->addRow(tr("&Line style:"), dash);
    auto *halo = bindCheck(new QCheckBox(tr("Light halo under the lines"), lineBox), style,
                           &ReleaseStyle::halo, &ReleaseStyle::setHalo);
    halo->setObjectName(QStringLiteral("releaseHalo"));
    lineForm->addRow(QString(), halo);
    auto *tint = bindDouble(makeDSpin(lineBox, 0, 100, 5, 0, style->areaOpacity() * 100, tr(" %")),
                            style, &ReleaseStyle::areaOpacity, &ReleaseStyle::setAreaOpacity, 100);
    tint->setObjectName(QStringLiteral("releaseAreaOpacity"));
    tint->setToolTip(tr("Area fill, as a share of the line color's opacity."));
    lineForm->addRow(tr("Area &tint:"), tint);
    lay->addWidget(lineBox);

    auto *pointBox = new QGroupBox(tr("Points"), page);
    auto *pointForm = new QFormLayout(pointBox);
    auto *shape = bindShape(new MarkerShapeCombo(pointBox), style, &ReleaseStyle::pointShape,
                            &ReleaseStyle::setPointShape);
    shape->setObjectName(QStringLiteral("releasePointShape"));
    pointForm->addRow(tr("S&hape:"), shape);
    auto *size = bindDouble(makeDSpin(pointBox, 2, 60, .5, 1, style->pointSizePx(), tr(" px")),
                            style, &ReleaseStyle::pointSizePx, &ReleaseStyle::setPointSizePx);
    size->setObjectName(QStringLiteral("releasePointSize"));
    pointForm->addRow(tr("&Size:"), size);
    auto *fill = bindColor(new ColorButton(pointBox), style, &ReleaseStyle::pointFill,
                           &ReleaseStyle::setPointFill);
    fill->setObjectName(QStringLiteral("releasePointFill"));
    fill->setToolTip(tr("Inside the point's outline, which takes the row's color."));
    pointForm->addRow(tr("&Fill:"), fill);
    lay->addWidget(pointBox);
    lay->addStretch();
    auto *symbology = wrapScroll(page, tabs);
    symbology->setObjectName(QStringLiteral("releaseSymbologyTab"));
    tabs->addTab(symbology, tr("Symbology"));

    QPointer<ReleaseStyle> guarded = style;
    const auto numeric = numericAttributes(openswmmvis::particles::releaseAttributes());
    auto *sizePage = new QWidget(tabs);
    auto *sizeLay = new QVBoxLayout(sizePage);
    auto *pointSize = new SizeChannelEditor(
        style, [guarded] { return guarded ? guarded->sizeChannel() : SizeChannel(); },
        [guarded](const SizeChannel &c) {
            if (guarded)
                guarded->setSizeChannel(c);
        },
        numeric, /*point=*/true, [guarded] { return guarded ? guarded->pointSizePx() : 11.0; },
        sizePage);
    pointSize->setObjectName(QStringLiteral("releasePointSizeChannel"));
    sizeLay->addWidget(pointSize);
    auto *lineWidth = new SizeChannelEditor(
        style, [guarded] { return guarded ? guarded->widthChannel() : SizeChannel(); },
        [guarded](const SizeChannel &c) {
            if (guarded)
                guarded->setWidthChannel(c);
        },
        numeric, /*point=*/false, [guarded] { return guarded ? guarded->lineWidthPx() : 2.0; },
        sizePage);
    lineWidth->setObjectName(QStringLiteral("releaseLineWidthChannel"));
    sizeLay->addWidget(lineWidth);
    sizeLay->addStretch();
    auto *sizeTab = wrapScroll(sizePage, tabs);
    sizeTab->setObjectName(QStringLiteral("releaseSizeTab"));
    tabs->addTab(sizeTab, tr("Size"));
}

void ParticleTraceStylePanel::buildConcentrationTabs(QTabWidget *tabs)
{
    QPointer<ParticleTraceLayer> layer = m_layer;
    ConcentrationStyle *style = m_layer->concentrationStyle();
    auto *row = m_layer->concentrationSublayer();
    m_pageKey = style->colorByAttributeKey();

    auto *page = new QWidget(tabs);
    auto *lay = new QVBoxLayout(page);
    lay->addWidget(passHeader(page, row, tr("Show concentration")));
    auto *cellsBox = new QGroupBox(tr("Cells"), page);
    auto *form = new QFormLayout(cellsBox);
    auto *hideZero = bindCheck(new QCheckBox(tr("Hide cells without mass"), cellsBox), style,
                               &ConcentrationStyle::hideZero, &ConcentrationStyle::setHideZero);
    hideZero->setObjectName(QStringLiteral("concentrationHideZero"));
    hideZero->setToolTip(tr("Shown, they take the color of zero."));
    form->addRow(QString(), hideZero);
    lay->addWidget(cellsBox);
    lay->addWidget(attributeEditor(
        style, row, &row->legendInputs(),
        [layer] { return layer ? layer->concentrationSamples() : QVector<double>(); },
        [layer] {
            double lo = 0, hi = 1;
            return pairOrUnit(layer && layer->concentrationRange(&lo, &hi), lo, hi);
        },
        QStringLiteral("concentration"), page));
    lay->addStretch();
    auto *symbology = wrapScroll(page, tabs);
    symbology->setObjectName(QStringLiteral("concentrationSymbologyTab"));
    tabs->addTab(symbology, tr("Symbology"));
}

} // namespace openswmmvis::ui
