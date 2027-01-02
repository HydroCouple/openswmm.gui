// Interface modernization V6 — the Welcome tab's page (ui/widgets/welcomepage.h, design spec
// section 5). The page is a view: these tests feed it lists through its setters and check that
// it shows them (heading, recent rows, grouped examples, Learn links, start-up check box) and
// that every control reports through its signal, by mouse and by keyboard. cardsFollowTheTheme
// checks that the cards draw with the current scheme's tokens in light and dark; writeGallery
// optionally renders the page with the mock's data for the fidelity review.

/**
 * @file      test_welcomepage.cpp
 * @brief     Tests for the Welcome tab's page.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <QtTest/QtTest>

#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QLabel>
#include <QSet>
#include <QSignalSpy>
#include <QStyleFactory>

#include "project/examplesseeder.h"
#include "ui/theme/chromestyle.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"
#include "ui/widgets/welcomepage.h"

using openswmmvis::project::examples::ExampleInfo;
using openswmmvis::ui::ThemeManager;
using openswmmvis::ui::WelcomePage;

Q_DECLARE_METATYPE(openswmmvis::project::examples::ExampleInfo)

namespace
{

/** @brief Build an example with a name, category and open path (the other fields stay empty). */
ExampleInfo example(const QString &name, const QString &category)
{
    ExampleInfo info;
    info.displayName = name;
    info.category = category;
    info.description = QStringLiteral("%1 description").arg(name);
    info.openPath = QStringLiteral("/examples/%1/%1.inp").arg(name);
    info.sourceRoot = QStringLiteral("/examples/%1").arg(name);
    info.isDirectory = true;
    return info;
}

/** @brief The page's buttons with @p name, in creation (display) order. */
QList<QAbstractButton *> buttons(const WelcomePage &page, const QString &name)
{
    return page.findChildren<QAbstractButton *>(name);
}

/** @brief The single button named @p name, or null. */
QAbstractButton *button(const WelcomePage &page, const QString &name)
{
    const QList<QAbstractButton *> found = buttons(page, name);
    return found.size() == 1 ? found.first() : nullptr;
}

/** @brief Folder for this test's files (CLAUDE.md 4.1: reviewable, not a temp folder). */
QString outputDir()
{
    const QString dir = QStringLiteral(WELCOMEPAGE_TEST_OUTPUT);
    QDir().mkpath(dir);
    return dir;
}

} // namespace

class TestWelcomePage : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanup();

    void headerShowsTheHeading();
    void actionCardsEmit();
    void recentFilesShowRowsAndClear();
    void examplesAreGroupedAndCollapsible();
    void learnLinksEmit();
    void learnLinksSitAboveTheExamples();
    void startupCheckBoxReportsOnlyUserChanges();
    void keyboardReachesAndActivatesEveryControl();
    void cardsFollowTheTheme();
    void writeGallery();
};

void TestWelcomePage::initTestCase()
{
    qRegisterMetaType<ExampleInfo>();
}

void TestWelcomePage::cleanup()
{
    ThemeManager::instance()->setMode(ThemeManager::Mode::System);
    ThemeManager::instance()->setContrastPreference(ThemeManager::Preference::Automatic);
}

/** @brief The page carries the heading the plan names (the application name stays unchanged). */
void TestWelcomePage::headerShowsTheHeading()
{
    WelcomePage page;
    auto *heading = page.findChild<QLabel *>(QStringLiteral("welcomeHeading"));
    QVERIFY(heading);
    QCOMPARE(heading->text(), QStringLiteral("Open-Source Stormwater Management Model"));
    QVERIFY(page.findChild<QCheckBox *>(QStringLiteral("welcomeShowOnStartup")));
}

/** @brief New Project and Open report their requests on a click. */
void TestWelcomePage::actionCardsEmit()
{
    WelcomePage page;
    QSignalSpy newSpy(&page, &WelcomePage::newProjectRequested);
    QSignalSpy openSpy(&page, &WelcomePage::openRequested);

    QAbstractButton *newCard = button(page, QStringLiteral("welcomeNewProject"));
    QAbstractButton *openCard = button(page, QStringLiteral("welcomeOpen"));
    QVERIFY(newCard && openCard);

    page.resize(1200, 800);
    page.show();
    QVERIFY(QTest::qWaitForWindowExposed(&page));
    QTest::mouseClick(newCard, Qt::LeftButton);
    QTest::mouseClick(openCard, Qt::LeftButton);
    QCOMPARE(newSpy.count(), 1);
    QCOMPARE(openSpy.count(), 1);
}

