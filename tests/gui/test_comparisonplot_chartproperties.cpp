/**
 * @file      test_comparisonplot_chartproperties.cpp
 * @brief     Tests for comparisonplot chartproperties.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Slice AT.3 — pins ChartProperties' wrapper semantics:
 *   - Y-range setters apply to the chart's first vertical axis
 *   - Gridline toggles propagate to QAbstractAxis::isGridLineVisible
 *   - Title text / font setters apply to QChart
 *   - Chart theme enum round-trips
 *   - The wrapper survives chart deletion (setters become no-ops)
 *
 * Self-contained: links chartproperties.cpp + Qt6 Charts.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "plot/chartproperties.h"
#include "plot/meshprofileplotoptions.h"
#include "plot/profileplotoptions.h"
#include "plot/utctimeaxis.h"
#include "ui/delegates/numberformatpropertydelegate.h"
#include "ui/dialogs/chartpropertiesdialog.h"

#include <qpropertyitemdelegate.h>
#include <qpropertymodel.h>

#include <QChart>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFont>
#include <QLineSeries>
#include <QLegend>
#include <QObject>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTest>
#include <QTreeView>
#include <QValueAxis>

#include <memory>

using openswmmvis::plot::ChartProperties;
using openswmmvis::plot::NumberFormat;
using openswmmvis::plot::NumberFormatMode;

class TestComparisonPlotChartProperties : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void yRangeSettersApplyToAxis();
    void gridlineTogglesPropagate();
    void titleTextRoundTrips();
    void chartThemeEnumRoundTrips();
    void setterAreNoOpsAfterChartDeleted();
    void dialogUsesQPropertyModelDelegate();
    void statisticsNumberFormatRoundTripsThroughPropertySurface();
    void xLabelFormatSkipsUtcTimeAxis();
    void legendPositionAppliesThroughProperties();
    void legendPositionRowIsAChoice();
    void newChartsDefaultToGeneralFormat();
    void generalAxisFollowsItsTicks();
    void numberFormatRowsUseTheirEditors();
    void profileOptionsOfferTheFormatEditors();

private:
    /** @brief Allocate a two-point chart with numeric X/Y ranges 0..1 and 0..10.
     * @return New chart owning its series and axes; the caller must delete it or transfer it to a chart view. */
    QChart *makeChart()
    {
        auto *chart = new QChart;
        auto *series = new QLineSeries;
        series->append(0.0, 0.0);
        series->append(1.0, 10.0);
        chart->addSeries(series);
        auto *xAxis = new QValueAxis;
        xAxis->setRange(0.0, 1.0);
        auto *yAxis = new QValueAxis;
        yAxis->setRange(0.0, 10.0);
        chart->addAxis(xAxis, Qt::AlignBottom);
        chart->addAxis(yAxis, Qt::AlignLeft);
        series->attachAxis(xAxis);
        series->attachAxis(yAxis);
        return chart;
    }
};

/** @brief Verify reflected legend-position changes update alignment, emit only on change and remain callable after chart deletion. */
void TestComparisonPlotChartProperties::legendPositionAppliesThroughProperties()
{
    auto *chart = makeChart();
    chart->legend()->setAlignment(Qt::AlignTop);
    ChartProperties props(chart);
    QCOMPARE(props.legendPosition(), ChartProperties::Top);
    QVERIFY(props.metaObject()->indexOfProperty("legendPosition") >= 0);
    QCOMPARE(props.displayLabelFor("legendPosition"), QString("Legend — Position"));
    QSignalSpy changed(&props, &ChartProperties::legendPositionChanged);
    const Qt::Alignment alignments[] = {Qt::AlignTop, Qt::AlignBottom, Qt::AlignLeft,
                                        Qt::AlignRight};
    for (int position : {1, 2, 3, 0}) {
        const auto value = static_cast<ChartProperties::LegendPosition>(position);
        QVERIFY(props.setProperty("legendPosition", QVariant::fromValue(value)));
        QCOMPARE(props.legendPosition(), value);
        QCOMPARE(chart->legend()->alignment(), alignments[position]);
    }
    QCOMPARE(changed.count(), 4);
    props.setLegendPosition(ChartProperties::Top);
    QCOMPARE(changed.count(), 4);
    delete chart;
    props.setLegendPosition(ChartProperties::Bottom);
    QCOMPARE(props.legendPosition(), ChartProperties::Bottom);
}

