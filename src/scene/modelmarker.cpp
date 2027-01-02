/**
 * @file      modelmarker.cpp
 * @brief     The model marker's card at globe scale (3D globe viewer design spec section 10).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/modelmarker.h"

#include "ui/theme/thememanager.h"
#include "ui/widgets/overlaychrome.h"

#include <QEvent>
#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>

#include <cmath>

namespace openswmmvis::scene
{

namespace
{

using ui::OverlayColors;

/*!
 * \class FlyButton
 * \brief "Fly to model": the card's primary button, painted in the accent (spec section 10).
 */
class FlyButton final : public QPushButton
{
public:
    explicit FlyButton(QWidget *parent) : QPushButton(parent)
    {
        setText(QObject::tr("Fly to model"));
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        setAutoDefault(false);
        setFont(ui::overlayFont(12.5, QFont::DemiBold));
    }

    QSize sizeHint() const override
    {
        const QFontMetricsF metrics(font());
        return {int(std::ceil(metrics.horizontalAdvance(text()))) + 24, ModelMarker::kButtonHeight};
    }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const OverlayColors colors = OverlayColors::current();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF r = QRectF(rect());
        QColor fill = colors.accent;
        if (isDown())
            fill = fill.darker(112);
        else if (underMouse())
            fill = fill.lighter(106);
        p.setPen(Qt::NoPen);
        p.setBrush(fill);
        p.drawRoundedRect(r, 6.0, 6.0);
        if (hasFocus()) {
            p.setPen(QPen(colors.focus, 2.0));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(r.adjusted(1.0, 1.0, -1.0, -1.0), 5.0, 5.0);
        }
        p.setPen(colors.accentText);
        p.setFont(font());
        p.drawText(r, Qt::AlignCenter, text());
    }
};

} // namespace

ModelMarker::ModelMarker(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("globeModelMarker"));
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_NoSystemBackground);
    setFocusPolicy(Qt::NoFocus);
    m_fly = new FlyButton(this);
    m_fly->setObjectName(QStringLiteral("globeFlyToModel"));
    m_fly->setAccessibleName(tr("Fly to model"));
    connect(m_fly, &QPushButton::clicked, this, &ModelMarker::flyRequested);
    connect(ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this,
            [this] { update(); });
    relayout();
}

QString ModelMarker::formatLonLat(const QPointF &lonLat)
{
    const double lat = lonLat.y();
    const double lon = lonLat.x();
    return QStringLiteral("%1° %2 %3° %4")
        .arg(std::abs(lat), 0, 'f', 4)
        .arg(lat >= 0.0 ? QLatin1Char('N') : QLatin1Char('S'))
        .arg(std::abs(lon), 0, 'f', 4)
        .arg(lon >= 0.0 ? QLatin1Char('E') : QLatin1Char('W'));
}

void ModelMarker::setModel(const QString &name, const QPointF &lonLat)
{
    const QString coordinates = formatLonLat(lonLat);
    if (name == m_name && coordinates == m_coordinates)
        return;
    m_name = name;
    m_coordinates = coordinates;
    setAccessibleName(tr("Model %1 at %2").arg(name, coordinates));
    relayout();
    update();
}

QSize ModelMarker::sizeHint() const
{
    const QFontMetricsF nameMetrics(ui::overlayFont(12.5, QFont::DemiBold));
    const QFontMetricsF fixedMetrics(ui::overlayFixedFont(11.5));
    const double content = std::max({nameMetrics.horizontalAdvance(m_name),
                                     fixedMetrics.horizontalAdvance(m_coordinates),
                                     double(m_fly->sizeHint().width())});
    const double height =
        nameMetrics.height() + kRowGap + fixedMetrics.height() + kRowGap + kButtonHeight;
    const int margin = ui::kOverlayShadowMargin;
    return {int(std::ceil(content)) + 2 * (kPadX + 1) + 2 * margin,
            int(std::ceil(height)) + 2 * (kPadY + 1) + 2 * margin};
}

QRect ModelMarker::cardRect() const
{
    const int margin = ui::kOverlayShadowMargin;
    return rect().adjusted(margin, margin, -margin, -margin);
}

void ModelMarker::placeAtLeader(const QPointF &leaderEnd)
{
    const int margin = ui::kOverlayShadowMargin;
    move(int(std::lround(leaderEnd.x())) + kLeaderGap - margin,
         int(std::lround(leaderEnd.y())) - kLeaderToTop - margin);
}

void ModelMarker::relayout()
{
    resize(sizeHint());
    const QRect card = cardRect();
    const int width = card.width() - 2 * (kPadX + 1);
    m_fly->setGeometry(card.left() + kPadX + 1, card.bottom() + 1 - kPadY - 1 - kButtonHeight,
                       width, kButtonHeight);
}

void ModelMarker::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::FontChange || event->type() == QEvent::ApplicationFontChange)
        relayout();
}

void ModelMarker::paintEvent(QPaintEvent *)
{
    const OverlayColors colors = OverlayColors::current();
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    const QRectF card = QRectF(cardRect());
    ui::paintOverlayShadow(p, card, kRadius, colors.shadow);
    p.setPen(QPen(colors.border, 1.0));
    p.setBrush(colors.raised);
    p.drawRoundedRect(card.adjusted(0.5, 0.5, -0.5, -0.5), kRadius, kRadius);

    const QFont nameFont = ui::overlayFont(12.5, QFont::DemiBold);
    const QFont fixedFont = ui::overlayFixedFont(11.5);
    const QFontMetricsF nameMetrics(nameFont);
    const QFontMetricsF fixedMetrics(fixedFont);
    const double left = card.left() + kPadX + 1;
    double top = card.top() + kPadY + 1;
    p.setFont(nameFont);
    p.setPen(colors.text);
    p.drawText(QPointF(left, top + nameMetrics.ascent()), m_name);
    top += nameMetrics.height() + kRowGap;
    p.setFont(fixedFont);
    p.setPen(colors.hint);
    p.drawText(QPointF(left, top + fixedMetrics.ascent()), m_coordinates);
}

} // namespace openswmmvis::scene
