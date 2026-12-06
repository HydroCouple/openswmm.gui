/**
 * @file      thememanager.cpp
 * @brief     UI redesign P2 — applies the design tokens (themetokens.h) as the application-wide
 *            QPalette plus a minimal QSS overlay, and tracks the OS appearance when the mode is
 *            System (QStyleHints::colorScheme).
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/theme/thememanager.h"
#include "ui/theme/chromestyle.h"
#include "ui/theme/reducedmotion.h"
#include "ui/theme/themetokens.h"

#include <QApplication>
#include <QFont>
#include <QGuiApplication>
#include <QPalette>
#include <QStyleHints>

namespace openswmmvis::ui
{

namespace
{

/*! Blend \a fg toward \a bg — used to derive the Disabled palette group
 *  from the enabled tokens instead of hand-picking more colors.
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

} // namespace

ThemeManager::ThemeManager(QObject *parent) : QObject(parent), mSystem(platform::systemAccessibility())
{
    // In System mode, follow the OS appearance live.
    if (auto *hints = QGuiApplication::styleHints()) {
        connect(hints, &QStyleHints::colorSchemeChanged, this, [this]() {
            if (mMode == Mode::System)
                apply();
        });
    }
    // Qt 6.9 does not report the contrast and motion settings, so read them again whenever the
    // application becomes active (the user changes them in the system's settings and returns).
    if (auto *gui = qobject_cast<QGuiApplication *>(QCoreApplication::instance()))
        connect(gui, &QGuiApplication::applicationStateChanged, this,
                [this](Qt::ApplicationState state) {
                    if (state == Qt::ApplicationActive)
                        refreshSystemSettings();
                });
    setMotionReduced(reduceMotion());
}

ThemeManager *ThemeManager::instance()
{
    static ThemeManager *s_instance = nullptr;
    if (!s_instance)
        s_instance = new ThemeManager(QCoreApplication::instance());
    return s_instance;
}

void ThemeManager::setMode(Mode mode)
{
    if (mMode == mode)
        return;
    mMode = mode;
    apply();
}

Qt::ColorScheme ThemeManager::effectiveScheme() const
{
    switch (mMode) {
    case Mode::Light:
        return Qt::ColorScheme::Light;
    case Mode::Dark:
        return Qt::ColorScheme::Dark;
    case Mode::System:
        break;
    }
    const auto *hints = QGuiApplication::styleHints();
    const Qt::ColorScheme system = hints ? hints->colorScheme() : Qt::ColorScheme::Unknown;
    // Offscreen/minimal platforms report Unknown — light is the safe floor.
    return system == Qt::ColorScheme::Dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light;
}

const ThemeColors &ThemeManager::colors() const
{
    const bool dark = effectiveScheme() == Qt::ColorScheme::Dark;
    if (highContrast())
        return dark ? highContrastDarkColors() : highContrastLightColors();
    return dark ? darkColors() : lightColors();
}

bool ThemeManager::highContrast() const
{
    return mContrast == Preference::On ||
           (mContrast == Preference::Automatic && mSystem.highContrast);
}

bool ThemeManager::reduceMotion() const
{
    return mMotion == Preference::On || (mMotion == Preference::Automatic && mSystem.reduceMotion);
}

void ThemeManager::setContrastPreference(Preference preference)
{
    if (preference == mContrast)
        return;
    const bool before = highContrast();
    mContrast = preference;
    if (highContrast() != before)
        apply();
}

void ThemeManager::setMotionPreference(Preference preference)
{
    if (preference == mMotion)
        return;
    const bool before = reduceMotion();
    mMotion = preference;
    publishMotion(before);
}

void ThemeManager::publishMotion(bool before)
{
    setMotionReduced(reduceMotion());
    if (reduceMotion() != before)
        emit motionChanged();
}

void ThemeManager::refreshSystemSettings()
{
    const platform::SystemAccessibility now = mReader ? mReader() : platform::systemAccessibility();
    if (now == mSystem)
        return;
    const bool contrastBefore = highContrast();
    const bool motionBefore = reduceMotion();
    mSystem = now;
    if (highContrast() != contrastBefore)
        apply();
    publishMotion(motionBefore);
}

void ThemeManager::setSystemSettingsReader(std::function<platform::SystemAccessibility()> reader)
{
    mReader = std::move(reader);
    refreshSystemSettings();
}

QString ThemeManager::preferenceToString(Preference preference)
{
    switch (preference) {
    case Preference::On:
        return QStringLiteral("On");
    case Preference::Off:
        return QStringLiteral("Off");
    case Preference::Automatic:
        break;
    }
    return QStringLiteral("Automatic");
}

ThemeManager::Preference ThemeManager::preferenceFromString(const QString &text)
{
    if (text.compare(QStringLiteral("On"), Qt::CaseInsensitive) == 0)
        return Preference::On;
    if (text.compare(QStringLiteral("Off"), Qt::CaseInsensitive) == 0)
        return Preference::Off;
    return Preference::Automatic;
}

void ThemeManager::apply()
{
    auto *app = qobject_cast<QApplication *>(QCoreApplication::instance());
    if (!app)
        return;

    const Qt::ColorScheme scheme = effectiveScheme();
    const ThemeColors &c = colors();

    QPalette pal;
    pal.setColor(QPalette::Window, c.surfaceWindow);
    pal.setColor(QPalette::WindowText, c.text);
    pal.setColor(QPalette::Base, c.surfaceRaised);
    pal.setColor(QPalette::AlternateBase, c.surfaceWindow); // alternate rows (spec §2)
    pal.setColor(QPalette::Text, c.text);
    pal.setColor(QPalette::Button, c.surfaceWindow);
    pal.setColor(QPalette::ButtonText, c.text);
    pal.setColor(QPalette::ToolTipBase, c.surfaceRaised);
    pal.setColor(QPalette::ToolTipText, c.text);
    pal.setColor(QPalette::PlaceholderText, c.hintText);
    pal.setColor(QPalette::Highlight, c.selectionFill);
    pal.setColor(QPalette::HighlightedText, c.selectionText);
    // Highlight is the soft selection (D8); views that paint with the accent read Accent.
    pal.setColor(QPalette::Accent, c.accent);
    pal.setColor(QPalette::Link, c.accent);
    pal.setColor(QPalette::BrightText, c.surfaceRaised);
    // Mid carries hint text for the pre-existing `palette(mid)` stylesheet
    // sites — with this role tokenized they become theme-correct as-is.
    pal.setColor(QPalette::Mid, c.hintText);
    pal.setColor(QPalette::Dark, c.border);
    pal.setColor(QPalette::Midlight, mixed(c.border, c.surfaceWindow, 0.5));
    pal.setColor(QPalette::Light, c.surfaceRaised);
    pal.setColor(QPalette::Shadow, mixed(c.text, c.surfaceSunken, 0.5));

    const QColor disabledText = mixed(c.text, c.surfaceWindow, 0.45);
    pal.setColor(QPalette::Disabled, QPalette::WindowText, disabledText);
    pal.setColor(QPalette::Disabled, QPalette::Text, disabledText);
    pal.setColor(QPalette::Disabled, QPalette::ButtonText, disabledText);
    pal.setColor(QPalette::Disabled, QPalette::PlaceholderText, disabledText);
    pal.setColor(QPalette::Disabled, QPalette::Highlight, c.border);
    pal.setColor(QPalette::Disabled, QPalette::HighlightedText, disabledText);
    pal.setColor(QPalette::Disabled, QPalette::Accent, c.border);

    app->setPalette(pal);

    // A header label is painted on the header's viewport, in the application font, but Qt sizes
    // header sections from the header widget's own font, which the platform may set smaller
    // (macOS: 11 pt against 13 pt). Under the sheet's semibold section rule that cut the labels
    // of columns sized to their contents; headers measure in the font they are drawn in.
    if (QApplication::font("QHeaderView") != QApplication::font())
        QApplication::setFont(QApplication::font(), "QHeaderView");

    // Interface modernization V2: the chrome stylesheet generated from the same tokens — what
    // the palette cannot express (shapes, focus borders, region surfaces). It keeps the
    // keyboard-focus outline of item views and tabs (review A-11) and widens every focus
    // indicator to 3 px with high contrast (review A-21).
    app->setStyleSheet(chromeStyleSheet(c, highContrast()));

    if (scheme != mAppliedScheme || highContrast() != mAppliedContrast) {
        mAppliedScheme = scheme;
        mAppliedContrast = highContrast();
        emit themeChanged();
    }
}

QString ThemeManager::modeToString(Mode mode)
{
    switch (mode) {
    case Mode::Light:
        return QStringLiteral("Light");
    case Mode::Dark:
        return QStringLiteral("Dark");
    case Mode::System:
        break;
    }
    return QStringLiteral("System");
}

ThemeManager::Mode ThemeManager::modeFromString(const QString &text)
{
    if (text.compare(QStringLiteral("Light"), Qt::CaseInsensitive) == 0)
        return Mode::Light;
    if (text.compare(QStringLiteral("Dark"), Qt::CaseInsensitive) == 0)
        return Mode::Dark;
    return Mode::System;
}

} // namespace openswmmvis::ui