/** @brief Verify Y-range properties update the first numeric vertical axis and emit one signal per changed endpoint. */
void TestComparisonPlotChartProperties::yRangeSettersApplyToAxis()
{
    auto *chart = makeChart();
    ChartProperties props(chart);

    QSignalSpy minSpy(&props, &ChartProperties::yMinChanged);
    QSignalSpy maxSpy(&props, &ChartProperties::yMaxChanged);

    props.setYMin(2.5);
    props.setYMax(7.5);
    QCOMPARE(props.yMin(), 2.5);
    QCOMPARE(props.yMax(), 7.5);

    auto *yAxis = qobject_cast<QValueAxis *>(chart->axes(Qt::Vertical).first());
    QVERIFY(yAxis);
    QCOMPARE(yAxis->min(), 2.5);
    QCOMPARE(yAxis->max(), 7.5);

    QCOMPARE(minSpy.count(), 1);
    QCOMPARE(maxSpy.count(), 1);
    delete chart;
}

/** @brief Verify both horizontal and vertical grid visibility follow wrapper toggles. */
void TestComparisonPlotChartProperties::gridlineTogglesPropagate()
{
    auto *chart = makeChart();
    ChartProperties props(chart);

    props.setXGridVisible(false);
    props.setYGridVisible(false);
    QVERIFY(!chart->axes(Qt::Horizontal).first()->isGridLineVisible());
    QVERIFY(!chart->axes(Qt::Vertical).first()->isGridLineVisible());

    props.setXGridVisible(true);
    props.setYGridVisible(true);
    QVERIFY(chart->axes(Qt::Horizontal).first()->isGridLineVisible());
    QVERIFY(chart->axes(Qt::Vertical).first()->isGridLineVisible());
    delete chart;
}

/** @brief Verify chart title property writes through and repeating the same title emits no additional signal. */
void TestComparisonPlotChartProperties::titleTextRoundTrips()
{
    auto *chart = makeChart();
    ChartProperties props(chart);

    QSignalSpy spy(&props, &ChartProperties::titleTextChanged);
    props.setTitleText(QStringLiteral("Custom"));
    QCOMPARE(props.titleText(), QStringLiteral("Custom"));
    QCOMPARE(chart->title(), QStringLiteral("Custom"));
    QCOMPARE(spy.count(), 1);

    // Same value — no signal.
    props.setTitleText(QStringLiteral("Custom"));
    QCOMPARE(spy.count(), 1);
    delete chart;
}

/** @brief Verify selecting Dark updates both stored wrapper theme and QChart theme. */
void TestComparisonPlotChartProperties::chartThemeEnumRoundTrips()
{
    auto *chart = makeChart();
    ChartProperties props(chart);

    const int dark = static_cast<int>(QChart::ChartThemeDark);
    props.setChartTheme(dark);
    QCOMPARE(props.chartTheme(), dark);
    QCOMPARE(static_cast<int>(chart->theme()), dark);
    delete chart;
}

/** @brief Verify setting range/title after chart deletion does not dereference the deleted chart and the guarded chart pointer is null. */
void TestComparisonPlotChartProperties::setterAreNoOpsAfterChartDeleted()
{
    auto *chart = makeChart();
    ChartProperties props(chart);
    delete chart;

    // QPointer goes null; setters must not crash.
    props.setYMin(99.0);
    props.setYMax(101.0);
    props.setTitleText(QStringLiteral("x"));
    QCOMPARE(props.chart(), nullptr);
}

/** @brief Verify the chart-properties dialog installs QPropertyModel and QPropertyItemDelegate. */
void TestComparisonPlotChartProperties::dialogUsesQPropertyModelDelegate()
{
    auto *chart = makeChart();
    openswmmvis::ui::ChartPropertiesDialog dlg(new ChartProperties(chart));

    auto *tree = dlg.findChild<QTreeView *>();
    QVERIFY(tree);
    QVERIFY(qobject_cast<QPropertyModel *>(tree->model()));
    QVERIFY(qobject_cast<QPropertyItemDelegate *>(tree->itemDelegate()));

    delete chart;
}

