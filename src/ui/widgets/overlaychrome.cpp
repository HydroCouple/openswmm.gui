/**
 * @file      overlaychrome.cpp
 * @brief     Colors, fonts and shadows shared by the 3D view's map overlays.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/widgets/overlaychrome.h"

#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

#include <QApplication>
#include <QFontDatabase>
#include <QPainter>
#include <QPainterPath>
#include <QSvgRenderer>

#include <cmath>

namespace openswmmvis::ui
{

namespace
{
QColor withAlpha(QColor c, double alpha)
{
    c.setAlphaF(float(alpha));
    return c;
}
} // namespace

OverlayColors OverlayColors::current()
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    OverlayColors o;
    o.dark = c.surfaceRaised.lightnessF() < 0.5f;
    o.raised = c.surfaceRaised;
    o.sunken = c.surfaceSunken;
    o.text = c.text;
    o.hint = c.hintText;
    o.border = c.border;
    o.controlBorder = c.controlBorder;
    o.accent = c.accent;
    o.accentText = c.accentText;
    o.accentSoft = c.accentSoft;
    o.accentInk = c.accentInk;
    o.flag = c.flag;
    o.focus = c.focusRing;
    o.shadow = o.dark ? withAlpha(Qt::black, 0.45) : withAlpha(c.text, 0.16);
    return o;
}

void paintOverlayShadow(QPainter &painter, const QRectF &rect, double radius, const QColor &color,
                        double offsetY, double blur)
{
    // A Gaussian blur of the shape, approximated by nested rounded rectangles whose alphas add up
    // to the shadow color under the card and fall off over the blur radius.
    painter.save();
    painter.setPen(Qt::NoPen);
    const int steps = std::max(4, int(std::ceil(blur / 2.0)));
    const double sigma = blur / 2.0;
    const QRectF base = rect.translated(0.0, offsetY);
    double drawn = 0.0;
    for (int i = steps; i >= 0; --i) {
        const double grow = blur * double(i) / steps - sigma * 0.5;
        // Coverage of a blurred edge at distance grow outside it, as an error function.
        const double coverage = 0.5 * std::erfc(grow / (sigma * std::sqrt(2.0)));
        const double alpha = std::max(0.0, coverage - drawn) / std::max(1e-6, 1.0 - drawn);
        drawn = coverage;
        QColor c = color;
        c.setAlphaF(float(color.alphaF() * alpha));
        painter.setBrush(c);
        const QRectF r = base.adjusted(-grow, -grow, grow, grow);
        const double rr = std::max(0.0, radius + grow);
        painter.drawRoundedRect(r, rr, rr);
    }
    painter.restore();
}

void paintGlyph(QPainter &painter, const QRectF &box, const OverlayGlyph &glyph, const QColor &tone,
                const QColor &accent)
{
    const auto stroke = [](const char *d, const QColor &c) {
        return QStringLiteral("<path d=\"%1\" stroke=\"%2\" stroke-opacity=\"%3\"/>")
            .arg(QLatin1String(d), c.name(QColor::HexRgb))
            .arg(c.alphaF());
    };
    QString svg = QStringLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 24 24\" "
                                 "fill=\"none\" stroke-width=\"1.5\" stroke-linecap=\"round\" "
                                 "stroke-linejoin=\"round\">");
    svg += stroke(glyph.tone, tone);
    if (glyph.accent)
        svg += stroke(glyph.accent, accent);
    svg += QStringLiteral("</svg>");
    QSvgRenderer renderer(svg.toUtf8());
    renderer.render(&painter, box);
}

QFont overlayFont(double imageSize, QFont::Weight weight)
{
    QFont f = QApplication::font();
    if (f.pointSizeF() > 0)
        f.setPointSizeF(f.pointSizeF() * imageSize / 12.5);
    else
        f.setPixelSize(std::max(1, int(std::lround(f.pixelSize() * imageSize / 12.5))));
    f.setWeight(weight);
    return f;
}

QFont overlayFixedFont(double imageSize, QFont::Weight weight)
{
    QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    const QFont ui = QApplication::font();
    if (ui.pointSizeF() > 0)
        f.setPointSizeF(ui.pointSizeF() * imageSize / 12.5);
    f.setWeight(weight);
    return f;
}

} // namespace openswmmvis::ui
