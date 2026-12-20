/**
 * @file      losslesswebp.cpp
 * @brief     Reads a lossless WebP image (include/scene/losslesswebp.h).
 * @details   The names follow RFC 9649 section 3 ("Specification for WebP Lossless Bitstream").
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/losslesswebp.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace openswmmvis::scene
{

namespace
{

constexpr int kMaxSide = 1024;     ///< Pixels; the service's tiles are 512.
constexpr int kMaxCodeLength = 15; ///< Bits of the longest prefix code.
constexpr int kLengthSymbols = 24; ///< Green symbols 256 to 279 are copy lengths.
constexpr int kDistanceSymbols = 40;
constexpr uint32_t kOpaque = 0xff000000u;

using Pixels = std::vector<uint32_t>; ///< ARGB, row by row.

/*! \brief Reads the stream's bits, least significant first; past the end it gives 0 and says so. */
class BitReader
{
public:
    BitReader(const uint8_t *data, size_t size) : m_data(data), m_size(size) {}

    uint32_t read(int count)
    {
        fill();
        const uint32_t value = uint32_t(m_bits & ((uint64_t(1) << count) - 1));
        skip(count);
        return value;
    }
    /*! \brief The next kMaxCodeLength bits, not taken. */
    uint32_t peek()
    {
        fill();
        return uint32_t(m_bits & ((1u << kMaxCodeLength) - 1));
    }
    void skip(int count)
    {
        m_pastEnd = m_pastEnd || count > m_held;
        count = std::min(count, m_held);
        m_bits >>= count;
        m_held -= count;
    }
    [[nodiscard]] bool pastEnd() const { return m_pastEnd; }

private:
    void fill()
    {
        for (; m_held <= 48 && m_at < m_size; m_held += 8)
            m_bits |= uint64_t(m_data[m_at++]) << m_held;
    }

    const uint8_t *m_data;
    size_t m_size;
    size_t m_at = 0;
    uint64_t m_bits = 0;
    int m_held = 0; ///< Bits in m_bits.
    bool m_pastEnd = false;
};

uint32_t reversedBits(uint32_t value, int count)
{
    uint32_t out = 0;
    for (int i = 0; i < count; ++i)
        out |= ((value >> i) & 1u) << (count - 1 - i);
    return out;
}

/*!
 * \brief A canonical prefix code as a lookup table: the next 8 bits give a symbol, or for a longer
 *        code the second table that the rest of its bits look up.
 */
class PrefixCode
{
public:
    /*! \brief Builds the code from each symbol's length (0: unused); false when it is not a
     *         complete code. A code of one symbol takes no bits. */
    bool build(const std::vector<uint8_t> &lengths)
    {
        std::array<int, kMaxCodeLength + 1> count{};
        int used = 0;
        int last = 0;
        for (size_t symbol = 0; symbol < lengths.size(); ++symbol)
            if (lengths[symbol]) {
                ++count[lengths[symbol]];
                ++used;
                last = int(symbol);
            }
        if (used == 0)
            return false;
        m_table.assign(kRootSize, Entry{uint16_t(last), 0});
        if (used == 1)
            return true;
        std::array<uint32_t, kMaxCodeLength + 1> next{}; // The first code of each length.
        int open = 1;                                    // Codes still free at the length.
        for (int bits = 1; bits <= kMaxCodeLength; ++bits) {
            open = 2 * open - count[bits];
            if (open < 0)
                return false;
            next[bits] = (next[bits - 1] + uint32_t(bits > 1 ? count[bits - 1] : 0)) << 1;
        }
        if (open != 0)
            return false;

        // Second tables: as deep as the longest code under each root entry.
        std::vector<uint32_t> codes(lengths.size(), 0);
        std::array<uint8_t, kRootSize> deepest{};
        for (size_t symbol = 0; symbol < lengths.size(); ++symbol) {
            const int bits = lengths[symbol];
            if (bits == 0)
                continue;
            codes[symbol] = reversedBits(next[bits]++, bits);
            uint8_t &deep = deepest[codes[symbol] % kRootSize];
            deep = std::max(deep, uint8_t(std::max(bits - kRootBits, 0)));
        }
        for (uint32_t root = 0; root < kRootSize; ++root)
            if (deepest[root]) {
                m_table[root] = {uint16_t(m_table.size()), uint8_t(kRootBits + deepest[root])};
                m_table.resize(m_table.size() + (size_t(1) << deepest[root]));
            }
        for (size_t symbol = 0; symbol < lengths.size(); ++symbol) {
            const int bits = lengths[symbol];
            if (bits == 0)
                continue;
            const Entry entry{uint16_t(symbol), uint8_t(bits)};
            if (bits <= kRootBits) {
                for (uint32_t i = codes[symbol]; i < kRootSize; i += 1u << bits)
                    m_table[i] = entry;
                continue;
            }
            const Entry root = m_table[codes[symbol] % kRootSize];
            const uint32_t size = 1u << (root.bits - kRootBits);
            for (uint32_t i = codes[symbol] >> kRootBits; i < size; i += 1u << (bits - kRootBits))
                m_table[root.value + i] = entry;
        }
        return true;
    }

