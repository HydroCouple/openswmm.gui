/**
 * @file systemcredentialstore.cpp
 * @brief QtKeychain behind the credential store interface.
 * @details The library's plain-text fallback is off by default and is never turned on.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "ai/systemcredentialstore.h"
#include <QCoreApplication>
#include <keychain.h>
namespace openswmmvis
{
namespace
{
/** @brief Describe a failure for the user. @param[in] job Finished job. @return Message, or empty. */
QString problem(const QKeychain::Job *job)
{
    const auto tr = [](const char *text) {
        return QCoreApplication::translate("SystemCredentialStore", text);
    };
    switch (job->error()) {
    case QKeychain::NoError:
    case QKeychain::EntryNotFound:
        return {};
    case QKeychain::AccessDeniedByUser:
    case QKeychain::AccessDenied:
        return tr("The system's password store did not allow access.");
    case QKeychain::NoBackendAvailable:
    case QKeychain::NotImplemented:
        return tr("This computer has no password store that SWMMVis can use.");
    default:
        return tr("The system's password store reported a problem: %1").arg(job->errorString());
    }
}
}

SystemCredentialStore::SystemCredentialStore(QString service) : mService(std::move(service)) {}

bool SystemCredentialStore::available()
{
    return QKeychain::isAvailable();
}

QString SystemCredentialStore::entry(const QString &id) const
{
    return mService + '/' + id; // Windows finds an entry by this name alone.
}

void SystemCredentialStore::write(const QString &id, const QString &secret, Done done)
{
    auto *job = new QKeychain::WritePasswordJob(mService);
    job->setKey(entry(id));
    job->setTextData(secret);
    QObject::connect(job, &QKeychain::Job::finished,
                     [done](QKeychain::Job *finished) { done(problem(finished)); });
    job->start();
}

void SystemCredentialStore::read(const QString &id, Secret done)
{
    auto *job = new QKeychain::ReadPasswordJob(mService);
    job->setKey(entry(id));
    QObject::connect(job, &QKeychain::Job::finished, [job, done](QKeychain::Job *) {
        done(job->error() == QKeychain::NoError ? job->textData() : QString(), problem(job));
    });
    job->start();
}

void SystemCredentialStore::remove(const QString &id, Done done)
{
    auto *job = new QKeychain::DeletePasswordJob(mService);
    job->setKey(entry(id));
    QObject::connect(job, &QKeychain::Job::finished,
                     [done](QKeychain::Job *finished) { done(problem(finished)); });
    job->start();
}

std::unique_ptr<CredentialStore> makeCredentialStore()
{
    if (SystemCredentialStore::available())
        return std::make_unique<SystemCredentialStore>();
    return std::make_unique<SessionCredentialStore>();
}
}
