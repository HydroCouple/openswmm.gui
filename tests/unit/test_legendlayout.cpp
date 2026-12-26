/**
 * @file      test_legendlayout.cpp
 * @brief     Map legend geometry: where the title, headings, symbols and labels go, the
 *            legend's size, text shortening and which line a point picks.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <gtest/gtest.h>

#include "render/legendentry.h"
#include "render/legendlayout.h"
#include "render/legendoverlaystyle.h"
#include "render/symbollayer.h"

#include <memory>
#include <utility>

#include <QFontMetrics>
#include <QGuiApplication>

using OpenSWMM::Render::LegendEntry;
using OpenSWMM::Render::LegendLayoutResult;
using OpenSWMM::Render::LegendOverlayStyle;
using OpenSWMM::Render::SymbolLayer;
using OpenSWMM::Render::SymbolLayerKind;
using OpenSWMM::Render::SymbolStyle;
namespace LegendLayout = OpenSWMM::Render::LegendLayout;

namespace
{

// Fonts need a QGuiApplication; the offscreen platform needs no display.
struct LayoutFixture : public ::testing::Test {
    static void SetUpTestSuite()
    {
        if (!QCoreApplication::instance()) {
            if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
                qputenv("QT_QPA_PLATFORM", "offscreen");
            static int argc = 1;
            static char arg0[] = "test_legendlayout";
            static char *argv[] = {arg0, nullptr};
            new QGuiApplication(argc, argv);
        }
    }
};

// The look these tests' expected numbers were measured with.
struct ClassicStyle : public LegendOverlayStyle {
    ClassicStyle() { applyPreset(builtinPreset(BuiltinLook::Classic)); }
};

SymbolStyle pass(SymbolLayerKind kind, const char *key = nullptr, double value = 0)
{
    SymbolLayer layer;
    layer.kind = kind;
    if (key)
        layer.props.insert(QString::fromLatin1(key), value);
    return SymbolStyle{{layer}};
}

LegendEntry heading(const QString &label, int block)
{
    LegendEntry e;
    e.kind = LegendEntry::Kind::GroupHeading;
    e.label = label;
    e.blockId = block;
    return e;
}

LegendEntry row(const QString &label, const SymbolStyle &symbol, int block)
{
    LegendEntry e;
    e.kind = symbol.layers.isEmpty() ? LegendEntry::Kind::Subheading : LegendEntry::Kind::Symbol;
    e.label = label;
    e.symbol = symbol;
    e.blockId = block;
    return e;
}

} // namespace

TEST_F(LayoutFixture, NothingToShowHasNoSize)
{
    ClassicStyle style;
    const auto layout = LegendLayout::compute({}, style);
    EXPECT_TRUE(layout.isEmpty());
    EXPECT_EQ(layout.contentSize, QSizeF());
}

TEST_F(LayoutFixture, TitleAloneIsPaddedAndSpaced)
{
    ClassicStyle style;
    style.setShowTitle(true);
    style.setTitle(QStringLiteral("Legend"));
    const QFontMetrics tfm(style.titleFont());
    const auto layout = LegendLayout::compute({}, style);
    ASSERT_EQ(layout.boxes.size(), 1);
    EXPECT_EQ(layout.boxes[0].entryIndex, -1);
    EXPECT_EQ(layout.contentSize, QSizeF(tfm.horizontalAdvance(QStringLiteral("Legend")) + 16,
                                         8 + tfm.height() + 2 + 8));
    EXPECT_EQ(layout.boxes[0].textRect.topLeft(), QPointF(8, 8));
}

TEST_F(LayoutFixture, RowsStackUnderTheirHeadingWithSymbolsBeforeLabels)
{
    ClassicStyle style;
    const QFontMetrics fm(style.itemFont());
    const QFontMetrics hfm(style.layerHeaderFont());
    const QList<LegendEntry> entries = {
        heading(QStringLiteral("Layer"), 1),
        row(QStringLiteral("Fill"), pass(SymbolLayerKind::SimpleFill), 1),
        row(QStringLiteral("Big marker"), pass(SymbolLayerKind::SimpleMarker, "size", 22), 1),
        row(QStringLiteral("Section"), SymbolStyle{}, 1),
    };
    const auto layout = LegendLayout::compute(entries, style);
    ASSERT_EQ(layout.boxes.size(), 4);

    int y = 8;
    EXPECT_EQ(layout.boxes[0].textRect.top(), y);
    y += hfm.height();
    // The marker is wider than the 14 px swatch, so the layer's symbol slot is 22 wide.
    const int fillH = std::max(fm.height(), 14);
    EXPECT_EQ(layout.boxes[1].symbolRect, QRectF(8, y, 22, fillH));
    EXPECT_EQ(layout.boxes[1].textRect.left(), 8 + 22 + 6);
    y += fillH + 2;
    const int markerH = std::max(fm.height(), 22);
    EXPECT_EQ(layout.boxes[2].symbolRect, QRectF(8, y, 22, markerH));
    y += markerH + 2;
    // A sub-heading has no symbol; its text starts at the padding.
    EXPECT_TRUE(layout.boxes[3].symbolRect.isEmpty());
    EXPECT_EQ(layout.boxes[3].textRect.left(), 8);
    y += std::max(fm.height(), 14) + 2;
    EXPECT_EQ(layout.contentSize.height(), y + 8);
}

TEST_F(LayoutFixture, EachLayerHasItsOwnSymbolSlotWidth)
{
    ClassicStyle style;
    const QList<LegendEntry> entries = {
        heading(QStringLiteral("Lines"), 1),
        row(QStringLiteral("Wide"), pass(SymbolLayerKind::SimpleLine, "width", 4), 1),
        heading(QStringLiteral("Fills"), 2),
        row(QStringLiteral("Fill"), pass(SymbolLayerKind::SimpleFill), 2),
    };
    const auto layout = LegendLayout::compute(entries, style);
    // Lines take at least twice the swatch; fills keep the swatch.
    EXPECT_EQ(layout.boxes[1].symbolRect.width(), 28);
    EXPECT_EQ(layout.boxes[3].symbolRect.width(), 14);
    // The second heading sits 6 px below the first layer's last row.
    EXPECT_EQ(layout.boxes[2].rect.top(), layout.boxes[1].rect.bottom() + 2 + 6);
}

TEST_F(LayoutFixture, NarrowFixedWidthShortensLabels)
{
    ClassicStyle style;
    // Fits the 220 px label limit, but not a 120 px box.
    const QString longLabel = QStringLiteral("A longer legend label");
    const int labelW = QFontMetrics(style.itemFont()).horizontalAdvance(longLabel);
    ASSERT_GT(labelW, 120 - 8 - 14 - 6 - 8);
    ASSERT_LT(labelW, 220);
    const QList<LegendEntry> entries = {heading(QStringLiteral("Layer"), 1),
                                        row(longLabel, pass(SymbolLayerKind::SimpleFill), 1)};
    const auto natural = LegendLayout::compute(entries, style);
    EXPECT_EQ(natural.boxes[1].lines.value(0), longLabel);

    style.setExplicitWidth(120);
    const auto narrow = LegendLayout::compute(entries, style);
    EXPECT_EQ(narrow.width, 120);
    EXPECT_TRUE(narrow.boxes[1].lines.value(0).endsWith(QChar(0x2026)));
    EXPECT_EQ(narrow.boxes[1].textRect.right(), 120 - 8);
    // A live resize lays out for the box width, not the saved one.
    EXPECT_EQ(LegendLayout::compute(entries, style, 400).boxes[1].lines.value(0), longLabel);
    // The fitted size does not depend on the fixed width.
    EXPECT_EQ(narrow.naturalSize, natural.naturalSize);
}

TEST_F(LayoutFixture, ClickingPicksTheRowAboveTheSpaceBelowIt)
{
    ClassicStyle style;
    style.setRowSpacing(6);
    const QList<LegendEntry> entries = {
        heading(QStringLiteral("A"), 1),
        row(QStringLiteral("a"), pass(SymbolLayerKind::SimpleFill), 1),
        heading(QStringLiteral("B"), 2),
        row(QStringLiteral("b"), pass(SymbolLayerKind::SimpleFill), 2)};
    const auto layout = LegendLayout::compute(entries, style);
    const QRectF rowA = layout.boxes[1].rect;
    const auto *inSpacing = layout.boxAt(QPointF(rowA.center().x(), rowA.bottom() + 3));
    ASSERT_NE(inSpacing, nullptr);
    EXPECT_EQ(inSpacing->entryIndex, 1);
    // The gap above the second heading picks nothing.
    const QRectF headingB = layout.boxes[2].rect;
    EXPECT_EQ(layout.boxAt(QPointF(headingB.center().x(), headingB.top() - 3)), nullptr);
    EXPECT_EQ(layout.boxAt(QPointF(headingB.center().x(), headingB.center().y()))->entryIndex, 2);
}

// ── Columns, wrapping, symbols and spacing ────────────────────────────────────

namespace
{
/** @p layers layers named L1…, each a heading and @p rows fill rows. */
QList<LegendEntry> layers(int count, int rows)
{
    QList<LegendEntry> out;
    for (int b = 1; b <= count; ++b) {
        out.append(heading(QStringLiteral("L%1").arg(b), b));
        for (int r = 0; r < rows; ++r)
            out.append(row(QStringLiteral("row %1.%2").arg(b).arg(r),
                           pass(SymbolLayerKind::SimpleFill), b));
    }
    return out;
}

