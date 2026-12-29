/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file test_composerlaunch.cpp
 * @brief Open in Composer: the composition written from the saved model, the command that opens
 *        Composer on it, and the dialog that asks for it. No real Composer is started; a small
 *        stand-in program records the arguments it was given.
 */
#include "dialog_a11y_checks.h"
#include "simulation/componentexecution.h"
#include "simulation/composerlaunch.h"
#include "ui/dialogs/composeropendialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QProcess>
#include <QPushButton>
#include <QTest>

using namespace openswmmvis::simulation;

namespace
{
void write(const QString &path, const QByteArray &bytes, bool executable = false)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size())
        qFatal("Cannot write %s", qPrintable(path));
    file.close();
    if (executable)
        file.setPermissions(file.permissions() | QFileDevice::ExeOwner | QFileDevice::ExeUser);
}

QJsonObject read(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject{};
}
} // namespace

class TestComposerLaunch : public QObject
{
    Q_OBJECT
    QString work_;

    /// A fresh folder for one case, with a saved model, a stand-in Composer, the component
    /// library folder and two folders of installed components.
    ComposerLaunchRequest request(const QString &mode = QStringLiteral("split_water"))
    {
        QObject owner;
        ComponentEngineRegistry registry(&owner);
        ComposerLaunchRequest r;
        r.settings = registry.settings();
        r.settings.insert(QStringLiteral("mode"), mode);
        r.name = QStringLiteral("River basin 2");
        r.model = work_ + QStringLiteral("/model.inp");
        write(r.model, "[TITLE]\nA saved model\n");
        r.program = work_ + QStringLiteral("/stand_in_composer.sh");
        write(r.program, "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"$(dirname \"$0\")/started_with.txt\"\n", true);
        r.components = work_ + QStringLiteral("/bundled");
        r.installed = {work_ + QStringLiteral("/components/org.example.coupling.river/1.4.2/lib"),
                       work_ + QStringLiteral("/components/org.example.adapters.units/0.2.0")};
        for (const auto &folder : QStringList{r.components} + r.installed)
            QDir().mkpath(folder);
        return r;
    }

private slots:
    void init()
    {
        work_ = QStringLiteral(COMPOSER_OUTPUT_DIRECTORY "/") + QString::fromLatin1(QTest::currentTestFunction());
        QDir(work_).removeRecursively();
        QVERIFY(QDir().mkpath(work_));
    }

    void aNameMustBeAFolderName_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<bool>("accepted");
        QTest::newRow("words") << QStringLiteral("River basin 2") << true;
        QTest::newRow("one letter") << QStringLiteral("a") << true;
        QTest::newRow("dots inside") << QStringLiteral("v1.2_split-water") << true;
        QTest::newRow("empty") << QString() << false;
        QTest::newRow("separator") << QStringLiteral("a/b") << false;
        QTest::newRow("backslash") << QStringLiteral("a\\b") << false;
        QTest::newRow("parent") << QStringLiteral("..") << false;
        QTest::newRow("hidden") << QStringLiteral(".hidden") << false;
        QTest::newRow("ends with a dot") << QStringLiteral("basin.") << false;
        QTest::newRow("ends with a space") << QStringLiteral("basin ") << false;
        QTest::newRow("reserved on Windows") << QStringLiteral("con") << false;
        QTest::newRow("too long") << QString(65, QLatin1Char('a')) << false;
        QTest::newRow("64 letters") << QString(64, QLatin1Char('a')) << true;
    }

    void aNameMustBeAFolderName()
    {
        QFETCH(QString, name);
        QFETCH(bool, accepted);
        QCOMPARE(composerNameProblem(name).isEmpty(), accepted);
        auto r = request();
        r.name = name;
        QString why;
        QCOMPARE(prepareComposerLaunch(r, &why).has_value(), accepted);
        QCOMPARE(why.isEmpty(), accepted);
        // A refused name writes nothing.
        QCOMPARE(QFileInfo::exists(work_ + QStringLiteral("/compositions")), accepted);
    }

