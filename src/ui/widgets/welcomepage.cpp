/**
 * @file      welcomepage.cpp
 * @brief     The Welcome tab's page (interface modernization V6, design spec section 5).
 *
 * Every control on the page is one painted button class (`Tile`), in six kinds: the filled and
 * outlined action cards, recent-file rows, Learn links, the quiet Clear button and the example
 * category headers; example cards are outlined cards with a wrapping description. Colors come
 * from `ThemeManager::colors()` at paint time and glyphs from `IconFactory`, so a scheme switch
 * repaints the page with no reconnect.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/widgets/welcomepage.h"

#include "ui/theme/iconfactory.h"
#include "ui/theme/themehelpers.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

#include <QAbstractButton>
#include <QBoxLayout>
#include <QCheckBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QGridLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QMap>
#include <QPainter>
#include <QPainterPath>
#include <QScrollArea>
#include <QTextLayout>
#include <QtMath>

#include <cmath>

namespace openswmmvis::ui
{

namespace
{

namespace ex = openswmmvis::project::examples;

constexpr int kColumnMaxWidth = 1240; ///< content column, design spec section 5
constexpr int kLeftMinWidth = 380;    ///< the columns stack below 380 + 40 + 520
constexpr int kRightMinWidth = 520;
constexpr int kColumnGap = 40;
constexpr qreal kDisabledOpacity = 0.42; ///< design spec section 1

const ThemeColors &tokens()
{
    return ThemeManager::instance()->colors();
}

/** @brief @p base scaled by @p factor (the mock's sizes over its 12.5 px body) at @p weight. */
QFont scaledFont(const QFont &base, qreal factor, int weight)
{
    QFont font(base);
    if (font.pointSizeF() > 0)
        font.setPointSizeF(font.pointSizeF() * factor);
    else
        font.setPixelSize(qRound(font.pixelSize() * factor));
    font.setWeight(QFont::Weight(weight));
    return font;
}

/** @brief A heading label: h1 is x1.92 bold, h2 x1.2 semibold. */
QLabel *heading(const QString &text, bool primary, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setFont(primary ? scaledFont(label->font(), 1.92, QFont::Bold)
                           : scaledFont(label->font(), 1.2, QFont::DemiBold));
    return label;
}

/** @brief The folder shown under a recent file's name: the home folder reads "~" off Windows. */
QString displayFolder(const QString &folder)
{
#ifndef Q_OS_WIN
    const QString home = QDir::homePath();
    if (folder == home || folder.startsWith(home + QLatin1Char('/')))
        return QLatin1Char('~') + folder.mid(home.size());
#endif
    return QDir::toNativeSeparators(folder);
}

/** @brief When a recent file last changed: "Today, 10:42", "Yesterday", "Dec 2" or "Dec 2, 2025";
 *  empty when the file is missing. */
QString displayDate(const QFileInfo &file)
{
    if (!file.exists())
        return {};
    const QDateTime when = file.lastModified();
    const QDate today = QDate::currentDate();
    const QLocale locale;
    if (when.date() == today)
        return WelcomePage::tr("Today, %1").arg(locale.toString(when.time(), QLocale::ShortFormat));
    if (when.date() == today.addDays(-1))
        return WelcomePage::tr("Yesterday");
    return locale.toString(when.date(), when.date().year() == today.year()
                                            ? QStringLiteral("MMM d")
                                            : QStringLiteral("MMM d, yyyy"));
}

/**
 * @brief Lay @p text out wrapped to @p width with lines @p pitch apart (QPainter::drawText has no
 *  line height; the mock sets 17 px lines on 12.5 px example descriptions).
 * @param painter Draws the text at @p origin with its current pen when given; null only measures.
 * @return The height of the laid-out text.
 */
qreal wrappedText(const QString &text, const QFont &font, qreal width, qreal pitch,
                  QPainter *painter = nullptr, const QPointF &origin = {})
{
    if (text.isEmpty())
        return 0;
    QTextLayout layout(text, font);
    QTextOption option;
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    layout.setTextOption(option);
    const qreal lead = (pitch - QFontMetricsF(font).height()) / 2;
    qreal y = 0;
    layout.beginLayout();
    for (QTextLine line = layout.createLine(); line.isValid(); line = layout.createLine()) {
        line.setLineWidth(width);
        line.setPosition(QPointF(0, y + lead));
        y += pitch;
    }
    layout.endLayout();
    if (painter)
        layout.draw(painter, origin);
    return y;
}

