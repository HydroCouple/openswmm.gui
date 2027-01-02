/**
 * @file      planlockchip.cpp
 * @brief     The chip at the map's top center while plan view is locked (design spec section 4).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/widgets/planlockchip.h"

#include "scene/scenecameramodel.h"
#include "ui/actionregistry.h"
#include "ui/theme/thememanager.h"
#include "ui/widgets/overlaychrome.h"

#include <QEvent>
#include <QFontMetricsF>
#include <QPainter>

#include <cmath>

namespace openswmmvis::ui
{

namespace
{
constexpr double kKeyPadX = 6.0; ///< Key cap side padding.
constexpr double kKeyPadY = 1.0; ///< Key cap top and bottom padding.
} // namespace

PlanLockChip::PlanLockChip(QWidget *map, scene::SceneCameraModel *camera)
    : QAbstractButton(map), m_map(map), m_camera(camera)
{
    setObjectName(QStringLiteral("planLockChip"));
    setProperty("excludeFromMapCapture", true);
    setFocusPolicy(Qt::TabFocus);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_Hover);
    connect(this, &QAbstractButton::clicked, this, [this] {
        if (m_camera && m_camera->isPlanLocked()) {
            m_camera->setPlanLocked(false);
        } else if (m_offered) {
            setOffered(false);
            emit lockRequested();
        }
    });
    if (m_camera)
        connect(m_camera, &scene::SceneCameraModel::planLockedChanged, this, [this](bool locked) {
            if (locked)
                m_offered = false;
            sync();
        });
    connect(ActionRegistry::instance(), &ActionRegistry::shortcutChanged, this,
            [this](const QString &id) {
                if (id == QLatin1String(kLockActionId))
                    relayout();
            });
    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] { update(); });
    if (map)
        map->installEventFilter(this);
    sync();
}

void PlanLockChip::setOffered(bool offered)
{
    if (offered == m_offered)
        return;
    m_offered = offered;
    sync();
}

QString PlanLockChip::label() const
{
    const bool narrow = m_map && m_map->width() < kNarrowMap;
    if (m_offered && !(m_camera && m_camera->isPlanLocked()))
        return narrow ? tr("Lock plan view?") : tr("Lock plan view for editing?");
    return narrow ? tr("Plan locked") : tr("Plan view locked · grid north");
}

QString PlanLockChip::keyText() const
{
    const QList<QKeySequence> keys =
        ActionRegistry::instance()->effectiveShortcuts(QLatin1String(kLockActionId));
    return keys.isEmpty() ? QString() : keys.first().toString(QKeySequence::NativeText);
}

QSize PlanLockChip::sizeHint() const
{
    const QFontMetricsF text(overlayFont(12.5));
    double width = 1.0 + kPadding + kGlyph + kGap + text.horizontalAdvance(label());
    const QString key = keyText();
    if (!key.isEmpty()) {
        const QFontMetricsF fixed(overlayFixedFont(10.5));
        width += kGap + fixed.horizontalAdvance(key) + 2.0 * kKeyPadX + 2.0;
    }
    width += kPadding + 1.0;
    return {int(std::ceil(width)), kHeight};
}

QRect PlanLockChip::chipRect() const
{
    const QSize size = sizeHint();
    const int mapWidth = m_map ? m_map->width() : size.width();
    return {(mapWidth - size.width()) / 2, kTop, size.width(), size.height()};
}

void PlanLockChip::relayout()
{
    // The widget holds the chip and its shadow; hitButton() passes a press on the shadow to the
    // map.
    const int reach = kOverlayShadowMargin;
    setGeometry(chipRect().adjusted(-reach, -reach, reach, reach));
    update();
}

void PlanLockChip::sync()
{
    const bool locked = m_camera && m_camera->isPlanLocked();
    setAccessibleName(locked ? tr("Plan view is locked. Unlock")
                             : tr("Lock plan view for editing"));
    setToolTip(locked ? tr("Unlock plan view") : tr("Lock plan view while editing"));
    relayout();
    setVisible(locked || m_offered);
    if (locked || m_offered)
        raise();
}

bool PlanLockChip::hitButton(const QPoint &pos) const
{
    const int reach = kOverlayShadowMargin;
    return QRect(reach, reach, width() - 2 * reach, height() - 2 * reach).contains(pos);
}

bool PlanLockChip::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_map && event->type() == QEvent::Resize)
        relayout();
    return QAbstractButton::eventFilter(watched, event);
}

void PlanLockChip::paintEvent(QPaintEvent *)
{
    const OverlayColors colors = OverlayColors::current();
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    const int reach = kOverlayShadowMargin;
    const QRectF chip(reach, reach, width() - 2 * reach, height() - 2 * reach);
    paintOverlayShadow(p, chip, kHeight / 2.0, colors.shadow);
    p.setPen(QPen(colors.accent, 1.0));
    p.setBrush(underMouse() ? colors.accentSoft.lighter(108) : colors.accentSoft);
    p.drawRoundedRect(chip.adjusted(0.5, 0.5, -0.5, -0.5), kHeight / 2.0 - 0.5,
                      kHeight / 2.0 - 0.5);

    double x = chip.left() + 1.0 + kPadding;
    paintGlyph(p, QRectF(x, chip.center().y() - kGlyph / 2.0, kGlyph, kGlyph), kGlyphLock,
               colors.accentInk, colors.accent);
    x += kGlyph + kGap;
    const QFont font = overlayFont(12.5);
    const QString text = label();
    const double textWidth = QFontMetricsF(font).horizontalAdvance(text);
    p.setFont(font);
    p.setPen(colors.text);
    p.drawText(QRectF(x, chip.top(), textWidth + 1.0, chip.height()),
               Qt::AlignVCenter | Qt::AlignLeft, text);
    x += textWidth + kGap;

    const QString key = keyText();
    if (!key.isEmpty()) {
        const QFont fixed = overlayFixedFont(10.5);
        const QFontMetricsF metrics(fixed);
        const QRectF cap(x, chip.center().y() - (metrics.height() + 2.0 * kKeyPadY + 2.0) / 2.0,
                         metrics.horizontalAdvance(key) + 2.0 * kKeyPadX + 2.0,
                         metrics.height() + 2.0 * kKeyPadY + 2.0);
        p.setPen(QPen(colors.controlBorder, 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(cap.adjusted(0.5, 0.5, -0.5, -0.5), 4.5, 4.5);
        p.setFont(fixed);
        p.setPen(colors.accentInk);
        p.drawText(cap, Qt::AlignCenter, key);
    }
    if (hasFocus()) {
        p.setPen(QPen(colors.focus, 2.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(chip.adjusted(1.0, 1.0, -1.0, -1.0), kHeight / 2.0 - 1.0,
                          kHeight / 2.0 - 1.0);
    }
}

} // namespace openswmmvis::ui
