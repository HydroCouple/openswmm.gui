/**
 * @file      swmmelementsymboleditor.cpp
 * @brief     Live SWMM base-symbol, label and flow-arrow controls with a preview swatch.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/editors/swmmelementsymboleditor.h"

#include "layers/swmmelementsymboladapter.h"
#include "scene/extrusionsnapshot.h" // kExtrusionAttributes
#include "ui/widgets/colorbutton.h"
#include "ui/widgets/stylepreviewswatch.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QFontComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace openswmmvis::ui
{

SwmmElementSymbolEditor::SwmmElementSymbolEditor(SwmmElementSymbolAdapter *adapter, QWidget *parent)
    : IStyleEditorWidget(parent), m_adapter(adapter)
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 8);

    // Owner 2026-12-09: every group and row shows only for the kinds that draw it (the layer's
    // KindTraits): no flow arrows on nodes, areas or gages, no outline on links, no size on
    // areas, no fill or size on outlets.
    const SwmmElementSymbolAdapter::KindTraits traits =
        m_adapter ? m_adapter->kindTraits() : SwmmElementSymbolAdapter::KindTraits{};

    // ── Symbology group ────────────────────────────────────────────────
    auto *symBox = new QGroupBox(tr("Symbology"), this);
    symBox->setObjectName(QStringLiteral("symbologyGroup"));
    auto *symForm = new QFormLayout(symBox);

    m_fillBtn = new ColorButton(this);
    symForm->addRow(tr("F&ill color:"), m_fillBtn);

    m_outlineBtn = new ColorButton(this);
    symForm->addRow(tr("&Outline color:"), m_outlineBtn);

    m_outlineWSpin = new QDoubleSpinBox(this);
    m_outlineWSpin->setRange(0.0, 20.0);
    m_outlineWSpin->setDecimals(2);
    m_outlineWSpin->setSingleStep(0.25);
    m_outlineWSpin->setSuffix(tr(" px"));
    symForm->addRow(tr("O&utline width:"), m_outlineWSpin);

    m_sizeSpin = new QDoubleSpinBox(this);
    // Named so the Graduated panel can gray it while "Size by value" is on
    // (feedback C2 — the base symbol group under classified renderers).
    m_sizeSpin->setObjectName(QStringLiteral("baseSymbolSize"));
    m_sizeSpin->setRange(0.5, 60.0);
    m_sizeSpin->setDecimals(1);
    m_sizeSpin->setSingleStep(0.5);
    m_sizeSpin->setSuffix(tr(" px"));
    symForm->addRow(traits.sizeIsLineWidth ? tr("&Line width:") : tr("Si&ze:"), m_sizeSpin);

    symForm->setRowVisible(m_fillBtn, traits.fill);
    symForm->setRowVisible(m_outlineBtn, traits.outlineColor);
    symForm->setRowVisible(m_outlineWSpin, traits.outlineWidth);
    symForm->setRowVisible(m_sizeSpin, traits.size);
    symBox->setVisible(traits.fill || traits.outlineColor || traits.outlineWidth || traits.size);
    root->addWidget(symBox);

    // ── Labels group ───────────────────────────────────────────────────
    auto *labelBox = new QGroupBox(tr("Labels"), this);
    labelBox->setObjectName(QStringLiteral("labelsGroup"));
    labelBox->setVisible(traits.labels);
    auto *labelForm = new QFormLayout(labelBox);

    m_showLabelBox = new QCheckBox(tr("Show element labels"), this);
    labelForm->addRow(QString(), m_showLabelBox);

    m_labelFontCombo = new QFontComboBox(this);
    labelForm->addRow(tr("Fo&nt:"), m_labelFontCombo);

    m_labelColorBtn = new ColorButton(this);
    labelForm->addRow(tr("Co&lor:"), m_labelColorBtn);

    root->addWidget(labelBox);

    // ── Flow arrows group: the link kinds only ─────────────────────────
    auto *arrowBox = new QGroupBox(tr("Flow direction arrows"), this);
    arrowBox->setObjectName(QStringLiteral("flowArrowsGroup"));
    arrowBox->setVisible(traits.arrows);
    auto *arrowForm = new QFormLayout(arrowBox);

    m_showArrowsBox = new QCheckBox(tr("Show flow arrows"), this);
    arrowForm->addRow(QString(), m_showArrowsBox);

    m_arrowSizeSpin = new QDoubleSpinBox(this);
    m_arrowSizeSpin->setRange(2.0, 60.0);
    m_arrowSizeSpin->setDecimals(1);
    m_arrowSizeSpin->setSingleStep(0.5);
    m_arrowSizeSpin->setSuffix(tr(" px"));
    arrowForm->addRow(tr("&Length:"), m_arrowSizeSpin);

    m_arrowWidSpin = new QDoubleSpinBox(this);
    m_arrowWidSpin->setRange(2.0, 60.0);
    m_arrowWidSpin->setDecimals(1);
    m_arrowWidSpin->setSingleStep(0.5);
    m_arrowWidSpin->setSuffix(tr(" px"));
    m_arrowWidSpin->setToolTip(tr("Arrowhead width across the link — "
                                  "independent of its length."));
    arrowForm->addRow(tr("&Width:"), m_arrowWidSpin);

    m_arrowColorBtn = new ColorButton(this);
    arrowForm->addRow(tr("Colo&r:"), m_arrowColorBtn);

    m_arrowsFlowPosBox = new QCheckBox(tr("Only when flow > 0"), this);
    arrowForm->addRow(QString(), m_arrowsFlowPosBox);

    root->addWidget(arrowBox);

    // ── 3D globe viewer R39: the ground marker, node kinds only ─────────
    m_groundBox = new QGroupBox(tr("Ground marker (3D)"), this);
    m_groundBox->setObjectName(QStringLiteral("groundMarkerGroup"));
    m_groundBox->setToolTip(
        tr("Where a node meets the ground (a terrain or a 2D mesh's bed) in "
           "the 3D view, with Network at invert elevations (View tab); a ring keeps its "
           "own style over results"));
    auto *groundForm = new QFormLayout(m_groundBox);

    m_groundShowBox = new QCheckBox(tr("Show ground marker"), this);
    m_groundShowBox->setObjectName(QStringLiteral("groundMarkerShow"));
    groundForm->addRow(QString(), m_groundShowBox);

    m_groundStyleCombo = new QComboBox(this);
    m_groundStyleCombo->setObjectName(QStringLiteral("groundMarkerStyle"));
    m_groundStyleCombo->addItem(tr("Ring")); // SWMMElementSymbol::GroundMarker::Ring
    m_groundStyleCombo->addItem(tr("Glyph"));
    m_groundStyleCombo->setItemData(0, tr("A ring lying on the ground in the type's shape"),
                                    Qt::ToolTipRole);
    m_groundStyleCombo->setItemData(1, tr("The 2D glyph, facing the screen"), Qt::ToolTipRole);
    groundForm->addRow(tr("St&yle:"), m_groundStyleCombo);

    m_groundSizeSpin = new QDoubleSpinBox(this);
    m_groundSizeSpin->setObjectName(QStringLiteral("groundMarkerSize"));
    m_groundSizeSpin->setRange(2.0, 60.0);
    m_groundSizeSpin->setDecimals(1);
    m_groundSizeSpin->setSingleStep(0.5);
    m_groundSizeSpin->setSuffix(tr(" px"));
    groundForm->addRow(tr("Siz&e:"), m_groundSizeSpin);

    m_groundFillBtn = new ColorButton(this);
    m_groundFillBtn->setObjectName(QStringLiteral("groundMarkerFill"));
    groundForm->addRow(tr("&Fill color:"), m_groundFillBtn);

    m_groundOutlineBtn = new ColorButton(this);
    m_groundOutlineBtn->setObjectName(QStringLiteral("groundMarkerOutline"));
    groundForm->addRow(tr("Rin&g color:"), m_groundOutlineBtn);

    m_groundOutlineWSpin = new QDoubleSpinBox(this);
    m_groundOutlineWSpin->setObjectName(QStringLiteral("groundMarkerOutlineWidth"));
    m_groundOutlineWSpin->setRange(0.0, 20.0);
    m_groundOutlineWSpin->setDecimals(2);
    m_groundOutlineWSpin->setSingleStep(0.25);
    m_groundOutlineWSpin->setSuffix(tr(" px"));
    groundForm->addRow(tr("Ring wi&dth:"), m_groundOutlineWSpin);

    m_groundOpacitySpin = new QSpinBox(this);
    m_groundOpacitySpin->setObjectName(QStringLiteral("groundMarkerOpacity"));
    m_groundOpacitySpin->setRange(0, 100);
    m_groundOpacitySpin->setSingleStep(5);
    m_groundOpacitySpin->setSuffix(tr(" %"));
    groundForm->addRow(tr("O&pacity:"), m_groundOpacitySpin);

    m_groundBox->setVisible(traits.groundMarker);
    root->addWidget(m_groundBox);

    // ── T1 (owner 2026-12-10): the 3D body, Storage Units only ──────────
    m_bodyBox = new QGroupBox(tr("Body (3D)"), this);
    m_bodyBox->setObjectName(QStringLiteral("bodyGroup"));
    m_bodyBox->setToolTip(
        tr("A storage unit in the 3D view, with Network at invert elevations (View tab): "
           "a cylinder from its invert to its rim, or a prism on its footprint when "
           "[POLYGONS] gives it one"));
    auto *bodyForm = new QFormLayout(m_bodyBox);

    m_bodyScaleSpin = new QDoubleSpinBox(this);
    m_bodyScaleSpin->setObjectName(QStringLiteral("bodyScale"));
    m_bodyScaleSpin->setRange(1.0, 50.0);
    m_bodyScaleSpin->setDecimals(2);
    m_bodyScaleSpin->setSingleStep(0.25);
    m_bodyScaleSpin->setSuffix(tr(" × a junction's body"));
    m_bodyScaleSpin->setToolTip(tr("The cylinder's width, in bodies of a junction at the same "
                                   "place (1.2 m, or 1.25 times the widest link that joins it); "
                                   "a storage unit on its footprint takes the footprint's shape"));
    bodyForm->addRow(tr("&Width:"), m_bodyScaleSpin);

    m_bodyColorBtn = new ColorButton(this);
    m_bodyColorBtn->setObjectName(QStringLiteral("bodyColor"));
    bodyForm->addRow(tr("&Color:"), m_bodyColorBtn);

    m_bodyBox->setVisible(traits.body);
    root->addWidget(m_bodyBox);

    // ── 3D globe viewer (2026-12-09): the extrusion, Subcatchments only ──
    m_extrusionBox = new QGroupBox(tr("Extrusion (3D)"), this);
    m_extrusionBox->setObjectName(QStringLiteral("extrusionGroup"));
    m_extrusionBox->setToolTip(
        tr("Raise each subcatchment in the 3D view to a height that encodes a value"));
    auto *extrusionForm = new QFormLayout(m_extrusionBox);

    m_extrusionShowBox = new QCheckBox(tr("Extrude by value"), this);
    m_extrusionShowBox->setObjectName(QStringLiteral("extrusionShow"));
    extrusionForm->addRow(QString(), m_extrusionShowBox);

    m_extrusionSourceCombo = new QComboBox(this);
    m_extrusionSourceCombo->setObjectName(QStringLiteral("extrusionSource"));
    m_extrusionSourceCombo->addItem(tr("Attribute"));
    m_extrusionSourceCombo->addItem(tr("Result"));
    m_extrusionSourceCombo->setItemData(
        1, tr("The shown results layer's subcatchment variable at the current time step"),
        Qt::ToolTipRole);
    extrusionForm->addRow(tr("Sou&rce:"), m_extrusionSourceCombo);

    m_extrusionAttributeCombo = new QComboBox(this);
    m_extrusionAttributeCombo->setObjectName(QStringLiteral("extrusionAttribute"));
    for (const auto &attribute : openswmmvis::scene::kExtrusionAttributes)
        m_extrusionAttributeCombo->addItem(
            QCoreApplication::translate("ExtrusionAttribute", attribute.label),
            QString::fromLatin1(attribute.key));
    extrusionForm->addRow(tr("A&ttribute:"), m_extrusionAttributeCombo);

    m_extrusionTransformCombo = new QComboBox(this);
    m_extrusionTransformCombo->setObjectName(QStringLiteral("extrusionTransform"));
    m_extrusionTransformCombo->addItem(tr("Linear"));
    m_extrusionTransformCombo->addItem(tr("Square root"));
    m_extrusionTransformCombo->addItem(tr("Logarithmic"));
    extrusionForm->addRow(tr("Sca&le:"), m_extrusionTransformCombo);

    const auto heightSpin = [this](const char *name) {
        auto *spin = new QDoubleSpinBox(this);
        spin->setObjectName(QLatin1String(name));
        spin->setRange(0.0, 10000.0);
        spin->setDecimals(1);
        spin->setSingleStep(1.0);
        spin->setSuffix(tr(" m"));
        return spin;
    };
    m_extrusionMinSpin = heightSpin("extrusionMinHeight");
    extrusionForm->addRow(tr("&Minimum height:"), m_extrusionMinSpin);
    m_extrusionMaxSpin = heightSpin("extrusionMaxHeight");
    extrusionForm->addRow(tr("Ma&ximum height:"), m_extrusionMaxSpin);

    m_extrusionFixedBox = new QCheckBox(tr("Fixed value range"), this);
    m_extrusionFixedBox->setObjectName(QStringLiteral("extrusionFixedRange"));
    m_extrusionFixedBox->setToolTip(tr(
        "Map this range to the heights; otherwise the values' own span (a result's over the run)"));
    extrusionForm->addRow(QString(), m_extrusionFixedBox);

    const auto rangeSpin = [this](const char *name) {
        auto *spin = new QDoubleSpinBox(this);
        spin->setObjectName(QLatin1String(name));
        spin->setRange(-1e9, 1e9);
        spin->setDecimals(4);
        return spin;
    };
    m_extrusionRangeMinSpin = rangeSpin("extrusionRangeMin");
    extrusionForm->addRow(tr("Range f&rom:"), m_extrusionRangeMinSpin);
    m_extrusionRangeMaxSpin = rangeSpin("extrusionRangeMax");
    extrusionForm->addRow(tr("Range t&o:"), m_extrusionRangeMaxSpin);

    m_extrusionBox->setVisible(traits.extrusion);
    root->addWidget(m_extrusionBox);

    // ── Live preview ───────────────────────────────────────────────────
    auto *previewBox = new QGroupBox(tr("Preview"), this);
    auto *previewLay = new QVBoxLayout(previewBox);
    m_preview = new StylePreviewSwatch(previewBox);
    m_preview->setKind(traits.sizeIsLineWidth || traits.arrows ? StylePreviewSwatch::LineKind
                                                               : StylePreviewSwatch::PointKind);
    previewLay->addWidget(m_preview);
    root->addWidget(previewBox);

    // ── Bindings ───────────────────────────────────────────────────────
    connect(m_fillBtn, &ColorButton::colorChanged, this,
            [this](const QColor &c) { m_adapter->setFillColor(c); });
    connect(m_outlineBtn, &ColorButton::colorChanged, this,
            [this](const QColor &c) { m_adapter->setOutlineColor(c); });
    connect(m_outlineWSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
            [this](double v) { m_adapter->setOutlineWidth(v); });
    connect(m_sizeSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
            [this](double v) { m_adapter->setSize(v); });

    connect(m_showLabelBox, &QCheckBox::toggled, this,
            [this](bool v) { m_adapter->setShowLabel(v); });
    connect(m_labelFontCombo, &QFontComboBox::currentFontChanged, this,
            [this](const QFont &f) { m_adapter->setLabelFont(f); });
    connect(m_labelColorBtn, &ColorButton::colorChanged, this,
            [this](const QColor &c) { m_adapter->setLabelColor(c); });

    connect(m_showArrowsBox, &QCheckBox::toggled, this,
            [this](bool v) { m_adapter->setShowArrows(v); });
    connect(m_arrowSizeSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
            [this](double v) { m_adapter->setArrowSize(v); });
    connect(m_arrowWidSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
            [this](double v) { m_adapter->setArrowWidth(v); });
    connect(m_arrowColorBtn, &ColorButton::colorChanged, this,
            [this](const QColor &c) { m_adapter->setArrowColor(c); });
    connect(m_arrowsFlowPosBox, &QCheckBox::toggled, this,
            [this](bool v) { m_adapter->setArrowOnlyWhenFlowPos(v); });

    connect(m_groundShowBox, &QCheckBox::toggled, this,
            [this](bool v) { m_adapter->setShowGroundMarker(v); });
    connect(m_groundStyleCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int i) { m_adapter->setGroundMarker(i); });
    connect(m_groundSizeSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
            [this](double v) { m_adapter->setGroundSize(v); });
    connect(m_groundFillBtn, &ColorButton::colorChanged, this,
            [this](const QColor &c) { m_adapter->setGroundFillColor(c); });
    connect(m_groundOutlineBtn, &ColorButton::colorChanged, this,
            [this](const QColor &c) { m_adapter->setGroundOutlineColor(c); });
    connect(m_groundOutlineWSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
            [this](double v) { m_adapter->setGroundOutlineWidth(v); });
    connect(m_groundOpacitySpin, qOverload<int>(&QSpinBox::valueChanged), this,
            [this](int v) { m_adapter->setGroundOpacity(v / 100.0); });

    connect(m_bodyScaleSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
            [this](double v) { m_adapter->setBodyScale(v); });
    connect(m_bodyColorBtn, &ColorButton::colorChanged, this,
            [this](const QColor &c) { m_adapter->setBodyColor(c); });

    connect(m_extrusionShowBox, &QCheckBox::toggled, this,
            [this](bool v) { m_adapter->setExtrusionEnabled(v); });
    connect(m_extrusionSourceCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int i) { m_adapter->setExtrusionSource(i); });
    connect(m_extrusionAttributeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int i) {
                m_adapter->setExtrusionAttribute(m_extrusionAttributeCombo->itemData(i).toString());
            });
    connect(m_extrusionTransformCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int i) { m_adapter->setExtrusionTransform(i); });
    connect(m_extrusionMinSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
            [this](double v) { m_adapter->setExtrusionMinMeters(v); });
    connect(m_extrusionMaxSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
            [this](double v) { m_adapter->setExtrusionMaxMeters(v); });
    connect(m_extrusionFixedBox, &QCheckBox::toggled, this,
            [this](bool v) { m_adapter->setExtrusionFixedRange(v); });
    connect(m_extrusionRangeMinSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
            [this](double v) { m_adapter->setExtrusionRangeMin(v); });
    connect(m_extrusionRangeMaxSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
            [this](double v) { m_adapter->setExtrusionRangeMax(v); });

    connect(m_adapter, &SwmmElementSymbolAdapter::symbolChanged, this,
            &SwmmElementSymbolEditor::refreshFromModel, Qt::UniqueConnection);

    refreshFromModel();
}

void SwmmElementSymbolEditor::refreshFromModel()
{
    if (!m_adapter)
        return;
    QSignalBlocker b1(m_fillBtn), b2(m_outlineBtn), b3(m_outlineWSpin), b4(m_sizeSpin),
        b5(m_showLabelBox), b6(m_labelFontCombo), b7(m_labelColorBtn), b8(m_showArrowsBox),
        b9(m_arrowSizeSpin), b10(m_arrowColorBtn), b11(m_arrowsFlowPosBox), b12(m_arrowWidSpin),
        b13(m_groundShowBox), b14(m_groundStyleCombo), b15(m_groundSizeSpin), b16(m_groundFillBtn),
        b17(m_groundOutlineBtn), b18(m_groundOutlineWSpin), b19(m_groundOpacitySpin),
        b20(m_extrusionShowBox), b21(m_extrusionSourceCombo), b22(m_extrusionAttributeCombo),
        b23(m_extrusionTransformCombo), b24(m_extrusionMinSpin), b25(m_extrusionMaxSpin),
        b26(m_extrusionFixedBox), b27(m_extrusionRangeMinSpin), b28(m_extrusionRangeMaxSpin);

    m_fillBtn->setColor(m_adapter->fillColor());
    m_outlineBtn->setColor(m_adapter->outlineColor());
    m_outlineWSpin->setValue(m_adapter->outlineWidth());
    m_sizeSpin->setValue(m_adapter->size());

    m_showLabelBox->setChecked(m_adapter->showLabel());
    m_labelFontCombo->setCurrentFont(m_adapter->labelFont());
    m_labelColorBtn->setColor(m_adapter->labelColor());

    m_showArrowsBox->setChecked(m_adapter->showArrows());
    m_arrowSizeSpin->setValue(m_adapter->arrowSize());
    m_arrowWidSpin->setValue(m_adapter->arrowWidth());
    m_arrowColorBtn->setColor(m_adapter->arrowColor());
    m_arrowsFlowPosBox->setChecked(m_adapter->arrowOnlyWhenFlowPos());

    m_groundShowBox->setChecked(m_adapter->showGroundMarker());
    m_groundStyleCombo->setCurrentIndex(m_adapter->groundMarker() == 1 ? 1 : 0);
    m_groundSizeSpin->setValue(m_adapter->groundSize());
    m_groundFillBtn->setColor(m_adapter->groundFillColor());
    m_groundOutlineBtn->setColor(m_adapter->groundOutlineColor());
    m_groundOutlineWSpin->setValue(m_adapter->groundOutlineWidth());
    m_groundOpacitySpin->setValue(int(std::lround(m_adapter->groundOpacity() * 100.0)));

    m_bodyScaleSpin->setValue(m_adapter->bodyScale());
    m_bodyColorBtn->setColor(m_adapter->bodyColor());

    m_extrusionShowBox->setChecked(m_adapter->extrusionEnabled());
    m_extrusionSourceCombo->setCurrentIndex(m_adapter->extrusionSource() == 1 ? 1 : 0);
    const int attribute = m_extrusionAttributeCombo->findData(m_adapter->extrusionAttribute());
    m_extrusionAttributeCombo->setCurrentIndex(std::max(attribute, 0));
    m_extrusionTransformCombo->setCurrentIndex(std::clamp(m_adapter->extrusionTransform(), 0, 2));
    m_extrusionMinSpin->setValue(m_adapter->extrusionMinMeters());
    m_extrusionMaxSpin->setValue(m_adapter->extrusionMaxMeters());
    m_extrusionFixedBox->setChecked(m_adapter->extrusionFixedRange());
    m_extrusionRangeMinSpin->setValue(m_adapter->extrusionRangeMin());
    m_extrusionRangeMaxSpin->setValue(m_adapter->extrusionRangeMax());
    updateExtrusionEnables();

    updatePreview();
}

void SwmmElementSymbolEditor::updateExtrusionEnables()
{
    m_extrusionAttributeCombo->setEnabled(m_extrusionSourceCombo->currentIndex() == 0);
    const bool fixed = m_extrusionFixedBox->isChecked();
    m_extrusionRangeMinSpin->setEnabled(fixed);
    m_extrusionRangeMaxSpin->setEnabled(fixed);
}

void SwmmElementSymbolEditor::updatePreview()
{
    if (!m_preview || !m_adapter)
        return;
    m_preview->setColor(m_adapter->fillColor());
    QPen outline(m_adapter->outlineColor());
    outline.setWidthF(m_adapter->outlineWidth());
    m_preview->setStrokePen(outline);
    m_preview->setMarkerSizePx(m_adapter->size());
    m_preview->setLineWidthPx(m_adapter->size());
    m_preview->setShowArrows(m_adapter->showArrows());
}

// Registry
REGISTER_STYLE_EDITOR(SwmmElementSymbolAdapter,
                      [](QObject *obj, QWidget *parent) -> IStyleEditorWidget * {
                          if (auto *a = qobject_cast<SwmmElementSymbolAdapter *>(obj))
                              return new SwmmElementSymbolEditor(a, parent);
                          return nullptr;
                      })

} // namespace openswmmvis::ui