    void theCompositionIsTheOneARunWouldUseAndComposerIsStartedOnIt()
    {
#ifdef Q_OS_WIN
        QSKIP("The stand-in Composer is a shell script.");
#endif
        const auto r = request();
        QString why;
        const auto launch = prepareComposerLaunch(r, &why);
        QVERIFY2(launch, qPrintable(why));
        const auto folder = work_ + QStringLiteral("/compositions/River basin 2");
        QCOMPARE(launch->document, folder + QStringLiteral("/composition.json"));
        QCOMPARE(launch->program, r.program);

        // The document is exactly what the run code builds for that folder: what is edited in
        // Composer and what later runs are made by one piece of code.
        ComponentRunRequest run;
        run.model = r.model;
        run.settings = r.settings;
        run.surface = true;
        run.directory = folder;
        const auto written = read(launch->document);
        QCOMPARE(written, run.composition());
        QCOMPARE(written.value(QStringLiteral("schema_version")).toString(), QStringLiteral("1.1"));
        const auto components = written.value(QStringLiteral("components")).toArray();
        QCOMPARE(components.size(), 2);
        // The saved model is the core component, by its absolute path.
        QCOMPARE(components.at(0)
                     .toObject()
                     .value(QStringLiteral("arguments"))
                     .toObject()
                     .value(QStringLiteral("configuration"))
                     .toObject()
                     .value(QStringLiteral("model"))
                     .toString(),
                 QFileInfo(r.model).absoluteFilePath());

        // Composer's window opens on the document; its palette gets the library folder and
        // every folder of installed components.
        const QStringList expected{launch->document,   QStringLiteral("--components"), r.components,
                                   QStringLiteral("--components"), r.installed.at(0),
                                   QStringLiteral("--components"), r.installed.at(1)};
        QCOMPARE(launch->arguments, expected);
        QVERIFY(!launch->arguments.contains(QStringLiteral("--run")));

        // The stand-in program receives them unchanged, the space in the name included.
        QProcess composer;
        composer.start(launch->program, launch->arguments);
        QVERIFY(composer.waitForFinished(10000));
        QCOMPARE(composer.exitCode(), 0);
        QFile started(work_ + QStringLiteral("/started_with.txt"));
        QVERIFY(started.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(started.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts), expected);
    }

    void withoutTheModelTheCompositionIsEmpty()
    {
        auto r = request(QStringLiteral("complete"));
        r.fromModel = false;
        r.installed.clear();
        QString why;
        const auto launch = prepareComposerLaunch(r, &why);
        QVERIFY2(launch, qPrintable(why));
        const auto written = read(launch->document);
        QVERIFY(written.contains(QStringLiteral("components")) && written.contains(QStringLiteral("connections")));
        QVERIFY(written.value(QStringLiteral("components")).toArray().isEmpty());
        QVERIFY(written.value(QStringLiteral("connections")).toArray().isEmpty());
        QCOMPARE(written.value(QStringLiteral("schema_version")).toString(), QStringLiteral("1.1"));
        QVERIFY(written.contains(QStringLiteral("workflow")));
        QCOMPARE(launch->arguments,
                 (QStringList{launch->document, QStringLiteral("--components"), r.components}));
    }

    void aCompositionIsNeverOverwritten()
    {
        const auto r = request();
        QVERIFY(prepareComposerLaunch(r, nullptr));
        const auto document = work_ + QStringLiteral("/compositions/River basin 2/composition.json");
        write(document, "edited in Composer");
        QString why;
        QVERIFY(!prepareComposerLaunch(r, &why));
        QVERIFY2(why.contains(QStringLiteral("River basin 2")), qPrintable(why));
        QFile kept(document);
        QVERIFY(kept.open(QIODevice::ReadOnly));
        QCOMPARE(kept.readAll(), QByteArray("edited in Composer"));
    }

    void whatIsMissingIsRefusedBeforeAnythingIsWritten_data()
    {
        QTest::addColumn<QString>("fault");
        for (const char *fault : {"native arrangement", "no Composer", "no library folder", "model not saved",
                                  "installed folder gone", "relative installed folder", "bad settings"})
            QTest::newRow(fault) << QString::fromLatin1(fault);
    }

    void whatIsMissingIsRefusedBeforeAnythingIsWritten()
    {
        QFETCH(QString, fault);
        auto r = request();
        if (fault == QLatin1String("native arrangement"))
            r.settings.insert(QStringLiteral("mode"), QStringLiteral("native"));
        else if (fault == QLatin1String("no Composer"))
            r.program = work_ + QStringLiteral("/missing");
        else if (fault == QLatin1String("no library folder"))
            r.components = work_ + QStringLiteral("/missing");
        else if (fault == QLatin1String("model not saved"))
            r.model.clear();
        else if (fault == QLatin1String("installed folder gone"))
            QVERIFY(QDir(r.installed.at(1)).removeRecursively());
        else if (fault == QLatin1String("relative installed folder"))
            r.installed[0] = QStringLiteral("components");
        else
            r.settings.insert(QStringLiteral("capacity"), 0);
        QString why;
        QVERIFY(!prepareComposerLaunch(r, &why));
        QVERIFY(!why.isEmpty());
        QVERIFY(!QFileInfo::exists(work_ + QStringLiteral("/compositions")));
        // With the library folder there, only the Composer application is asked for.
        if (fault == QLatin1String("no Composer") || fault == QLatin1String("no library folder"))
            QCOMPARE(why.contains(QStringLiteral("library folder")), fault == QLatin1String("no library folder"));
    }