/** @brief One row per recent file (name, folder and date for a screen reader, path on the tip);
 *  a click reports the path; Clear is enabled only with rows and reports its request. */
void TestWelcomePage::recentFilesShowRowsAndClear()
{
    const QString present = QDir(outputDir()).filePath(QStringLiteral("recent_present.inp"));
    {
        QFile file(present);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write("[TITLE]\nWelcome page recent-file fixture\n");
    }
    const QString missing = QDir(outputDir()).filePath(QStringLiteral("recent_missing.inp"));
    QFile::remove(missing);

    WelcomePage page;
    QAbstractButton *clear = button(page, QStringLiteral("welcomeClearRecentFiles"));
    QVERIFY(clear);
    QVERIFY(!clear->isEnabled());

    page.setRecentFiles({present, missing});
    const QList<QAbstractButton *> rows = buttons(page, QStringLiteral("welcomeRecentFile"));
    QCOMPARE(rows.size(), 2);
    QCOMPARE(rows[0]->text(), QStringLiteral("recent_present.inp"));
    QCOMPARE(rows[0]->toolTip(), present);
    QVERIFY2(rows[0]->accessibleDescription().contains(QFileInfo(present).absolutePath()),
             qPrintable(rows[0]->accessibleDescription()));
    // Written just now, so the date reads "Today, hh:mm"; a missing file has no date.
    QVERIFY2(rows[0]->accessibleDescription().contains(QStringLiteral("Today")),
             qPrintable(rows[0]->accessibleDescription()));
    QCOMPARE(rows[1]->accessibleDescription(), QFileInfo(missing).absolutePath());
    QVERIFY(clear->isEnabled());

    page.resize(1200, 800);
    page.show();
    QVERIFY(QTest::qWaitForWindowExposed(&page));
    QSignalSpy openSpy(&page, &WelcomePage::recentFileRequested);
    QSignalSpy clearSpy(&page, &WelcomePage::clearRecentFilesRequested);
    QTest::mouseClick(rows[1], Qt::LeftButton);
    QCOMPARE(openSpy.count(), 1);
    QCOMPARE(openSpy.first().first().toString(), missing);
    QTest::mouseClick(clear, Qt::LeftButton);
    QCOMPARE(clearSpy.count(), 1);

    // Replacing the list drops the old rows; an empty list disables Clear.
    page.setRecentFiles({});
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCOMPARE(buttons(page, QStringLiteral("welcomeRecentFile")).size(), 0);
    QVERIFY(!clear->isEnabled());
}

/** @brief Examples sit under category headers: the default group leads and starts open, named
 *  groups follow alphabetically and start closed, a header click opens its group, and a card
 *  click reports its example. */
void TestWelcomePage::examplesAreGroupedAndCollapsible()
{
    WelcomePage page;
    page.setExamples({example(QStringLiteral("Alpha"), QString()),
                      example(QStringLiteral("Swashes"), QStringLiteral("Zeta checks")),
                      example(QStringLiteral("Beta"), QString()),
                      example(QStringLiteral("Mesh"), QStringLiteral("Meshing"))});
    page.resize(1200, 900);
    page.show();
    QVERIFY(QTest::qWaitForWindowExposed(&page));

    const QList<QAbstractButton *> headers = buttons(page, QStringLiteral("welcomeExampleGroup"));
    QCOMPARE(headers.size(), 3);
    QCOMPARE(headers[0]->text(), QStringLiteral("Getting Started"));
    QCOMPARE(headers[1]->text(), QStringLiteral("Meshing"));
    QCOMPARE(headers[2]->text(), QStringLiteral("Zeta checks"));
    QVERIFY(headers[0]->isChecked());
    QVERIFY(!headers[1]->isChecked() && !headers[2]->isChecked());

    QStringList shown;
    for (QAbstractButton *card : buttons(page, QStringLiteral("welcomeExample")))
        if (card->isVisibleTo(&page))
            shown << card->text();
    QCOMPARE(shown, (QStringList{QStringLiteral("Alpha"), QStringLiteral("Beta")}));

    QTest::mouseClick(headers[1], Qt::LeftButton);
    QVERIFY(headers[1]->isChecked());
    shown.clear();
    for (QAbstractButton *card : buttons(page, QStringLiteral("welcomeExample")))
        if (card->isVisibleTo(&page))
            shown << card->text();
    QCOMPARE(shown, (QStringList{QStringLiteral("Alpha"), QStringLiteral("Beta"),
                                 QStringLiteral("Mesh")}));

    QSignalSpy spy(&page, &WelcomePage::exampleRequested);
    for (QAbstractButton *card : buttons(page, QStringLiteral("welcomeExample")))
        if (card->text() == QLatin1String("Mesh"))
            QTest::mouseClick(card, Qt::LeftButton);
    QCOMPARE(spy.count(), 1);
    const auto info = spy.first().first().value<ExampleInfo>();
    QCOMPARE(info.openPath, QStringLiteral("/examples/Mesh/Mesh.inp"));
    QCOMPARE(info.category, QStringLiteral("Meshing"));

    // No examples: no headers, and a note in their place.
    WelcomePage empty;
    empty.setExamples({});
    QCOMPARE(buttons(empty, QStringLiteral("welcomeExampleGroup")).size(), 0);
}