    int read(BitReader &bits) const
    {
        const uint32_t ahead = bits.peek();
        Entry entry = m_table[ahead % kRootSize];
        if (entry.bits > kRootBits) {
            const uint32_t mask = (1u << (entry.bits - kRootBits)) - 1;
            entry = m_table[entry.value + ((ahead >> kRootBits) & mask)];
        }
        bits.skip(entry.bits);
        return entry.value;
    }

private:
    static constexpr int kRootBits = 8;
    static constexpr uint32_t kRootSize = 1u << kRootBits;
    struct Entry {
        uint16_t value = 0; ///< The symbol, or where the second table starts.
        uint8_t bits = 0;   ///< The code's length; over kRootBits in the root: a second table.
    };
    std::vector<Entry> m_table;
};

/*! \brief Reads one prefix code for \p alphabet symbols (RFC 9649 section 3.7.2.1). */
bool readPrefixCode(BitReader &bits, int alphabet, PrefixCode &code)
{
    std::vector<uint8_t> lengths(size_t(alphabet), 0);
    if (bits.read(1)) { // A simple code: one or two symbols, named.
        const bool two = bits.read(1);
        const uint32_t first = bits.read(bits.read(1) ? 8 : 1);
        const uint32_t second = two ? bits.read(8) : first;
        if (first >= uint32_t(alphabet) || second >= uint32_t(alphabet))
            return false;
        lengths[first] = lengths[second] = 1;
        return !bits.pastEnd() && code.build(lengths);
    }
    static constexpr uint8_t kOrder[19] = {17, 18, 0, 1,  2,  3,  4,  5,  16, 6,
                                           7,  8,  9, 10, 11, 12, 13, 14, 15};
    std::vector<uint8_t> codeLengths(19, 0);
    const int given = 4 + int(bits.read(4));
    for (int i = 0; i < given; ++i)
        codeLengths[kOrder[i]] = uint8_t(bits.read(3));
    PrefixCode lengthCode;
    if (!lengthCode.build(codeLengths))
        return false;
    int left = alphabet; // Length symbols still to read.
    if (bits.read(1)) {
        const int width = 2 + 2 * int(bits.read(3));
        left = 2 + int(bits.read(width));
        if (left > alphabet)
            return false;
    }
    uint8_t previous = 8;
    for (int symbol = 0; symbol < alphabet && left > 0; --left) {
        const int value = lengthCode.read(bits);
        if (bits.pastEnd())
            return false;
        if (value < 16) {
            lengths[size_t(symbol++)] = uint8_t(value);
            if (value)
                previous = uint8_t(value);
            continue;
        }
        // 16 repeats the last length that was not 0; 17 and 18 are runs of 0.
        const int run = value == 16   ? 3 + int(bits.read(2))
                        : value == 17 ? 3 + int(bits.read(3))
                                      : 11 + int(bits.read(7));
        if (symbol + run > alphabet)
            return false;
        std::fill_n(lengths.begin() + symbol, run, value == 16 ? previous : uint8_t(0));
        symbol += run;
    }
    return !bits.pastEnd() && code.build(lengths);
}

/*! \brief A copy's length or distance from its prefix symbol and extra bits (section 3.6.2.2). */
uint32_t readCopyValue(BitReader &bits, int symbol)
{
    if (symbol < 4)
        return uint32_t(symbol) + 1;
    const int extra = (symbol - 2) >> 1;
    return ((2u + (symbol & 1u)) << extra) + bits.read(extra) + 1;
}

