/**
 * @file      sublayertabhelpers.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Shared builders and bindings for the per-sublayer styling panels
 *         (Swmm2DResultsStylePanel, Swmm2DMeshStylePanel): spin-box
 *         factories with the shared minimum widths; the follow-the-model
 *         bindings every control uses (hydrate from the style, write the
 *         user's edits while the style lives, follow the style with the
 *         control's signals blocked); the pass header; the scrolling display
 *         tab whose first control is the display's Show box; and the isoline
 *         level / stroke / label rows. Hoisted out of the results panel's
 *         anonymous namespace when the mesh panel became its structural
 *         sibling.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_UI_DIALOGS_SUBLAYERTABHELPERS_H
#define OPENSWMMVIS_UI_DIALOGS_SUBLAYERTABHELPERS_H

#include "render/isublayer.h"
#include "render/linkstroke.h"
#include "render/sublayerstyle.h"
#include "render/sublayers/isolinesublayer.h"
#include "ui/widgets/colorbutton.h"
#include "ui/widgets/dashstylecombo.h"

#include <QAbstractButton>
#include <QBoxLayout>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QObject>
#include <QPointer>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QString>
#include <QStyle>
#include <QTabWidget>
#include <QWidget>

#include <algorithm>
#include <functional>
#include <optional>
#include <type_traits>

namespace openswmmvis::ui
{

// Minimum field widths — keeps the QFormLayouts from compressing the
// editors when the dialog is narrow; the per-tab scroll areas pick up the
// slack instead.
inline constexpr int kSpinMinWidthPx = 110;
inline constexpr int kComboMinWidthPx = 140;

/**
 * @param[in] parent Optional QWidget owner, caller owns parentless result.
 * @param[in] lo Requested raw minimum, passed to Qt range handling.
 * @param[in] hi Requested raw maximum, Qt normalizes inconsistent range.
 * @param[in] step Requested increment, passed without finite/positive validation.
 * @param[in] decimals Requested decimal precision, Qt clamps supported range.
 * @param[in] value Initial raw value, rounded/clamped by Qt editor configuration.
 * @param[in] suffix Optional copied display suffix, no value conversion.
 * @return New double spin minimum 110 logical pixels wide, default Qt keyboard tracking/signals. No
 *   source binding, model write or implicit units conversion. GUI-thread factory.
 */
inline QDoubleSpinBox *makeDSpin(QWidget *parent, double lo, double hi, double step, int decimals,
                                 double value, const QString &suffix = QString())
{
    auto *s = new QDoubleSpinBox(parent);
    s->setRange(lo, hi);
    s->setSingleStep(step);
    s->setDecimals(decimals);
    if (!suffix.isEmpty())
        s->setSuffix(suffix);
    s->setValue(value);
    s->setMinimumWidth(kSpinMinWidthPx);
    return s;
}

/**
 * @param[in] parent Optional owner, caller manages parentless result.
 * @param[in] lo Requested integer lower range.
 * @param[in] hi Requested integer upper range, Qt normalizes.
 * @param[in] value Initial value, Qt clamps to resulting range.
 * @return New integer spin minimum 110 logical pixels wide, no source/model binding, undo or
 *   notifications beyond widget initialization.
 */
inline QSpinBox *makeSpin(QWidget *parent, int lo, int hi, int value)
{
    auto *s = new QSpinBox(parent);
    s->setRange(lo, hi);
    s->setValue(value);
    s->setMinimumWidth(kSpinMinWidthPx);
    return s;
}

/**
 * @brief Show @p value in a spin box without echoing it back as an edit. A value the box already
 * shows after its own clamping and rounding is skipped, so text being typed survives model
 * notifications (animation ticks invalidate every row each frame).
 */