/** Column of each heading, in order. */
QList<int> headingColumns(const LegendLayoutResult &layout, const QList<LegendEntry> &entries)
{
    QList<int> out;
    for (const auto &box : layout.boxes)
        if (box.entryIndex >= 0 && entries[box.entryIndex].kind == LegendEntry::Kind::GroupHeading)
            out.append(box.column);
    return out;
}
} // namespace

TEST_F(LayoutFixture, LayersSpreadEvenlyOverColumns)
{
    ClassicStyle style;
    const auto entries = layers(6, 2);
    style.setColumnCount(2);
    auto layout = LegendLayout::compute(entries, style);
    EXPECT_EQ(headingColumns(layout, entries), (QList<int>{0, 0, 0, 1, 1, 1}));
    EXPECT_EQ(layout.columnCount, 2);
    style.setColumnCount(3);
    layout = LegendLayout::compute(entries, style);
    EXPECT_EQ(headingColumns(layout, entries), (QList<int>{0, 0, 1, 1, 2, 2}));
    // The second column starts after the first column's width and the column spacing, and both
    // columns start at the top.
    const auto &first = layout.boxes[0];
    const auto &third = layout.boxes[2 * 3]; // heading of the third layer, top of column 1
    EXPECT_EQ(third.column, 1);
    EXPECT_EQ(third.rect.top(), first.rect.top());
    EXPECT_EQ(third.rect.left(), first.rect.right() + style.columnSpacing());
    // Two columns are shorter and wider than one.
    style.setColumnCount(1);
    const auto single = LegendLayout::compute(entries, style);
    style.setColumnCount(2);
    const auto twin = LegendLayout::compute(entries, style);
    EXPECT_LT(twin.contentSize.height(), single.contentSize.height());
    EXPECT_GT(twin.contentSize.width(), single.contentSize.width());
}

