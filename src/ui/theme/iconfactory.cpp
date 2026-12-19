/**
 * @file      iconfactory.cpp
 * @brief     UI redesign P3 — theme-aware icon rendering.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/theme/iconfactory.h"

#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

#include <QFile>
#include <QHash>
#include <QIconEngine>
#include <QPainter>
#include <QPixmapCache>
#include <QSvgRenderer>

namespace openswmmvis::ui
{

namespace
{

/*! The monochrome glyph grays baked into SVGs under resources/images. Only
 *  these are substituted — deliberate colors (rule-status red/green,
 *  thermometer blues, pure white/black) are left untouched. */
const char *kGlyphGrays[] = {
    "#777777", "#626262", "#989898", "#A4A0A0", "#9E9E9E",
};

/*! The accent sentinel of the two-tone glyphs (design spec §6): the part of a
 *  drawing that carries its meaning, swapped for the accent of the mode. As
 *  with the grays, fills are swapped like strokes (layer-tree tints rely on
 *  it). */
const char *kAccentSentinels[] = {
    "#0071BF", "#0071bf",
};

/// Disabled glyphs keep 42 % of each tone over the window (spec: disabled 42 %).
constexpr qreal kDisabledShare = 0.42;

/**
 * @brief Blend RGB channel values without retaining input alpha.
 * @param[in] fg Foreground color.
 * @param[in] bg Background color.
 * @param[in] fgShare Foreground weight, expected in [0,1]; no clamp is applied here.
 * @return Opaque QColor with integer-truncated weighted RGB channels.
 */
QColor mixed(const QColor &fg, const QColor &bg, qreal fgShare)
{
    const qreal bgShare = 1.0 - fgShare;
    return QColor(int(fg.red() * fgShare + bg.red() * bgShare),
                  int(fg.green() * fgShare + bg.green() * bgShare),
                  int(fg.blue() * fgShare + bg.blue() * bgShare));
}

/*! The two colors a glyph is drawn in: the glyph tone and the accent tone. */
struct GlyphTones {
    QColor glyph;
    QColor accent;
};

/**
 * @brief Resolve the glyph and accent tones from the current scheme, icon mode and state.
 * @param[in] mode Disabled mixes both tones 42 % over the window; Selected draws both in
 *   selectionText (painted on the selection fill); Normal and Active follow @p state.
 * @param[in] state On (a checked button, on accentSoft) draws both in accentInk; Off draws text
 *   and accent.
 * @param[in] surface Bar draws both in the white of the status bar's values (the lightest token,
 *   as in chromestyle.cpp), mixed 42 % toward barSurface when disabled; mode and state aside.
 * @return Theme-derived tones; unknown modes follow Normal.
 */
GlyphTones tonesFor(QIcon::Mode mode, QIcon::State state, IconFactory::Surface surface)
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    if (surface == IconFactory::Surface::Bar) {
        QColor tone =
            c.surfaceRaised.lightnessF() >= c.text.lightnessF() ? c.surfaceRaised : c.text;
        if (mode == QIcon::Disabled)
            tone = mixed(tone, c.barSurface, kDisabledShare);
        return {tone, tone};
    }
    switch (mode) {
    case QIcon::Disabled:
        return {mixed(c.text, c.surfaceWindow, kDisabledShare),
                mixed(c.accent, c.surfaceWindow, kDisabledShare)};
    case QIcon::Selected:
        return {c.selectionText, c.selectionText};
    case QIcon::Active:
    case QIcon::Normal:
    default:
        if (state == QIcon::On)
            return {c.accentInk, c.accentInk};
        return {c.text, c.accent};
    }
}

class ThemedIconEngine : public QIconEngine
{
public:
    /**
     * @brief Store a resource alias for lazy SVG loading.
     * @param[in] alias Exact :/swmmvis/ resource suffix, copied into this engine.
     * @param[in] surface Surface the icon is drawn on, selecting its tones.
     */
    ThemedIconEngine(const QString &alias, IconFactory::Surface surface)
        : mAlias(alias), mSurface(surface)
    {
    }

    /**
     * @brief Clone this alias-based engine without copying its lazy source cache.
     * @return Newly allocated engine ownership for the QIcon framework.
     */
    QIconEngine *clone() const override { return new ThemedIconEngine(mAlias, mSurface); }