inline void followValue(QDoubleSpinBox *spin, double value)
{
    value = std::clamp(value, spin->minimum(), spin->maximum());
    if (spin->value() == spin->valueFromText(spin->textFromValue(value)))
        return;
    const QSignalBlocker block(spin);
    spin->setValue(value);
}
/** @brief Integer overload of followValue(). */
inline void followValue(QSpinBox *spin, int value)
{
    value = std::clamp(value, spin->minimum(), spin->maximum());
    if (spin->value() == value)
        return;
    const QSignalBlocker block(spin);
    spin->setValue(value);
}
/** @brief Check or uncheck @p box without emitting toggled. */
inline void followCheck(QAbstractButton *box, bool on)
{
    if (box->isChecked() == on)
        return;
    const QSignalBlocker block(box);
    box->setChecked(on);
}

/**
 * @brief Bind a check box to a boolean property of a style: hydrate it, write the user's edits
 * while the style lives, and follow the style with the box's signals blocked. Widgets that depend
 * on the value read the style, not this box.
 * @param get Callable `(S *) -> bool`. @param set Callable `(S *, bool)`.
 * @return @p box.
 */
template <class S, class Get, class Set>
QCheckBox *bindCheck(QCheckBox *box, S *style, Get get, Set set)
{
    QPointer<S> p = style;
    box->setChecked(std::invoke(get, style));
    QObject::connect(box, &QCheckBox::toggled, box, [p, set](bool on) {
        if (p)
            std::invoke(set, p.data(), on);
    });
    QObject::connect(style, &OpenSWMM::Render::SublayerStyle::styleChanged, box, [box, p, get] {
        if (p)
            followCheck(box, std::invoke(get, p.data()));
    });
    return box;
}
/**
 * @brief Bind a spin box to a numeric style property, shown multiplied by @p scale.
 * @return @p spin.
 */
template <class S, class Get, class Set>
QDoubleSpinBox *bindDouble(QDoubleSpinBox *spin, S *style, Get get, Set set, double scale = 1.0)
{
    QPointer<S> p = style;
    spin->setValue(scale * std::invoke(get, style));
    QObject::connect(spin, qOverload<double>(&QDoubleSpinBox::valueChanged), spin,
                     [p, set, scale](double v) {
                         if (p)
                             std::invoke(set, p.data(), v / scale);
                     });
    QObject::connect(style, &OpenSWMM::Render::SublayerStyle::styleChanged, spin,
                     [spin, p, get, scale] {
                         if (p)
                             followValue(spin, scale * std::invoke(get, p.data()));
                     });
    return spin;
}
/** @brief Bind an integer spin box to an integer style property. @return @p spin. */
template <class S, class Get, class Set>
QSpinBox *bindInt(QSpinBox *spin, S *style, Get get, Set set)
{
    QPointer<S> p = style;
    spin->setValue(std::invoke(get, style));
    QObject::connect(spin, qOverload<int>(&QSpinBox::valueChanged), spin, [p, set](int v) {
        if (p)
            std::invoke(set, p.data(), v);
    });
    QObject::connect(style, &OpenSWMM::Render::SublayerStyle::styleChanged, spin, [spin, p, get] {
        if (p)
            followValue(spin, std::invoke(get, p.data()));
    });
    return spin;
}
/** @brief Bind an alpha-capable color button to a color style property. @return @p button. */
template <class S, class Get, class Set>
ColorButton *bindColor(ColorButton *button, S *style, Get get, Set set)
{
    QPointer<S> p = style;
    button->setShowAlpha(true);
    button->setColor(std::invoke(get, style));
    QObject::connect(button, &ColorButton::colorChanged, button, [p, set](const QColor &c) {
        if (p)
            std::invoke(set, p.data(), c);
    });
    QObject::connect(style, &OpenSWMM::Render::SublayerStyle::styleChanged, button,
                     [button, p, get] {
                         if (!p)
                             return;
                         const QColor color = std::invoke(get, p.data());
                         if (button->color() != color) {
                             const QSignalBlocker block(button);
                             button->setColor(color);
                         }
                     });
    return button;
}
/** @brief Bind a stroke-style combo to a pen-style property. @return @p dash. */
template <class S, class Get, class Set>
DashStyleCombo *bindDash(DashStyleCombo *dash, S *style, Get get, Set set)
{
    QPointer<S> p = style;
    dash->setPenStyle(std::invoke(get, style));
    QObject::connect(dash, &DashStyleCombo::penStyleChanged, dash, [p, set](Qt::PenStyle s) {
        if (p)
            std::invoke(set, p.data(), s);
    });
    QObject::connect(style, &OpenSWMM::Render::SublayerStyle::styleChanged, dash, [dash, p, get] {
        if (!p)
            return;
        const Qt::PenStyle s = std::invoke(get, p.data());
        if (dash->penStyle() != s) {
            const QSignalBlocker block(dash);
            dash->setPenStyle(s);
        }
    });
    return dash;
}
/**
 * @brief PF9: bind a dash pattern field to a custom dash list property. The field shows the
 * lengths with spaces between ("4 2 1 2": dash and gap lengths in line widths, 1 to 4 pairs;
 * commas are taken too). When editing finishes a pattern reaches the style and an empty field
 * clears it; anything else is refused: the field shows the style's list again and its tool tip
 * says why. The field follows the style unless it holds an edit not yet finished.
 * @param get Callable `(S *) -> QList<qreal>`. @param set Callable `(S *, QList<qreal>)`.
 * @return @p edit.
 */
