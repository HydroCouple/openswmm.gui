/**
 * @file      sunpopover.cpp
 * @brief     3D globe viewer R38: the sun popover (include/ui/widgets/sunpopover.h).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/widgets/sunpopover.h"

#include "core/preferencesmanager.h"
#include "ui/widgets/overlaychrome.h"

#include <QAbstractButton>
#include <QApplication>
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
constexpr double kLinkFont = 11.5;            ///< The Reset link's text, as the header's hint.

/*! \brief The header's Reset: accent text, underlined on hover, a focus ring from the keyboard. */
class LinkButton final : public QAbstractButton
{
public:
    LinkButton(const QString &text, QWidget *parent) : QAbstractButton(parent)
    {
        setText(text);
        setFocusPolicy(Qt::TabFocus);
        setAttribute(Qt::WA_Hover);
        setCursor(Qt::PointingHandCursor);
    }

    [[nodiscard]] QSize sizeHint() const override
    {
        const QFontMetrics metrics(overlayFont(kLinkFont, QFont::Medium));
        return {metrics.horizontalAdvance(text()) + 8, SunPopover::kRowHeight - 6};
    }

protected:
    void enterEvent(QEnterEvent *event) override
    {
        QAbstractButton::enterEvent(event);
        update();
    }
    void leaveEvent(QEvent *event) override
    {
        QAbstractButton::leaveEvent(event);
        update();
    }
    void paintEvent(QPaintEvent *) override
    {
        const OverlayColors colors = OverlayColors::current();
        QPainter p(this);
        p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
        QFont font = overlayFont(kLinkFont, QFont::Medium);
        font.setUnderline(underMouse());
        p.setFont(font);
        p.setPen(colors.accent);
        p.drawText(QRectF(rect()), Qt::AlignCenter, text());
        if (hasFocus()) {
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(colors.focus, 2.0));
            p.drawRoundedRect(QRectF(rect()).adjusted(1.0, 1.0, -1.0, -1.0), 4.0, 4.0);
        }
    }
};

} // namespace

SunPopover::SunPopover(QWidget *map) : QWidget(map), m_map(map)
{
    setObjectName(QStringLiteral("sunPopover"));
    setAccessibleName(tr("Sun and lighting"));
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_Hover);
    setFixedSize(kWidth + 2 * kMargin, kHeight + 2 * kMargin);

    struct Spec {
        int row;
        const char *name;
        int minimum, maximum;
    };
    for (const Spec &spec :
         {Spec{Azimuth, "sunAzimuthSlider", 0, 359}, Spec{Altitude, "sunAltitudeSlider", 0, 90},
          Spec{Shading, "sunShadingSlider", 0, 100},
          Spec{Brightness, "sunBrightnessSlider", 50, 150}}) {
        auto *slider = new QSlider(Qt::Horizontal, this);
        slider->setObjectName(QLatin1String(spec.name));
        slider->setAccessibleName(labelText(spec.row));
        slider->setRange(spec.minimum, spec.maximum);
        slider->setFocusPolicy(Qt::TabFocus);
        m_sliders[spec.row] = slider;
        connect(slider, &QSlider::valueChanged, this, [this, row = spec.row](int value) {
            if (!m_syncing) {
                PreferencesManager *prefs = PreferencesManager::instance();
                switch (row) {
                case Azimuth:
                    prefs->setSunAzimuth(value);
                    break;
                case Altitude:
                    prefs->setSunAltitude(value);
                    break;
                case Shading:
                    prefs->setShadingStrength(value / 100.0);
                    break;
                case Brightness:
                    prefs->setSunBrightness(value / 100.0);
                    break;
                default:
                    break;
                }
            }
            update();
        });
    }
    m_reset = new LinkButton(tr("Reset"), this);
    m_reset->setObjectName(QStringLiteral("sunReset"));
    m_reset->setAccessibleName(tr("Reset the sun and lighting"));
    connect(m_reset, &QAbstractButton::clicked, this,
            [] { PreferencesManager::instance()->resetLighting(); });
    connect(PreferencesManager::instance(), &PreferencesManager::preferenceChanged, this,
            [this](const QString &group, const QString &) {
                if (group == QLatin1String("View3D"))
                    syncFromModel();
            });
    relayout();
    syncFromModel();
    hide();
}

