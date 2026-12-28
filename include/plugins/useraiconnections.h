/**
 * @file useraiconnections.h
 * @brief The user's AI provider connections, shared by Preferences and every extension.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
namespace openswmmvis
{
class AiConnections;
/** @brief One model for the session, so a key kept only for the session outlives the dialog it was
 * entered in. GUI thread only. @return Model owned by the application, made on first use. */
AiConnections *userAiConnections();
}