TEST_F(LayoutFixture, LayersStayWholeUnlessSplit)
{
    ClassicStyle style;
    style.setColumnCount(2);
    QList<LegendEntry> entries = layers(1, 10);
    entries += layers(1, 1).mid(0); // a second, small layer (block 1 again: renumber)
    entries[11].blockId = entries[12].blockId = 2;
    auto layout = LegendLayout::compute(entries, style);
    for (int i = 0; i <= 10; ++i)
        EXPECT_EQ(layout.boxes[i].column, 0) << i;

    style.setSplitLayers(true);
    layout = LegendLayout::compute(entries, style);
    EXPECT_EQ(layout.columnCount, 2);
    // The big layer's rows continue in the second column; its heading stays with its first row.
    EXPECT_EQ(layout.boxes[0].column, layout.boxes[1].column);
    EXPECT_EQ(layout.boxes[10].column, 1);
    // No column ends with a heading whose rows are in the next column.
    EXPECT_EQ(layout.boxes[11].column, layout.boxes[12].column);
}

TEST_F(LayoutFixture, EqualColumnWidthsAndSeparators)
{
    ClassicStyle style;
    style.setColumnCount(2);
    QList<LegendEntry> entries = {heading(QStringLiteral("Short"), 1),
                                  row(QStringLiteral("a"), pass(SymbolLayerKind::SimpleFill), 1),
                                  heading(QStringLiteral("A much longer heading"), 2),
                                  row(QStringLiteral("b"), pass(SymbolLayerKind::SimpleFill), 2)};
    auto layout = LegendLayout::compute(entries, style);
    EXPECT_LT(layout.boxes[0].rect.width(), layout.boxes[2].rect.width());
    EXPECT_TRUE(layout.columnSeparators.isEmpty());
    style.setEqualColumnWidths(true);
    style.setShowColumnSeparators(true);
    layout = LegendLayout::compute(entries, style);
    EXPECT_EQ(layout.boxes[0].rect.width(), layout.boxes[2].rect.width());
    ASSERT_EQ(layout.columnSeparators.size(), 1);
    const double gapMiddle = layout.boxes[0].rect.right() + style.columnSpacing() / 2.0;
    EXPECT_DOUBLE_EQ(layout.columnSeparators[0].x1(), gapMiddle);
}