/*! \brief Distance codes 1 to 120: the pixel to copy from, columns left and rows up. */
constexpr int8_t kNearby[120][2] = {
    {0, 1},  {1, 0},  {1, 1},  {-1, 1}, {0, 2},  {2, 0},  {1, 2},  {-1, 2}, {2, 1},  {-2, 1},
    {2, 2},  {-2, 2}, {0, 3},  {3, 0},  {1, 3},  {-1, 3}, {3, 1},  {-3, 1}, {2, 3},  {-2, 3},
    {3, 2},  {-3, 2}, {0, 4},  {4, 0},  {1, 4},  {-1, 4}, {4, 1},  {-4, 1}, {3, 3},  {-3, 3},
    {2, 4},  {-2, 4}, {4, 2},  {-4, 2}, {0, 5},  {3, 4},  {-3, 4}, {4, 3},  {-4, 3}, {5, 0},
    {1, 5},  {-1, 5}, {5, 1},  {-5, 1}, {2, 5},  {-2, 5}, {5, 2},  {-5, 2}, {4, 4},  {-4, 4},
    {3, 5},  {-3, 5}, {5, 3},  {-5, 3}, {0, 6},  {6, 0},  {1, 6},  {-1, 6}, {6, 1},  {-6, 1},
    {2, 6},  {-2, 6}, {6, 2},  {-6, 2}, {4, 5},  {-4, 5}, {5, 4},  {-5, 4}, {3, 6},  {-3, 6},
    {6, 3},  {-6, 3}, {0, 7},  {7, 0},  {1, 7},  {-1, 7}, {5, 5},  {-5, 5}, {7, 1},  {-7, 1},
    {4, 6},  {-4, 6}, {6, 4},  {-6, 4}, {2, 7},  {-2, 7}, {7, 2},  {-7, 2}, {3, 7},  {-3, 7},
    {7, 3},  {-7, 3}, {5, 6},  {-5, 6}, {6, 5},  {-6, 5}, {8, 0},  {4, 7},  {-4, 7}, {7, 4},
    {-7, 4}, {8, 1},  {8, 2},  {6, 6},  {-6, 6}, {8, 3},  {5, 7},  {-5, 7}, {7, 5},  {-7, 5},
    {8, 4},  {6, 7},  {-6, 7}, {7, 6},  {-7, 6}, {8, 5},  {7, 7},  {-7, 7}, {8, 6},  {8, 7}};

/*! \brief Blocks of 2^\p bits pixels that cover \p size pixels. */
int blocks(int size, int bits)
{
    return (size + (1 << bits) - 1) >> bits;
}

/*!
 * \brief Reads an entropy-coded image (section 3.7.3).
 * \param main The image itself, which may use several groups of prefix codes; false for the small
 *             images that hold a transform's data or the choice of group.
 */
bool readImage(BitReader &bits, int width, int height, bool main, Pixels &out)
{
    int cacheBits = 0;
    if (bits.read(1)) {
        cacheBits = int(bits.read(4));
        if (cacheBits < 1 || cacheBits > 11)
            return false;
    }
    Pixels groupOf; // The group of each block; empty: one group for all.
    int groupBits = 0;
    uint32_t groupCount = 1;
    if (main && bits.read(1)) {
        groupBits = 2 + int(bits.read(3));
        if (!readImage(bits, blocks(width, groupBits), blocks(height, groupBits), false, groupOf))
            return false;
        for (uint32_t &group : groupOf) {
            group = (group >> 8) & 0xffff;
            groupCount = std::max(groupCount, group + 1);
        }
    }
    const int alphabets[5] = {256 + kLengthSymbols + (cacheBits ? 1 << cacheBits : 0), 256, 256,
                              256, kDistanceSymbols};
    std::vector<std::array<PrefixCode, 5>> groups; // Green or length or cache, red, blue, alpha,
    for (uint32_t g = 0; g < groupCount; ++g) {    // distance.
        groups.emplace_back();
        for (int k = 0; k < 5; ++k)
            if (!readPrefixCode(bits, alphabets[k], groups.back()[size_t(k)]))
                return false;
    }

    Pixels cache(cacheBits ? size_t(1) << cacheBits : 0);
    const auto remember = [&](uint32_t pixel) {
        if (cacheBits)
            cache[(0x1e35a7bdu * pixel) >> (32 - cacheBits)] = pixel;
    };
    const size_t total = size_t(width) * size_t(height);
    const size_t blocksWide = size_t(blocks(width, groupBits));
    out.assign(total, 0);
    for (size_t i = 0; i < total;) {
        if (bits.pastEnd())
            return false;
        const size_t x = i % size_t(width);
        const size_t y = i / size_t(width);
        const auto &code =
            groups[groupOf.empty() ? 0 : groupOf[(y >> groupBits) * blocksWide + (x >> groupBits)]];
        const int symbol = code[0].read(bits);
        if (symbol < 256) {
            const uint32_t red = uint32_t(code[1].read(bits));
            const uint32_t blue = uint32_t(code[2].read(bits));
            const uint32_t alpha = uint32_t(code[3].read(bits));
            out[i] = alpha << 24 | red << 16 | uint32_t(symbol) << 8 | blue;
            remember(out[i++]);
        } else if (symbol < 256 + kLengthSymbols) {
            const size_t length = readCopyValue(bits, symbol - 256);
            const int64_t coded = readCopyValue(bits, code[4].read(bits));
            const int64_t distance =
                coded > 120 ? coded - 120
                            : std::max<int64_t>(1, kNearby[coded - 1][0] +
                                                       int64_t(kNearby[coded - 1][1]) * width);
            if (distance > int64_t(i) || i + length > total)
                return false;
            for (const size_t end = i + length; i < end; ++i) {
                out[i] = out[i - size_t(distance)];
                remember(out[i]);
            }
        } else {
            out[i++] = cache[size_t(symbol - 256 - kLengthSymbols)];
        }
    }
    return !bits.pastEnd();
}

