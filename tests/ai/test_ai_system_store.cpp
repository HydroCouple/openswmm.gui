/**
 * @file test_ai_system_store.cpp
 * @brief The operating system's password store, for real.
 * @details Runs only when SWMMVIS_TEST_SYSTEM_STORE is set, because it adds and removes an entry in
 * the user's own store. "write" and "read" run as separate processes, as a restart would.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "ai/systemcredentialstore.h"
#include <QProcess>
#include <QtTest>
using namespace openswmmvis;
namespace
{
const QString SERVICE = QStringLiteral("SWMMVis test entry");
const QString VALUE = QStringLiteral("test-value-é-0123456789");
/** @brief Wait for one answer. @return Whether it came. */
template <typename Start> bool answered(Start start)
{
    bool done = false;
    start([&done] { done = true; });
    return QTest::qWaitFor([&done] { return done; }, 20000);
}
}
class AiSystemStoreTest : public QObject
{
    Q_OBJECT
    SystemCredentialStore mStore{SERVICE};
    QString mValue, mError;
    bool write(const QString &value)
    {
        return answered([&](auto done) {
            mStore.write("one", value, [=, this](const QString &error) { mError = error; done(); });
        });
    }
    bool read(const QString &id)
    {
        return answered([&](auto done) {
            mStore.read(id, [=, this](const QString &value, const QString &error) {
                mValue = value;
                mError = error;
                done();
            });
        });
    }
    bool remove()
    {
        return answered([&](auto done) {
            mStore.remove("one", [=, this](const QString &error) { mError = error; done(); });
        });
    }
private slots:
    void initTestCase()
    {
        if (!qEnvironmentVariableIsSet("SWMMVIS_TEST_SYSTEM_STORE"))
            QSKIP("Set SWMMVIS_TEST_SYSTEM_STORE to test this computer's password store.");
        if (!SystemCredentialStore::available())
            QSKIP("This computer has no password store running.");
    }
    void keepsReplacesAndForgets()
    {
        QVERIFY(remove()); // Not there yet, which is not an error.
        QVERIFY2(mError.isEmpty(), qPrintable(mError));
        QVERIFY(write("first"));
        QVERIFY2(mError.isEmpty(), qPrintable(mError));
        QVERIFY(write(VALUE));
        QVERIFY2(mError.isEmpty(), qPrintable(mError));
        QVERIFY(read("two"));
        QVERIFY(mValue.isEmpty() && mError.isEmpty());
        // A second process finds it, as SWMMVis would after a restart.
        QProcess again;
        again.start(QCoreApplication::applicationFilePath(), {"--read"});
        QVERIFY(again.waitForFinished(30000));
        QCOMPARE(again.exitCode(), 0);
        QVERIFY(remove());
        QVERIFY2(mError.isEmpty(), qPrintable(mError));
        QVERIFY(read("one"));
        QVERIFY(mValue.isEmpty() && mError.isEmpty());
    }
    void cleanupTestCase()
    {
        if (qEnvironmentVariableIsSet("SWMMVIS_TEST_SYSTEM_STORE"))
            remove();
    }
};
int main(int argc, char **argv)
{
    // The macOS store answers on the main run loop, which a program with windows has anyway.
    qputenv("QT_EVENT_DISPATCHER_CORE_FOUNDATION", "1");
    QCoreApplication app(argc, argv);
    if (app.arguments().contains("--read")) {
        SystemCredentialStore store(SERVICE);
        bool same = false;
        const bool came = answered([&](auto done) {
            store.read("one", [&, done](const QString &value, const QString &) {
                same = value == VALUE;
                done();
            });
        });
        return came && same ? 0 : 1;
    }
    AiSystemStoreTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "test_ai_system_store.moc"