template <class S, class Get, class Set>
QLineEdit *bindDashList(QLineEdit *edit, S *style, Get get, Set set)
{
    using OpenSWMM::Render::formatDashPattern;
    const QString hint =
        QObject::tr("Dash and gap lengths in line widths, alternating; 1 to 4 pairs");
    QPointer<S> p = style;
    edit->setPlaceholderText(QStringLiteral("4 2 1 2"));
    edit->setToolTip(hint);
    edit->setText(formatDashPattern(std::invoke(get, style)));
    QObject::connect(edit, &QLineEdit::editingFinished, edit, [edit, p, get, set, hint] {
        if (!p)
            return;
        const QString text = edit->text();
        const std::optional<QVector<qreal>> pattern =
            text.trimmed().isEmpty() ? std::optional<QVector<qreal>>(QVector<qreal>())
                                     : OpenSWMM::Render::parseDashPattern(text);
        if (pattern) {
            edit->setToolTip(hint);
            std::invoke(set, p.data(), *pattern);
        } else {
            edit->setToolTip(QObject::tr("\"%1\" refused. %2").arg(text, hint));
        }
        edit->setText(formatDashPattern(std::invoke(get, p.data())));
    });
    QObject::connect(style, &OpenSWMM::Render::SublayerStyle::styleChanged, edit, [edit, p, get] {
        if (!p || edit->isModified())
            return;
        const QString text = formatDashPattern(std::invoke(get, p.data()));
        if (edit->text() != text)
            edit->setText(text);
    });
    return edit;
}
/**
 * @brief Bind a combo whose item data are the property's values (enumerators as int).
 * @return @p combo.
 */
