/**
 * @file      tooltipformatter.cpp
 * @brief     One layout for every tooltip (see tooltipformatter.h).
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/theme/tooltipformatter.h"

#include <QEvent>
#include <QFontMetricsF>
#include <QLabel>
#include <QRegularExpression>
#include <QStringList>
#include <QTextDocument>
#include <QVariant>

#include <algorithm>
#include <cmath>

namespace openswmmvis::ui
{

namespace
{

/// Widest line, in average characters of the tooltip's font.
constexpr int kLineCharacters = 56;
/// Longest first line taken as a title.
constexpr int kTitleCharacters = 60;
/// Space above a new line and above a new group, in pixels.
constexpr int kLineGap = 3;
constexpr int kGroupGap = 8;
/// Start of every laid-out tooltip.
constexpr QLatin1String kFrame("<qt><table cellspacing=\"0\" cellpadding=\"0\" width=\"");

bool endsSentence(const QString &line)
{
    return line.endsWith(QLatin1Char('.')) || line.endsWith(QLatin1Char('!')) ||
           line.endsWith(QLatin1Char('?')) || line.endsWith(QLatin1String(".)"));
}

/// "Name\nWhat it does.": a short first line with no closing mark, then a sentence.
bool hasTitle(const QStringList &lines)
{
    return lines.size() > 1 && lines[0].size() <= kTitleCharacters && !endsSentence(lines[0]) &&
           !lines[0].endsWith(QLatin1Char(':')) && !lines[0].endsWith(QLatin1Char(',')) &&
           endsSentence(lines[1].trimmed());
}

/// Lets a word too long for a line (a file path) break after its separators: each gets a
/// zero-width space.
QString withBreaksInLongWords(const QString &line)
{
    static const QRegularExpression separator(QStringLiteral("([/\\\\_.-])"));
    QStringList words = line.split(QLatin1Char(' '));
    for (QString &word : words)
        if (word.size() > kLineCharacters / 2)
            word.replace(separator, QStringLiteral("\\1\u200B"));
    return words.join(QLatin1Char(' '));
}

QString htmlFromPlainText(const QString &text, const QFontMetricsF &metrics)
{
    const QString bullet = QStringLiteral("• ");
    const int hang = qRound(metrics.horizontalAdvance(bullet));
    const QStringList lines = text.trimmed().split(QLatin1Char('\n'));
    const bool titled = hasTitle(lines);
    QString html;
    int gap = 0;
    for (const QString &line : lines) {
        const QString content = line.trimmed();
        if (content.isEmpty()) {
            gap = kGroupGap;
            continue;
        }
        QString style = QStringLiteral("margin:%1px 0px 0px ").arg(gap);
        if (content.startsWith(bullet))
            style += QStringLiteral("%1px; text-indent:-%1px").arg(hang);
        else if (line.startsWith(QLatin1String("  "))) // an example under its line
            style += QStringLiteral("%1px").arg(2 * hang);
        else
            style += QStringLiteral("0px");
        const QString escaped = withBreaksInLongWords(content).toHtmlEscaped();
        html += QStringLiteral("<p style=\"%1\">%2</p>")
                    .arg(style, titled && html.isEmpty() ? QStringLiteral("<b>%1</b>").arg(escaped)
                                                         : escaped);
        gap = kLineGap;
    }
    return html;
}

/// Narrowest width, down to half the limit, that needs no more height than the limit does.
int balancedWidth(const QString &html, const QFont &font, qreal limit)
{
    QTextDocument document;
    document.setDocumentMargin(0);
    document.setDefaultFont(font);
    document.setHtml(html);
    document.setTextWidth(limit);
    const qreal height = document.size().height();
    int fits = static_cast<int>(std::ceil(std::min(document.idealWidth(), limit)));
    int tooNarrow = static_cast<int>(limit / 2);
    while (fits - tooNarrow > 2) {
        const int width = (fits + tooNarrow) / 2;
        document.setTextWidth(width);
        (document.size().height() > height ? tooNarrow : fits) = width;
    }
    return fits;
}

} // namespace

QString standardToolTip(const QString &text, const QFont &font)
{
    if (text.startsWith(kFrame))
        return text;
    const QFontMetricsF metrics(font);
    const qreal limit = kLineCharacters * metrics.averageCharWidth();
    const bool rich = Qt::mightBeRichText(text);
    if (!rich && !text.contains(QLatin1Char('\n')) && metrics.horizontalAdvance(text) <= limit)
        return text;
    const QString html = rich ? text : htmlFromPlainText(text, metrics);
    return kFrame + QString::number(balancedWidth(html, font, limit)) +
           QStringLiteral("\"><tr><td>") + html + QStringLiteral("</td></tr></table></qt>");
}

ToolTipFormatter::ToolTipFormatter(QObject *parent) : QObject(parent) {}

bool ToolTipFormatter::eventFilter(QObject *watched, QEvent *event)
{
    // QToolTip gives its label the text, applies the style sheet to it again (this StyleChange),
    // and only then sizes, places and shows it. Changing the text here is thus seen by all three.
    if (event->type() == QEvent::StyleChange && watched->inherits("QTipLabel")) {
        auto *tip = static_cast<QLabel *>(watched);
        tip->setAttribute(Qt::WA_TranslucentBackground); // the theme's rounded corners
        const QString source = tip->text();
        const QString laidOut = standardToolTip(source, tip->font());
        if (laidOut == source)
            return false;
        auto *owner = tip->property("_q_stylesheet_parent").value<QWidget *>();
        // Qt leaves a tooltip where it is when the pointer rests again on the same widget. It
        // compares the texts to tell, which now differ, so the place is kept here instead.
        mHold.reset();
        if (tip->isVisible() && tip == mTip && owner == mOwner && source == mSource)
            mHold = tip->pos();
        mTip = tip;
        mOwner = owner;
        mSource = source;
        tip->setText(laidOut);
    } else if (event->type() == QEvent::Move && mHold && watched == mTip) {
        const QPoint place = *mHold;
        mHold.reset();
        mTip->move(place);
    }
    return false;
}

} // namespace openswmmvis::ui