TEST_F(LayoutFixture, WrappedLabelsGrowTheirRow)
{
    ClassicStyle style;
    style.setLabelOverflow(LegendOverlayStyle::LabelOverflow::Wrap);
    style.setMaxLabelWidth(80);
    style.setLineSpacing(3);
    const QString label = QStringLiteral("one two three four five six seven eight");
    const QList<LegendEntry> entries = {heading(QStringLiteral("L"), 1),
                                        row(label, pass(SymbolLayerKind::SimpleFill), 1)};
    const auto layout = LegendLayout::compute(entries, style);
    const auto &box = layout.boxes[1];
    ASSERT_GT(box.lines.size(), 2);
    EXPECT_EQ(box.lines.join(QLatin1Char(' ')), label);
    const QFontMetrics fm(style.itemFont());
    for (const QString &line : box.lines)
        EXPECT_LE(fm.horizontalAdvance(line), 80) << line.toStdString();
    EXPECT_EQ(box.rect.height(), box.lines.size() * fm.height() + (box.lines.size() - 1) * 3);

    // A narrower fixed width wraps into more lines.
    style.setMaxLabelWidth(400);
    const auto wide = LegendLayout::compute(entries, style);
    style.setExplicitWidth(90);
    const auto narrow = LegendLayout::compute(entries, style);
    EXPECT_GT(narrow.boxes[1].lines.size(), wide.boxes[1].lines.size());

    // Labels also break at the wrap text.
    style.setExplicitWidth(0);
    style.setWrapString(QStringLiteral("|"));
    const auto split = LegendLayout::compute(
        {heading(QStringLiteral("L"), 1),
         row(QStringLiteral("Top|Bottom"), pass(SymbolLayerKind::SimpleFill), 1)},
        style);
    EXPECT_EQ(split.boxes[1].lines, (QStringList{QStringLiteral("Top"), QStringLiteral("Bottom")}));
}

TEST_F(LayoutFixture, SymbolsOnTheRightAndFittedSymbols)
{
    ClassicStyle style;
    const QList<LegendEntry> entries = {
        heading(QStringLiteral("L"), 1),
        row(QStringLiteral("Big"), pass(SymbolLayerKind::SimpleMarker, "size", 40), 1)};
    style.setSymbolPosition(LegendOverlayStyle::SymbolPosition::Right);
    auto layout = LegendLayout::compute(entries, style);
    const auto &box = layout.boxes[1];
    EXPECT_EQ(box.symbolRect.right(), box.rect.right());
    EXPECT_EQ(box.textRect.left(), box.rect.left());
    EXPECT_LE(box.textRect.right() + style.symbolLabelSpacing(), box.symbolRect.left());
    // As on the map, the slot grows to the marker; fitted, it keeps the set size.
    EXPECT_EQ(box.symbolRect.width(), 40);
    style.setSymbolSizeMode(LegendOverlayStyle::SymbolSizeMode::Fit);
    style.setSymbolWidth(16);
    style.setSymbolHeight(12);
    layout = LegendLayout::compute(entries, style);
    EXPECT_EQ(layout.boxes[1].symbolRect.width(), 16);
    EXPECT_EQ(LegendLayout::symbolExtent(entries[1].symbol, style), QSize(16, 12));
    // The largest symbol size limits a marker on the map too.
    style.setSymbolSizeMode(LegendOverlayStyle::SymbolSizeMode::MapSize);
    style.setSymbolWidth(0);
    style.setSymbolHeight(0);
    style.setMaxSymbolSize(20);
    EXPECT_EQ(LegendLayout::symbolExtent(entries[1].symbol, style), QSize(20, 20));
}

