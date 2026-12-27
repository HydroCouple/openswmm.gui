/**
 * @file sseparser.h
 * @brief Incremental reader for server-sent events, as both AI wire formats stream them.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include <QByteArray>
#include <QList>
namespace openswmmvis
{
/** @brief One event: its name, empty when the server gave none, and its data. */
struct SseEvent
{
    QByteArray name;
    QByteArray data;
};
/** @brief Splits a byte stream into events, whatever the network's chunk boundaries are.
 * @details Comment lines are skipped. Lines may end in LF or CRLF. */
class SseParser
{
public:
    /** @brief Add received bytes. @param[in] bytes Next bytes. @return Events now complete. */
    QList<SseEvent> feed(const QByteArray &bytes);
    /** @brief End the stream. @return A last event whose blank line never came, if any. */
    QList<SseEvent> finish();

private:
    void line(QByteArray text, QList<SseEvent> &out);
    QByteArray mBuffer; ///< Bytes of a line not yet ended.
    SseEvent mEvent;    ///< Event being read.
    bool mHasData = false; ///< Whether mEvent has a data line.
};
}