template <class S, class Get, class Set>
QComboBox *bindCombo(QComboBox *combo, S *style, Get get, Set set)
{
    using V = std::decay_t<std::invoke_result_t<Get, S *>>;
    QPointer<S> p = style;
    const auto show = [combo](V v) {
        const int index = combo->findData(int(v));
        if (index >= 0 && combo->currentIndex() != index) {
            const QSignalBlocker block(combo);
            combo->setCurrentIndex(index);
        }
    };
    show(std::invoke(get, style));
    QObject::connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), combo,
                     [p, set, combo](int i) {
                         if (p && i >= 0)
                             std::invoke(set, p.data(), static_cast<V>(combo->itemData(i).toInt()));
                     });
    QObject::connect(style, &OpenSWMM::Render::SublayerStyle::styleChanged, combo, [p, get, show] {
        if (p)
            show(std::invoke(get, p.data()));
    });
    return combo;
}
/** @brief Bind a check box to a sublayer's visibility, following it. @return @p box. */
inline QCheckBox *bindVisible(QCheckBox *box, OpenSWMM::Render::ISublayer *sub)
{
    QPointer<OpenSWMM::Render::ISublayer> p = sub;
    box->setChecked(sub->isVisible());
    QObject::connect(box, &QCheckBox::toggled, box, [p](bool on) {
        if (p)
            p->setVisible(on);
    });
    QObject::connect(sub, &OpenSWMM::Render::ISublayer::invalidated, box, [box, p] {
        if (p)
            followCheck(box, p->isVisible());
    });
    return box;
}
/**
 * @brief Bind a spin box to a sublayer's opacity, shown multiplied by @p scale; follows it.
 * @return @p spin.
 */
inline QDoubleSpinBox *bindOpacity(QDoubleSpinBox *spin, OpenSWMM::Render::ISublayer *sub,
                                   double scale)
{
    QPointer<OpenSWMM::Render::ISublayer> p = sub;
    spin->setValue(scale * sub->opacity());
    QObject::connect(spin, qOverload<double>(&QDoubleSpinBox::valueChanged), spin,
                     [p, scale](double v) {
                         if (p)
                             p->setOpacity(v / scale);
                     });
    QObject::connect(sub, &OpenSWMM::Render::ISublayer::invalidated, spin, [spin, p, scale] {
        if (p)
            followValue(spin, scale * p->opacity());
    });
    return spin;
}
/**
 * @brief Opacity of a pass or built-in sublayer and, with a caption, its visibility; both follow
 * the sublayer.
 * @param showLabel Show box caption, or empty for the opacity alone.
 * @return New parent-owned header.
 */
inline QWidget *passHeader(QWidget *parent, OpenSWMM::Render::ISublayer *sub,
                           const QString &showLabel)
{
    auto *row = new QWidget(parent);
    auto *form = new QFormLayout(row);
    form->setContentsMargins(0, 0, 0, 0);
    if (!showLabel.isEmpty()) {
        auto *show = new QCheckBox(showLabel, row);
        form->addRow(QString(), show);
        if (sub)
            bindVisible(show, sub);
    }
    auto *opacity = makeDSpin(row, 0.0, 1.0, 0.05, 2, sub ? double(sub->opacity()) : 1.0);
    form->addRow(QObject::tr("Opacity:"), opacity);
    if (sub)
        bindOpacity(opacity, sub, 1.0);
    return row;
}
/**
 * @brief Move @p page into a new frameless resizable scroll area, so a short dialog scrolls
 * instead of compressing the editors below their minimum sizes.
 * @return New @p owner-owned scroll area.
 */
inline QScrollArea *wrapScroll(QWidget *page, QWidget *owner)
{
    auto *scroll = new QScrollArea(owner);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(page);
    return scroll;
}
/**
 * @brief Add a scrolling display tab whose first control is the display's Show box.
 * The box writes the display toggle and, when turned on, also shows the row, so a display turned
 * on is never silently invisible. It follows the style, and the tab carries a check icon while the
 * toggle is on (on, not drawn: a hidden row draws nothing).
 * @param page Tab content with a box layout; the Show box goes to its top.
 * @param pageName Object name of the tab page (routing, tab restore).
 * @param get Callable `(S *) -> bool`. @param set Callable `(S *, bool)`.
 * @return The Show box.
 */
