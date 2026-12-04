/**
 * @file      playbackstrip.cpp
 * @brief     The results playback strip under the map (replaces the Animation ribbon tab).
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/widgets/playbackstrip.h"

#include "ui/theme/iconfactory.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

#include <QAction>
#include <QCheckBox>
#include <QEvent>
#include <QFocusEvent>
#include <QHelpEvent>
#include <QLabel>
#include <QPainter>
#include <QSettings>
#include <QToolButton>
#include <QToolTip>

namespace openswmmvis::ui
{

namespace
{

const char kSettingsGroup[] = "SWMMVis::Playback";

QColor mix(const QColor &a, const QColor &b, qreal t)
{
    return QColor::fromRgbF(float(a.redF() * (1 - t) + b.redF() * t),
                            float(a.greenF() * (1 - t) + b.greenF() * t),
                            float(a.blueF() * (1 - t) + b.blueF() * t));
}

/*! \brief What one strip button looks like right now. */
struct Look {
    bool hovered = false;
    bool down = false;
    bool checked = false;
    bool enabled = true;
    bool primary = false;
    bool focusRing = false;
};

/*! \brief Paint a 28 px strip button: muted glyph, hover well, tinted while on, focus ring. */
void paintButton(QWidget *w, const QIcon &icon, const Look &look)
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    QPainter p(w);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF box = QRectF(w->rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QColor fill = Qt::transparent;
    if (look.checked)
        fill = mix(c.surfaceRaised, c.accent, 0.18);
    else if (look.down)
        fill = mix(c.surfaceSunken, c.text, 0.08);
    else if (look.hovered && look.enabled)
        fill = c.surfaceSunken;
    p.setPen(Qt::NoPen);
    p.setBrush(fill);
    p.drawRoundedRect(box, 6, 6);

    QColor glyph = look.checked ? c.accent : (look.hovered || look.primary) ? c.text : c.hintText;
    if (!look.enabled)
        glyph.setAlphaF(0.4f);
    const QSize size(PlaybackStrip::kIconSize, PlaybackStrip::kIconSize);
    const QPixmap pixmap = IconFactory::tinted(icon, size, w->devicePixelRatioF(), glyph);
    p.drawPixmap(QPointF((w->width() - size.width()) / 2.0, (w->height() - size.height()) / 2.0),
                 pixmap);

    if (look.focusRing) {
        p.setPen(QPen(c.focusRing, 2.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(box.adjusted(1, 1, -1, -1), 5, 5);
    }
}

bool isKeyboardReason(Qt::FocusReason reason)
{
    return reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason ||
           reason == Qt::ShortcutFocusReason;
}

/*! \brief An action's button on the strip. */
class StripButton final : public QToolButton
{
public:
    StripButton(QAction *action, bool primary, const QIcon &checkedIcon, const QString &checkedText,
                QWidget *parent)
        : QToolButton(parent), mPrimary(primary), mCheckedIcon(checkedIcon),
          mCheckedText(checkedText)
    {
        setDefaultAction(action);
        setAutoRaise(true);
        setToolButtonStyle(Qt::ToolButtonIconOnly);
        setFixedSize(PlaybackStrip::kButtonSize, PlaybackStrip::kButtonSize);
        setIconSize(QSize(PlaybackStrip::kIconSize, PlaybackStrip::kIconSize));
        setFocusPolicy(Qt::TabFocus);
        if (!mCheckedText.isEmpty()) {
            // Read aloud as what a press does now: "Pause" while frames advance.
            connect(action, &QAction::changed, this, [this]() { syncName(); });
            syncName();
        }
    }

    /*! A transport button: @p press decides what a click does; setAlternate() picks the face. */
    void setPress(std::function<void()> press) { mPress = std::move(press); }
    void setAlternate(bool alternate)
    {
        if (alternate == mAlternate)
            return;
        mAlternate = alternate;
        syncName();
        update();
    }

protected:
    /*! Whether to show the swapped face: the controller's word for a transport button, else the
     *  action's checked state. */
    bool alternate() const { return mPress ? mAlternate : isChecked(); }

    void nextCheckState() override
    {
        if (mPress)
            mPress();
        else
            QToolButton::nextCheckState();
    }

    void paintEvent(QPaintEvent *) override
    {
        Look look;
        look.hovered = underMouse();
        look.down = isDown();
        // A swapped face (Play/Pause) is a command, not a toggle: no tint while checked.
        look.checked = isChecked() && mCheckedIcon.isNull();
        look.enabled = isEnabled();
        look.primary = mPrimary;
        look.focusRing = hasFocus() && mKeyboardFocus;
        paintButton(this, alternate() && !mCheckedIcon.isNull() ? mCheckedIcon : icon(), look);
    }

    bool event(QEvent *event) override
    {
        if (event->type() == QEvent::ToolTip && alternate() && !mCheckedText.isEmpty()) {
            QToolTip::showText(static_cast<QHelpEvent *>(event)->globalPos(), mCheckedText, this);
            return true;
        }
        return QToolButton::event(event);
    }

    void focusInEvent(QFocusEvent *event) override
    {
        mKeyboardFocus = isKeyboardReason(event->reason());
        QToolButton::focusInEvent(event);
    }

private:
    void syncName()
    {
        if (QAction *action = defaultAction())
            setAccessibleName(alternate() ? mCheckedText : action->text().remove('&'));
    }

    bool mPrimary = false;
    QIcon mCheckedIcon;
    QString mCheckedText;
    bool mKeyboardFocus = false;
    std::function<void()> mPress;
    bool mAlternate = false;
};

/*! \brief A checkbox drawn as an icon toggle: same role, name and state for assistive tech. */
class StripToggle final : public QCheckBox
{
public:
    StripToggle(const QString &text, const QIcon &icon, QWidget *parent)
        : QCheckBox(text, parent), mGlyph(icon)
    {
        setFixedSize(PlaybackStrip::kButtonSize, PlaybackStrip::kButtonSize);
        setFocusPolicy(Qt::TabFocus);
        setAttribute(Qt::WA_Hover, true);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        Look look;
        look.hovered = underMouse();
        look.down = isDown();
        look.checked = isChecked();
        look.enabled = isEnabled();
        look.focusRing = hasFocus() && mKeyboardFocus;
        paintButton(this, mGlyph, look);
    }

    bool hitButton(const QPoint &pos) const override { return rect().contains(pos); }

    void focusInEvent(QFocusEvent *event) override
    {
        mKeyboardFocus = isKeyboardReason(event->reason());
        QCheckBox::focusInEvent(event);
    }

private:
    QIcon mGlyph;
    bool mKeyboardFocus = false;
};

/*! \brief A muted caption ("Window", "Speed"), with an optional glyph before it. */
class Caption final : public QLabel
{
public:
    Caption(const QString &text, const QIcon &icon, QWidget *parent)
        : QLabel(text, parent), mGlyph(icon)
    {
        QFont f = font();
        f.setPixelSize(12);
        setFont(f);
        if (!mGlyph.isNull())
            setIndent(kGlyph + kGap);
        setContentsMargins(6, 0, 2, 0);
        const auto recolor = [this]() {
            QPalette pal = palette();
            pal.setColor(QPalette::WindowText, ThemeManager::instance()->colors().hintText);
            setPalette(pal);
        };
        connect(ThemeManager::instance(), &ThemeManager::themeChanged, this, recolor);
        recolor();
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        const ThemeColors &c = ThemeManager::instance()->colors();
        if (!mGlyph.isNull()) {
            QPainter p(this);
            const QPixmap pixmap =
                IconFactory::tinted(mGlyph, QSize(kGlyph, kGlyph), devicePixelRatioF(), c.hintText);
            p.drawPixmap(QPointF(contentsMargins().left(), (height() - kGlyph) / 2.0), pixmap);
        }
        QLabel::paintEvent(event);
    }

private:
    static constexpr int kGlyph = 16;
    static constexpr int kGap = 4;
    QIcon mGlyph;
};

} // namespace

PlaybackStrip::PlaybackStrip(QWidget *parent) : QToolBar(tr("Playback"), parent)
{
    // Lives in the main window's central widget, not a toolbar area: a plain row of controls.
    setObjectName(QStringLiteral("playbackStrip"));
    setAccessibleName(tr("Playback"));
    setMovable(false);
    setFloatable(false);
    setIconSize(QSize(kIconSize, kIconSize));
    setFixedHeight(kHeight);

    QSettings settings;
    mWanted = settings.value(QStringLiteral("%1/Visible").arg(QLatin1String(kSettingsGroup)), true)
                  .toBool();

    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this,
            &PlaybackStrip::applyTheme);
    applyTheme();
    refresh();
}

