/**
 * @file      heighttileserver.h
 * @brief     A local stand-in for the online terrain service, for tests: nothing leaves the machine.
 * @details   Answers /{z}/{x}/{y}.webp with a 512 pixel lossless WebP tile of Terrarium heights
 *            taken from a function of longitude and latitude, and keeps every request it gets. The
 *            tiles are written here, pixel by pixel without compression, because Qt writes WebP
 *            only with the add-on the app does without.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_TESTS_HEIGHTTILESERVER_H
#define OPENSWMMVIS_TESTS_HEIGHTTILESERVER_H

#include <QByteArray>
#include <QHostAddress>
#include <QList>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QTcpServer>
#include <QTcpSocket>

#include <algorithm>
#include <cmath>
#include <functional>

class HeightTileServer : public QTcpServer
{
public:
    using Surface = std::function<double(double lon, double lat)>; ///< Meters.
    enum class Answer { Tile, NotFound, Unavailable, Garbage, Nothing };

    static constexpr int kSize = 512;

    explicit HeightTileServer(Surface surface) : m_surface(std::move(surface))
    {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *socket = nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                    const QByteArray request = socket->readAll();
                    if (socket->property("asked").toBool())
                        return;
                    socket->setProperty("asked", true);
                    const QString target = QString::fromUtf8(
                        request.left(request.indexOf("\r\n")).split(' ').value(1));
                    requests.append(target);
                    if (answer == Answer::Nothing)
                        m_waiting.append({socket, target});
                    else
                        reply(socket, target);
                });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
    }

    Answer answer = Answer::Tile; ///< How requests are answered from now on.
    QStringList requests;         ///< Every request's target, as "/12/2156/1282.webp".
    QStringList missing;          ///< Targets the service does not have: answered 404.

    /*! \brief The address to give a TerrainSource. */
    [[nodiscard]] QString address() const
    {
        return QStringLiteral("http://127.0.0.1:%1/{z}/{x}/{y}.webp").arg(serverPort());
    }
    /*! \brief Answers what Answer::Nothing kept waiting. */
    void release(Answer with = Answer::Tile)
    {
        answer = with;
        const auto waiting = std::exchange(m_waiting, {});
        for (const auto &[socket, target] : waiting)
            if (socket)
                reply(socket, target);
    }
    /*! \brief The zooms asked for, each once. */
    [[nodiscard]] QList<int> zooms() const
    {
        QList<int> out;
        for (const QString &target : requests)
            if (const int z = target.section(QLatin1Char('/'), 1, 1).toInt(); !out.contains(z))
                out.append(z);
        std::sort(out.begin(), out.end());
        return out;
    }

private:
    void reply(QTcpSocket *socket, const QString &target)
    {
        QByteArray status = "200 OK";
        QByteArray body;
        if (answer == Answer::NotFound || missing.contains(target))
            status = "404 Not Found";
        else if (answer == Answer::Unavailable)
            status = "503 Service Unavailable";
        else if (answer == Answer::Garbage)
            body = "<html>Maintenance</html>";
        else
            body = tile(
                target.section(QLatin1Char('/'), 1, 1).toInt(),
                target.section(QLatin1Char('/'), 2, 2).toInt(),
                target.section(QLatin1Char('/'), 3, 3).section(QLatin1Char('.'), 0, 0).toInt());
        socket->write("HTTP/1.1 " + status + "\r\nContent-Length: " +
                      QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
        socket->disconnectFromHost();
    }

    /*! \brief Puts bits into bytes, the least significant first. */
    struct BitWriter {
        QByteArray bytes;
        quint64 held = 0;
        int count = 0;
        void put(quint32 value, int bits)
        {
            held |= quint64(value) << count;
            for (count += bits; count >= 8; count -= 8, held >>= 8)
                bytes.append(char(held & 0xff));
        }
    };

    /*! \brief A lossless WebP file whose every channel value is its own 8-bit code. */
    [[nodiscard]] QByteArray tile(int z, int x, int y) const
    {
        BitWriter w;
        w.put(0x2f, 8);       // The signature.
        w.put(kSize - 1, 14); // Width and height.
        w.put(kSize - 1, 14);
        w.put(0, 1 + 3);     // No transparency; version 0.
        w.put(0, 1 + 1 + 1); // No transform, no color cache, one group of codes.
        // A code for which the 256 values have length 8 and \p unused more have none.
        const auto byteCode = [&w](int unused) {
            w.put(0, 1); // Not a simple code: the lengths follow, coded themselves.
            w.put(8, 4); // Twelve lengths, in the format's order: 17, 18, 0 to 5, 16, 6, 7, 8.
            for (int symbol : {17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8})
                w.put(symbol == 8 || (symbol == 18 && unused) ? 1 : 0, 3);
            w.put(0, 1); // Every symbol's length is given.
            if (!unused)
                return; // One length symbol alone takes no bits.
            for (int i = 0; i < 256; ++i)
                w.put(0, 1); // Symbol 8 is the code 0.
            w.put(1, 1);     // Symbol 18, a run of zeros, is 1: 11 + 7 bits' value of them.
            w.put(quint32(unused - 11), 7);
        };
        byteCode(24); // Green, with the 24 copy lengths never used.
        byteCode(0);  // Red.
        byteCode(0);  // Blue.
        w.put(1, 1);  // Alpha: a simple code of the one symbol 255.
        w.put(0, 1);
        w.put(1, 1);
        w.put(255, 8);
        w.put(1, 1); // Distance: of the one symbol 0.
        w.put(0, 1 + 1 + 1);
        const auto put = [&w](quint32 value) {
            quint32 reversed = 0;
            for (int i = 0; i < 8; ++i)
                reversed |= ((value >> i) & 1u) << (7 - i);
            w.put(reversed, 8);
        };
        const double world = double(kSize) * double(1 << z);
        for (int j = 0; j < kSize; ++j) {
            const double v = (double(y) * kSize + j + 0.5) / world;
            const double lat = std::atan(std::sinh(M_PI * (1.0 - 2.0 * v))) * 180.0 / M_PI;
            for (int i = 0; i < kSize; ++i) {
                const double lon = (double(x) * kSize + i + 0.5) / world * 360.0 - 180.0;
                const double meters = std::clamp(m_surface(lon, lat), -32768.0, 32767.0);
                const auto code = quint32(std::lround((meters + 32768.0) * 256.0));
                put((code >> 8) & 0xff);
                put(code >> 16);
                put(code & 0xff);
            }
        }
        w.put(0, 7); // The last byte.
        if (w.bytes.size() % 2)
            w.bytes.append('\0');
        const auto size32 = [](qsizetype n) {
            QByteArray out;
            for (int k = 0; k < 4; ++k)
                out.append(char((n >> (8 * k)) & 0xff));
            return out;
        };
        return "RIFF" + size32(w.bytes.size() + 12) + "WEBPVP8L" + size32(w.bytes.size()) + w.bytes;
    }

    Surface m_surface;
    QList<std::pair<QPointer<QTcpSocket>, QString>> m_waiting;
};

#endif // OPENSWMMVIS_TESTS_HEIGHTTILESERVER_H
