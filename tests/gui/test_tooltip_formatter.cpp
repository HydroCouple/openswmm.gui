/**
 * @file      test_tooltip_formatter.cpp
 * @brief     Every tooltip is shown in one layout: a readable width, a bold title, paragraphs, lists.
 *
 * Tooltips are shown the way the application shows them (QHelpEvent, chrome style sheet, filter on
 * the application) and read back from Qt's tooltip label. Pictures go to TOOLTIP_TEST_OUTPUT.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <QtTest/QtTest>

#include <QDir>
#include <QHeaderView>
#include <QHelpEvent>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QTextBlock>
#include <QTextDocument>
#include <QToolTip>

#include "ui/theme/thememanager.h"
#include "ui/theme/tooltipformatter.h"

using openswmmvis::ui::standardToolTip;
using openswmmvis::ui::ThemeManager;
using openswmmvis::ui::ToolTipFormatter;

namespace
{

const QString kLong = QStringLiteral(
    "Filter for the rows of this table by any column, with the same conditions as the attribute "
    "table, and keep the filter while the results of a run are still being read from the file.");

/// Qt's tooltip label, or null while none is shown.
QLabel *shownTip()
{
    for (QWidget *w : QApplication::topLevelWidgets())
        if (w->inherits("QTipLabel") && w->isVisible())
            return static_cast<QLabel *>(w);
    return nullptr;
}

/// Rest the pointer on \a w at \a pos, as QApplication does after the hover delay.
QLabel *hover(QWidget *w, const QPoint &pos)
{
    QHelpEvent event(QEvent::ToolTip, pos, w->mapToGlobal(pos));
    QCoreApplication::sendEvent(w, &event);
    return shownTip();
}

/// The limit standardToolTip() promises, plus the label's own padding.
int widest(const QLabel *tip)
{
    return qRound(56 * QFontMetricsF(tip->font()).averageCharWidth()) + 30;
}

QString plain(const QString &html)
{
    QTextDocument document;
    document.setHtml(html);
    return document.toPlainText().trimmed();
}

} // namespace

class TestToolTipFormatter : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanup();

    void aShortTipStaysAsWritten();
    void aLongTipWrapsAtAReadableWidth();
    void aTitleIsBoldOnlyAboveASentence();
    void plainTextIsShownLiterally();
    void blankLinesAndListsAreSpaced();
    void aLongPathStaysInsideTheTip();
    void richTipsGetTheSameWidth();
    void linesAreBalanced();
    void itemAndHeaderTipsAreLaidOut();
    void directTipsAreLaidOut();
    void aRepeatedTipStaysInPlace();
    void theToolTipPropertyKeepsItsText();
    void aResultIsNotLaidOutTwice();
    void gallery();
};

void TestToolTipFormatter::initTestCase()
{
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
    ThemeManager::instance()->apply();
    qApp->installEventFilter(new ToolTipFormatter(qApp));
}

void TestToolTipFormatter::cleanup()
{
    if (QLabel *tip = shownTip())
        delete tip;
}

void TestToolTipFormatter::aShortTipStaysAsWritten()
{
    QPushButton button;
    button.setToolTip(QStringLiteral("Add rule"));
    button.show();
    QLabel *tip = hover(&button, {5, 5});
    QVERIFY(tip);
    QCOMPARE(tip->text(), QStringLiteral("Add rule"));
    // The theme rounds the corners: nothing is painted in the outermost pixel.
    const QImage picture = tip->grab().toImage();
    QCOMPARE(picture.pixelColor(0, 0).alpha(), 0);
    QCOMPARE(picture.pixelColor(picture.width() / 2, 2).alpha(), 255);
}

void TestToolTipFormatter::aLongTipWrapsAtAReadableWidth()
{
    QPushButton button;
    button.setToolTip(kLong);
    button.show();
    QLabel *tip = hover(&button, {5, 5});
    QVERIFY(tip);
    const int line = QFontMetrics(tip->font()).lineSpacing();
    QVERIFY2(tip->width() <= widest(tip), qPrintable(QString::number(tip->width())));
    QVERIFY2(tip->height() >= 3 * line && tip->height() <= 6 * line,
             qPrintable(QString::number(tip->height())));
    QCOMPARE(plain(tip->text()), kLong);
}

void TestToolTipFormatter::aTitleIsBoldOnlyAboveASentence()
{
    const QFont font = QToolTip::font();
    const QString titled = standardToolTip(QStringLiteral("Cycle\nRestart at the end."), font);
    QVERIFY2(titled.contains(QStringLiteral("<b>Cycle</b>")), qPrintable(titled));
    QVERIFY(!titled.contains(QStringLiteral("<b>Restart")));
    // Two sentences, a list heading and a list of values have no title.
    for (const char *text : {"Applies to all.\nNothing else changes.", "Values:\nNumbers are read.",
                             "Started 10:00\nFinished 10:05"})
        QVERIFY2(!standardToolTip(QString::fromLatin1(text), font).contains(QStringLiteral("<b>")),
                 text);
}

void TestToolTipFormatter::plainTextIsShownLiterally()
{
    const QString text = QStringLiteral("Depth\nRows where depth < 5 & flow > 2 are kept.");
    const QString html = standardToolTip(text, QToolTip::font());
    QVERIFY(html.contains(QStringLiteral("depth &lt; 5 &amp; flow &gt; 2")));
    QCOMPARE(plain(html), text);
}

void TestToolTipFormatter::blankLinesAndListsAreSpaced()
{
    const QString html = standardToolTip(
        QStringLiteral("Filter rows.\n\nValues:\n• Numbers: 1e3\n    \"Max depth\" > 5"),
        QToolTip::font());
    QTextDocument document;
    document.setHtml(html);
    QHash<QString, QTextBlockFormat> formats;
    for (QTextBlock b = document.begin(); b.isValid(); b = b.next())
        formats.insert(b.text(), b.blockFormat());
    const auto group = formats.value(QStringLiteral("Values:"));
    const auto item = formats.value(QStringLiteral("• Numbers: 1e3"));
    const auto example = formats.value(QStringLiteral("\"Max depth\" > 5"));
    QVERIFY(group.topMargin() > item.topMargin() && item.topMargin() > 0);
    QVERIFY(item.leftMargin() > 0);
    QCOMPARE(item.textIndent(), -item.leftMargin()); // wrapped lines start under the text
    QVERIFY(example.leftMargin() > item.leftMargin());
}

void TestToolTipFormatter::aLongPathStaysInsideTheTip()
{
    for (const QString &separator : {QStringLiteral("/"), QStringLiteral("\\")}) {
        QPushButton button;
        button.setToolTip(QStringList(12, QStringLiteral("a_long_folder_name")).join(separator));
        button.show();
        QLabel *tip = hover(&button, {5, 5});
        QVERIFY(tip);
        QVERIFY2(tip->width() <= widest(tip), qPrintable(QString::number(tip->width())));
        QVERIFY(tip->height() >= 3 * QFontMetrics(tip->font()).lineSpacing());
        delete tip;
    }
}

void TestToolTipFormatter::richTipsGetTheSameWidth()
{
    QPushButton button;
    // Long enough that Qt's own wrapping of rich text would be wider.
    button.setToolTip(QStringLiteral("<b>Single Symbol</b> ") + kLong.repeated(8));
    button.show();
    QLabel *tip = hover(&button, {5, 5});
    QVERIFY(tip);
    QVERIFY2(tip->width() <= widest(tip), qPrintable(QString::number(tip->width())));
    QVERIFY(tip->text().contains(QStringLiteral("<b>Single Symbol</b>")));
    QVERIFY(!plain(tip->text()).contains(QLatin1Char('<')));
}

void TestToolTipFormatter::linesAreBalanced()
{
    // One word too many for a line: two even lines rather than a full one and a lone word.
    const QFont font = QToolTip::font();
    const QFontMetricsF metrics(font);
    QString text = QStringLiteral("Rows");
    while (metrics.horizontalAdvance(text) <= 56 * metrics.averageCharWidth())
        text += QStringLiteral(" rows");
    QTextDocument document;
    document.setDefaultFont(font);
    document.setDocumentMargin(0);
    document.setHtml(standardToolTip(text, font));
    document.setTextWidth(1000);
    QVERIFY2(document.idealWidth() < 0.7 * metrics.horizontalAdvance(text),
             qPrintable(QString::number(document.idealWidth())));
}

void TestToolTipFormatter::itemAndHeaderTipsAreLaidOut()
{
    QTableWidget table(2, 2);
    auto *cell = new QTableWidgetItem(QStringLiteral("cell"));
    cell->setToolTip(kLong);
    table.setItem(0, 0, cell);
    auto *header = new QTableWidgetItem(QStringLiteral("head"));
    header->setToolTip(QStringLiteral("Depth\n") + kLong);
    table.setHorizontalHeaderItem(0, header);
    table.resize(300, 200);
    table.show();
    QVERIFY(QTest::qWaitForWindowExposed(&table));

    QLabel *tip = hover(table.viewport(), table.visualItemRect(cell).center());
    QVERIFY(tip);
    QVERIFY(tip->width() <= widest(tip));
    QCOMPARE(plain(tip->text()), kLong);
    delete tip;

    tip = hover(table.horizontalHeader()->viewport(), {10, 8});
    QVERIFY(tip);
    QVERIFY(tip->width() <= widest(tip));
    QVERIFY(tip->text().contains(QStringLiteral("<b>Depth</b>")));
}

void TestToolTipFormatter::directTipsAreLaidOut()
{
    QPushButton button;
    button.show();
    QToolTip::showText(button.mapToGlobal(QPoint(3, 3)), kLong, &button);
    QLabel *tip = shownTip();
    QVERIFY(tip);
    QVERIFY(tip->width() <= widest(tip));
}

void TestToolTipFormatter::aRepeatedTipStaysInPlace()
{
    QPushButton button;
    button.setToolTip(kLong);
    button.resize(400, 200);
    button.show();
    QLabel *tip = hover(&button, {5, 5});
    QVERIFY(tip);
    const QRect place = tip->geometry();
    // The pointer rests again elsewhere on the same widget.
    QCOMPARE(hover(&button, {150, 90}), tip);
    QCOMPARE(tip->geometry(), place);
    // Another text is a new tooltip, at the pointer.
    button.setToolTip(kLong + QStringLiteral(" More."));
    QCOMPARE(hover(&button, {150, 90}), tip);
    QVERIFY(tip->geometry().topLeft() != place.topLeft());
}

void TestToolTipFormatter::theToolTipPropertyKeepsItsText()
{
    QPushButton button;
    button.setToolTip(kLong);
    button.show();
    QVERIFY(hover(&button, {5, 5}));
    QCOMPARE(button.toolTip(), kLong);
}

void TestToolTipFormatter::aResultIsNotLaidOutTwice()
{
    const QString once = standardToolTip(kLong, QToolTip::font());
    QVERIFY(once != kLong);
    QCOMPARE(standardToolTip(once, QToolTip::font()), once);
}

void TestToolTipFormatter::gallery()
{
    const QString folder = QStringLiteral(TOOLTIP_TEST_OUTPUT);
    QVERIFY(QDir().mkpath(folder));
    const QList<QPair<QString, QString>> tips{
        {QStringLiteral("name"), QStringLiteral("Zoom To Selection")},
        {QStringLiteral("sentence"), kLong},
        {QStringLiteral("title"),
         QStringLiteral("Live rendering\nFollow incoming 1D and 2D results selected in Analysis. "
                        "Drag the timeline to hold the map while results keep streaming.")},
        {QStringLiteral("list"),
         QStringLiteral("Filter rows by a SQL-like WHERE clause.\n\nColumn names:\n• Quote with "
                        "double quotes (or [brackets]) when they contain spaces:\n    \"Invert "
                        "elev\" > 100\n• Lookup is case-insensitive.\n\nUse != or <> for not "
                        "equal.")},
    };
    for (const auto &[name, text] : tips) {
        QPushButton button;
        button.setToolTip(text);
        button.show();
        QLabel *tip = hover(&button, {5, 5});
        QVERIFY(tip);
        QVERIFY(tip->grab().save(folder + QLatin1Char('/') + name + QStringLiteral(".png")));
        delete tip;
    }
}

QTEST_MAIN(TestToolTipFormatter)
#include "test_tooltip_formatter.moc"