/*! \brief The sum of two pixels, each channel modulo 256. */
uint32_t sum(uint32_t a, uint32_t b)
{
    return (((a & 0xff00ff00u) + (b & 0xff00ff00u)) & 0xff00ff00u) |
           (((a & 0x00ff00ffu) + (b & 0x00ff00ffu)) & 0x00ff00ffu);
}

/*! \brief The mean of two pixels, each channel rounded down. */
uint32_t mean(uint32_t a, uint32_t b)
{
    return (((a ^ b) & 0xfefefefeu) >> 1) + (a & b);
}

int channel(uint32_t pixel, int k)
{
    return int((pixel >> (8 * k)) & 0xff);
}

/*! \brief A pixel from its left, top, top right and top left neighbors (section 3.5.1). */
uint32_t predicted(int mode, uint32_t left, uint32_t top, uint32_t topRight, uint32_t topLeft)
{
    const auto perChannel = [](auto value) {
        uint32_t pixel = 0;
        for (int k = 0; k < 4; ++k)
            pixel |= uint32_t(std::clamp(value(k), 0, 255)) << (8 * k);
        return pixel;
    };
    switch (mode) {
    case 1:
        return left;
    case 2:
        return top;
    case 3:
        return topRight;
    case 4:
        return topLeft;
    case 5:
        return mean(mean(left, topRight), top);
    case 6:
        return mean(left, topLeft);
    case 7:
        return mean(left, top);
    case 8:
        return mean(topLeft, top);
    case 9:
        return mean(top, topRight);
    case 10:
        return mean(mean(left, topLeft), mean(top, topRight));
    case 11: {
        int toLeft = 0; // How far left + top - top left lies from the left and from the top.
        int toTop = 0;
        for (int k = 0; k < 4; ++k) {
            toLeft += std::abs(channel(top, k) - channel(topLeft, k));
            toTop += std::abs(channel(left, k) - channel(topLeft, k));
        }
        return toLeft < toTop ? left : top;
    }
    case 12:
        return perChannel(
            [&](int k) { return channel(left, k) + channel(top, k) - channel(topLeft, k); });
    case 13: {
        const uint32_t middle = mean(left, top);
        return perChannel([&](int k) {
            return channel(middle, k) + (channel(middle, k) - channel(topLeft, k)) / 2;
        });
    }
    default:
        return kOpaque;
    }
}

/*! \brief The color transform's step: the product of two signed bytes, over 32. */
uint32_t colorStep(uint32_t factor, uint32_t value)
{
    return uint32_t((int(int8_t(factor & 0xff)) * int(int8_t(value & 0xff))) >> 5);
}

/*! \brief What the encoder did to the pixels before writing them (section 3.5). */
struct Transform {
    enum Type { Predictor = 0, Color = 1, SubtractGreen = 2, ColorIndexing = 3 };
    int type = Predictor;
    int bits = 0;  ///< Block size, or for ColorIndexing pixels packed in one, as a power of 2.
    int width = 0; ///< The image's width before the transform.
    Pixels data;   ///< One entry a block, or the color table.
};

bool readTransform(BitReader &bits, int width, int height, Transform &out)
{
    out.type = int(bits.read(2));
    out.width = width;
    switch (out.type) {
    case Transform::SubtractGreen:
        return true;
    case Transform::ColorIndexing: {
        const int colors = int(bits.read(8)) + 1;
        if (!readImage(bits, colors, 1, false, out.data))
            return false;
        for (size_t i = 1; i < out.data.size(); ++i)
            out.data[i] = sum(out.data[i], out.data[i - 1]);
        out.bits = colors <= 2 ? 3 : colors <= 4 ? 2 : colors <= 16 ? 1 : 0;
        return true;
    }
    default:
        out.bits = 2 + int(bits.read(3));
        return readImage(bits, blocks(width, out.bits), blocks(height, out.bits), false, out.data);
    }
}