/** @brief Verify the statistics format is three grid rows (format, decimals, custom spec) that round-trip mode, precision and custom text. */
void TestComparisonPlotChartProperties::statisticsNumberFormatRoundTripsThroughPropertySurface()
{
    auto *chart = makeChart();
    ChartProperties props(chart);

    // Owner request 2026-12-05: the format is chosen in a combo, the digit
    // count in a spin box and the printf spec in an editable combo, so each
    // is its own grid row; the combined preset row is gone.
    QVERIFY(props.metaObject()->indexOfProperty("statisticsFormatPreset") < 0);
    QVERIFY(props.metaObject()->indexOfProperty("statisticsFormatMode") >= 0);
    QVERIFY(props.metaObject()->indexOfProperty("statisticsPrecision") >= 0);
    QVERIFY(props.metaObject()->indexOfProperty("statisticsFormat") >= 0);
    QCOMPARE(props.displayLabelFor(QStringLiteral("statisticsFormatMode")),
             QStringLiteral("Statistics — Number format"));
    QCOMPARE(props.displayLabelFor(QStringLiteral("statisticsPrecision")),
             QStringLiteral("Statistics — Decimals"));
    QCOMPARE(props.displayLabelFor(QStringLiteral("statisticsFormat")),
             QStringLiteral("Statistics — Custom format"));

    props.setStatisticsFormatMode(ChartProperties::SignificantFigures);
    props.setStatisticsPrecision(4);
    props.setStatisticsFormat(QStringLiteral("%.3g ft"));

    auto format = props.statisticsNumberFormat();
    QCOMPARE(static_cast<int>(format.mode), static_cast<int>(NumberFormatMode::SignificantFigures));
    QCOMPARE(format.count, 4);
    QCOMPARE(format.custom, QStringLiteral("%.3g ft"));

    props.setStatisticsNumberFormat(
        NumberFormat{NumberFormatMode::Decimals, 2, QStringLiteral("%.2f")});
    format = props.statisticsNumberFormat();
    QCOMPARE(static_cast<int>(format.mode), static_cast<int>(NumberFormatMode::Decimals));
    QCOMPARE(format.count, 2);
    QCOMPARE(format.custom, QStringLiteral("%.2f"));

    delete chart;
}

/** @brief Verify numeric X formatting leaves UTC calendar labels untouched while numeric Y labels receive the requested format. */
void TestComparisonPlotChartProperties::xLabelFormatSkipsUtcTimeAxis()
{
    // Issue #11: UtcTimeAxis derives from QCategoryAxis → QValueAxis, so the
    // "is a QValueAxis" test that routes printf label specs would stamp the
    // X spec over its date labels unless ChartProperties skips it explicitly
    // (QDateTimeAxis was skipped only by accident of its hierarchy).
    auto *chart = new QChart;
    auto *series = new QLineSeries;
    const QDateTime t0(QDate(2026, 1, 1), QTime(0, 0), Qt::UTC);
    const QDateTime t1 = t0.addDays(1);
    series->append(static_cast<qreal>(t0.toMSecsSinceEpoch()), 0.0);
    series->append(static_cast<qreal>(t1.toMSecsSinceEpoch()), 10.0);
    chart->addSeries(series);
    auto *xAxis = new openswmmvis::plot::UtcTimeAxis;
    xAxis->setFormat(QStringLiteral("yyyy-MM-dd HH:mm"));
    xAxis->setTickCount(3);
    auto *yAxis = new QValueAxis;
    yAxis->setRange(0.0, 10.0);
    chart->addAxis(xAxis, Qt::AlignBottom);
    chart->addAxis(yAxis, Qt::AlignLeft);
    series->attachAxis(xAxis);
    series->attachAxis(yAxis);
    xAxis->setRange(t0, t1);
    const QStringList dates{QStringLiteral("2026-01-01 00:00"), QStringLiteral("2026-01-01 12:00"),
                            QStringLiteral("2026-01-02 00:00")};
    QCOMPARE(xAxis->categoriesLabels(), dates);

    ChartProperties props(chart);
    props.setXLabelFormatMode(ChartProperties::Decimals);
    props.setXLabelPrecision(3);
    props.setYLabelFormatMode(ChartProperties::Decimals);
    props.setYLabelPrecision(3);

    QCOMPARE(xAxis->categoriesLabels(), dates);
    QVERIFY2(
        xAxis->labelFormat().isEmpty(),
        qPrintable(QStringLiteral("time axis got a numeric spec: %1").arg(xAxis->labelFormat())));
    QCOMPARE(yAxis->labelFormat(), QStringLiteral("%.3f"));
    delete chart;
}