/** @brief Each Learn link shows its text and reports its address. */
void TestWelcomePage::learnLinksEmit()
{
    WelcomePage page;
    const QUrl manual(QStringLiteral("https://example.org/manual"));
    const QUrl issues(QStringLiteral("https://example.org/issues"));
    page.setLearnLinks(
        {{QStringLiteral("User Manual"), manual}, {QStringLiteral("Report an Issue"), issues}});
    const QList<QAbstractButton *> links = buttons(page, QStringLiteral("welcomeLearnLink"));
    QCOMPARE(links.size(), 2);
    QCOMPARE(links[0]->text(), QStringLiteral("User Manual"));
    QCOMPARE(links[1]->text(), QStringLiteral("Report an Issue"));

    page.resize(1200, 800);
    page.show();
    QVERIFY(QTest::qWaitForWindowExposed(&page));
    QSignalSpy spy(&page, &WelcomePage::linkRequested);
    QTest::mouseClick(links[1], Qt::LeftButton);
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.first().first().toUrl(), issues);
}

/** @brief Learn SWMM sits at the top of the right column, above Example Projects (owner request
 *  2026-12-05: the recent list can be long), so twenty recent files do not push the links down. */
void TestWelcomePage::learnLinksSitAboveTheExamples()
{
    WelcomePage page;
    page.setExamples(
        {example(QStringLiteral("Alpha"), QString()), example(QStringLiteral("Beta"), QString())});
    page.setLearnLinks({{QStringLiteral("User Manual"), QUrl(QStringLiteral("https://a"))}});
    page.resize(1400, 900);
    page.show();
    QVERIFY(QTest::qWaitForWindowExposed(&page));

    QAbstractButton *link = button(page, QStringLiteral("welcomeLearnLink"));
    const QList<QAbstractButton *> cards = buttons(page, QStringLiteral("welcomeExample"));
    QAbstractButton *newCard = button(page, QStringLiteral("welcomeNewProject"));
    QVERIFY(link && cards.size() == 2 && newCard);
    const auto at = [&page](const QWidget *w) { return w->mapTo(&page, QPoint(0, 0)); };
    const auto bottom = [&page](const QWidget *w) {
        return w->mapTo(&page, QPoint(0, w->height())).y();
    };
    // Right of the Start Modeling cards, in the examples' column, above the first card and level
    // with the top of the left column.
    QVERIFY2(at(link).x() > at(newCard).x() + newCard->width(), "link not in the right column");
    QVERIFY(at(link).x() >= at(cards.first()).x() - 8);
    QVERIFY(bottom(link) < at(cards.first()).y());
    QVERIFY(at(link).y() < bottom(newCard));

    const int before = at(link).y();
    QStringList recent;
    for (int i = 0; i < 20; ++i)
        recent << QStringLiteral("/models/model_%1.inp").arg(i);
    page.setRecentFiles(recent);
    QCoreApplication::processEvents();
    QTRY_COMPARE(buttons(page, QStringLiteral("welcomeRecentFile")).size(), 20);
    QCOMPARE(at(link).y(), before);
}

/** @brief setShowOnStartup shows the preference silently; a user click reports the new state. */
void TestWelcomePage::startupCheckBoxReportsOnlyUserChanges()
{
    WelcomePage page;
    auto *box = page.findChild<QCheckBox *>(QStringLiteral("welcomeShowOnStartup"));
    QVERIFY(box);
    QSignalSpy spy(&page, &WelcomePage::showOnStartupToggled);
    page.setShowOnStartup(true);
    QVERIFY(box->isChecked());
    page.setShowOnStartup(false);
    QVERIFY(!box->isChecked());
    QCOMPARE(spy.count(), 0);

    page.resize(1200, 800);
    page.show();
    QVERIFY(QTest::qWaitForWindowExposed(&page));
    QTest::mouseClick(box, Qt::LeftButton);
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.first().first().toBool(), true);
}

