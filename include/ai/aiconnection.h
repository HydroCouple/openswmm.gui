/**
 * @file aiconnection.h
 * @brief The user's AI provider connections: name, wire format, address, model and secret source.
 * @details Settings hold everything but the secret. A connection refers to its secret by id, or
 * names an environment variable; the variable's value is never stored.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include <QList>
#include <QString>
#include <QUrl>
class QSettings;
namespace openswmmvis
{
/** @brief One connection as the user set it up. */
struct AiConnection
{
    enum class Format { Anthropic, OpenAiCompatible, OpenAiResponses };
    enum class Secret { Stored, Environment, None };
    QString id;                                ///< Stable generated id; also the secret's key.
    QString name;                              ///< The user's name for it.
    Format format = Format::Anthropic;         ///< Wire format its address speaks.
    QUrl address;                              ///< Base address, such as https://api.anthropic.com/v1.
    QString model;                             ///< Model id; never fixed in code.
    Secret secret = Secret::Stored;            ///< Where its key comes from.
    QString environmentVariable;               ///< Variable name when secret is Environment.

    /** @brief Say why this connection cannot be used. @return Empty when it can. */
    QString problem() const;
    /** @brief Resolve an endpoint under the base address, keeping the base's own path.
     * @param[in] path Relative path without a leading slash. @return Full address. */
    QUrl endpoint(const QString &path) const;
};

/** @brief Whether an address is this computer, where plain HTTP is allowed.
 * @param[in] url Address. @return True for localhost, 127.0.0.0/8 and ::1. */
bool isThisComputer(const QUrl &url);

/** @brief Reads and writes connections under ai/connections/ in the host settings. */
class AiConnectionStore
{
public:
    /** @brief Bind to settings. @param[in] settings Borrowed host settings; must outlive this. */
    explicit AiConnectionStore(QSettings *settings) : mSettings(settings) {}
    /** @brief List connections by name. @return Owning copies. */
    QList<AiConnection> all() const;
    /** @brief Add or replace one. @param[in] connection Must have an id. */
    void save(const AiConnection &connection);
    /** @brief Remove one from settings; its secret is removed by the caller.
     * @param[in] id Connection id. */
    void remove(const QString &id);

private:
    QSettings *mSettings; ///< Borrowed host settings.
};
}
