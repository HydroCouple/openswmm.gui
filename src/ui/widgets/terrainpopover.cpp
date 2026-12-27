/**
 * @file      terrainpopover.cpp
 * @brief     3D globe viewer P3: the terrain popover (include/ui/widgets/terrainpopover.h).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/widgets/terrainpopover.h"

#include "ui/widgets/overlaychrome.h"

#include <QApplication>
#include <QCheckBox>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QSlider>

#include <cmath>

namespace openswmmvis::ui
{

namespace
{

constexpr int kMargin = kOverlayShadowMargin; ///< Around the card, for its shadow.
constexpr int kSliderGap = 8;                 ///< Label to slider, slider to value.
constexpr int kExaggerationSteps = 10;        ///< Slider steps per 1x.

} // namespace

TerrainPopover::TerrainPopover(QWidget *map, scene::TerrainDisplayModel *model)
    : QWidget(map), m_map(map), m_model(model)
{
    setObjectName(QStringLiteral("terrainPopover"));
    setAccessibleName(tr("Terrain display"));
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_Hover);
    setFixedSize(kWidth + 2 * kMargin, kHeight + 2 * kMargin);

    m_exaggeration = new QSlider(Qt::Horizontal, this);
    m_exaggeration->setObjectName(QStringLiteral("terrainExaggerationSlider"));
    m_exaggeration->setAccessibleName(tr("Exaggeration"));
    m_exaggeration->setRange(
        int(scene::TerrainDisplayModel::kMinExaggeration * kExaggerationSteps),
        int(scene::TerrainDisplayModel::kMaxExaggeration * kExaggerationSteps));
    m_opacity = new QSlider(Qt::Horizontal, this);
    m_opacity->setObjectName(QStringLiteral("terrainOpacitySlider"));
    m_opacity->setAccessibleName(tr("Opacity"));
    m_opacity->setRange(0, 100);
    m_hillshade = new QCheckBox(this);
    m_hillshade->setObjectName(QStringLiteral("terrainHillshadeToggle"));
    m_hillshade->setAccessibleName(tr("Hillshade"));
    m_hillshade->setProperty("chromeToggle", true); // the chrome style's 30 x 16 switch
    for (QWidget *w : {static_cast<QWidget *>(m_exaggeration), static_cast<QWidget *>(m_opacity),
                       static_cast<QWidget *>(m_hillshade)})
        w->setFocusPolicy(Qt::TabFocus);

    connect(m_exaggeration, &QSlider::valueChanged, this, [this](int value) {
        if (!m_syncing && m_model)
            m_model->setExaggeration(double(value) / kExaggerationSteps);
        update();
    });
    connect(m_opacity, &QSlider::valueChanged, this, [this](int value) {
        if (!m_syncing && m_model)
            m_model->setOpacity(double(value) / 100.0);
        update();
    });
    connect(m_hillshade, &QCheckBox::toggled, this, [this](bool on) {
        if (!m_syncing && m_model)
            m_model->setHillshade(on);
    });
    if (m_model) {
        connect(m_model, &scene::TerrainDisplayModel::displayChanged, this,
                &TerrainPopover::syncFromModel);
        connect(m_model, &scene::TerrainDisplayModel::sourceChanged, this,
                qOverload<>(&QWidget::update));
    }
    relayout();
    syncFromModel();
    hide();
}

QRect TerrainPopover::cardRect() const
{
    return {kMargin, kMargin, kWidth, kHeight};
}

QRect TerrainPopover::rowRect(int row) const
{
    const QRect card = cardRect();
    return {card.left() + kPadding, card.top() + kPadding + row * (kRowHeight + kRowGap),
            kWidth - 2 * kPadding, kRowHeight};
}

QString TerrainPopover::labelText(int row) const
{
    switch (row) {
    case Header:
        return tr("Terrain");
    case Exaggeration:
        return tr("Exaggeration");
    case Opacity:
        return tr("Opacity");
    case Hillshade:
        return tr("Hillshade");
    default:
        return {};
    }
}

QString TerrainPopover::valueText(int row) const
{
    switch (row) {
    case Exaggeration:
        return QStringLiteral("%1×").arg(
            QString::number(double(m_exaggeration->value()) / kExaggerationSteps, 'f', 1));
    case Opacity:
        return QStringLiteral("%1 %").arg(m_opacity->value());
    default:
        return {};
    }
}

QString TerrainPopover::sourceText() const
{
    if (m_model && m_model->heightSource() == scene::HeightSource::Online)
        return tr("Online terrain (%1)").arg(scene::onlineTerrainSource().name);
    if (!m_model || !m_model->hasTerrain())
        return tr("(none)");
    return m_model->source().name.isEmpty() ? m_model->source().path : m_model->source().name;
}

void TerrainPopover::openAbove(const QRect &rowRect)
{
    const QRect card = cardRect();
    move(rowRect.right() + 1 - kWidth - card.left(),
         rowRect.top() - kGapAbove - kHeight - card.top());
    // Input over the card and its shadow; the map takes the rest.
    setMask(QRegion(card.adjusted(-kMargin, -kMargin, kMargin, kMargin)));
    syncFromModel();
    show();
    raise();
    setFocus(Qt::PopupFocusReason);
    if (!m_filtering) {
        qApp->installEventFilter(this);
        m_filtering = true;
    }
}

void TerrainPopover::dismiss()
{
    if (m_filtering) {
        qApp->removeEventFilter(this);
        m_filtering = false;
    }
    if (!isVisible())
        return;
    hide();
    emit closed();
}

void TerrainPopover::syncFromModel()
{
    if (!m_model)
        return;
    m_syncing = true;
    m_exaggeration->setValue(int(std::lround(m_model->exaggeration() * kExaggerationSteps)));
    m_opacity->setValue(int(std::lround(m_model->opacity() * 100.0)));
    m_hillshade->setChecked(m_model->hillshade());
    m_syncing = false;
    update();
}

void TerrainPopover::relayout()
{
    for (int row : {int(Exaggeration), int(Opacity)}) {
        const QRect r = rowRect(row);
        QSlider *slider = row == Exaggeration ? m_exaggeration : m_opacity;
        const int left = r.left() + kLabelWidth + kSliderGap;
        const int right = r.right() + 1 - kValueWidth - kSliderGap;
        slider->setGeometry(left, r.top(), right - left, r.height());
    }
    const QRect h = rowRect(Hillshade);
    m_hillshade->setGeometry(h.right() + 1 - kToggleWidth, h.center().y() - kToggleHeight / 2,
                             kToggleWidth, kToggleHeight);
}

void TerrainPopover::paintEvent(QPaintEvent *)
{
    const OverlayColors colors = OverlayColors::current();
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    const QRectF card = QRectF(cardRect());
    paintOverlayShadow(p, card, kRadius, colors.shadow);
    p.setPen(QPen(colors.border, 1.0));
    p.setBrush(colors.raised);
    p.drawRoundedRect(card.adjusted(0.5, 0.5, -0.5, -0.5), kRadius - 0.5, kRadius - 0.5);

    // Header: "Terrain" semibold, the source's name at the right in the hint tone.
    const QRectF header = QRectF(rowRect(Header));
    p.setFont(overlayFont(12.5, QFont::DemiBold));
    p.setPen(colors.text);
    p.drawText(header, Qt::AlignVCenter | Qt::AlignLeft, labelText(Header));
    p.setFont(overlayFont(11.5));
    p.setPen(colors.hint);
    const QFontMetricsF hintMetrics(p.font());
    const double nameWidth =
        header.width() - hintMetrics.horizontalAdvance(labelText(Header)) - 8.0;
    p.drawText(header, Qt::AlignVCenter | Qt::AlignRight,
               hintMetrics.elidedText(sourceText(), Qt::ElideMiddle, nameWidth));

    // The rows: label in the hint tone; the slider rows' value in the fixed font.
    for (int row : {int(Exaggeration), int(Opacity), int(Hillshade)}) {
        const QRectF r = QRectF(rowRect(row));
        p.setFont(overlayFont(12.0));
        p.setPen(colors.hint);
        p.drawText(QRectF(r.left(), r.top(), kLabelWidth, r.height()),
                   Qt::AlignVCenter | Qt::AlignLeft, labelText(row));
        if (row != Hillshade) {
            p.setFont(overlayFixedFont(12.0));
            p.setPen(colors.text);
            p.drawText(QRectF(r.right() + 1 - kValueWidth, r.top(), kValueWidth, r.height()),
                       Qt::AlignVCenter | Qt::AlignRight, valueText(row));
        }
    }
}

void TerrainPopover::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        dismiss();
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void TerrainPopover::mousePressEvent(QMouseEvent *event)
{
    // The shadow margin is outside the card.
    if (!cardRect().contains(event->pos()))
        dismiss();
    else
        event->accept();
}

bool TerrainPopover::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::MouseButtonPress && isVisible()) {
        auto *widget = qobject_cast<QWidget *>(watched);
        if (widget && widget != this && !isAncestorOf(widget) &&
            !(m_passThrough && (widget == m_passThrough || m_passThrough->isAncestorOf(widget))))
            dismiss();
    }
    return QWidget::eventFilter(watched, event);
}

} // namespace openswmmvis::ui