/** @brief Tab reaches every visible control, and Enter or Space activates the focused one. */
void TestWelcomePage::keyboardReachesAndActivatesEveryControl()
{
    const QString present = QDir(outputDir()).filePath(QStringLiteral("recent_present.inp"));
    WelcomePage page;
    page.setRecentFiles({present});
    page.setExamples({example(QStringLiteral("Alpha"), QString()),
                      example(QStringLiteral("Mesh"), QStringLiteral("Meshing"))});
    page.setLearnLinks({{QStringLiteral("User Manual"), QUrl(QStringLiteral("https://a"))}});
    page.resize(1200, 900);
    page.show();
    page.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&page));

    QSet<QWidget *> expected;
    for (QAbstractButton *b : page.findChildren<QAbstractButton *>())
        if (b->isVisibleTo(&page))
            expected.insert(b);
    QVERIFY(expected.size() >= 8); // check box, two cards, clear, row, link, two headers, card

    QAbstractButton *newCard = button(page, QStringLiteral("welcomeNewProject"));
    QVERIFY(newCard);
    newCard->setFocus(Qt::TabFocusReason);
    QSet<QWidget *> reached;
    for (int i = 0; i < 4 * expected.size() && reached != expected; ++i) {
        if (QWidget *focus = QApplication::focusWidget(); expected.contains(focus))
            reached.insert(focus);
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Tab);
    }
    for (QWidget *w : expected)
        QVERIFY2(reached.contains(w), qPrintable(w->objectName() + QLatin1Char(' ') +
                                                 static_cast<QAbstractButton *>(w)->text()));

    QSignalSpy newSpy(&page, &WelcomePage::newProjectRequested);
    QSignalSpy rowSpy(&page, &WelcomePage::recentFileRequested);
    QSignalSpy headerSpy(&page, &WelcomePage::exampleRequested);
    newCard->setFocus(Qt::TabFocusReason);
    QTest::keyClick(newCard, Qt::Key_Return);
    QCOMPARE(newSpy.count(), 1);
    QAbstractButton *row = button(page, QStringLiteral("welcomeRecentFile"));
    QVERIFY(row);
    row->setFocus(Qt::TabFocusReason);
    QTest::keyClick(row, Qt::Key_Space);
    QCOMPARE(rowSpy.count(), 1);
    QAbstractButton *meshing = buttons(page, QStringLiteral("welcomeExampleGroup")).value(1);
    QVERIFY(meshing && !meshing->isChecked());
    meshing->setFocus(Qt::TabFocusReason);
    QTest::keyClick(meshing, Qt::Key_Enter);
    QVERIFY(meshing->isChecked());
    QCOMPARE(headerSpy.count(), 0);
}

/** @brief The New Project card fills with the accent and the Open card with the raised surface,
 *  read from the scheme in force when they paint. */
void TestWelcomePage::cardsFollowTheTheme()
{
    WelcomePage page;
    page.resize(1200, 800);
    page.show();
    QVERIFY(QTest::qWaitForWindowExposed(&page));
    QAbstractButton *newCard = button(page, QStringLiteral("welcomeNewProject"));
    QAbstractButton *openCard = button(page, QStringLiteral("welcomeOpen"));
    QVERIFY(newCard && openCard);

    for (const ThemeManager::Mode mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
        ThemeManager::instance()->setMode(mode);
        const openswmmvis::ui::ThemeColors &c = ThemeManager::instance()->colors();
        // A point in the card's empty right part, clear of the rounded corners and the text.
        const QImage filled = newCard->grab().toImage();
        const QImage outlined = openCard->grab().toImage();
        const QPointF probe(0.92, 0.5);
        const QColor newFill =
            filled.pixelColor(int(filled.width() * probe.x()), int(filled.height() * probe.y()));
        const QColor openFill = outlined.pixelColor(int(outlined.width() * probe.x()),
                                                    int(outlined.height() * probe.y()));
        QCOMPARE(newFill.name(), c.accent.name());
        QCOMPARE(openFill.name(), c.surfaceRaised.name());
    }
}