    /**
     * @brief Draw a rendered cached icon into the requested painter rectangle at device scale.
     * @param[in,out] painter Required painter; device DPR is read when available.
     * @param[in] rect Destination logical-pixel rectangle.
     * @param[in] mode Interaction mode selecting the tones.
     * @param[in] state On/Off state selecting the tones (On = checked).
     */
    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State state) override
    {
        const qreal dpr = painter->device() ? painter->device()->devicePixelRatio() : 1.0;
        const QPixmap pm = scaledPixmap(rect.size(), mode, state, dpr);
        if (!pm.isNull())
            painter->drawPixmap(rect, pm);
    }

    /**
     * @brief Render/cache a standard-scale alias icon.
     * @param[in] size Logical icon dimensions.
     * @param[in] mode Interaction mode selecting the tones.
     * @param[in] state On/Off state selecting the tones.
     * @return Raster from scaledPixmap() at scale one.
     */
    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override
    {
        return scaledPixmap(size, mode, state, 1.0);
    }

    /**
     * @brief Load/recolor/rasterize SVG at a scale and cache it by alias/surface/scheme/contrast/
     *   mode/state/size/scale.
     * @param[in] size Logical dimensions; empty returns a null pixmap.
     * @param[in] mode Interaction mode selecting the tones.
     * @param[in] state On/Off state selecting the tones.
     * @param[in] scale Positive finite render scale/device-pixel ratio, expected valid.
     * @return Cached/new transparent-background raster, or null for missing/invalid SVG content.
     */
    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state,
                         qreal scale) override
    {
        if (size.isEmpty())
            return {};

        const ThemeManager *theme = ThemeManager::instance();
        const QString cacheKey = QStringLiteral("themedicon|%1|%2|%3|%4|%5|%6|%7x%8|%9")
                                     .arg(mAlias)
                                     .arg(int(mSurface))
                                     .arg(int(theme->effectiveScheme()))
                                     .arg(int(theme->highContrast()))
                                     .arg(int(mode))
                                     .arg(int(state))
                                     .arg(size.width())
                                     .arg(size.height())
                                     .arg(scale);
        QPixmap pm;
        if (QPixmapCache::find(cacheKey, &pm))
            return pm;

        const QByteArray svg = recoloredSvg(tonesFor(mode, state, mSurface));
        if (svg.isEmpty())
            return {};
        QSvgRenderer renderer(svg);
        if (!renderer.isValid())
            return {};

        QImage image(size * scale, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter p(&image);
        renderer.render(&p, QRectF(QPointF(0, 0), QSizeF(size * scale)));
        p.end();
        image.setDevicePixelRatio(scale);

        pm = QPixmap::fromImage(image);
        QPixmapCache::insert(cacheKey, pm);
        return pm;
    }

    /**
     * @brief Test whether lazy source bytes are absent.
     * @return True for empty/unreadable source; a nonempty invalid SVG can report false here yet fail rendering.
     */
    bool isNull() override { return sourceSvg().isEmpty(); }

private:
    /**
     * @brief Read resource bytes once, retaining success or failure in the engine cache.
     * @return Engine-held source reference; an unreadable resource remains empty without retry.
     */
    const QByteArray &sourceSvg()
    {
        if (!mLoaded) {
            mLoaded = true;
            QFile file(QStringLiteral(":/swmmvis/%1").arg(mAlias));
            if (file.open(QIODevice::ReadOnly))
                mSvg = file.readAll();
        }
        return mSvg;
    }

    /**
     * @brief Copy source bytes and replace only the fixed monochrome hex family with the glyph tone
     *   and the accent sentinel with the accent tone.
     * @param[in] tones Replacement colors; alpha is omitted by HexRgb encoding.
     * @return Recolored bytes or empty for absent source. Literal replacement is case-sensitive; no XML-wide color parsing occurs.
     */
    QByteArray recoloredSvg(const GlyphTones &tones)
    {
        QByteArray svg = sourceSvg();
        if (svg.isEmpty())
            return svg;
        const QByteArray glyph = tones.glyph.name(QColor::HexRgb).toLatin1();
        for (const char *gray : kGlyphGrays)
            svg.replace(gray, glyph.constData());
        const QByteArray accent = tones.accent.name(QColor::HexRgb).toLatin1();
        for (const char *sentinel : kAccentSentinels)
            svg.replace(sentinel, accent.constData());
        return svg;
    }

    QString mAlias;
    IconFactory::Surface mSurface;
    QByteArray mSvg;
    bool mLoaded = false;
};

} // namespace

QIcon IconFactory::icon(const QString &alias, Surface surface)
{
    // One QIcon per alias and surface — engines render per-theme via the
    // pixmap cache key, so a single shared icon serves every scheme and mode.
    static QHash<QString, QIcon> s_icons;
    const QString key = alias + QLatin1Char('|') + QString::number(int(surface));
    auto it = s_icons.constFind(key);
    if (it != s_icons.constEnd())
        return it.value();

    if (!QFile::exists(QStringLiteral(":/swmmvis/%1").arg(alias)))
        return QIcon();

    const QIcon icon(new ThemedIconEngine(alias, surface)); // QIcon takes ownership
    s_icons.insert(key, icon);
    return icon;
}

QPixmap IconFactory::tinted(const QIcon &icon, const QSize &size, qreal dpr, const QColor &color)
{
    QPixmap pixmap(size * dpr);
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    if (icon.isNull())
        return pixmap;
    QPainter p(&pixmap);
    icon.paint(&p, QRect(QPoint(0, 0), size));
    // Keep the glyph's coverage (its antialiased edges), replace its color.
    p.setCompositionMode(QPainter::CompositionMode_SourceIn);
    p.fillRect(QRect(QPoint(0, 0), size), color);
    return pixmap;
}

} // namespace openswmmvis::ui