    /// An installed SWMMVis ships the engine's components: an empty folder setting means that
    /// folder, a set one wins, and a build that ships none has nothing to offer.
    void anEmptyFolderSettingMeansTheShippedFolder()
    {
        // The program's folder and the shipped folder, in a macOS application and in a Windows or
        // Linux install.
        const QList<QPair<QString, QString>> layouts{
            {QStringLiteral("mac/SWMMVis.app/Contents/MacOS"),
             QStringLiteral("mac/SWMMVis.app/Contents/Resources/hydrocouple/components")},
            {QStringLiteral("install/bin"), QStringLiteral("install/share/hydrocouple/components")}};
        for (const auto &[program, shipped] : layouts) {
            QVERIFY(QDir().mkpath(work_ + QLatin1Char('/') + program));
            QCOMPARE(bundledComponentLibraryFolder(work_ + QLatin1Char('/') + program), QString());
            QVERIFY(QDir().mkpath(work_ + QLatin1Char('/') + shipped));
            QCOMPARE(bundledComponentLibraryFolder(work_ + QLatin1Char('/') + program),
                     QFileInfo(work_ + QLatin1Char('/') + shipped).canonicalFilePath());
        }
        QCOMPARE(componentLibraryFolder(work_ + QStringLiteral("/chosen")), work_ + QStringLiteral("/chosen"));
        // This test program is in a build folder, which ships no components.
        QCOMPARE(componentLibraryFolder(QStringLiteral("  ")), QString());
    }

    void theDialogAsksForANameAnArrangementAndTheModel()
    {
        ComposerOpenDialog dialog(QStringLiteral("model"), QStringLiteral("split_material"), 2);
        auto *name = dialog.findChild<QLineEdit *>(QStringLiteral("composerName"));
        auto *arrangement = dialog.findChild<QComboBox *>(QStringLiteral("composerArrangement"));
        auto *fromModel = dialog.findChild<QCheckBox *>(QStringLiteral("composerFromModel"));
        auto *note = dialog.findChild<QLabel *>(QStringLiteral("composerNote"));
        auto *message = dialog.findChild<QLabel *>(QStringLiteral("composerError"));
        auto *buttons = dialog.findChild<QDialogButtonBox *>();
        QVERIFY(name && arrangement && fromModel && note && message && buttons);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));

        // The project's arrangement is offered first; the native engine is no composition.
        QCOMPARE(dialog.name(), QStringLiteral("model"));
        QCOMPARE(arrangement->count(), 3);
        QCOMPARE(arrangement->findData(QStringLiteral("native")), -1);
        QCOMPARE(dialog.mode(), QStringLiteral("split_material"));
        QVERIFY(dialog.fromModel());
        QVERIFY2(note->text().contains(QStringLiteral("saved model")) &&
                     note->text().endsWith(QStringLiteral("Folders of installed components: 2")),
                 qPrintable(note->text()));
        QTest::qWait(30);
        dialog.grab().save(QStringLiteral(COMPOSER_OUTPUT_DIRECTORY "/open_in_composer.png"));
        swmmvis_test::assertDialogA11y(&dialog);

        // A name that cannot be a folder keeps the dialog open and says why.
        name->setText(QStringLiteral("../elsewhere"));
        buttons->button(QDialogButtonBox::Ok)->click();
        QVERIFY(dialog.isVisible());
        QCOMPARE(dialog.result(), int(QDialog::Rejected));
        QVERIFY(!message->text().isEmpty());
        QTest::qWait(30); // Let the layout make room for the message before the picture.
        dialog.grab().save(QStringLiteral(COMPOSER_OUTPUT_DIRECTORY "/open_in_composer_bad_name.png"));

        name->setText(QStringLiteral("  River basin 2 "));
        arrangement->setCurrentIndex(arrangement->findData(QStringLiteral("complete")));
        fromModel->setChecked(false);
        buttons->button(QDialogButtonBox::Ok)->click();
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
        QCOMPARE(dialog.name(), QStringLiteral("River basin 2"));
        QCOMPARE(dialog.mode(), QStringLiteral("complete"));
        QVERIFY(!dialog.fromModel());
    }
};

QTEST_MAIN(TestComposerLaunch)
#include "test_composerlaunch.moc"
