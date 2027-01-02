/**
 * @file aiconnection.cpp
 * @brief Checks, endpoint addresses and settings storage of AI provider connections.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "ai/aiconnection.h"
#include <QCoreApplication>
#include <QHostAddress>
#include <QRegularExpression>
#include <QSettings>
#include <algorithm>
namespace openswmmvis
{
namespace
{
const QString kGroup = QStringLiteral("ai/connections");
/** @brief Translate in this file's context. @param[in] text Source text. @return Translation. */
QString tr(const char *text)
{
    return QCoreApplication::translate("AiConnection", text);
}
}

bool isThisComputer(const QUrl &url)
{
    const auto host = url.host().toLower();
    return host == QLatin1String("localhost") || QHostAddress(host).isLoopback();
}

QString AiConnection::problem() const
{
    if (!address.isValid() || address.host().isEmpty())
        return tr("The address is not valid.");
    if (!address.userInfo().isEmpty())
        return tr("The address must not contain a user name or password.");
    if (address.hasQuery() || address.hasFragment())
        return tr("The address must end at its path, without a query.");
    if (address.scheme() != QLatin1String("https") &&
        !(address.scheme() == QLatin1String("http") && isThisComputer(address)))
        return tr("The address must use https. Plain http is allowed only for this computer.");
    static const QRegularExpression variable(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]*$"));
    if (secret == Secret::Environment && !variable.match(environmentVariable).hasMatch())
        return tr("The environment variable's name is not valid.");
    return {};
}

QUrl AiConnection::endpoint(const QString &path) const
{
    QUrl url(address);
    auto base = url.path();
    while (base.endsWith('/'))
        base.chop(1);
    url.setPath(base + '/' + path);
    return url;
}

QList<AiConnection> AiConnectionStore::all() const
{
    QList<AiConnection> found;
    mSettings->beginGroup(kGroup);
    for (const auto &id : mSettings->childGroups()) {
        mSettings->beginGroup(id);
        AiConnection c;
        c.id = id;
        c.name = mSettings->value("name").toString();
        const auto format = mSettings->value("format").toString();
        c.address = QUrl(mSettings->value("address").toString());
        // OpenAI's own models take tools together with reasoning only in its newer format, so a
        // connection to its server uses that one however it was entered.
        c.format = format == QLatin1String("anthropic") ? AiConnection::Format::Anthropic
                   : format == QLatin1String("openai-responses")
                           || c.address.host() == QLatin1String("api.openai.com")
                       ? AiConnection::Format::OpenAiResponses
                       : AiConnection::Format::OpenAiCompatible;
        c.model = mSettings->value("model").toString();
        const auto secret = mSettings->value("secret").toString();
        c.secret = secret == QLatin1String("environment") ? AiConnection::Secret::Environment
                   : secret == QLatin1String("none")      ? AiConnection::Secret::None
                                                          : AiConnection::Secret::Stored;
        c.environmentVariable = mSettings->value("environmentVariable").toString();
        mSettings->endGroup();
        // A format this version does not know must not be sent as another one.
        if (format == QLatin1String("anthropic") || format == QLatin1String("openai")
            || format == QLatin1String("openai-responses"))
            found.append(c);
    }
    mSettings->endGroup();
    std::sort(found.begin(), found.end(), [](const AiConnection &a, const AiConnection &b) {
        return a.name.localeAwareCompare(b.name) < 0;
    });
    return found;
}

void AiConnectionStore::save(const AiConnection &c)
{
    Q_ASSERT(!c.id.isEmpty());
    mSettings->beginGroup(kGroup + '/' + c.id);
    mSettings->setValue("name", c.name);
    mSettings->setValue("format", c.format == AiConnection::Format::Anthropic         ? "anthropic"
                                  : c.format == AiConnection::Format::OpenAiResponses ? "openai-responses"
                                                                                      : "openai");
    mSettings->setValue("address", c.address.toString());
    mSettings->setValue("model", c.model);
    mSettings->setValue("secret", c.secret == AiConnection::Secret::Environment ? "environment"
                                  : c.secret == AiConnection::Secret::None      ? "none"
                                                                                : "stored");
    mSettings->setValue("environmentVariable", c.environmentVariable);
    mSettings->endGroup();
}

void AiConnectionStore::remove(const QString &id)
{
    mSettings->remove(kGroup + '/' + id);
}
}
