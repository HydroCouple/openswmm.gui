/**
 * @file test_toolruns.cpp
 * @brief Ownership, overlapping cancellation, staged progress and retained output tests.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "plugins/guiextensionhost.h"
#include "plugins/extensionstateregistry.h"
#include "plugins/extensiontoolruns.h"
#include "ui/panels/toolrunspanel.h"
#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFrame>
#include <QLabel>
#include <QLayout>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTest>
#include <QTextDocument>
#include <QTimer>
#include <QToolButton>
#include <algorithm>
#include <limits>

using namespace openswmmvis;
using namespace OpenSWMM::Sdk;

/** @brief Native host fixture with reviewable settings and copied progress/log observations. */
class ToolRunsTest final : public QObject
{
    Q_OBJECT
    QMainWindow window;
    std::unique_ptr<QSettings> settings;
    std::unique_ptr<ExtensionStateRegistry> registry;
    QList<QUuid> progressIds;
    QStringList progressStages;
    QList<QUuid> finishedIds;
    QStringList logs;
    std::unique_ptr<GuiExtensionHost> host(const QString &id)
    {
        ExtensionUiBridge bridge;
        bridge.progressChanged = [this](const QUuid &id, const QString &, double, const QString &stage) {
            progressIds.append(id);
            progressStages.append(stage);
        };
        bridge.progressFinished = [this](const QUuid &id) { finishedIds.append(id); };
        bridge.logMessage = [this](const QString &, const QString &text) { logs.append(text); };
        return std::make_unique<GuiExtensionHost>(id, CompatibilityManifest{}, &window, nullptr,
            std::move(bridge), settings.get(), nullptr, registry.get());
    }
    IToolRuns *registerTool(GuiExtensionHost *owner,
                            const QString &caption = QStringLiteral("Download"))
    {
        auto *action = new QAction(caption, owner);
        if (!owner->registerAction("download", action))
            return nullptr;
        ToolSpec spec;
        spec.id = "download";
        spec.actionId = "download";
        spec.tags = {"download"};
        if (!owner->registerTool(spec, owner, [](ExtensionHost *) { return new QWidget; }))
            return nullptr;
        return qobject_cast<IToolRuns *>(owner->lifetime());
    }
    /** @brief A History panel's run cards in their order on screen, newest first. */
    static QList<QFrame *> cards(QWidget *panel)
    {
        QList<QFrame *> found;
        for (auto *card : panel->findChildren<QFrame *>(QStringLiteral("toolRunCard")))
            if (card->parentWidget() && card->parentWidget()->layout() &&
                card->parentWidget()->layout()->indexOf(card) >= 0)
                found << card;
        std::sort(found.begin(), found.end(), [](QFrame *a, QFrame *b) {
            auto *layout = a->parentWidget()->layout();
            return layout->indexOf(a) < layout->indexOf(b);
        });
        return found;
    }
    /** @brief The card of one run, or null. */
    static QFrame *card(QWidget *panel, const QUuid &id)
    {
        for (auto *found : cards(panel))
            if (found->property("runId").toUuid() == id)
                return found;
        return nullptr;
    }
    /** @brief The text of a card's named label, or empty. */
    static QString text(QWidget *card, const char *name)
    {
        auto *label = card ? card->findChild<QLabel *>(QString::fromLatin1(name)) : nullptr;
        return label ? label->text() : QString();
    }
    /** @brief A card's output link with the given result title, or null. */
    static QLabel *output(QWidget *card, const QString &title)
    {
        for (auto *label : card->findChildren<QLabel *>(QStringLiteral("toolRunOutput")))
            if (label->property("resultTitle").toString() == title)
                return label;
        return nullptr;
    }
private slots:
    void init()
    {
        QVERIFY(QDir().mkpath(SDK_TOOLRUNS_VERIFICATION_DIRECTORY));
        settings = std::make_unique<QSettings>(
            QStringLiteral(SDK_TOOLRUNS_VERIFICATION_DIRECTORY "/settings.ini"), QSettings::IniFormat);
        settings->clear();
        registry = std::make_unique<ExtensionStateRegistry>();
        progressIds.clear();
        progressStages.clear();
        finishedIds.clear();
        logs.clear();
        if (auto *store = window.findChild<ToolRunStore *>())
            delete store;
    }
    void distinctOwnersAndOverlappingCancellation()
    {
        auto owner = host("test.runs");
        auto foreign = host("test.foreign");
        auto *runs = registerTool(owner.get());
        auto *other = registerTool(foreign.get());
        QVERIFY(runs);
        QVERIFY(other);
        QObject first, second;
        int cancelled = 0;
        const auto a = runs->beginToolRun({"download", "USGS", "site A"}, &first, [&] { ++cancelled; });
        const auto b = runs->beginToolRun({"download", "DEM", "tile B"}, &second);
        QVERIFY(!a.isNull());
        QVERIFY(!b.isNull());
        QVERIFY(a != b);
        QVERIFY(!other->cancelToolRun(a));
        QVERIFY(!other->updateToolRun(a, .5, "foreign"));
        QVERIFY(runs->cancelToolRun(a));
        QVERIFY(runs->cancelToolRun(a));
        QCOMPARE(cancelled, 1);
        QCOMPARE(runs->toolRuns().size(), 2);
        QVERIFY(other->toolRuns().isEmpty());
        auto *store = ToolRunStore::forWindow(&window);
        QVERIFY(store->run(a).cancelRequested);
        QVERIFY(!store->run(b).cancelRequested);
        QVERIFY(!store->remove(b));
        QVERIFY(runs->finishToolRun(a, ToolRunOutcome::Cancelled));
        QVERIFY(!runs->finishToolRun(a, ToolRunOutcome::Succeeded));
        QVERIFY(runs->updateToolRun(b, .9, "Importing"));
        QVERIFY(runs->finishToolRun(b, ToolRunOutcome::Succeeded));
        QCOMPARE(finishedIds.count(a), 1);
        QCOMPARE(finishedIds.count(b), 1);
        QVERIFY(store->remove(a));
    }
    void childProgressIsAttributedAndParentWaitsForImport()
    {
        auto owner = host("test.staged");
        auto *runs = registerTool(owner.get());
        QVERIFY(runs);
        QObject context;
        const auto id = runs->beginToolRun({"download", "Download"}, &context);
        QVERIFY(!id.isNull());
        bool settled = false;
        auto *job = runs->runToolJob(id, "Validate", [](IJobContext &job) {
            job.setProgress(.5, "Validating source");
        }, [&](bool ok, const QString &) { settled = ok; });
        QVERIFY(job);
        QTRY_VERIFY(settled);
        auto *store = ToolRunStore::forWindow(&window);
        QVERIFY(!store->run(id).isFinished());
        QCOMPARE(store->run(id).operationIds.size(), 1);
        QVERIFY(!progressIds.isEmpty());
        for (const auto &published : progressIds)
            QCOMPARE(published, id);
        QVERIFY(finishedIds.isEmpty());
        QCOMPARE(logs.filter("Validating source").size(), 1);
        QVERIFY(runs->updateToolRun(id, .9, "Importing"));
        QVERIFY(runs->finishToolRun(id, ToolRunOutcome::Succeeded));
        QCOMPARE(finishedIds, QList<QUuid>{id});
    }
    void boundedHistoryAndClosedController()
    {
        auto owner = host("test.bounds");
        auto *runs = registerTool(owner.get());
        QVERIFY(runs);
        auto context = std::make_unique<QObject>();
        const auto active = runs->beginToolRun({"download", "Active"}, context.get());
        QVERIFY(!active.isNull());
        QVERIFY(!runs->updateToolRun(active, std::numeric_limits<double>::quiet_NaN(), "invalid"));
        for (int i = 0; i < 1005; ++i)
            QVERIFY(runs->appendToolMessage(active, "info", QString::number(i)));
        auto *store = ToolRunStore::forWindow(&window);
        QCOMPARE(store->run(active).messages.size(), 1000);
        QVERIFY(store->run(active).messagesTruncated);
        QObject terminal;
        for (int i = 0; i < 102; ++i) {
            const auto id = runs->beginToolRun({"download", "Finished"}, &terminal);
            QVERIFY(runs->finishToolRun(id, ToolRunOutcome::Succeeded));
        }
        QCOMPARE(store->runs().size(), 101);
        QVERIFY(!store->run(active).isFinished());
        context.reset();
        QVERIFY(store->run(active).isFinished());
        QCOMPARE(store->run(active).outcome, ToolRunOutcome::Cancelled);
        QCOMPARE(store->runs().size(), 100);
        QVERIFY(!runs->updateToolRun(active, .9, "late"));
    }
    void completedFileSurvivesHistoryRemovalAndOwnerShutdown()
    {
        auto owner = host("test.outputs");
        auto *runs = registerTool(owner.get());
        QVERIFY(runs);
        QObject context;
        const auto id = runs->beginToolRun({"download", "Download"}, &context);
        const QString path = QStringLiteral(SDK_TOOLRUNS_VERIFICATION_DIRECTORY "/completed.txt");
        QSaveFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("completed\n"), 10);
        QVERIFY(file.commit());
        ToolResult output{ToolResultKind::File, "Saved source", {}, path};
        QVERIFY(runs->addToolResult(id, output));
        QVERIFY(runs->finishToolRun(id, ToolRunOutcome::Warning, "Saved, not added"));
        auto *store = ToolRunStore::forWindow(&window);
        QVERIFY(store->navigate(output));
        owner.reset();
        QCOMPARE(store->run(id).results.size(), 1);
        QVERIFY(store->remove(id));
        QVERIFY(QFileInfo::exists(path));
    }
    void shutdownCancelsControllerAndRetainsInspection()
    {
        auto owner = host("test.shutdown");
        auto *runs = registerTool(owner.get());
        QVERIFY(runs);
        QObject context;
        int cancelled = 0;
        const auto id = runs->beginToolRun({"download", "Download", "Selected site and reviewed area"},
            &context, [&] { ++cancelled; });
        QVERIFY(runs->updateToolRun(id, .5, "Downloading source"));
        QVERIFY(runs->addToolResult(id, {ToolResultKind::Value, "Observations", "42 rows"}));
        owner->prepareShutdown();
        QCOMPARE(cancelled, 1);
        auto *store = ToolRunStore::forWindow(&window);
        QCOMPARE(store->run(id).outcome, ToolRunOutcome::Cancelled);
        QCOMPARE(store->run(id).results.size(), 1);
        QVERIFY(!store->requestCancel(id));
        auto history = std::unique_ptr<QWidget>(createToolRunsPanel(&window));
        history->resize(420, 420);
        history->show();
        QTest::qWait(20);
        auto *canceled = card(history.get(), id);
        QVERIFY(canceled);
        QCOMPARE(text(canceled, "toolRunState"), QStringLiteral("Canceled"));
        QCOMPARE(canceled->findChild<QLabel *>("toolRunValue")->text(), QStringLiteral("42 rows"));
        QVERIFY(history->grab().save(QStringLiteral(SDK_TOOLRUNS_VERIFICATION_DIRECTORY "/history.png")));
        auto scoped = std::unique_ptr<QWidget>(createToolRunsPanel(&window, "test.shutdown", "download"));
        QVERIFY(scoped->findChild<QTabWidget *>("toolRunTabs"));
        scoped->resize(420, 300);
        scoped->show();
        QTest::qWait(20);
        QVERIFY(scoped->grab().save(QStringLiteral(SDK_TOOLRUNS_VERIFICATION_DIRECTORY "/tool-results.png")));
    }
    void reentrantHistoryObserverCannotRestoreOldProgress()
    {
        auto owner = host("test.reentry");
        auto *runs = registerTool(owner.get());
        QVERIFY(runs);
        QObject context;
        const auto id = runs->beginToolRun({"download", "Download"}, &context);
        auto *store = ToolRunStore::forWindow(&window);
        bool changed = false;
        connect(store, &ToolRunStore::changed, &context, [&] {
            if (!changed && store->run(id).stage == "First stage") {
                changed = true;
                QVERIFY(runs->updateToolRun(id, .8, "Later stage"));
            }
        });
        QVERIFY(runs->updateToolRun(id, .2, "First stage"));
        QVERIFY(changed);
        QCOMPARE(store->run(id).stage, QStringLiteral("Later stage"));
        QCOMPARE(progressStages.last(), QStringLiteral("Later stage"));
    }
    void layerResultNeverRebindsToReloadedGeneration()
    {
        auto owner = host("test.layer-result");
        auto *runs = registerTool(owner.get());
        QVERIFY(runs);
        QObject model, context;
        const auto session = registry->registerSession(&model,
            {QUuid::createUuid(), "Original model", {}, {}, false, 0});
        const auto originalGeneration = registry->beginLoad(session);
        registry->finishLoad(session, originalGeneration, true);
        LayerViewState first;
        first.layerId = "saved-layer";
        first.layerSessionId = QUuid::createUuid();
        ViewSnapshot view;
        view.layers.append(first);
        registry->refreshViews(session, view);
        const auto run = runs->beginToolRun(
            {"download", "Import", {}, session, originalGeneration}, &context);
        QVERIFY(!run.isNull());
        ToolResult result{ToolResultKind::Layer, "Output", {}, {}, first.layerId, session};
        QVERIFY(runs->addToolResult(run, result));
        auto *store = ToolRunStore::forWindow(&window);
        QCOMPARE(store->run(run).results.first().layerSessionId, first.layerSessionId);
        QCOMPARE(store->run(run).results.first().loadGeneration, originalGeneration);

        const auto reloadedGeneration = registry->beginLoad(session);
        QVERIFY(reloadedGeneration > originalGeneration);
        registry->finishLoad(session, reloadedGeneration, true);
        auto replacement = first;
        replacement.layerSessionId = QUuid::createUuid();
        view.layers = {replacement};
        registry->refreshViews(session, view);
        QVERIFY(runs->addToolResult(run, result));
        const auto oldRun = store->run(run);
        QCOMPARE(oldRun.results.size(), 2);
        QVERIFY(oldRun.results.last().layerSessionId.isNull());
        QCOMPARE(oldRun.results.last().loadGeneration, originalGeneration);

        const auto fresh = runs->beginToolRun(
            {"download", "Import", {}, session, reloadedGeneration}, &context);
        QVERIFY(runs->addToolResult(fresh, result));
        QCOMPARE(store->run(fresh).results.first().layerSessionId, replacement.layerSessionId);
        QCOMPARE(store->run(fresh).results.first().loadGeneration, reloadedGeneration);
    }
    /** @brief UI-4b: a tool's panel shows the tool's latest run under Results and Messages tabs, with
     *  its state beside the tabs and its timing: a details line with the start and, while it runs,
     *  the elapsed time, updated each second without touching the results or messages; its tooltip
     *  has the full timestamps. A newer run of the tool takes its place. */
    void timestampsAndLiveTiming()
    {
        auto owner = host("test.timing");
        auto *runs = registerTool(owner.get());
        QVERIFY(runs);
        QObject context;
        auto *store = ToolRunStore::forWindow(&window);
        ToolRunsPanel panel(store, "test.timing", "download");
        panel.resize(420, 360);
        panel.show();
        auto *details = panel.findChild<QLabel *>("toolRunDetails");
        auto *state = panel.findChild<QLabel *>("toolRunState");
        auto *note = panel.findChild<QLabel *>("toolRunNote");
        auto *messages = panel.findChild<QPlainTextEdit *>("toolRunMessages");
        auto *tabs = panel.findChild<QTabWidget *>("toolRunTabs");
        auto *timer = panel.findChild<QTimer *>("toolRunElapsedTimer");
        QVERIFY(details && state && note && messages && tabs && timer);
        QVERIFY(!panel.findChild<QComboBox *>());
        for (auto *button : panel.findChildren<QToolButton *>())
            QVERIFY(button->text() != QStringLiteral("Results and messages"));
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(tabs->tabText(0), QStringLiteral("Results"));
        QCOMPARE(tabs->tabText(1), QStringLiteral("Messages"));
        QCOMPARE(tabs->widget(1), messages);
        QCOMPARE(tabs->cornerWidget(Qt::TopRightCorner), state);
        QCOMPARE(details->text(), QStringLiteral("No runs of this tool yet."));

        const auto id = runs->beginToolRun({"download", "Download", "Reviewed site A"}, &context);
        QVERIFY(!id.isNull());
        QVERIFY(runs->appendToolMessage(id, "info", "Receiving observations"));
        QVERIFY(runs->addToolResult(id, {ToolResultKind::Value, "Observations", "42 rows"}));
        QCOMPARE(state->text(), QStringLiteral("Running"));
        QVERIFY(details->text().startsWith("Download · Reviewed site A · started "));
        QVERIFY(details->text().contains(" · elapsed 00:00:0"));
        QVERIFY(details->toolTip().contains("Started "));
        QVERIFY(details->toolTip().contains("Elapsed "));
        const QRegularExpression timestamp(
            R"(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}\.\d{3} .+ \([+-]\d{2}:\d{2}\))");
        QVERIFY(timestamp.match(details->toolTip()).hasMatch());
        QVERIFY(timestamp.match(messages->toPlainText()).hasMatch());
        QVERIFY(timestamp.match(logs.first()).hasMatch());
        QCOMPARE(timer->interval(), 1000);
        QVERIFY(timer->isActive());
        auto *value = panel.findChild<QLabel *>("toolRunValue");
        QVERIFY(value);
        QCOMPARE(value->text(), QStringLiteral("42 rows"));
        QCOMPARE(value->property("resultTitle").toString(), QStringLiteral("Observations"));
        const auto initialTip = details->toolTip();
        const auto documentRevision = messages->document()->revision();
        QTRY_VERIFY_WITH_TIMEOUT(details->toolTip() != initialTip, 3000);
        QCOMPARE(messages->document()->revision(), documentRevision);
        QCOMPARE(panel.findChild<QLabel *>("toolRunValue"), value);

        QVERIFY(runs->finishToolRun(id, ToolRunOutcome::Succeeded, "Observation import complete"));
        const auto finished = store->run(id);
        QVERIFY(finished.startedAt <= finished.finishedAt);
        QCOMPARE(finished.messages.last().at, finished.finishedAt);
        QVERIFY(QRegularExpression(R"(^Completed · \d{2}:\d{2}:\d{2}$)")
                    .match(state->text())
                    .hasMatch());
        QCOMPARE(note->text(), QStringLiteral("Observation import complete"));
        QVERIFY(!details->text().contains("elapsed"));
        QVERIFY(details->toolTip().contains("Finished "));
        QVERIFY(details->toolTip().contains("Duration "));
        QVERIFY(!details->toolTip().contains("Elapsed "));
        QVERIFY(!timer->isActive());
        QVERIFY(logs.last().contains("Started "));
        QVERIFY(logs.last().contains("Finished "));
        QVERIFY(logs.last().contains("Duration "));
        const auto start = QDateTime::fromString("2026-10-31T23:59:59.123Z", Qt::ISODateWithMs);
        QCOMPARE(toolRunDuration(start, start.addMSecs(90061001)), QStringLiteral("25:01:01.001"));
        QCoreApplication::processEvents();
        QVERIFY(panel.grab().save(
            QStringLiteral(SDK_TOOLRUNS_VERIFICATION_DIRECTORY "/timing-complete.png")));
        tabs->setCurrentWidget(messages);
        QCoreApplication::processEvents();
        QVERIFY(panel.grab().save(QStringLiteral(SDK_TOOLRUNS_VERIFICATION_DIRECTORY "/timing-messages.png")));

        const auto next = runs->beginToolRun({"download", "Download", "Reviewed site B"}, &context);
        QCOMPARE(panel.findChild<QFrame *>("toolRunCard")->property("runId").toUuid(), next);
        QVERIFY(!panel.findChild<QLabel *>("toolRunValue"));
        QCOMPARE(state->text(), QStringLiteral("Running"));
        QVERIFY(note->text().isEmpty());
        QVERIFY(runs->finishToolRun(next, ToolRunOutcome::Cancelled));
        QCOMPARE(state->text(), QStringLiteral("Canceled"));
    }
    /** @brief UI-4b: History lists every run as a card, newest first, kept by run ID and updated in
     *  place: the tool's toolbox title in bold and its state on the right; a progress bar while it
     *  runs (busy until a fraction); a details line; values and output links (an unavailable output
     *  is disabled and says why); Cancel only on a cancellable running card; a Messages expander;
     *  Remove entry in a finished card's context menu; and filters by tool and model. */
    void historyShowsRunsAsCards()
    {
        auto owner = host("test.cards");
        auto *runs = registerTool(owner.get(), QStringLiteral("&USGS time series..."));
        auto other = host("test.cards-other");
        auto *otherRuns = registerTool(other.get(), QStringLiteral("Elevation raster"));
        QVERIFY(runs && otherRuns);
        auto *store = ToolRunStore::forWindow(&window);
        ToolRunsPanel history(store);
        history.resize(420, 900);
        history.show();
        QVERIFY(QTest::qWaitForWindowExposed(&history));
        auto *empty = history.findChild<QLabel *>("toolRunEmpty");
        QVERIFY(empty && empty->isVisible());
        QVERIFY(!history.findChild<QComboBox *>("toolRunSelector"));
        QVERIFY(cards(&history).isEmpty());

        const QString path =
            QStringLiteral(SDK_TOOLRUNS_VERIFICATION_DIRECTORY "/cards-source.csv");
        QSaveFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("site,flow\n"), 10);
        QVERIFY(file.commit());
        // Published, then deleted: its output link is disabled and says why.
        const QString missing =
            QStringLiteral(SDK_TOOLRUNS_VERIFICATION_DIRECTORY "/cards-missing.csv");
        QFile gone(missing);
        QVERIFY(gone.open(QIODevice::WriteOnly));
        gone.close();
        QObject context;
        const auto done = runs->beginToolRun({"download", "Download", "site 09380000"}, &context);
        QVERIFY(runs->addToolResult(done, {ToolResultKind::Value, "Observations", "42 rows"}));
        QVERIFY(runs->addToolResult(done, {ToolResultKind::File, "Saved source", {}, path}));
        QVERIFY(runs->addToolResult(done, {ToolResultKind::File, "Missing source", {}, missing}));
        QVERIFY(QFile::remove(missing));
        QVERIFY(runs->finishToolRun(done, ToolRunOutcome::Succeeded));
        const auto failed = runs->beginToolRun({"download", "Download", "site 0"}, &context);
        QVERIFY(
            runs->finishToolRun(failed, ToolRunOutcome::Failed, "The site has no observations"));
        int cancels = 0;
        const auto running =
            runs->beginToolRun({"download", "Download", "site 1"}, &context, [&] { ++cancels; });
        const auto plain = otherRuns->beginToolRun({"download", "Download", "tile B"}, &context);

        auto shown = cards(&history);
        QCOMPARE(shown.size(), 4);
        QCOMPARE(shown[0]->property("runId").toUuid(), plain);
        QCOMPARE(shown[1]->property("runId").toUuid(), running);
        QCOMPARE(shown[2]->property("runId").toUuid(), failed);
        QCOMPARE(shown[3]->property("runId").toUuid(), done);
        QCOMPARE(shown[1]->property("toolId").toString(), QStringLiteral("download"));
        QCOMPARE(shown[1]->property("pluginId").toString(), QStringLiteral("test.cards"));
        QVERIFY(!empty->isVisible());
        QCOMPARE(text(shown[1], "toolRunTitle"), QStringLiteral("USGS time series"));
        QCOMPARE(text(shown[0], "toolRunTitle"), QStringLiteral("Elevation raster"));

        auto *runningCard = shown[1];
        auto *progress = runningCard->findChild<QProgressBar *>("toolRunProgress");
        QVERIFY(progress && progress->isVisible());
        QCOMPARE(progress->maximum(), 0);
        QCOMPARE(text(runningCard, "toolRunState"), QStringLiteral("Running"));
        QVERIFY(runs->updateToolRun(running, .5, "Downloading"));
        QCOMPARE(cards(&history)[1], runningCard);
        QCOMPARE(text(runningCard, "toolRunState"), QStringLiteral("Running · Downloading"));
        QCOMPARE(progress->maximum(), 1000);
        QCOMPARE(progress->value(), 500);
        QVERIFY(text(runningCard, "toolRunDetails").startsWith("Download · site 1 · started "));
        auto *cancel = runningCard->findChild<QPushButton *>("cancelToolRun");
        QVERIFY(cancel && cancel->isVisible() && cancel->isEnabled());
        QVERIFY(!shown[0]->findChild<QPushButton *>("cancelToolRun")->isVisible());
        QVERIFY(!shown[2]->findChild<QPushButton *>("cancelToolRun")->isVisible());
        cancel->click();
        QCOMPARE(cancels, 1);
        QCOMPARE(text(runningCard, "toolRunState"), QStringLiteral("Canceling"));
        QCOMPARE(runningCard->findChild<QPushButton *>("cancelToolRun"), cancel);
        QVERIFY(!cancel->isEnabled());

        auto *doneCard = shown[3];
        QVERIFY(QRegularExpression(R"(^Completed · \d{2}:\d{2}:\d{2}$)")
                    .match(text(doneCard, "toolRunState"))
                    .hasMatch());
        QVERIFY(!doneCard->findChild<QProgressBar *>("toolRunProgress")->isVisible());
        auto *value = doneCard->findChild<QLabel *>("toolRunValue");
        QVERIFY(value);
        QCOMPARE(value->text(), QStringLiteral("42 rows"));
        QCOMPARE(value->property("resultTitle").toString(), QStringLiteral("Observations"));
        auto *saved = output(doneCard, "Saved source");
        auto *absent = output(doneCard, "Missing source");
        QVERIFY(saved && absent);
        QVERIFY(saved->isEnabled());
        QVERIFY(saved->text().contains("cards-source.csv"));
        QCOMPARE(saved->property("resultValue").toString(), path);
        QVERIFY(!absent->isEnabled());
        QVERIFY(absent->toolTip().contains("unavailable"));
        QCOMPARE(text(shown[2], "toolRunState"), QStringLiteral("Failed"));
        QCOMPARE(text(shown[2], "toolRunNote"), QStringLiteral("The site has no observations"));

        auto *toggle = doneCard->findChild<QToolButton *>("toolRunMessagesToggle");
        auto *messages = doneCard->findChild<QPlainTextEdit *>("toolRunMessages");
        QVERIFY(toggle && messages);
        QVERIFY(toggle->isVisible());
        QVERIFY(!messages->isVisible());
        QVERIFY(toggle->text().startsWith("Messages ("));
        toggle->click();
        QVERIFY(messages->isVisible());
        QVERIFY(messages->toPlainText().contains("Started Download"));
        QCoreApplication::processEvents();
        QVERIFY(history.grab().save(
            QStringLiteral(SDK_TOOLRUNS_VERIFICATION_DIRECTORY "/history-cards.png")));

        auto *tools = history.findChild<QComboBox *>("toolRunToolFilter");
        auto *models = history.findChild<QComboBox *>("toolRunProjectFilter");
        QVERIFY(tools && models);
        QCOMPARE(tools->itemText(0), QStringLiteral("All tools"));
        QCOMPARE(models->itemText(0), QStringLiteral("All models"));
        QVERIFY(tools->findText("USGS time series") > 0);
        tools->setCurrentIndex(tools->findText("Elevation raster"));
        QCOMPARE(cards(&history).size(), 1);
        QCOMPARE(cards(&history).first()->property("runId").toUuid(), plain);
        tools->setCurrentIndex(0);
        QCOMPARE(cards(&history).size(), 4);

        doneCard = card(&history, done);
        auto *remove = doneCard->findChild<QAction *>("removeToolRun");
        QVERIFY(remove && remove->isEnabled());
        QCOMPARE(doneCard->contextMenuPolicy(), Qt::ActionsContextMenu);
        QVERIFY(doneCard->actions().contains(remove));
        QVERIFY(!card(&history, plain)->findChild<QAction *>("removeToolRun")->isEnabled());
        remove->trigger();
        QVERIFY(store->run(done).id.isNull());
        QVERIFY(!card(&history, done));
        QCOMPARE(cards(&history).size(), 3);
    }
};
QTEST_MAIN(ToolRunsTest)
#include "test_toolruns.moc"
