/**
 * @file      onlineterrainprompt.cpp
 * @brief     The question at the map's top center: show online terrain?
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/widgets/onlineterrainprompt.h"

#include "core/preferencesmanager.h"
#include "scene/terraindisplaymodel.h"
#include "ui/theme/thememanager.h"
#include "ui/widgets/overlaychrome.h"
#include "ui/widgets/planlockchip.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>

#include <algorithm>

namespace openswmmvis::ui
{

namespace
{
constexpr int kSide = 14; ///< Least distance from the map's sides.
constexpr int kPadX = 14; ///< Card side padding.
constexpr int kPadY = 6;  ///< Card top and bottom padding.
constexpr int kGap = 8;   ///< Between the text and the buttons, and below the plan-lock chip.
constexpr double kRadius = 10.0;
} // namespace

OnlineTerrainPrompt::OnlineTerrainPrompt(QWidget *map) : QWidget(map), m_map(map)
{
    setObjectName(QStringLiteral("onlineTerrainPrompt"));
    setProperty("excludeFromMapCapture", true);
    setAttribute(Qt::WA_TranslucentBackground);
    const QString service = scene::onlineTerrainSource().name;
    m_text =
        new QLabel(tr("Show online terrain? The area you view is sent to %1.").arg(service), this);
    m_text->setWordWrap(true);
    m_text->setFont(overlayFont(12.5));
    m_show = new QPushButton(tr("Show"), this);
    m_show->setToolTip(tr("Show online terrain for projects that have no terrain of their own"));
    m_notNow = new QPushButton(tr("Not now"), this);
    m_notNow->setToolTip(tr("Ask again the next time SWMMVis starts. Until then, choose it in the "
                            "View tab's Ground list or in Preferences, 3D View."));
    for (QPushButton *button : {m_show, m_notNow}) {
        button->setFont(overlayFont(12.5));
        button->setCursor(Qt::PointingHandCursor);
        button->setFocusPolicy(Qt::TabFocus);
    }
    auto *row = new QHBoxLayout(this);
    const int reach = kOverlayShadowMargin;
    row->setContentsMargins(reach + kPadX, reach + kPadY, reach + kPadX, reach + kPadY);
    row->setSpacing(kGap);
    row->addWidget(m_text, 1);
    row->addWidget(m_show);
    row->addWidget(m_notNow);
    connect(m_show, &QPushButton::clicked, this, [] {
        PreferencesManager::instance()->setOnlineTerrain(PreferencesManager::OnlineTerrain::Always);
    });
    connect(m_notNow, &QPushButton::clicked, this,
            [] { PreferencesManager::instance()->declineOnlineTerrain(); });
    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this,
            &OnlineTerrainPrompt::applyTheme);
    if (map)
        map->installEventFilter(this);
    applyTheme();
    sync();
}

void OnlineTerrainPrompt::setModel(scene::TerrainDisplayModel *model)
{
    if (m_model)
        disconnect(m_model, nullptr, this, nullptr);
    m_model = model;
    if (model)
        connect(model, &scene::TerrainDisplayModel::onlineOfferedChanged, this,
                &OnlineTerrainPrompt::sync);
    sync();
}

void OnlineTerrainPrompt::sync()
{
    const bool offered = m_model && m_model->onlineOffered();
    if (offered) {
        relayout();
        raise();
    }
    setVisible(offered);
}

void OnlineTerrainPrompt::relayout()
{
    if (!m_map)
        return;
    const int reach = kOverlayShadowMargin;
    const int wanted = 2 * (reach + kPadX) + 2 * kGap + 1 +
                       m_text->fontMetrics().horizontalAdvance(m_text->text()) +
                       m_show->sizeHint().width() + m_notNow->sizeHint().width();
    const int width = std::min(wanted, m_map->width() + 2 * (reach - kSide));
    const int top = PlanLockChip::kTop + PlanLockChip::kHeight + kGap;
    setGeometry((m_map->width() - width) / 2, top - reach, width,
                layout()->totalHeightForWidth(width));
}

void OnlineTerrainPrompt::applyTheme()
{
    const OverlayColors colors = OverlayColors::current();
    setStyleSheet(
        QStringLiteral("QLabel { color: %1; background: transparent; }"
                       "QPushButton { color: %1; background: transparent; border: 1px solid %2;"
                       " border-radius: 6px; padding: 3px 10px; }"
                       "QPushButton:hover { background: %3; }"
                       "QPushButton:focus { border: 2px solid %4; padding: 2px 9px; }")
            .arg(colors.text.name(), colors.controlBorder.name(), colors.sunken.name(),
                 colors.focus.name()));
    relayout();
    update();
}

void OnlineTerrainPrompt::mousePressEvent(QMouseEvent *event)
{
    // The card keeps a press; one on the shadow around it goes to the map.
    const int reach = kOverlayShadowMargin;
    event->setAccepted(
        rect().adjusted(reach, reach, -reach, -reach).contains(event->position().toPoint()));
}

bool OnlineTerrainPrompt::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_map && event->type() == QEvent::Resize)
        relayout();
    return QWidget::eventFilter(watched, event);
}

void OnlineTerrainPrompt::paintEvent(QPaintEvent *)
{
    const OverlayColors colors = OverlayColors::current();
    const int reach = kOverlayShadowMargin;
    const QRectF card = QRectF(rect()).adjusted(reach, reach, -reach, -reach);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    paintOverlayShadow(p, card, kRadius, colors.shadow);
    p.setPen(QPen(colors.accent, 1.0));
    p.setBrush(colors.accentSoft);
    p.drawRoundedRect(card.adjusted(0.5, 0.5, -0.5, -0.5), kRadius - 0.5, kRadius - 0.5);
}

} // namespace openswmmvis::ui