/**
 * @brief The painted button the page is built from.
 *
 * Primary and Card are the Start Modeling cards (24 px glyph, title, wrapping subtitle); Example
 * is an example card (18 px folder glyph and name over a wrapping description); Row is a 44 px
 * recent-file row (name over folder, date on the right); Link is a 32 px Learn link; Quiet is a
 * 28 px text button; Group is a checkable category header (chevron, title, count). Enter and
 * Return activate a focused tile, as Space does for any button.
 */
class Tile : public QAbstractButton
{
public:
    enum class Kind { Primary, Card, Example, Row, Link, Quiet, Group };

    Tile(Kind kind, const QString &text, const QString &iconAlias, QWidget *parent)
        : QAbstractButton(parent), mKind(kind), mIconAlias(iconAlias)
    {
        setText(text);
        setFocusPolicy(Qt::StrongFocus);
        setAttribute(Qt::WA_Hover);
        setCursor(Qt::PointingHandCursor);
        QSizePolicy policy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        if (kind == Kind::Primary || kind == Kind::Card || kind == Kind::Example)
            policy = QSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        else if (kind == Kind::Row)
            policy.setHorizontalPolicy(QSizePolicy::Expanding);
        policy.setHeightForWidth(wraps());
        setSizePolicy(policy);
        if (kind == Kind::Primary || kind == Kind::Card)
            setMinimumWidth(200);
        if (kind == Kind::Group)
            setCheckable(true);
    }

    /** @brief The second line: a card's subtitle, a row's folder, an example's description. */
    void setSubtitle(const QString &subtitle)
    {
        mSubtitle = subtitle;
        updateGeometry();
        update();
    }

    /** @brief The right-hand note: a row's date, a header's example count. */
    void setTrailing(const QString &trailing)
    {
        mTrailing = trailing;
        updateGeometry();
        update();
    }

    QSize sizeHint() const override
    {
        const QFontMetrics title(titleFont());
        const QFontMetrics small(subtitleFont());
        switch (mKind) {
        case Kind::Primary:
        case Kind::Card:
        case Kind::Example: {
            const int width = 2 * horizontalPadding() + 320;
            return {width, heightForWidth(width)};
        }
        case Kind::Row:
            return {16 + 18 + 10 + title.horizontalAdvance(text()) + 16 +
                        small.horizontalAdvance(mTrailing),
                    44};
        case Kind::Link:
            return {10 + 16 + 8 + title.horizontalAdvance(text()) + 10, 32};
        case Kind::Quiet:
            return {10 + 14 + 6 + title.horizontalAdvance(text()) + 10, 28};
        case Kind::Group:
            return {13 + 6 + title.horizontalAdvance(text()) + 6 +
                        small.horizontalAdvance(mTrailing) + 4,
                    28};
        }
        return {};
    }

    QSize minimumSizeHint() const override
    {
        if (mKind == Kind::Row)
            return {120, 44};
        // A wrapping tile's height follows its width; at the minimum report the preferred
        // height, so a narrow minimum does not ask for a tall tile.
        return wraps() ? QSize(mKind == Kind::Example ? 160 : 200, sizeHint().height())
                       : sizeHint();
    }

    bool hasHeightForWidth() const override { return wraps(); }

