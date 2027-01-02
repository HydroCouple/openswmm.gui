/**
 * @file useraiconnections.cpp
 * @brief The user's AI provider connections, over the application's settings and key store.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "plugins/useraiconnections.h"
#include "ai/aiconnections.h"
#include "ai/systemcredentialstore.h"
#include "plugins/extensionnetwork.h"
#include <QCoreApplication>
namespace openswmmvis
{
AiConnections *userAiConnections()
{
    static AiConnections *const connections = [] {
        auto *settings = new QSettings(qApp);
        return new AiConnections(new ExtensionNetwork(settings, qApp), settings,
                                 makeCredentialStore(), qApp);
    }();
    return connections;
}
}
