/**
 * @file test_ai_providers_page.cpp
 * @brief Preferences → AI providers over a stand-in server and stand-in key stores.
 * @details Settings and pictures of the page go to tests/output/ai for review.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "sdk/INetworkPolicy.hpp"
#include "standinserver.h"
#include "ui/dialogs/aiproviderspage.h"
#include "ui/theme/thememanager.h"
#include <QComboBox>
#include <QDate>
#include <QDir>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QTreeWidget>
#include <QtTest>
using namespace openswmmvis;
namespace
{
const QString KEY = QStringLiteral("test-key-0123456789");
class NoNetwork final : public OpenSWMM::Sdk::INetworkPolicy
{
public:
    bool allowed(const QUrl &) const override { return false; }
    QNetworkAccessManager *shared() override { return nullptr; }
};
/** @brief A store that says it is permanent and answers late, as a system's does. */
class LateStore final : public CredentialStore
{
public:
    QHash<QString, QString> keys;
    QString failure; ///< Error to answer changes with.
    bool permanent = true;
    int reads = 0;
    bool persistent() const override { return permanent; }
    void write(const QString &id, const QString &key, Done done) override
    {
        QTimer::singleShot(5, [=, this] {
            if (failure.isEmpty())
                keys.insert(id, key);
            done(failure);
        });
    }
    void read(const QString &id, Secret done) override
    {
        ++reads;
        done(keys.value(id), {});
    }
    void remove(const QString &id, Done done) override
    {
        QTimer::singleShot(5, [=, this] {
            if (failure.isEmpty())
                keys.remove(id);
            done(failure);
        });
    }
};
}
class AiProvidersPageTest : public QObject
{
    Q_OBJECT
    NoNetwork mPolicy;
    std::unique_ptr<QSettings> mSettings;
    LateStore *mKeys = nullptr;
    std::unique_ptr<AiConnections> mModel;
    std::unique_ptr<AiProvidersPage> mPage;
    template <typename T> T *on(QWidget *parent, const char *name)
    {
        return parent->findChild<T *>(QLatin1String(name));
    }
    AiConnectionDialog *open(const char *button)
    {
        on<QPushButton>(mPage.get(), button)->click();
        return mPage->findChild<AiConnectionDialog *>();
    }
    /** @brief Save a connection straight into the model. */
    QString add(const QString &name, const QString &address,
                AiConnection::Secret secret = AiConnection::Secret::Stored)
    {
        AiConnection c;
        c.name = name;
        c.address = QUrl(address);
        c.model = "model-x";
        c.format = AiConnection::Format::OpenAiCompatible;
        c.secret = secret;
        c.environmentVariable = secret == AiConnection::Secret::Environment ? "SWMMVIS_TEST_NOT_SET" : "";
        QString error = "waiting";
        mModel->save(c, secret == AiConnection::Secret::Stored ? KEY : QString(), this,
                     [&error](const QString &e) { error = e; });
        if (!QTest::qWaitFor([&error] { return error != "waiting"; }) || !error.isEmpty())
            return {};
        for (const auto &saved : mModel->all())
            if (saved.name == name)
                return saved.id;
        return {};
    }
    AiConnection saved(const QString &id)
    {
        for (const auto &c : mModel->all())
            if (c.id == id)
                return c;
        return {};
    }
    QString settingsText()
    {
        mSettings->sync();
        QFile file(mSettings->fileName());
        return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
    }
private slots:
    void initTestCase() { QVERIFY(QDir().mkpath(AI_OUTPUT_DIRECTORY)); }
    void init()
    {
        mPage.reset();
        mModel.reset();
        mSettings = std::make_unique<QSettings>(QStringLiteral(AI_OUTPUT_DIRECTORY "/page.ini"),
                                                QSettings::IniFormat);
        mSettings->clear();
        auto keys = std::make_unique<LateStore>();
        mKeys = keys.get();
        mModel = std::make_unique<AiConnections>(&mPolicy, mSettings.get(), std::move(keys));
        mPage = std::make_unique<AiProvidersPage>(mModel.get());
        mPage->resize(780, 420);
        mPage->show();
    }
    void cleanup() { mPage.reset(); }
    void addsAConnection()
    {
        StandInServer server;
        server.answer = R"({"data":[{"id":"model-a"},{"id":"model-b"}]})";
        QPointer<AiConnectionDialog> dialog = open("aiAdd");
        QVERIFY(dialog);
        auto *save = on<QPushButton>(dialog, "aiSave"), *test = on<QPushButton>(dialog, "aiDialogTest");
        QCOMPARE(on<QLineEdit>(dialog, "aiAddress")->text(), QString("https://api.anthropic.com/v1"));
        QVERIFY(!save->isEnabled() && !test->isEnabled()); // No key yet.
        QCOMPARE(on<QLineEdit>(dialog, "aiKey")->echoMode(), QLineEdit::Password);
        on<QLineEdit>(dialog, "aiAddress")->setText(server.address());
        on<QLineEdit>(dialog, "aiKey")->setText(" " + KEY + "\n");
        QVERIFY(test->isEnabled() && !save->isEnabled()); // No model yet.
        test->click();
        auto *result = on<QLabel>(dialog, "aiResult");
        QTRY_VERIFY(result->text().startsWith("Works"));
        QCOMPARE(server.requests[0].headers.value("authorization"), "Bearer " + KEY.toUtf8());
        QVERIFY(mKeys->keys.isEmpty() && mModel->all().isEmpty()); // A test saves nothing.
        auto *models = on<QComboBox>(dialog, "aiModel");
        QCOMPARE(models->count(), 2);
        models->setCurrentIndex(1);
        dialog->grab().save(QStringLiteral(AI_OUTPUT_DIRECTORY "/add_connection.png"));
        QVERIFY(save->isEnabled());
        save->click();
        QTRY_COMPARE(mModel->all().size(), 1);
        QTRY_VERIFY(!dialog);
        const auto c = mModel->all().first();
        QCOMPARE(c.model, QString("model-b"));
        QCOMPARE(c.format, AiConnection::Format::Anthropic);
        QCOMPARE(mKeys->keys.value(c.id), KEY);
        QCOMPARE(mModel->defaultId(), c.id);
        QVERIFY(!settingsText().contains(KEY));
        QCOMPARE(on<QTreeWidget>(mPage.get(), "aiConnections")->topLevelItemCount(), 1);
    }
    void aStoredKeyStaysWithItsServer()
    {
        StandInServer first, second;
        const auto id = add("One", first.address());
        QVERIFY(!id.isEmpty());
        QPointer<AiConnectionDialog> dialog = open("aiEdit");
        auto *save = on<QPushButton>(dialog, "aiSave"), *test = on<QPushButton>(dialog, "aiDialogTest");
        auto *key = on<QLineEdit>(dialog, "aiKey");
        QVERIFY(key->text().isEmpty()); // The stored key is never shown.
        QVERIFY(save->isEnabled() && test->isEnabled());
        on<QLineEdit>(dialog, "aiAddress")->setText(second.address());
        QVERIFY(!save->isEnabled() && !test->isEnabled());
        QVERIFY(on<QLabel>(dialog, "aiKeyHint")->text().contains("another server"));
        // The model refuses too, whatever view asks.
        auto moved = saved(id);
        moved.address = QUrl(second.address());
        QString error;
        mModel->save(moved, {}, this, [&error](const QString &e) { error = e; });
        QVERIFY(!error.isEmpty());
        bool answered = false;
        mModel->test(moved, {}, this, [&](const QList<AiModel> &, const QString &e) {
            error = e;
            answered = true;
        });
        QTRY_VERIFY(answered);
        QVERIFY(error.contains("No key"));
        QCOMPARE(second.requests.size(), 0);
        QCOMPARE(saved(id).address, QUrl(first.address()));
        key->setText("second-key");
        QVERIFY(save->isEnabled());
        save->click();
        QTRY_VERIFY(!dialog);
        QCOMPARE(saved(id).address, QUrl(second.address()));
        QCOMPARE(mKeys->keys.value(id), QString("second-key"));
    }
    void anUnusedKeyIsNotLeftBehind()
    {
        const auto id = add("One", "http://localhost:1/v1");
        auto c = saved(id);
        c.secret = AiConnection::Secret::None;
        bool done = false;
        mModel->save(c, {}, this, [&done](const QString &) { done = true; });
        QTRY_VERIFY(done);
        QVERIFY(mKeys->keys.isEmpty());
    }
    void removing()
    {
        const auto id = add("One", "http://localhost:1/v1");
        const auto press = [this](const QString &label) {
            on<QPushButton>(mPage.get(), "aiRemove")->click();
            auto *box = mPage->findChild<QMessageBox *>();
            for (auto *button : box->buttons())
                if (button->text().remove('&') == label)
                    button->click();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            QTest::qWait(30);
        };
        press("Cancel");
        QCOMPARE(mModel->all().size(), 1);
        mKeys->failure = "The store said no.";
        press("Remove");
        QCOMPARE(mModel->all().size(), 1); // A key is not orphaned.
        QCOMPARE(on<QLabel>(mPage.get(), "aiError")->text(), mKeys->failure);
        mKeys->failure.clear();
        press("Remove");
        QTRY_VERIFY(mModel->all().isEmpty());
        QVERIFY(mKeys->keys.isEmpty());
        QVERIFY(!settingsText().contains(id));
    }
    void aKeyThatCannotBeStored()
    {
        mKeys->failure = "The store said no.";
        QVERIFY(add("One", "http://localhost:1/v1").isEmpty());
        QVERIFY(mModel->all().isEmpty());
    }
    void statuses()
    {
        StandInServer server;
        server.answer = R"({"data":[{"id":"model-x"}]})";
        const auto works = add("A works", server.address());
        const auto variable = add("B variable", "https://ai.example.org/v1",
                                  AiConnection::Secret::Environment);
        const auto local = add("C local", "http://localhost:1/v1", AiConnection::Secret::None);
        auto *list = on<QTreeWidget>(mPage.get(), "aiConnections");
        QCOMPARE(list->topLevelItemCount(), 3);
        QCOMPARE(list->topLevelItem(0)->text(3), QString("Not tested"));
        QVERIFY(list->topLevelItem(1)->text(3).contains("SWMMVIS_TEST_NOT_SET"));
        QCOMPARE(mKeys->reads, 0); // Listing asks the system for no key.
        list->setCurrentItem(list->topLevelItem(0));
        on<QPushButton>(mPage.get(), "aiTest")->click();
        QTRY_COMPARE(list->topLevelItem(0)->text(3), QString("Works"));
        AiReply reply;
        reply.usage = {1204000, -1, 38500};
        reply.stop = AiReply::Stop::ToolCalls;
        AiPart call;
        call.kind = AiPart::Kind::ToolCall;
        reply.message.parts.append(call);
        mModel->record(saved(works), reply, "org.example.one");
        QCOMPARE(list->topLevelItem(0)->text(3), QString("Works, can use tools"));
        QCOMPARE(mModel->tokens(works).input, 1204000);
        mModel->record(saved(works), reply, "org.example.two");
        QCOMPARE(mModel->tokens(works).output, 77000);
        QCOMPARE(mModel->tokensByExtension(works).value("org.example.two").output, 38500);
        QCOMPARE(list->topLevelItem(0)->toolTip(4).count("org.example."), 2);
        QCOMPARE(mModel->tokens(local).input, 0);
        QVERIFY(mModel->defaultId() == works);
        list->setCurrentItem(list->topLevelItem(2));
        on<QPushButton>(mPage.get(), "aiDefault")->click();
        QCOMPARE(mModel->defaultId(), local);
        QVERIFY(list->topLevelItem(2)->text(0).contains("(default)"));
        for (const auto mode : {ui::ThemeManager::Mode::Light, ui::ThemeManager::Mode::Dark}) {
            ui::ThemeManager::instance()->setMode(mode);
            mPage->hide();
            mPage->show();
            QTest::qWait(50);
        mPage->grab().save(QStringLiteral(AI_OUTPUT_DIRECTORY "/page_%1.png")
                                   .arg(mode == ui::ThemeManager::Mode::Dark ? "dark" : "light"));
        }
        // Last month's count is not this month's.
        mSettings->setValue("ai/usage/" + works + "/month", "2020-01");
        QCOMPARE(mModel->tokens(works).input, 0);
        QVERIFY(mModel->tokensByExtension(works).isEmpty());
        QVERIFY(!variable.isEmpty());
    }
    /** An extension's permission is shown, and withdrawn by clearing its box. */
    void permissions()
    {
        const auto id = add("A", "http://localhost:1/v1", AiConnection::Secret::None);
        auto *grants = on<QListWidget>(mPage.get(), "aiGrants");
        QVERIFY(grants->isHidden());
        using Permission = AiConnections::Permission;
        QCOMPARE(mModel->permission(id, "org.example.one"), Permission::NotAsked);
        mModel->setPermission(id, {"org.example.one", "Example one", true});
        mModel->setPermission(id, {"org.example.two", "Example two", false});
        QCOMPARE(grants->count(), 2);
        QVERIFY(!grants->isHidden());
        QCOMPARE(grants->item(0)->text(), QString("Example one"));
        QCOMPARE(grants->item(1)->checkState(), Qt::Unchecked);
        mPage->grab().save(QStringLiteral(AI_OUTPUT_DIRECTORY "/page_permissions.png"));
        grants->item(0)->setCheckState(Qt::Unchecked);
        QTRY_COMPARE(mModel->permission(id, "org.example.one"), Permission::Denied);
        QCOMPARE(grants->count(), 2);
        mModel->remove(id, this, [](const QString &) {});
        QTRY_COMPARE(mModel->permission(id, "org.example.two"), Permission::NotAsked);
        mModel->setPermission("gone", {"org.example.one", "Example one", true});
        QCOMPARE(mModel->permission("gone", "org.example.one"), Permission::NotAsked);
    }
    void notices()
    {
        const auto id = add("One", "http://localhost:1/v1");
        auto *notice = on<QLabel>(mPage.get(), "aiNotice");
        QVERIFY(notice->isHidden());
        mSettings->setValue("extensions/network/offline", true);
        mPage->hide();
        mPage->show();
        QVERIFY(notice->isVisible() && notice->text().contains("Work offline"));
        QVERIFY(!on<QPushButton>(mPage.get(), "aiTest")->isEnabled());
        QSignalSpy asked(mPage.get(), &AiProvidersPage::networkRequested);
        emit notice->linkActivated("network");
        QCOMPARE(asked.size(), 1);
        mKeys->permanent = false;
        mKeys->keys.clear(); // As after a restart.
        mPage->hide();
        mPage->show();
        QVERIFY(notice->text().contains("no password store"));
        QTRY_VERIFY(notice->height() >= notice->heightForWidth(notice->width()));
        QCOMPARE(mModel->status(saved(id)).kind, AiConnections::Status::Kind::Problem);
        QTest::qWait(50);
        mPage->grab().save(QStringLiteral(AI_OUTPUT_DIRECTORY "/page_notices.png"));
    }
};
QTEST_MAIN(AiProvidersPageTest)
#include "test_ai_providers_page.moc"