    int heightForWidth(int width) const override
    {
        if (!wraps())
            return sizeHint().height();
        const QFontMetrics title(titleFont());
        const QFontMetrics small(subtitleFont());
        if (mKind == Kind::Example) {
            const int textWidth = qMax(1, width - 2 * horizontalPadding());
            const int header = qMax(18, title.height());
            const int body = mSubtitle.isEmpty()
                                 ? 0
                                 : 6 + qCeil(wrappedText(mSubtitle, subtitleFont(), textWidth,
                                                         descriptionPitch()));
            return 12 + header + body + 12;
        }
        const int textWidth = qMax(1, width - 2 * horizontalPadding() - 24 - 12);
        const int body = title.height() + 2 + wrappedHeight(small, textWidth);
        return 14 + qMax(24, body) + 14;
    }

protected:
    void keyPressEvent(QKeyEvent *event) override
    {
        // As QPushButton does for an auto-default button.
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
            click();
            return;
        }
        QAbstractButton::keyPressEvent(event);
    }

    void paintEvent(QPaintEvent *) override
    {
        const ThemeColors &c = tokens();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        if (!isEnabled())
            p.setOpacity(kDisabledOpacity);
        const bool hot = isEnabled() && (underMouse() || isDown());
        const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        const qreal radius = mKind == Kind::Quiet                          ? 6
                             : (mKind == Kind::Row || mKind == Kind::Link) ? 8
                                                                           : 10;

        // Surface: the accent fill (accentInk when hot), an outlined raised card, or a hover fill.
        if (mKind == Kind::Primary) {
            p.setPen(Qt::NoPen);
            p.setBrush(hot ? c.accentInk : c.accent);
            p.drawRoundedRect(box, radius, radius);
        } else if (mKind == Kind::Card || mKind == Kind::Example) {
            p.setPen(QPen(c.border, 1));
            p.setBrush(hot ? c.accentSoft : c.surfaceRaised);
            p.drawRoundedRect(box, radius, radius);
        } else if (hot && (mKind == Kind::Row || mKind == Kind::Quiet)) {
            p.setPen(Qt::NoPen);
            p.setBrush(c.accentSoft);
            p.drawRoundedRect(box, radius, radius);
        }

        switch (mKind) {
        case Kind::Primary:
        case Kind::Card:
            paintActionCard(p, c);
            break;
        case Kind::Example:
            paintExample(p, c);
            break;
        case Kind::Row:
            paintRow(p, c);
            break;
        case Kind::Link:
        case Kind::Quiet:
            paintInline(p, c, hot);
            break;
        case Kind::Group:
            paintGroup(p, c);
            break;
        }

        // Keyboard focus: 2 px focusRing outline, 3 px in high contrast (design spec section 1).
        if (hasFocus() && window()->testAttribute(Qt::WA_KeyboardFocusChange)) {
            const qreal width = ThemeManager::instance()->highContrast() ? 3 : 2;
            p.setOpacity(1);
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(c.focusRing, width));
            const qreal inset = width / 2;
            p.drawRoundedRect(QRectF(rect()).adjusted(inset, inset, -inset, -inset), radius,
                              radius);
        }
    }