template <class S, class Get, class Set>
QCheckBox *addDisplayTab(QTabWidget *tabs, QWidget *page, const char *pageName,
                         const QString &caption, const QString &showLabel, const char *showName,
                         S *style, Get get, Set set, OpenSWMM::Render::ISublayer *row)
{
    auto *box = new QCheckBox(showLabel, page);
    box->setObjectName(QLatin1String(showName));
    box->setAccessibleName(showLabel);
    if (auto *layout = qobject_cast<QBoxLayout *>(page->layout()))
        layout->insertWidget(0, box);
    auto *scroll = wrapScroll(page, tabs);
    scroll->setObjectName(QLatin1String(pageName));
    tabs->addTab(scroll, caption);
    QPointer<S> p = style;
    QPointer<OpenSWMM::Render::ISublayer> r = row;
    box->setChecked(std::invoke(get, style));
    QObject::connect(box, &QCheckBox::toggled, box, [p, r, set](bool on) {
        if (!p)
            return;
        std::invoke(set, p.data(), on);
        if (on && r)
            r->setVisible(true);
    });
    const auto sync = [tabs, scroll, box, p, get] {
        if (!p)
            return;
        const bool on = std::invoke(get, p.data());
        followCheck(box, on);
        const int index = tabs->indexOf(scroll);
        if (index >= 0 && tabs->tabIcon(index).isNull() == on)
            tabs->setTabIcon(
                index, on ? tabs->style()->standardIcon(QStyle::SP_DialogApplyButton, nullptr, tabs)
                          : QIcon());
    };
    QObject::connect(style, &OpenSWMM::Render::SublayerStyle::styleChanged, box, sync);
    sync();
    return box;
}

/**
 * @brief Add the level controls of an isoline style: mode, then interval and base
 * (enabled in fixed interval mode). The level count and method sit on the row's classification
 * editor. All follow the style.
 */
inline void addIsolineLevelRows(QFormLayout *form, QWidget *owner,
                                OpenSWMM::Render::IsolineStyle *st)
{
    using OpenSWMM::Render::IsolineStyle;
    using LM = IsolineStyle::LevelMode;
    auto *mode = new QComboBox(owner);
    mode->addItem(QObject::tr("Level count"), int(LM::Count));
    mode->addItem(QObject::tr("Fixed interval + base"), int(LM::FixedInterval));
    mode->setMinimumWidth(kComboMinWidthPx);
    mode->setAccessibleName(QObject::tr("Contour levels"));
    bindCombo(mode, st, &IsolineStyle::levelMode, &IsolineStyle::setLevelMode);
    form->addRow(QObject::tr("M&ode:"), mode);
    auto *interval =
        bindDouble(makeDSpin(owner, 1e-6, 1e12, 0.1, 6, st->levelInterval(), QString()), st,
                   &IsolineStyle::levelInterval, &IsolineStyle::setLevelInterval);
    interval->setAccessibleName(QObject::tr("Contour interval"));
    form->addRow(QObject::tr("Interval (native units):"), interval);
    auto *base = bindDouble(makeDSpin(owner, -1e12, 1e12, 0.1, 6, st->baseLevel(), QString()), st,
                            &IsolineStyle::baseLevel, &IsolineStyle::setBaseLevel);
    base->setAccessibleName(QObject::tr("Contour base level"));
    base->setToolTip(QObject::tr("Contours fall at base + k × interval"));
    form->addRow(QObject::tr("Base level (native units):"), base);
    const auto apply = [st, interval, base] {
        const bool fixed = st->levelMode() == LM::FixedInterval;
        interval->setEnabled(fixed);
        base->setEnabled(fixed);
    };
    apply();
    QObject::connect(st, &OpenSWMM::Render::SublayerStyle::styleChanged, mode, apply);
}
/** @brief Add the stroke controls of an isoline style: color, width, dash and index contours. */
inline void addIsolineLineRows(QFormLayout *form, QWidget *owner,
                               OpenSWMM::Render::IsolineStyle *st)
{
    using OpenSWMM::Render::IsolineStyle;
    auto *color =
        bindColor(new ColorButton(owner), st, &IsolineStyle::color, &IsolineStyle::setColor);
    color->setAccessibleName(QObject::tr("Contour and label color"));
    form->addRow(QObject::tr("Line and label color (shared):"), color);
    auto *width =
        bindDouble(makeDSpin(owner, 0.1, 20.0, 0.25, 2, st->lineWidthPx(), QObject::tr(" px")), st,
                   &IsolineStyle::lineWidthPx, &IsolineStyle::setLineWidthPx);
    width->setAccessibleName(QObject::tr("Line width"));
    form->addRow(QObject::tr("&Width:"), width);
    auto *dash = bindDash(new DashStyleCombo(owner), st, &IsolineStyle::dashPattern,
                          &IsolineStyle::setDashPattern);
    dash->setMinimumWidth(kComboMinWidthPx);
    dash->setAccessibleName(QObject::tr("Contour stroke style"));
    form->addRow(QObject::tr("St&roke style:"), dash);
    auto *every = bindInt(makeSpin(owner, 0, 256, st->indexEvery()), st, &IsolineStyle::indexEvery,
                          &IsolineStyle::setIndexEvery);
    every->setSpecialValueText(QObject::tr("Off"));
    every->setToolTip(QObject::tr("Emphasize every Nth contour (topographic "
                                  "index contours); 0 disables"));
    form->addRow(QObject::tr("I&ndex contour every:"), every);
    auto *indexWidth =
        bindDouble(makeDSpin(owner, 0.1, 20.0, 0.25, 2, st->indexWidthPx(), QObject::tr(" px")), st,
                   &IsolineStyle::indexWidthPx, &IsolineStyle::setIndexWidthPx);
    form->addRow(QObject::tr("Inde&x width:"), indexWidth);
    const auto apply = [st, indexWidth] { indexWidth->setEnabled(st->indexEvery() >= 1); };
    apply();
    QObject::connect(st, &OpenSWMM::Render::SublayerStyle::styleChanged, indexWidth, apply);
}
/**
 * @brief Add the label controls of an isoline style: the toggle (with a caption), the shared
 * color (with a caption), decimals, font size and halo.
 */