QRect SunPopover::cardRect() const
{
    return {kMargin, kMargin, kWidth, kHeight};
}

QRect SunPopover::rowRect(int row) const
{
    const QRect card = cardRect();
    return {card.left() + kPadding, card.top() + kPadding + row * (kRowHeight + kRowGap),
            kWidth - 2 * kPadding, kRowHeight};
}

QString SunPopover::labelText(int row) const
{
    switch (row) {
    case Header:
        return tr("Sun");
    case Azimuth:
        return tr("Azimuth");
    case Altitude:
        return tr("Altitude");
    case Shading:
        return tr("Shading");
    case Brightness:
        return tr("Brightness");
    default:
        return {};
    }
}

QString SunPopover::valueText(int row) const
{
    switch (row) {
    case Azimuth:
    case Altitude:
        return QStringLiteral("%1°").arg(m_sliders[row]->value());
    case Shading:
    case Brightness:
        return QStringLiteral("%1 %").arg(m_sliders[row]->value());
    default:
        return {};
    }
}

QSlider *SunPopover::slider(int row) const
{
    return row > Header && row < kRows ? m_sliders[row] : nullptr;
}

void SunPopover::openAbove(const QRect &rowRect)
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

void SunPopover::dismiss()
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

void SunPopover::syncFromModel()
{
    const PreferencesManager *prefs = PreferencesManager::instance();
    m_syncing = true;
    m_sliders[Azimuth]->setValue(int(std::lround(prefs->sunAzimuth())) % 360);
    m_sliders[Altitude]->setValue(int(std::lround(prefs->sunAltitude())));
    m_sliders[Shading]->setValue(int(std::lround(prefs->shadingStrength() * 100.0)));
    m_sliders[Brightness]->setValue(int(std::lround(prefs->sunBrightness() * 100.0)));
    m_syncing = false;
    update();
}

void SunPopover::relayout()
{
    for (int row = Azimuth; row < kRows; ++row) {
        const QRect r = rowRect(row);
        const int left = r.left() + kLabelWidth + kSliderGap;
        const int right = r.right() + 1 - kValueWidth - kSliderGap;
        m_sliders[row]->setGeometry(left, r.top(), right - left, r.height());
    }
    const QRect header = rowRect(Header);
    const QSize link = m_reset->sizeHint();
    m_reset->setGeometry(header.right() + 1 - link.width(), header.center().y() - link.height() / 2,
                         link.width(), link.height());
}

void SunPopover::paintEvent(QPaintEvent *)
{
    const OverlayColors colors = OverlayColors::current();
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    const QRectF card = QRectF(cardRect());
    paintOverlayShadow(p, card, kRadius, colors.shadow);
    p.setPen(QPen(colors.border, 1.0));
    p.setBrush(colors.raised);
    p.drawRoundedRect(card.adjusted(0.5, 0.5, -0.5, -0.5), kRadius - 0.5, kRadius - 0.5);

    // Header: "Sun" semibold; the Reset link is a child at the right.
    p.setFont(overlayFont(12.5, QFont::DemiBold));
    p.setPen(colors.text);
    p.drawText(QRectF(rowRect(Header)), Qt::AlignVCenter | Qt::AlignLeft, labelText(Header));

    // The slider rows: label in the hint tone, value in the fixed font.
    for (int row = Azimuth; row < kRows; ++row) {
        const QRectF r = QRectF(rowRect(row));
        p.setFont(overlayFont(12.0));
        p.setPen(colors.hint);
        p.drawText(QRectF(r.left(), r.top(), kLabelWidth, r.height()),
                   Qt::AlignVCenter | Qt::AlignLeft, labelText(row));
        p.setFont(overlayFixedFont(12.0));
        p.setPen(colors.text);
        p.drawText(QRectF(r.right() + 1 - kValueWidth, r.top(), kValueWidth, r.height()),
                   Qt::AlignVCenter | Qt::AlignRight, valueText(row));
    }
}

void SunPopover::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        dismiss();
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void SunPopover::mousePressEvent(QMouseEvent *event)
{
    // The shadow margin is outside the card.
    if (!cardRect().contains(event->pos()))
        dismiss();
    else
        event->accept();
}

bool SunPopover::eventFilter(QObject *watched, QEvent *event)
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