private:
    bool wraps() const
    {
        return mKind == Kind::Primary || mKind == Kind::Card || mKind == Kind::Example;
    }

    int horizontalPadding() const { return mKind == Kind::Example ? 14 : 16; }

    /** @brief Line pitch of an example description: 17 px over the mock's 12.5 px body. */
    qreal descriptionPitch() const { return QFontInfo(subtitleFont()).pixelSize() * 17.0 / 12.5; }

    QFont titleFont() const
    {
        switch (mKind) {
        case Kind::Primary:
        case Kind::Card:
            return scaledFont(font(), 1.12, QFont::DemiBold);
        case Kind::Example:
            return scaledFont(font(), 1.08, QFont::DemiBold);
        case Kind::Row:
        case Kind::Link:
            return scaledFont(font(), 1.0, QFont::Medium);
        case Kind::Group:
            return scaledFont(font(), 1.0, QFont::DemiBold);
        case Kind::Quiet:
            break;
        }
        return font();
    }

    QFont subtitleFont() const
    {
        switch (mKind) {
        case Kind::Primary:
        case Kind::Card:
            return scaledFont(font(), 0.96, QFont::Normal);
        case Kind::Row:
            return scaledFont(font(), 0.92, QFont::Normal);
        default:
            break;
        }
        return scaledFont(font(), 1.0, QFont::Normal);
    }

    int wrappedHeight(const QFontMetrics &metrics, int width) const
    {
        if (mSubtitle.isEmpty())
            return 0;
        return metrics.boundingRect(QRect(0, 0, width, 100000), Qt::TextWordWrap, mSubtitle)
            .height();
    }

    QPixmap glyph(int size, const QColor *tint) const
    {
        const QIcon icon = IconFactory::icon(mIconAlias);
        if (tint)
            return IconFactory::tinted(icon, QSize(size, size), devicePixelRatioF(), *tint);
        return icon.pixmap(QSize(size, size), devicePixelRatioF());
    }

    /** @brief New Project (one accentText tone on the accent) or Open (two-tone glyph, hint
     *  subtitle): a 24 px glyph left of a title over a wrapping subtitle, centered vertically. */
    void paintActionCard(QPainter &p, const ThemeColors &c) const
    {
        const bool filled = mKind == Kind::Primary;
        const int pad = horizontalPadding();
        const QFontMetrics title(titleFont());
        const QFontMetrics small(subtitleFont());
        const int textLeft = pad + 24 + 12;
        const int textWidth = qMax(1, width() - textLeft - pad);
        const int textHeight = title.height() + 2 + wrappedHeight(small, textWidth);
        const int top = (height() - textHeight) / 2;

        p.drawPixmap(pad, (height() - 24) / 2, glyph(24, filled ? &c.accentText : nullptr));
        p.setPen(filled ? c.accentText : c.text);
        p.setFont(titleFont());
        p.drawText(QRect(textLeft, top, textWidth, title.height()),
                   Qt::AlignLeft | Qt::AlignVCenter,
                   title.elidedText(text(), Qt::ElideRight, textWidth));
        p.setFont(subtitleFont());
        if (filled) {
            QColor subtitle = c.accentText;
            subtitle.setAlphaF(0.85);
            p.setPen(subtitle);
        } else {
            p.setPen(c.hintText);
        }
        p.drawText(QRect(textLeft, top + title.height() + 2, textWidth, height()),
                   Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, mSubtitle);
    }

    /** @brief An example card: an 18 px two-tone folder and the name, then the description in
     *  hint text, wrapped. */
    void paintExample(QPainter &p, const ThemeColors &c) const
    {
        const int pad = horizontalPadding();
        const QFontMetrics title(titleFont());
        const int header = qMax(18, title.height());
        p.drawPixmap(pad, 12 + (header - 18) / 2, glyph(18, nullptr));
        const int nameLeft = pad + 18 + 8;
        p.setPen(c.text);
        p.setFont(titleFont());
        p.drawText(QRect(nameLeft, 12, width() - nameLeft - pad, header),
                   Qt::AlignLeft | Qt::AlignVCenter,
                   title.elidedText(text(), Qt::ElideRight, width() - nameLeft - pad));
        p.setPen(c.hintText);
        wrappedText(mSubtitle, subtitleFont(), width() - 2 * pad, descriptionPitch(), &p,
                    QPointF(pad, 12 + header + 6));
    }

    /** @brief A recent-file row: hint file glyph, name over its folder (elided), date right. */
    void paintRow(QPainter &p, const ThemeColors &c) const
    {
        const QFontMetrics title(titleFont());
        const QFontMetrics small(subtitleFont());
        p.drawPixmap(10, (height() - 18) / 2, glyph(18, &c.hintText));
        const int dateWidth = mTrailing.isEmpty() ? 0 : small.horizontalAdvance(mTrailing);
        const int textLeft = 10 + 18 + 10;
        const int textWidth = qMax(1, width() - textLeft - 10 - (dateWidth ? dateWidth + 10 : 0));
        const int top = (height() - title.height() - small.height()) / 2;
        p.setPen(c.text);
        p.setFont(titleFont());
        p.drawText(QRect(textLeft, top, textWidth, title.height()),
                   Qt::AlignLeft | Qt::AlignVCenter,
                   title.elidedText(text(), Qt::ElideMiddle, textWidth));
        p.setPen(c.hintText);
        p.setFont(subtitleFont());
        p.drawText(QRect(textLeft, top + title.height(), textWidth, small.height()),
                   Qt::AlignLeft | Qt::AlignVCenter,
                   small.elidedText(mSubtitle, Qt::ElideMiddle, textWidth));
        if (dateWidth)
            p.drawText(QRect(width() - 10 - dateWidth, 0, dateWidth, height()),
                       Qt::AlignRight | Qt::AlignVCenter, mTrailing);
    }

    /** @brief A Learn link (16 px glyph and text in the accent, accentInk when hot) or the quiet
     *  Clear button (14 px glyph and text in hint). */
    void paintInline(QPainter &p, const ThemeColors &c, bool hot) const
    {
        const bool link = mKind == Kind::Link;
        const QColor ink = link ? (hot ? c.accentInk : c.accent) : c.hintText;
        const int size = link ? 16 : 14;
        const int gap = link ? 8 : 6;
        p.drawPixmap(10, (height() - size) / 2, glyph(size, &ink));
        p.setPen(ink);
        p.setFont(titleFont());
        p.drawText(QRect(10 + size + gap, 0, width() - 10 - size - gap, height()),
                   Qt::AlignLeft | Qt::AlignVCenter, text());
    }

    /** @brief A category header: a 13 px hint chevron (down when open), the title, the count. */
    void paintGroup(QPainter &p, const ThemeColors &c) const
    {
        const QRectF chevron(0, (height() - 13) / 2.0, 13, 13);
        p.save();
        p.translate(chevron.topLeft());
        p.scale(13.0 / 24.0, 13.0 / 24.0);
        p.setPen(QPen(c.hintText, 1.5 * 24.0 / 13.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        QPainterPath path;
        if (isChecked()) {
            path.moveTo(6, 9);
            path.lineTo(12, 15);
            path.lineTo(18, 9);
        } else {
            path.moveTo(9, 6);
            path.lineTo(15, 12);
            path.lineTo(9, 18);
        }
        p.drawPath(path);
        p.restore();

        const QFontMetrics title(titleFont());
        const int left = 13 + 6;
        p.setPen(c.text);
        p.setFont(titleFont());
        p.drawText(QRect(left, 0, width() - left, height()), Qt::AlignLeft | Qt::AlignVCenter,
                   text());
        const int countLeft = left + title.horizontalAdvance(text()) + 6;
        p.setPen(c.hintText);
        p.setFont(subtitleFont());
        p.drawText(QRect(countLeft, 0, qMax(0, width() - countLeft), height()),
                   Qt::AlignLeft | Qt::AlignVCenter, mTrailing);
    }

    Kind mKind;
    QString mIconAlias;
    QString mSubtitle;
    QString mTrailing;
};

/** @brief The content column. Its two columns share the width as the mock's flex row does:
 *  bases 380 and 520 plus 2 : 3 of what is left; below both bases they stack. */
class ContentColumn : public QWidget
{
public:
    using QWidget::QWidget;
    QBoxLayout *columns = nullptr; ///< set once the page's layouts exist

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        if (!columns)
            return;
        const int available = width() - 2 * 40 - kColumnGap;
        const int extra = available - kLeftMinWidth - kRightMinWidth;
        if (extra < 0) {
            columns->setDirection(QBoxLayout::TopToBottom);
            columns->setStretch(0, 0);
            columns->setStretch(1, 0);
            return;
        }
        // With stretch factors a box layout shares the space in their proportion, so stretches
        // equal to the target widths give those widths.
        columns->setDirection(QBoxLayout::LeftToRight);
        columns->setStretch(0, kLeftMinWidth + extra * 2 / 5);
        columns->setStretch(1, kRightMinWidth + extra - extra * 2 / 5);
    }
};