TEST_F(LayoutFixture, MarginsIndentsAndSpacing)
{
    ClassicStyle style;
    style.setMarginLeft(20);
    style.setMarginTop(15);
    style.setMarginRight(5);
    style.setMarginBottom(9);
    style.setItemIndent(10);
    style.setGroupSpacing(12);
    style.setHeaderSpacing(4);
    const QList<LegendEntry> entries = {
        heading(QStringLiteral("A"), 1),
        row(QStringLiteral("a"), pass(SymbolLayerKind::SimpleFill), 1),
        heading(QStringLiteral("B"), 2),
        row(QStringLiteral("b"), pass(SymbolLayerKind::SimpleFill), 2)};
    const auto layout = LegendLayout::compute(entries, style);
    const QFontMetrics fm(style.itemFont());
    const QFontMetrics hfm(style.layerHeaderFont());
    EXPECT_EQ(layout.boxes[0].rect.topLeft(), QPointF(20, 15));
    EXPECT_EQ(layout.boxes[1].rect.top(), 15 + hfm.height() + 4);
    EXPECT_EQ(layout.boxes[1].symbolRect.left(), 20 + 10);
    EXPECT_EQ(layout.boxes[2].rect.top(), layout.boxes[1].rect.bottom() + 2 + 12);
    const int rowW = 10 + 14 + 6 +
                     std::max(fm.horizontalAdvance(QStringLiteral("a")),
                              fm.horizontalAdvance(QStringLiteral("b")));
    const int widest = std::max({rowW, hfm.horizontalAdvance(QStringLiteral("A")),
                                 hfm.horizontalAdvance(QStringLiteral("B"))});
    EXPECT_EQ(layout.contentSize.width(), 20 + widest + 5);
    EXPECT_EQ(layout.contentSize.height(), layout.boxes[3].rect.bottom() + 2 + 9);
}

// ── Color bars ────────────────────────────────────────────────────────────────

namespace
{
LegendEntry rampEntry(const QString &label, bool caps)
{
    auto spec = std::make_shared<OpenSWMM::Render::LegendRampSpec>();
    spec->lo = 0;
    spec->hi = 10;
    spec->unitsSuffix = QStringLiteral(" m");
    spec->stops = {{0.0, Qt::black}, {1.0, Qt::white}};
    if (caps) {
        spec->belowColor = Qt::blue;
        spec->aboveColor = Qt::red;
    }
    LegendEntry e;
    e.kind = LegendEntry::Kind::RampBar;
    e.label = label;
    e.ramp = spec;
    e.blockId = 1;
    return e;
}

QStringList tickTexts(const LegendLayoutResult::Box &box)
{
    QStringList out;
    for (const auto &[rect, text] : box.tickLabels)
        out.append(text);
    return out;
}
} // namespace

TEST_F(LayoutFixture, VerticalColorBarHasItsValuesAndEndCaps)
{
    ClassicStyle style;
    const QFontMetrics fm(style.itemFont());
    auto layout = LegendLayout::compute(
        {heading(QStringLiteral("Depth"), 1), rampEntry(QString(), true)}, style);
    const auto &box = layout.boxes[1];
    EXPECT_EQ(box.barRect.size(), QSizeF(14, 120));
    EXPECT_EQ(tickTexts(box),
              (QStringList{QStringLiteral("0 m"), QStringLiteral("2.5 m"), QStringLiteral("5 m"),
                           QStringLiteral("7.5 m"), QStringLiteral("10 m")}));
    // High values at the top: 0 at the bottom of the bar, 10 at the top.
    EXPECT_DOUBLE_EQ(box.tickLabels.first().first.center().y(), box.barRect.bottom());
    EXPECT_DOUBLE_EQ(box.tickLabels.last().first.center().y(), box.barRect.top());
    EXPECT_GT(box.tickLabels.first().first.left(), box.barRect.right());
    // The caps point away from the bar: above-range at the top, below-range at the bottom.
    ASSERT_FALSE(box.capAbove.isEmpty());
    ASSERT_FALSE(box.capBelow.isEmpty());
    EXPECT_LT(box.capAbove.boundingRect().top(), box.barRect.top());
    EXPECT_GT(box.capBelow.boundingRect().bottom(), box.barRect.bottom());
    const int cap = qRound(14 * 0.8);
    EXPECT_EQ(box.rect.height(),
              std::max(cap, fm.height() / 2) + 120 + std::max(cap, fm.height() - fm.height() / 2));

    // Low at the top, no caps without below/above colors, fewer values.
    style.setRampHighAtTop(false);
    style.setRampTickCount(3);
    layout = LegendLayout::compute(
        {heading(QStringLiteral("Depth"), 1), rampEntry(QString(), false)}, style);
    const auto &low = layout.boxes[1];
    EXPECT_EQ(tickTexts(low).size(), 3);
    EXPECT_DOUBLE_EQ(low.tickLabels.first().first.center().y(), low.barRect.top());
    EXPECT_TRUE(low.capAbove.isEmpty());
    EXPECT_TRUE(low.capBelow.isEmpty());
}