QToolButton *PlaybackStrip::addButton(QAction *action, bool primary, const QIcon &checkedIcon,
                                      const QString &checkedText)
{
    auto *button = new StripButton(action, primary, checkedIcon, checkedText, this);
    addWidget(button);
    return button;
}

QToolButton *PlaybackStrip::addTransportButton(QAction *play, const QIcon &pauseIcon,
                                               const QString &pauseText,
                                               std::function<void()> press)
{
    auto *button = new StripButton(play, /*primary*/ true, pauseIcon, pauseText, this);
    button->setPress(std::move(press));
    addWidget(button);
    mTransport = button;
    return button;
}

void PlaybackStrip::setAdvancing(bool advancing)
{
    if (mTransport)
        static_cast<StripButton *>(mTransport.data())->setAlternate(advancing);
}

QCheckBox *PlaybackStrip::addToggle(const QString &objectName, const QString &text,
                                    const QIcon &icon)
{
    auto *toggle = new StripToggle(text, icon, this);
    toggle->setObjectName(objectName);
    addWidget(toggle);
    return toggle;
}

QLabel *PlaybackStrip::addCaption(const QString &text, const QIcon &icon)
{
    auto *caption = new Caption(text, icon, this);
    addWidget(caption);
    return caption;
}

void PlaybackStrip::setResultsAvailable(bool available)
{
    if (available == mResultsAvailable)
        return;
    mResultsAvailable = available;
    refresh();
}

void PlaybackStrip::setWanted(bool wanted)
{
    if (wanted == mWanted)
        return;
    mWanted = wanted;
    QSettings settings;
    settings.setValue(QStringLiteral("%1/Visible").arg(QLatin1String(kSettingsGroup)), wanted);
    refresh();
    emit wantedChanged(wanted);
}

void PlaybackStrip::refresh()
{
    setVisible(mResultsAvailable && mWanted);
}

void PlaybackStrip::applyTheme()
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    setStyleSheet(QStringLiteral("QToolBar#playbackStrip { background: %1; border: none;"
                                 " border-top: 1px solid %2; padding: 0px 10px; spacing: 6px; }"
                                 "QToolBar#playbackStrip::separator { background: %2; width: 1px;"
                                 " margin: 12px 4px; }")
                      .arg(c.surfaceWindow.name(), c.border.name()));
    update();
}

} // namespace openswmmvis::ui