void undo(const Transform &transform, int height, Pixels &pixels)
{
    const int width = transform.width;
    if (transform.type == Transform::SubtractGreen) {
        for (uint32_t &pixel : pixels) {
            const uint32_t green = (pixel >> 8) & 0xff;
            pixel = sum(pixel, green << 16 | green);
        }
        return;
    }
    const int across = blocks(width, transform.bits);
    if (transform.type == Transform::ColorIndexing) {
        const int depth = 8 >> transform.bits; // Bits of one index in the green channel.
        Pixels out(size_t(width) * size_t(height));
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x) {
                const uint32_t packed =
                    pixels[size_t(y) * size_t(across) + size_t(x >> transform.bits)] >> 8;
                const int place = depth * (x & ((1 << transform.bits) - 1));
                const uint32_t index = (packed >> place) & ((1u << depth) - 1);
                if (index < transform.data.size())
                    out[size_t(y) * size_t(width) + size_t(x)] = transform.data[index];
            }
        pixels.swap(out);
        return;
    }
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            uint32_t &pixel = pixels[size_t(y) * size_t(width) + size_t(x)];
            const uint32_t block = transform.data[size_t(y >> transform.bits) * size_t(across) +
                                                  size_t(x >> transform.bits)];
            if (transform.type == Transform::Color) {
                const uint32_t green = pixel >> 8;
                const uint32_t red = (pixel >> 16) + colorStep(block, green);
                const uint32_t blue =
                    pixel + colorStep(block >> 8, green) + colorStep(block >> 16, red);
                pixel = (pixel & 0xff00ff00u) | (red & 0xff) << 16 | (blue & 0xff);
                continue;
            }
            // The last column's top right neighbor is this row's first pixel, the next in memory.
            const uint32_t *at = &pixel;
            const uint32_t guess = x == 0 && y == 0 ? kOpaque
                                   : y == 0         ? at[-1]
                                   : x == 0         ? at[-width]
                                            : predicted(int((block >> 8) & 15), at[-1], at[-width],
                                                        at[1 - width], at[-width - 1]);
            pixel = sum(pixel, guess);
        }
}

} // namespace

QImage decodeLosslessWebp(const QByteArray &file)
{
    // "RIFF", a size, "WEBPVP8L", the chunk's size, then the chunk: its signature byte and bits.
    constexpr size_t kHeader = 20;
    const auto *data = reinterpret_cast<const uint8_t *>(file.constData());
    const size_t size = size_t(file.size());
    if (size <= kHeader || std::memcmp(data, "RIFF", 4) != 0 ||
        std::memcmp(data + 8, "WEBPVP8L", 8) != 0 || data[kHeader] != 0x2f)
        return {};
    const size_t chunk =
        size_t(data[16]) | size_t(data[17]) << 8 | size_t(data[18]) << 16 | size_t(data[19]) << 24;
    if (chunk < 1 || chunk > size - kHeader)
        return {};
    BitReader bits(data + kHeader + 1, chunk - 1);
    const int width = int(bits.read(14)) + 1;
    const int height = int(bits.read(14)) + 1;
    const bool transparent = bits.read(1);
    if (bits.read(3) != 0 || bits.pastEnd() || width > kMaxSide || height > kMaxSide)
        return {};

    std::vector<Transform> transforms;
    int codedWidth = width; // Color indexing packs pixels: the coded rows are shorter.
    while (bits.read(1)) {
        Transform transform;
        if (transforms.size() == 4 || !readTransform(bits, codedWidth, height, transform))
            return {};
        if (transform.type == Transform::ColorIndexing)
            codedWidth = blocks(codedWidth, transform.bits);
        transforms.push_back(std::move(transform));
    }
    Pixels pixels;
    if (!readImage(bits, codedWidth, height, true, pixels))
        return {};
    for (auto transform = transforms.crbegin(); transform != transforms.crend(); ++transform)
        undo(*transform, height, pixels);

    QImage out(width, height, transparent ? QImage::Format_ARGB32 : QImage::Format_RGB32);
    for (int y = 0; y < height; ++y)
        std::transform(pixels.cbegin() + ptrdiff_t(y) * width,
                       pixels.cbegin() + ptrdiff_t(y + 1) * width,
                       reinterpret_cast<uint32_t *>(out.scanLine(y)),
                       [transparent](uint32_t p) { return transparent ? p : p | kOpaque; });
    return out;
}

} // namespace openswmmvis::scene