TEST_F(LayoutFixture, HorizontalColorBarValuesNeverOverlap)
{
    // A pollutant bar: every value carries its units, on bars too short for five of them.
    LegendEntry bar = rampEntry(QString(), false);
    auto spec = std::make_shared<OpenSWMM::Render::LegendRampSpec>(*bar.ramp);
    spec->lo = 0.5;
    spec->hi = 25;
    spec->unitsSuffix = QStringLiteral(" [MG/L]");
    bar.ramp = spec;

    ClassicStyle style;
    style.setRampOrientation(LegendOverlayStyle::RampOrientation::Horizontal);
    for (const int length : {40, 120, 240, 600}) {
        style.setRampLength(length);
        const auto layout = LegendLayout::compute({heading(QStringLiteral("2D"), 1), bar}, style);
        const auto &box = layout.boxes[1];
        ASSERT_GE(box.tickLabels.size(), 2) << length;
        EXPECT_EQ(tickTexts(box).first(), QStringLiteral("0.5 [MG/L]"));
        EXPECT_EQ(tickTexts(box).last(), QStringLiteral("25 [MG/L]"));
        const QRectF content(QPointF(), layout.contentSize);
        for (int i = 0; i < box.tickLabels.size(); ++i) {
            const QRectF rect = box.tickLabels[i].first;
            EXPECT_TRUE(content.contains(rect)) << length << " value " << i;
            if (i > 0)
                EXPECT_GT(rect.left(), box.tickLabels[i - 1].first.right()) << length;
        }
        // The ends line up with the bar's ends, and a mark goes with every value.
        EXPECT_EQ(box.tickLabels.first().first.left(), box.barRect.left()) << length;
        if (length >= 240)
            EXPECT_NEAR(box.tickLabels.last().first.right(), box.barRect.right(), 1.0) << length;
        EXPECT_EQ(box.tickMarks.size(), box.tickLabels.size()) << length;
    }
    EXPECT_EQ(tickTexts(LegendLayout::compute({bar}, style).boxes[0]).size(), 5); // 600 px
}

TEST_F(LayoutFixture, HorizontalColorBarNumberFormatsAndTitle)
{
    ClassicStyle style;
    style.setRampOrientation(LegendOverlayStyle::RampOrientation::Horizontal);
    style.setRampLength(200);
    style.setRampNumberFormat(LegendOverlayStyle::NumberFormat::Fixed);
    style.setRampDecimals(1);
    const QFontMetrics fm(style.itemFont());
    auto layout = LegendLayout::compute(
        {heading(QStringLiteral("Depth"), 1), rampEntry(QStringLiteral("Water depth"), true)},
        style);
    const auto &box = layout.boxes[1];
    EXPECT_EQ(box.barRect.size(), QSizeF(200, 14));
    EXPECT_EQ(tickTexts(box).first(), QStringLiteral("0.0 m"));
    EXPECT_EQ(tickTexts(box).last(), QStringLiteral("10.0 m"));
    // The end values line up with the bar's ends, the others are centered under their ticks
    // (their boxes have 1 px of slack).
    EXPECT_EQ(box.tickLabels.first().first.left(), box.barRect.left());
    EXPECT_NEAR(box.tickLabels.last().first.right(), box.barRect.right(), 1.0);
    EXPECT_EQ(tickTexts(box), (QStringList{QStringLiteral("0.0 m"), QStringLiteral("5.0 m"),
                                           QStringLiteral("10.0 m")})); // five would touch
    EXPECT_NEAR(box.tickLabels[1].first.center().x(), box.barRect.center().x(), 1.0);
    EXPECT_GT(box.tickLabels.first().first.top(), box.barRect.bottom());
    // The title is above the bar.
    EXPECT_EQ(box.lines, QStringList{QStringLiteral("Water depth")});
    EXPECT_LE(box.textRect.bottom(), box.barRect.top());
    EXPECT_EQ(box.barRect.top(), box.rect.top() + fm.height() + 2);

    style.setRampNumberFormat(LegendOverlayStyle::NumberFormat::Scientific);
    EXPECT_EQ(style.formatRampValue(1500), QStringLiteral("1.5e+03"));
    style.setRampNumberFormat(LegendOverlayStyle::NumberFormat::Auto);
    EXPECT_EQ(style.formatRampValue(2.5), QStringLiteral("2.5"));
    EXPECT_EQ(style.formatRampValue(123456), QStringLiteral("1.235e+05"));
}