inline void addIsolineLabelRows(QFormLayout *form, QWidget *owner,
                                OpenSWMM::Render::IsolineStyle *st, const QString &toggle,
                                const QString &colorCaption)
{
    using OpenSWMM::Render::IsolineStyle;
    if (!toggle.isEmpty()) {
        auto *labels = bindCheck(new QCheckBox(toggle, owner), st, &IsolineStyle::labels,
                                 &IsolineStyle::setLabels);
        labels->setAccessibleName(toggle);
        form->addRow(QString(), labels);
    }
    if (!colorCaption.isEmpty()) {
        auto *color =
            bindColor(new ColorButton(owner), st, &IsolineStyle::color, &IsolineStyle::setColor);
        color->setAccessibleName(QObject::tr("Contour and label color"));
        form->addRow(colorCaption, color);
    }
    auto *decimals = bindInt(makeSpin(owner, 0, 9, st->labelDecimals()), st,
                             &IsolineStyle::labelDecimals, &IsolineStyle::setLabelDecimals);
    decimals->setAccessibleName(QObject::tr("Label decimal places"));
    form->addRow(QObject::tr("Decimals:"), decimals);
    auto *font =
        bindDouble(makeDSpin(owner, 4.0, 72.0, 0.5, 1, st->labelFontPt(), QObject::tr(" pt")), st,
                   &IsolineStyle::labelFontPt, &IsolineStyle::setLabelFontPt);
    font->setAccessibleName(QObject::tr("Label font size"));
    form->addRow(QObject::tr("Font si&ze:"), font);
    auto *halo = bindCheck(new QCheckBox(QObject::tr("Label halo"), owner), st,
                           &IsolineStyle::labelHalo, &IsolineStyle::setLabelHalo);
    form->addRow(QString(), halo);
}

} // namespace openswmmvis::ui

#endif // OPENSWMMVIS_UI_DIALOGS_SUBLAYERTABHELPERS_H