namespace
{

/** @brief Find the value cell of the grid row whose label is \a label.
 *  @return Column-1 index, or an invalid index when no row carries the label. */
QModelIndex valueCell(QAbstractItemModel *model, const QString &label,
                      const QModelIndex &parent = {})
{
    for (int row = 0; row < model->rowCount(parent); ++row) {
        const QModelIndex name = model->index(row, 0, parent);
        if (name.data().toString() == label)
            return model->index(row, 1, parent);
        const QModelIndex inner = valueCell(model, label, name);
        if (inner.isValid())
            return inner;
    }
    return {};
}

/** @brief The editor itself or the first child of type W inside it. */
template <class W> W *editorAs(QWidget *editor)
{
    if (auto *w = qobject_cast<W *>(editor))
        return w;
    return editor ? editor->findChild<W *>() : nullptr;
}

} // namespace

/** @brief Isolate the preferences store so chart defaults come from the application defaults. */
void TestComparisonPlotChartProperties::initTestCase()
{
    // Before anything calls PreferencesManager::instance(): its QSettings binds
    // to these at that first call (pattern from test_preferencesdialog_roundtrip).
    QCoreApplication::setOrganizationName(QStringLiteral("openswmm-test"));
    QCoreApplication::setApplicationName(QStringLiteral("test_comparisonplot_chartproperties"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    const QString dir = QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")))
                            .filePath(QStringLiteral("chartproperties_settings"));
    QDir().mkpath(dir);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir);
    QSettings s;
    s.clear();
    s.sync();
}

/** @brief Verify a new chart labels its value axes with the General format: one decimal count per
 *  axis, the fewest at which every tick prints exactly (owner, 2026-12-06). */
void TestComparisonPlotChartProperties::newChartsDefaultToGeneralFormat()
{
    auto *chart = makeChart();
    ChartProperties props(chart);
    QCOMPARE(props.xLabelFormatMode(), ChartProperties::General);
    QCOMPARE(props.yLabelFormatMode(), ChartProperties::General);
    QCOMPARE(props.statisticsFormatMode(), ChartProperties::General);
    QCOMPARE(props.yLabelFormat(), QStringLiteral("%g")); // what Custom starts from
    // Five ticks each: x 0 | 0.25 | 0.5 | 0.75 | 1, y 0 | 2.5 | 5 | 7.5 | 10.
    QCOMPARE(qobject_cast<QValueAxis *>(chart->axes(Qt::Horizontal).first())->labelFormat(),
             QStringLiteral("%.2f"));
    QCOMPARE(qobject_cast<QValueAxis *>(chart->axes(Qt::Vertical).first())->labelFormat(),
             QStringLiteral("%.1f"));
    delete chart;
}

/** @brief Verify a General axis prints one decimal count, just enough for its ticks, follows range
 *  changes, and stops following once another format is chosen. */
void TestComparisonPlotChartProperties::generalAxisFollowsItsTicks()
{
    auto *chart = makeChart();
    ChartProperties props(chart);
    auto *yAxis = qobject_cast<QValueAxis *>(chart->axes(Qt::Vertical).first());
    QVERIFY(yAxis);
    yAxis->setTickCount(5);
    yAxis->setRange(0.0, 4.905988); // ticks 1.226497 apart
    QCOMPARE(yAxis->labelFormat(), QStringLiteral("%.2f"));
    yAxis->setRange(0.0, 21.0); // 0 / 5.25 / 10.5 / 15.75 / 21
    QCOMPARE(yAxis->labelFormat(), QStringLiteral("%.2f"));
    yAxis->setRange(0.0, 20.0); // 0 / 5 / 10 / 15 / 20
    QCOMPARE(yAxis->labelFormat(), QStringLiteral("%.0f"));
    yAxis->setTickCount(7);
    yAxis->setRange(0.0, 0.05775);
    QCOMPARE(yAxis->labelFormat(), QStringLiteral("%.4f"));

    props.setYLabelFormatMode(ChartProperties::Decimals);
    props.setYLabelPrecision(1);
    QCOMPARE(yAxis->labelFormat(), QStringLiteral("%.1f"));
    yAxis->setRange(0.0, 4.905988);
    QCOMPARE(yAxis->labelFormat(), QStringLiteral("%.1f"));
    delete chart;
}

/** @brief Verify the grid edits the format in a labeled combo, the digits in a 0-10 spin box and
 *  the custom spec in an editable combo, and that each editor writes through to the axis. */
void TestComparisonPlotChartProperties::numberFormatRowsUseTheirEditors()
{
    auto *chart = makeChart();
    auto *props = new ChartProperties(chart);
    openswmmvis::ui::ChartPropertiesDialog dlg(props);
    auto *tree = dlg.findChild<QTreeView *>();
    QVERIFY(tree);
    auto *delegate =
        qobject_cast<openswmmvis::ui::NumberFormatPropertyDelegate *>(tree->itemDelegate());
    QVERIFY(delegate);
    QAbstractItemModel *model = tree->model();
    QStyleOptionViewItem option;
    auto *yAxis = qobject_cast<QValueAxis *>(chart->axes(Qt::Vertical).first());

    const QModelIndex mode = valueCell(model, QStringLiteral("Y Axis — Number format"));
    const QModelIndex digits = valueCell(model, QStringLiteral("Y Axis — Decimals"));
    const QModelIndex spec = valueCell(model, QStringLiteral("Y Axis — Custom format"));
    QVERIFY(mode.isValid() && digits.isValid() && spec.isValid());

    // Format: a combo of readable choices, General (%g) first.
    QWidget *modeEditor = delegate->createEditor(tree->viewport(), option, mode);
    auto *modeCombo = editorAs<QComboBox>(modeEditor);
    QVERIFY(modeCombo);
    QVERIFY(!modeCombo->isEditable());
    QStringList labels;
    for (int i = 0; i < modeCombo->count(); ++i)
        labels << modeCombo->itemText(i);
    QCOMPARE(labels,
             (QStringList{QStringLiteral("General (%g)"), QStringLiteral("Decimals"),
                          QStringLiteral("Significant figures"), QStringLiteral("Scientific"),
                          QStringLiteral("Engineering"), QStringLiteral("Thousands separators"),
                          QStringLiteral("Custom")}));
    delegate->setEditorData(modeEditor, mode);
    QCOMPARE(modeCombo->currentText(), QStringLiteral("General (%g)"));
    modeCombo->setCurrentIndex(modeCombo->findText(QStringLiteral("Decimals")));
    delegate->setModelData(modeEditor, model, mode);
    QCOMPARE(props->yLabelFormatMode(), ChartProperties::Decimals);
    delete modeEditor;

    // Decimals: a spin box bounded to the digits a format can use.
    QWidget *digitsEditor = delegate->createEditor(tree->viewport(), option, digits);
    auto *spin = editorAs<QSpinBox>(digitsEditor);
    QVERIFY(spin);
    QCOMPARE(spin->minimum(), 0);
    QCOMPARE(spin->maximum(), 10);
    delegate->setEditorData(digitsEditor, digits);
    QCOMPARE(spin->value(), props->yLabelPrecision());
    spin->setValue(4);
    delegate->setModelData(digitsEditor, model, digits);
    QCOMPARE(props->yLabelPrecision(), 4);
    QCOMPARE(yAxis->labelFormat(), QStringLiteral("%.4f"));
    delete digitsEditor;

    // Custom format: an editable combo of printf specs, %g first; typed text is kept.
    QWidget *specEditor = delegate->createEditor(tree->viewport(), option, spec);
    auto *specCombo = editorAs<QComboBox>(specEditor);
    QVERIFY(specCombo);
    QVERIFY(specCombo->isEditable());
    QCOMPARE(specCombo->itemText(0), QStringLiteral("%g"));
    QVERIFY(specCombo->findText(QStringLiteral("%.2f")) >= 0);
    QVERIFY(specCombo->findText(QStringLiteral("%.3e")) >= 0);
    delegate->setEditorData(specEditor, spec);
    QCOMPARE(specCombo->currentText(), QStringLiteral("%g"));
    specCombo->setEditText(QStringLiteral("%.1f m"));
    delegate->setModelData(specEditor, model, spec);
    QCOMPARE(props->yLabelFormat(), QStringLiteral("%.1f m"));
    QCOMPARE(yAxis->labelFormat(), QStringLiteral("%.4f")); // still Decimals
    props->setYLabelFormatMode(ChartProperties::Custom);
    QCOMPARE(yAxis->labelFormat(), QStringLiteral("%.1f m"));
    delete specEditor;

    // Rows outside the number format keep the stock editors.
    const QModelIndex title = valueCell(model, QStringLiteral("Title — Text"));
    QVERIFY(title.isValid());
    QWidget *titleEditor = delegate->createEditor(tree->viewport(), option, title);
    QVERIFY(!editorAs<QSpinBox>(titleEditor) && !editorAs<QComboBox>(titleEditor));
    delete titleEditor;

    dlg.close();
    delete chart;
}

/**
 * @brief The Legend — Position row opens a list of the four positions, not a plain value.
 * @note The enum is written unqualified in Q_PROPERTY: Qt resolves a "ChartProperties::" scope
 *   by bare class name, which misses this namespaced class.
 */
void TestComparisonPlotChartProperties::legendPositionRowIsAChoice()
{
    auto *chart = makeChart();
    auto *props = new ChartProperties(chart);
    openswmmvis::ui::ChartPropertiesDialog dlg(props);
    auto *tree = dlg.findChild<QTreeView *>();
    QVERIFY(tree);
    const QModelIndex cell = valueCell(tree->model(), QStringLiteral("Legend — Position"));
    QVERIFY(cell.isValid());
    QStyleOptionViewItem option;
    std::unique_ptr<QWidget> editor(
        tree->itemDelegate()->createEditor(tree->viewport(), option, cell));
    tree->itemDelegate()->setEditorData(editor.get(), cell);
    auto *combo = editorAs<QComboBox>(editor.get());
    QVERIFY2(combo, "the legend position row has no list of positions");
    QStringList items;
    for (int i = 0; i < combo->count(); ++i)
        items << combo->itemText(i);
    QCOMPARE(items, (QStringList{QStringLiteral("Top"), QStringLiteral("Bottom"),
                                 QStringLiteral("Left"), QStringLiteral("Right")}));
    editor.reset();
    dlg.close();
    delete chart;
}

/**
 * @brief The 1D and 2D profile Display Options rows get the same editors: a format combo, a
 *   0-10 spin box and an editable printf combo per axis, and General (%g) is the default.
 */
void TestComparisonPlotChartProperties::profileOptionsOfferTheFormatEditors()
{
    ProfilePlotOptions profile;
    MeshProfilePlotOptions mesh;
    for (QObject *options : {static_cast<QObject *>(&profile), static_cast<QObject *>(&mesh)}) {
        const QString name = QString::fromLatin1(options->metaObject()->className());
        QPropertyModel model(nullptr);
        model.setData(QVariant::fromValue<QObject *>(options));
        openswmmvis::ui::NumberFormatPropertyDelegate delegate;
        QWidget host;
        QStyleOptionViewItem option;
        for (const QString axis : {QStringLiteral("X"), QStringLiteral("Y")}) {
            const QModelIndex mode =
                valueCell(&model, axis + QStringLiteral(" Axis — Number format"));
            const QModelIndex digits = valueCell(&model, axis + QStringLiteral(" Axis — Decimals"));
            const QModelIndex spec =
                valueCell(&model, axis + QStringLiteral(" Axis — Custom format"));
            QVERIFY2(mode.isValid() && digits.isValid() && spec.isValid(), qPrintable(name + axis));

            std::unique_ptr<QWidget> modeEditor(delegate.createEditor(&host, option, mode));
            auto *modeCombo = qobject_cast<QComboBox *>(modeEditor.get());
            QVERIFY2(modeCombo, qPrintable(name + axis));
            QCOMPARE(modeCombo->count(), 7);
            delegate.setEditorData(modeEditor.get(), mode);
            QCOMPARE(modeCombo->currentText(), QStringLiteral("General (%g)"));

            std::unique_ptr<QWidget> digitsEditor(delegate.createEditor(&host, option, digits));
            auto *spin = qobject_cast<QSpinBox *>(digitsEditor.get());
            QVERIFY2(spin && spin->maximum() == 10, qPrintable(name + axis));

            std::unique_ptr<QWidget> specEditor(delegate.createEditor(&host, option, spec));
            auto *specCombo = qobject_cast<QComboBox *>(specEditor.get());
            QVERIFY2(specCombo && specCombo->isEditable(), qPrintable(name + axis));
            delegate.setEditorData(specEditor.get(), spec);
            QCOMPARE(specCombo->currentText(), QStringLiteral("%g"));
        }
    }
}

QTEST_MAIN(TestComparisonPlotChartProperties)
#include "test_comparisonplot_chartproperties.moc"