namespace
{
/** A pollutant's color bar as the 2D results layer describes it, over 0.5 .. 25. */
OpenSWMM::Render::LegendRampSpec tracerSpec()
{
    OpenSWMM::Render::LegendRampSpec spec = *rampEntry(QString(), false).ramp;
    spec.lo = 0.5;
    spec.hi = 25;
    spec.title = QStringLiteral("Tracer");
    spec.units = QStringLiteral("MG/L");
    spec.unitsSuffix = QStringLiteral(" [MG/L]");
    spec.openTop = true;
    return spec;
}

LegendEntry barEntry(const OpenSWMM::Render::LegendRampSpec &spec, const LegendOverlayStyle &style)
{
    LegendEntry e = rampEntry(LegendLayout::rampTitle(spec, style), false);
    e.ramp = std::make_shared<OpenSWMM::Render::LegendRampSpec>(spec);
    return e;
}

QStringList barTexts(const OpenSWMM::Render::LegendRampSpec &spec, const LegendOverlayStyle &style)
{
    const auto box = LegendLayout::compute({barEntry(spec, style)}, style).boxes[0];
    return box.lines + tickTexts(box);
}

void useNamedEnds(LegendOverlayStyle &style)
{
    style.setRampShowTitle(true);
    style.setRampUnitsInTitle(true);
    style.setRampValueLabels(LegendOverlayStyle::ValueLabels::Ends);
    style.setRampOpenEndText(true);
}
} // namespace

TEST_F(LayoutFixture, ColorBarNameHasTheUnitsOnce)
{
    ClassicStyle style;
    useNamedEnds(style);
    auto spec = tracerSpec();
    EXPECT_EQ(barTexts(spec, style),
              (QStringList{QStringLiteral("Tracer, mg/L"), QStringLiteral("0.5"),
                           QStringLiteral("25 and above")}));

    // Units after the values instead; and where there is no name to carry them.
    const QStringList atValues{QStringLiteral("0.5 [MG/L]"), QStringLiteral("25 [MG/L] and above")};
    style.setRampUnitsInTitle(false);
    EXPECT_EQ(barTexts(spec, style), QStringList{QStringLiteral("Tracer")} + atValues);
    style.setRampUnitsInTitle(true);
    style.setRampShowTitle(false);
    EXPECT_EQ(barTexts(spec, style), atValues);

    // The layer's own number format with its own units: they stay on the values.
    style.setRampShowTitle(true);
    OpenSWMM::Render::NumberLabelFormat numbers;
    numbers.suffix = QStringLiteral(" ppm");
    spec.numbers = numbers;
    EXPECT_EQ(barTexts(spec, style),
              (QStringList{QStringLiteral("Tracer"), QStringLiteral("0.5 ppm"),
                           QStringLiteral("25 ppm and above")}));
    spec.numbers.reset();

    // How units read in a name. "1" is how result files write "no unit".
    for (const auto &[units, title] : {std::pair{"UG/L", "Tracer, \u00b5g/L"},
                                       std::pair{"ft", "Tracer, ft"}, std::pair{"1", "Tracer"}}) {
        spec.units = QString::fromLatin1(units);
        EXPECT_EQ(barTexts(spec, style).first(), QString::fromUtf8(title));
    }
    spec.units.clear();
    spec.unitsSuffix.clear();
    EXPECT_EQ(barTexts(spec, style),
              (QStringList{QStringLiteral("Tracer"), QStringLiteral("0.5"),
                           QStringLiteral("25 and above")}));
}

TEST_F(LayoutFixture, AndAboveOnlyWhenHigherValuesTakeTheTopColor)
{
    ClassicStyle style;
    useNamedEnds(style);
    auto spec = tracerSpec();
    spec.openTop = false;
    EXPECT_EQ(barTexts(spec, style).last(), QStringLiteral("25"));
    spec.openTop = true;
    EXPECT_EQ(barTexts(spec, style).last(), QStringLiteral("25 and above"));
    style.setRampOpenEndText(false);
    EXPECT_EQ(barTexts(spec, style).last(), QStringLiteral("25"));

    // On a vertical bar the text is at the high end too.
    style.setRampOpenEndText(true);
    style.setRampOrientation(LegendOverlayStyle::RampOrientation::Vertical);
    const auto box = LegendLayout::compute({barEntry(spec, style)}, style).boxes[0];
    EXPECT_EQ(box.tickLabels.last().second, QStringLiteral("25 and above"));
    EXPECT_DOUBLE_EQ(box.tickLabels.last().first.center().y(), box.barRect.top());
}

