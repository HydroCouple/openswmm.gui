/**
 * @file standinserver.h
 * @brief A server on this computer that records requests and gives prepared answers.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include <QHash>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
/** @brief One HTTP answer per connection, sent in small pieces. */
class StandInServer : public QTcpServer
{
public:
    /** @brief A request as it arrived. */
    struct Request
    {
        QByteArray line;                        ///< Such as "POST /v1/messages HTTP/1.1".
        QHash<QByteArray, QByteArray> headers; ///< By lower-case name.
        QByteArray body;
    };
    QList<Request> requests;
    QByteArray status = "200 OK";
    QByteArray extraHeaders; ///< Complete lines ending in CRLF.
    QByteArray answer;
    QList<QByteArray> answers; ///< Given first, one to each request.
    int pieces = 7;          ///< Bytes per write.
    bool stall = false;      ///< Whether to stop half way and keep the connection open.

    StandInServer()
    {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this] {
            auto *socket = nextPendingConnection();
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] { read(socket); });
        });
    }
    QString address() const { return QStringLiteral("http://127.0.0.1:%1/v1").arg(serverPort()); }

private:
    void read(QTcpSocket *socket)
    {
        const auto received = socket->property("received").toByteArray() + socket->readAll();
        socket->setProperty("received", received);
        const auto end = received.indexOf("\r\n\r\n");
        if (end < 0)
            return;
        Request request;
        auto lines = received.left(end).split('\n');
        request.line = lines.takeFirst().trimmed();
        for (const auto &line : lines)
            request.headers.insert(line.left(line.indexOf(':')).trimmed().toLower(),
                                   line.mid(line.indexOf(':') + 1).trimmed());
        request.body = received.mid(end + 4);
        if (request.body.size() < request.headers.value("content-length").toInt())
            return;
        requests.append(request);
        if (!answers.isEmpty())
            answer = answers.takeFirst();
        socket->write("HTTP/1.1 " + status + "\r\n" + extraHeaders + "Connection: close\r\n\r\n");
        const auto total = stall ? answer.size() / 2 : answer.size();
        for (qsizetype at = 0; at < total; at += pieces) {
            socket->write(answer.mid(at, qMin<qsizetype>(pieces, total - at)));
            socket->flush();
        }
        if (!stall)
            socket->disconnectFromHost();
    }
};
