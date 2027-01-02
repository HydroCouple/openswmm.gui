/**
 * @file sseparser.cpp
 * @brief Line handling of the server-sent event reader.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "ai/sseparser.h"
namespace openswmmvis
{
QList<SseEvent> SseParser::feed(const QByteArray &bytes)
{
    QList<SseEvent> out;
    mBuffer += bytes;
    qsizetype start = 0;
    for (qsizetype end; (end = mBuffer.indexOf('\n', start)) >= 0; start = end + 1)
        line(mBuffer.mid(start, end - start), out);
    mBuffer.remove(0, start);
    return out;
}

QList<SseEvent> SseParser::finish()
{
    QList<SseEvent> out;
    if (!mBuffer.isEmpty())
        line(std::exchange(mBuffer, {}), out);
    line({}, out);
    return out;
}

void SseParser::line(QByteArray text, QList<SseEvent> &out)
{
    if (text.endsWith('\r'))
        text.chop(1);
    if (text.isEmpty()) {
        if (mHasData)
            out.append(mEvent);
        mEvent = {};
        mHasData = false;
        return;
    }
    const auto colon = text.indexOf(':');
    if (colon == 0)
        return; // A comment, which some servers send to keep the connection open.
    const auto field = colon < 0 ? text : text.left(colon);
    auto value = colon < 0 ? QByteArray() : text.mid(colon + 1);
    if (value.startsWith(' '))
        value.remove(0, 1);
    if (field == "event") {
        mEvent.name = value;
    } else if (field == "data") {
        if (mHasData)
            mEvent.data += '\n';
        mEvent.data += value;
        mHasData = true;
    }
}
}