/** @brief Render the page at the mock's width (1440) with the mock's recent files, examples and
 *  links in light, dark and high-contrast light, under the chrome style and sheet, when
 *  SWMMVIS_WELCOME_GALLERY_OUTPUT names a folder; skipped otherwise. */
void TestWelcomePage::writeGallery()
{
    const QString output = qEnvironmentVariable("SWMMVIS_WELCOME_GALLERY_OUTPUT");
    if (output.isEmpty())
        QSKIP("SWMMVIS_WELCOME_GALLERY_OUTPUT not set");
    QVERIFY(QDir().mkpath(output));
    qApp->setStyle(
        new openswmmvis::ui::ChromeStyle(QStyleFactory::create(QStringLiteral("Fusion"))));

    // Recent files named and dated as in the mock (today, yesterday, two older dates).
    const QDate today = QDate::currentDate();
    const struct {
        const char *name;
        QDateTime when;
    } recents[] = {{"BellingeSWMM_v021_nopervious.inp", QDateTime(today, QTime(10, 42))},
                   {"site_drainage_model.inp", QDateTime(today.addDays(-1), QTime(9, 0))},
                   {"road_culvert.inp", QDateTime(QDate(today.year(), 12, 2), QTime(9, 0))},
                   {"open_book_runoff.inp", QDateTime(QDate(today.year(), 11, 28), QTime(9, 0))}};
    QStringList paths;
    for (const auto &recent : recents) {
        const QString path = QDir(outputDir()).filePath(QString::fromLatin1(recent.name));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write("[TITLE]\nWelcome page gallery fixture\n");
        QVERIFY(file.flush()); // a write flushed later would move the time back to now
        QVERIFY(file.setFileTime(recent.when, QFileDevice::FileModificationTime));
        paths << path;
    }

    QVector<ExampleInfo> examples;
    const auto add = [&examples](const char *name, const char *description, const char *category) {
        ExampleInfo info = example(QString::fromUtf8(name), QString::fromUtf8(category));
        info.description = QString::fromUtf8(description);
        examples << info;
    };
    add("Bellinge 2D Urban Flood Model",
        "Coupled 1D drainage network and 2D overland-flow mesh for the Bellinge catchment (Odense, "
        "Denmark), with an 11-year rain-gage record.",
        "");
    add("Channel Burn at the Study Boundary",
        "Small synthetic meshing test: clip a channel at the domain edge, retire its interior "
        "junction and couple to a closed pipe.",
        "");
    add("road culvert", "", "");
    add("site drainage model", "", "");
    for (int i = 1; i <= 10; ++i)
        add(qPrintable(QStringLiteral("SWASHES case %1").arg(i)), "",
            "Analytical Verification (SWASHES)");

    const struct {
        const char *name;
        ThemeManager::Mode mode;
        ThemeManager::Preference contrast;
    } runs[] = {{"light", ThemeManager::Mode::Light, ThemeManager::Preference::Off},
                {"dark", ThemeManager::Mode::Dark, ThemeManager::Preference::Off},
                {"hc-light", ThemeManager::Mode::Light, ThemeManager::Preference::On}};
    for (const auto &run : runs) {
        auto *theme = ThemeManager::instance();
        theme->setMode(run.mode);
        theme->setContrastPreference(run.contrast);
        theme->apply();

        WelcomePage page;
        page.setAutoFillBackground(true);
        page.setShowOnStartup(true);
        page.setRecentFiles(paths);
        page.setExamples(examples);
        page.setLearnLinks(
            {{QStringLiteral("User Manual"), QUrl(QStringLiteral("https://a"))},
             {QStringLiteral("GUI Reference"), QUrl(QStringLiteral("https://b"))},
             {QStringLiteral("Engine API Reference"), QUrl(QStringLiteral("https://c"))},
             {QStringLiteral("Report an Engine Issue"), QUrl(QStringLiteral("https://d"))},
             {QStringLiteral("Report a GUI Issue"), QUrl(QStringLiteral("https://e"))},
             {QStringLiteral("Email Support"), QUrl(QStringLiteral("mailto:f@g"))}});
        page.resize(1440, 700);
        page.show();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        QCoreApplication::processEvents();

        QImage image(page.size() * 2, QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(2);
        image.fill(Qt::transparent);
        page.render(&image);
        const QString file =
            QDir(output).filePath(QStringLiteral("welcome_%1.png").arg(QLatin1String(run.name)));
        QVERIFY2(image.save(file), qPrintable(file));
    }
}

QTEST_MAIN(TestWelcomePage)
#include "test_welcomepage.moc"