/** @brief The outlined card the recent-file rows sit in (raised fill, border, radius 10). */
class OutlinedPanel : public QWidget
{
public:
    using QWidget::QWidget;

protected:
    void paintEvent(QPaintEvent *) override
    {
        const ThemeColors &c = tokens();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(c.border, 1));
        p.setBrush(c.surfaceRaised);
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
    }
};

/** @brief The application mark, drawn flat in the accent at 40 px (the shape of the
 *  application icon: a node on a line, embraced by an arc). */
class ApplicationMark : public QWidget
{
public:
    explicit ApplicationMark(QWidget *parent) : QWidget(parent) { setFixedSize(40, 40); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const QColor accent = tokens().accent;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(width() / 24.0, height() / 24.0);
        p.setPen(QPen(accent, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawLine(QPointF(3, 12), QPointF(6, 12));
        p.drawLine(QPointF(18, 12), QPointF(21, 12));
        // The arc through (13.5, 4.6) and (13.5, 19.4), radius 7.6, bulging left.
        const QPointF center(13.5 + std::sqrt(7.6 * 7.6 - 7.4 * 7.4), 12);
        const qreal start = qRadiansToDegrees(std::atan2(7.4, 13.5 - center.x()));
        QPainterPath arc;
        arc.arcMoveTo(QRectF(center - QPointF(7.6, 7.6), QSizeF(15.2, 15.2)), start);
        arc.arcTo(QRectF(center - QPointF(7.6, 7.6), QSizeF(15.2, 15.2)), start, 2 * (180 - start));
        p.setBrush(Qt::NoBrush);
        p.drawPath(arc);
        p.setPen(Qt::NoPen);
        p.setBrush(accent);
        p.drawEllipse(QPointF(13.5, 12), 3.6, 3.6);
    }
};

/** @brief Lays its widgets left to right and wraps them onto new lines (the Learn links). */
class FlowLayout : public QLayout
{
public:
    FlowLayout(QWidget *parent, int spacing) : QLayout(parent)
    {
        setContentsMargins(0, 0, 0, 0);
        setSpacing(spacing);
    }
    ~FlowLayout() override
    {
        while (QLayoutItem *item = takeAt(0))
            delete item;
    }

    void addItem(QLayoutItem *item) override { mItems.append(item); }
    int count() const override { return int(mItems.size()); }
    QLayoutItem *itemAt(int index) const override { return mItems.value(index); }
    QLayoutItem *takeAt(int index) override
    {
        return index >= 0 && index < mItems.size() ? mItems.takeAt(index) : nullptr;
    }
    Qt::Orientations expandingDirections() const override { return {}; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override { return arrange(QRect(0, 0, width, 0), false); }
    void setGeometry(const QRect &rect) override
    {
        QLayout::setGeometry(rect);
        arrange(rect, true);
    }
    QSize sizeHint() const override { return minimumSize(); }
    QSize minimumSize() const override
    {
        QSize size;
        for (const QLayoutItem *item : mItems)
            size = size.expandedTo(item->minimumSize());
        return size;
    }

private:
    int arrange(const QRect &rect, bool apply) const
    {
        int x = rect.x();
        int y = rect.y();
        int line = 0;
        for (QLayoutItem *item : mItems) {
            if (item->isEmpty())
                continue;
            const QSize hint = item->sizeHint();
            if (x > rect.x() && x + hint.width() > rect.right() + 1) {
                x = rect.x();
                y += line + spacing();
                line = 0;
            }
            if (apply)
                item->setGeometry(QRect(QPoint(x, y), hint));
            x += hint.width() + spacing();
            line = qMax(line, hint.height());
        }
        return y + line - rect.y();
    }

    QList<QLayoutItem *> mItems;
};

/** @brief Hide every widget in @p layout and delete it later (a row may be emitting the click
 *  that led here), then drop the layout items. */
void clearLayout(QLayout *layout)
{
    while (QLayoutItem *item = layout->takeAt(0)) {
        if (QWidget *widget = item->widget()) {
            widget->hide();
            widget->setObjectName(QString());
            widget->deleteLater();
        }
        delete item;
    }
}

} // namespace

WelcomePage::WelcomePage(QWidget *parent) : QWidget(parent)
{
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto *scroll = new QScrollArea(this);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    outer->addWidget(scroll);

    // The content column is at most 1240 wide and centered; the spacers take what it cannot.
    auto *content = new QWidget(scroll);
    auto *centering = new QHBoxLayout(content);
    centering->setContentsMargins(0, 0, 0, 0);
    auto *column = new ContentColumn(content);
    column->setMaximumWidth(kColumnMaxWidth);
    centering->addStretch(0);
    centering->addWidget(column, 1);
    centering->addStretch(0);
    scroll->setWidget(content);

    auto *page = new QVBoxLayout(column);
    page->setContentsMargins(40, 36, 40, 36);
    page->setSpacing(26);

    // Header: mark, heading over the subtitle, start-up check box on the right.
    auto *header = new QHBoxLayout();
    header->setSpacing(14);
    header->addWidget(new ApplicationMark(column));
    auto *titles = new QVBoxLayout();
    titles->setSpacing(2);
    QLabel *title = heading(tr("Open-Source Stormwater Management Model"), true, column);
    title->setObjectName(QStringLiteral("welcomeHeading"));
    titles->addWidget(title);
    const QString version = QCoreApplication::applicationVersion();
    auto *subtitle =
        new QLabel((version.isEmpty() ? QStringLiteral("SWMMVis")
                                      : QStringLiteral("SWMMVis %1").arg(version)) +
                       tr(" · 1D networks, 2D surface flow, groundwater and water quality"),
                   column);
    theme::applyHintRole(subtitle);
    titles->addWidget(subtitle);
    header->addLayout(titles, 1);
    mShowOnStartup = new QCheckBox(tr("Show welcome page on start up"), column);
    mShowOnStartup->setObjectName(QStringLiteral("welcomeShowOnStartup"));
    mShowOnStartup->setStyleSheet(theme::hintStyle());
    connect(mShowOnStartup, &QCheckBox::clicked, this, &WelcomePage::showOnStartupToggled);
    header->addWidget(mShowOnStartup);
    page->addLayout(header);

    // Two columns, 2 : 3 over their bases; they stack when too narrow (see ContentColumn).
    auto *columns = new QBoxLayout(QBoxLayout::LeftToRight);
    columns->setSpacing(kColumnGap);
    column->columns = columns;
    auto *left = new QVBoxLayout();
    left->setSpacing(14);
    auto *right = new QVBoxLayout();
    right->setSpacing(10);
    columns->addLayout(left, 2);
    columns->addLayout(right, 3);
    page->addLayout(columns);
    page->addStretch(1);

    // Left: Start Modeling.
    left->addWidget(heading(tr("Start Modeling"), false, column));
    auto *actions = new QHBoxLayout();
    actions->setSpacing(12);
    auto *newCard =
        new Tile(Tile::Kind::Primary, tr("New Project…"), QStringLiteral("New"), column);
    newCard->setObjectName(QStringLiteral("welcomeNewProject"));
    newCard->setSubtitle(tr("Start from an empty model"));
    connect(newCard, &QAbstractButton::clicked, this, &WelcomePage::newProjectRequested);
    auto *openCard = new Tile(Tile::Kind::Card, tr("Open…"), QStringLiteral("Open"), column);
    openCard->setObjectName(QStringLiteral("welcomeOpen"));
    openCard->setSubtitle(tr("Open an .inp or .oswp project"));
    connect(openCard, &QAbstractButton::clicked, this, &WelcomePage::openRequested);
    actions->addWidget(newCard, 1);
    actions->addWidget(openCard, 1);
    left->addLayout(actions);

    // Left: Open Recent Files, with the quiet Clear button on the heading's right.
    auto *recentHeader = new QHBoxLayout();
    recentHeader->setContentsMargins(0, 8, 0, 0);
    recentHeader->addWidget(heading(tr("Open Recent Files"), false, column));
    recentHeader->addStretch(1);
    auto *clear = new Tile(Tile::Kind::Quiet, tr("Clear Recent Files"),
                           QStringLiteral("ClearRecent"), column);
    clear->setObjectName(QStringLiteral("welcomeClearRecentFiles"));
    clear->setEnabled(false);
    connect(clear, &QAbstractButton::clicked, this, &WelcomePage::clearRecentFilesRequested);
    mClearRecent = clear;
    recentHeader->addWidget(clear);
    left->addLayout(recentHeader);
    mRecentCard = new OutlinedPanel(column);
    mRecentRows = new QVBoxLayout(mRecentCard);
    mRecentRows->setContentsMargins(6, 6, 6, 6);
    mRecentRows->setSpacing(2);
    left->addWidget(mRecentCard);
    left->addStretch(1);

    // Right: Learn SWMM on top, so a long recent list does not push it down; then the examples.
    right->addWidget(heading(tr("Learn SWMM"), false, column));
    mLinks = new QWidget(column);
    new FlowLayout(mLinks, 4);
    right->addWidget(mLinks);

    auto *exampleHeading = heading(tr("Example Projects"), false, column);
    exampleHeading->setContentsMargins(0, 8, 0, 0);
    right->addWidget(exampleHeading);
    auto *examples = new QWidget(column);
    mExamples = new QVBoxLayout(examples);
    mExamples->setContentsMargins(0, 0, 0, 0);
    mExamples->setSpacing(10);
    right->addWidget(examples);
    right->addStretch(1);

    setRecentFiles({});
    setExamples({});
}

void WelcomePage::setShowOnStartup(bool on)
{
    // clicked(), not toggled(), carries the user's changes, so setting it here reports nothing.
    mShowOnStartup->setChecked(on);
}

void WelcomePage::setRecentFiles(const QStringList &paths)
{
    clearLayout(mRecentRows);
    for (const QString &path : paths) {
        const QFileInfo file(path);
        auto *row =
            new Tile(Tile::Kind::Row, file.fileName(), QStringLiteral("Report"), mRecentCard);
        row->setObjectName(QStringLiteral("welcomeRecentFile"));
        row->setSubtitle(displayFolder(file.absolutePath()));
        const QString date = displayDate(file);
        row->setTrailing(date);
        row->setToolTip(path);
        row->setAccessibleDescription(
            date.isEmpty() ? file.absolutePath()
                           : QStringLiteral("%1, %2").arg(file.absolutePath(), date));
        connect(row, &QAbstractButton::clicked, this,
                [this, path] { emit recentFileRequested(path); });
        mRecentRows->addWidget(row);
    }
    if (paths.isEmpty()) {
        auto *note = new QLabel(tr("No recent files."), mRecentCard);
        note->setContentsMargins(10, 8, 10, 8);
        theme::applyHintRole(note);
        mRecentRows->addWidget(note);
    }
    mClearRecent->setEnabled(!paths.isEmpty());
}

void WelcomePage::setExamples(const QVector<ex::ExampleInfo> &examples)
{
    clearLayout(mExamples);
    QWidget *host = mExamples->parentWidget();
    if (examples.isEmpty()) {
        auto *note = new QLabel(tr("(No bundled examples found.)"), host);
        theme::applyHintRole(note);
        mExamples->addWidget(note);
        return;
    }

    // QMap orders the categories alphabetically with the empty default category first; each
    // group keeps the order it was given (discovery order, by directory name).
    QMap<QString, QVector<ex::ExampleInfo>> byCategory;
    for (const ex::ExampleInfo &info : examples)
        byCategory[info.category].append(info);

    bool first = true;
    for (auto it = byCategory.cbegin(); it != byCategory.cend(); ++it) {
        auto *header =
            new Tile(Tile::Kind::Group, it.key().isEmpty() ? tr("Getting Started") : it.key(),
                     QString(), host);
        header->setObjectName(QStringLiteral("welcomeExampleGroup"));
        header->setTrailing(QString::number(it.value().size()));
        header->setChecked(first);
        mExamples->addWidget(header, 0, Qt::AlignLeft);

        auto *cards = new QWidget(host);
        auto *grid = new QGridLayout(cards);
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setSpacing(12);
        grid->setColumnStretch(0, 1);
        grid->setColumnStretch(1, 1);
        int index = 0;
        for (const ex::ExampleInfo &info : it.value()) {
            auto *card =
                new Tile(Tile::Kind::Example, info.displayName, QStringLiteral("Open"), cards);
            card->setObjectName(QStringLiteral("welcomeExample"));
            card->setSubtitle(info.description.isEmpty()
                                  ? tr("Copy to a folder you choose, then open.")
                                  : info.description);
            connect(card, &QAbstractButton::clicked, this,
                    [this, info] { emit exampleRequested(info); });
            grid->addWidget(card, index / 2, index % 2);
            ++index;
        }
        cards->setVisible(first);
        connect(header, &QAbstractButton::toggled, cards, &QWidget::setVisible);
        mExamples->addWidget(cards);
        first = false;
    }
}

void WelcomePage::setLearnLinks(const QList<Link> &links)
{
    clearLayout(mLinks->layout());
    for (const Link &link : links) {
        auto *tile = new Tile(Tile::Kind::Link, link.text, QStringLiteral("Help"), mLinks);
        tile->setObjectName(QStringLiteral("welcomeLearnLink"));
        tile->setToolTip(link.url.toString());
        const QUrl url = link.url;
        connect(tile, &QAbstractButton::clicked, this, [this, url] { emit linkRequested(url); });
        mLinks->layout()->addWidget(tile);
    }
}

} // namespace openswmmvis::ui