TEST_F(LayoutFixture, EndValuesStayInsideTheBarsWidth)
{
    ClassicStyle style;
    useNamedEnds(style);
    style.setRampOrientation(LegendOverlayStyle::RampOrientation::Horizontal);
    style.setRampLength(240);
    style.setRampTickCount(5); // for evenly spaced values only
    style.setRampTitleSpacing(7);
    QFont big = style.rampTitleFont();
    big.setPointSizeF(16);
    big.setBold(true);
    style.setRampTitleFont(big);
    const auto layout = LegendLayout::compute({barEntry(tracerSpec(), style)}, style);
    const auto &box = layout.boxes[0];
    ASSERT_EQ(box.tickLabels.size(), 2);
    EXPECT_EQ(box.tickLabels.first().first.left(), box.barRect.left());
    EXPECT_NEAR(box.tickLabels.last().first.right(), box.barRect.right(), 1.0);
    EXPECT_EQ(layout.contentSize.width(), style.marginLeft() + 240 + style.marginRight());
    // The name is measured in its own font, the space below it is the style's.
    EXPECT_EQ(box.barRect.top() - box.rect.top(), QFontMetrics(big).height() + 7);

    // A layer's own choice wins over the legend's.
    LegendEntry own = barEntry(tracerSpec(), style);
    own.rampSettings.valueLabels = 1;
    own.rampSettings.length = 600;
    EXPECT_EQ(LegendLayout::compute({own}, style).boxes[0].tickLabels.size(), 5);
    style.setRampValueLabels(LegendOverlayStyle::ValueLabels::Even);
    own.rampSettings = {};
    own.rampSettings.valueLabels = 0;
    EXPECT_EQ(LegendLayout::compute({own}, style).boxes[0].tickLabels.size(), 2);

    // A legend made narrower than the bar shortens the bar instead of cutting it off.
    const auto narrow = LegendLayout::compute({own}, style, 180);
    const QRectF content(QPointF(), narrow.contentSize);
    EXPECT_EQ(narrow.boxes[0].barRect.width(), 180 - style.marginLeft() - style.marginRight());
    EXPECT_TRUE(content.contains(narrow.boxes[0].tickLabels.last().first));
}

TEST_F(LayoutFixture, TheCardLookHoldsItsBar)
{
    const LegendOverlayStyle style;
    const auto layout = LegendLayout::compute({barEntry(tracerSpec(), style)}, style);
    const auto &box = layout.boxes[0];
    EXPECT_EQ(box.lines + tickTexts(box),
              (QStringList{QStringLiteral("Tracer, mg/L"), QStringLiteral("0.5"),
                           QStringLiteral("25 and above")}));
    EXPECT_FALSE(box.barVertical);
    EXPECT_EQ(box.barRect.size(), QSizeF(240, 12));
    EXPECT_TRUE(box.tickMarks.isEmpty());
    // 14 px of card on every side (the last row's spacing is part of the bottom margin).
    EXPECT_EQ(layout.contentSize.width(), 14 + 240 + 14);
    EXPECT_EQ(box.rect.topLeft(), QPointF(14, 14));
    EXPECT_EQ(layout.contentSize.height() - box.rect.bottom(), 14);
}

TEST_F(LayoutFixture, ALongBarTitleWrapsAndKeepsItsUnits)
{
    auto spec = tracerSpec();
    spec.title = QStringLiteral("Groundwater — TRACER — unsaturated concentration");
    const LegendOverlayStyle card;
    auto layout = LegendLayout::compute({barEntry(spec, card)}, card);
    auto lines = layout.boxes[0].lines;
    EXPECT_GT(lines.size(), 1);
    EXPECT_EQ(lines.join(QLatin1Char(' ')),
              QStringLiteral("Groundwater — TRACER — unsaturated concentration, mg/L"));
    // Never "mg/" and "L", whatever the width.
    for (int length = 100; length <= 400; length += 5) {
        LegendOverlayStyle sized;
        sized.setRampLength(length);
        sized.setMaxLabelWidth(length);
        const auto at = LegendLayout::compute({barEntry(spec, sized)}, sized).boxes[0].lines;
        EXPECT_TRUE(at.last().endsWith(QStringLiteral("mg/L"))) << length;
    }
    EXPECT_GE(layout.boxes[0].barRect.top(), layout.boxes[0].textRect.bottom());
    EXPECT_EQ(layout.boxes[0].barRect.width(), 240);
    // Classic shortens a renamed bar's text, as it always did.
    const ClassicStyle classic;
    auto renamed = barEntry(spec, classic);
    renamed.label = QString(200, QLatin1Char('x'));
    layout = LegendLayout::compute({renamed}, classic);
    EXPECT_EQ(layout.boxes[0].lines.size(), 1);
    EXPECT_TRUE(layout.boxes[0].lines.first().endsWith(QStringLiteral("…")));
}
