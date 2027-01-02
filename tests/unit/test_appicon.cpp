// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file      test_appicon.cpp
 * @brief     The Windows icon (resources/swmmvis.ico) is the transparent app artwork at every
 *            size Windows asks for: each frame a PNG, its corners clear and its centre the blue
 *            artwork, never a black silhouette.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <gtest/gtest.h>

#include <QByteArray>
#include <QFile>
#include <QImage>
#include <QtEndian>

#include <set>
#include <vector>

namespace
{

struct Frame {
    int size = 0;    ///< Width and height in pixels (an ICO directory width of 0 means 256).
    QByteArray data; ///< The frame's stored bytes.
};

/**
 * @brief Read the frames of an ICO file from its directory.
 * @param[in] path The ICO file.
 * @return One entry per directory record; empty when the file cannot be read or is not an ICO.
 */
std::vector<Frame> icoFrames(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const QByteArray d = file.readAll();
    const auto u16 = [&](int at) { return qFromLittleEndian<quint16>(d.constData() + at); };
    const auto u32 = [&](int at) { return qFromLittleEndian<quint32>(d.constData() + at); };
    if (d.size() < 6 || u16(0) != 0 || u16(2) != 1)
        return {};
    std::vector<Frame> frames;
    for (int k = 0; k < u16(4) && 6 + 16 * (k + 1) <= d.size(); ++k) {
        const int entry = 6 + 16 * k;
        const quint32 bytes = u32(entry + 8), offset = u32(entry + 12);
        if (qint64(offset) + bytes > d.size())
            return {};
        const int width = quint8(d[entry]);
        frames.push_back({width == 0 ? 256 : width, d.mid(int(offset), int(bytes))});
    }
    return frames;
}

} // namespace

TEST(AppIcon, EveryWindowsIconFrameIsTheTransparentArtwork)
{
    const std::vector<Frame> frames =
        icoFrames(QStringLiteral(SWMMVIS_RESOURCES_DIR "/swmmvis.ico"));
    ASSERT_FALSE(frames.empty());
    std::set<int> sizes;
    for (const Frame &f : frames) {
        SCOPED_TRACE(f.size);
        sizes.insert(f.size);
        ASSERT_TRUE(f.data.startsWith("\x89PNG")) << "the frame is not a PNG";
        const QImage image = QImage::fromData(f.data).convertToFormat(QImage::Format_ARGB32);
        ASSERT_EQ(image.width(), f.size);
        ASSERT_EQ(image.height(), f.size);
        const int last = f.size - 1;
        for (const QPoint corner :
             {QPoint(0, 0), QPoint(last, 0), QPoint(0, last), QPoint(last, last)})
            EXPECT_EQ(qAlpha(image.pixel(corner)), 0) << "the background is not transparent";
        const QRgb centre = image.pixel(f.size / 2, f.size / 2);
        EXPECT_GT(qAlpha(centre), 200);
        EXPECT_GT(qBlue(centre), 160) << "the artwork is not the blue app icon";
    }
    for (const int size : {16, 24, 32, 48, 64, 128, 256})
        EXPECT_TRUE(sizes.count(size)) << "no " << size << " px frame";
}
