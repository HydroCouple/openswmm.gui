/**
 * @file      globe3dspike.h
 * @brief     3D globe viewer P0: the depth scene the spike test draws offscreen and in a
 *            QQuickRhiItem, so both answers come from the very same matrices and geometry.
 *
 * Ported from HydroCoupleComposer tests/gui/globespike.h (Globe G0b/G0d). Two horizontal
 * squares, half the range on a side, centered under the target: the top one red at z = 0,
 * the bottom one blue a separation below, seen at 30 degrees from the range. The top must
 * hide the bottom wherever it covers it.
 *
 * Three depth paths:
 * - Standard: float matrices built the way a QMatrix4x4 camera builds them, near 1/1000 and
 *   far 1000 times the range, a depth-stencil buffer, Less.
 * - Reversed: the eye and basis in double, an infinite far plane, depth 1 at the near plane
 *   and 0 at infinity, composed in double and cast once; a D32F depth texture, Greater.
 * - Logarithmic: the standard clip position with a far plane of 10^9 m; the fragment stage
 *   writes depth = log2(1 + w) / log2(1 + far). For backends whose clip depth is [-1, 1].
 *
 * The field of view is the globe plan's perspective mode (40 degrees, plan section 4.4).
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_TESTS_GLOBE3DSPIKE_H
#define OPENSWMMVIS_TESTS_GLOBE3DSPIKE_H

#include <QColor>
#include <QMatrix4x4>
#include <QVector3D>

#include <rhi/qrhi.h>

#include <array>
#include <cmath>

namespace globe3dspike
{
constexpr double kDegree = 3.14159265358979323846 / 180.0;
constexpr double kAzimuth = 20.0;
constexpr double kElevation = 30.0;
constexpr double kFieldOfView = 40.0;
constexpr double kLogFar = 1.0e9;

enum class DepthPath { Standard, Reversed, Logarithmic };

//! What a pair of squares is drawn as: the bottom then the top, the top then the bottom,
//! or the top alone (the mask of where it must win).
enum class Draw { BottomFirst, TopFirst, TopOnly };

inline const char *name(DepthPath path)
{
    switch (path) {
    case DepthPath::Standard:
        return "standard";
    case DepthPath::Reversed:
        return "reversed";
    case DepthPath::Logarithmic:
        return "logarithmic";
    }
    return "?";
}

//! The eye, range away from the origin at kAzimuth and kElevation, in double.
inline void eyeAt(double range, double eye[3])
{
    const double azimuth = kAzimuth * kDegree;
    const double elevation = kElevation * kDegree;
    const double horizontal = std::cos(elevation) * range;
    eye[0] = horizontal * std::sin(azimuth);
    eye[1] = -horizontal * std::cos(azimuth);
    eye[2] = std::sin(elevation) * range;
}

//! The standard path: float look-at and perspective, as a QMatrix4x4 camera builds them,
//! with the backend's clip-space correction. \a far = 0 means 1000 times the range.
inline QMatrix4x4 standard(QRhi &rhi, double range, double aspect = 1.0, double far = 0.0)
{
    double eye[3];
    eyeAt(range, eye);
    QMatrix4x4 view;
    view.lookAt(QVector3D(float(eye[0]), float(eye[1]), float(eye[2])), QVector3D(0.0f, 0.0f, 0.0f),
                QVector3D(0.0f, 0.0f, 1.0f));
    QMatrix4x4 projection;
    projection.perspective(float(kFieldOfView), float(aspect), float(range * 1.0e-3),
                           float(far > 0.0 ? far : range * 1.0e3));
    return rhi.clipSpaceCorrMatrix() * projection * view;
}

//! Reversed-Z: the same eye in double, an infinite far plane, depth 1 at the near plane and
//! 0 at infinity, composed in double and only then cast.
inline QMatrix4x4 reversed(QRhi &rhi, double range, double aspect = 1.0)
{
    double eye[3];
    eyeAt(range, eye);
    double f[3] = {-eye[0], -eye[1], -eye[2]};
    const double fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    for (double &v : f)
        v /= fl;
    // side = f x up(0,0,1); up' = side x f
    double side[3] = {f[1], -f[0], 0.0};
    const double sl = std::sqrt(side[0] * side[0] + side[1] * side[1]);
    for (double &v : side)
        v /= sl;
    const double up[3] = {side[1] * f[2] - side[2] * f[1], side[2] * f[0] - side[0] * f[2],
                          side[0] * f[1] - side[1] * f[0]};
    const auto dot = [](const double *a, const double *b) {
        return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    };
    const double view[4][4] = {{side[0], side[1], side[2], -dot(side, eye)},
                               {up[0], up[1], up[2], -dot(up, eye)},
                               {-f[0], -f[1], -f[2], dot(f, eye)},
                               {0.0, 0.0, 0.0, 1.0}};
    const double focal = 1.0 / std::tan(kFieldOfView * 0.5 * kDegree);
    const double near = range * 1.0e-3;
    const double projection[4][4] = {{focal / aspect, 0.0, 0.0, 0.0},
                                     {0.0, focal, 0.0, 0.0},
                                     {0.0, 0.0, 0.0, near},
                                     {0.0, 0.0, -1.0, 0.0}};
    float m[16];
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            double sum = 0.0;
            for (int k = 0; k < 4; ++k)
                sum += projection[r][k] * view[k][c];
            m[r * 4 + c] = float(sum);
        }
    }
    QMatrix4x4 mvp(m);
    if (!rhi.isYUpInNDC())
        mvp.setRow(1, -mvp.row(1));
    return mvp;
}

//! The matrix a path draws with.
inline QMatrix4x4 matrixFor(QRhi &rhi, DepthPath path, double range, double aspect = 1.0)
{
    switch (path) {
    case DepthPath::Standard:
        return standard(rhi, range, aspect);
    case DepthPath::Reversed:
        return reversed(rhi, range, aspect);
    case DepthPath::Logarithmic:
        return standard(rhi, range, aspect, kLogFar);
    }
    return {};
}

//! Depth clear value, compare op and whether the fragment stage writes depth, per path.
inline float clearDepth(DepthPath path)
{
    return path == DepthPath::Reversed ? 0.0f : 1.0f;
}
inline QRhiGraphicsPipeline::CompareOp depthOp(DepthPath path)
{
    return path == DepthPath::Reversed ? QRhiGraphicsPipeline::Greater : QRhiGraphicsPipeline::Less;
}

//! The two squares, bottom first: six float3 corners each.
using Quads = std::array<std::array<std::array<float, 3>, 6>, 2>;

inline Quads quads(double range, double separation)
{
    const float half = float(0.25 * range);
    const float bottom = float(-separation);
    Quads both{};
    const float corners[6][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, -1}, {1, 1}, {-1, 1}};
    for (int q = 0; q < 2; ++q)
        for (int v = 0; v < 6; ++v)
            both[q][v] = {corners[v][0] * half, corners[v][1] * half, q == 0 ? bottom : 0.0f};
    return both;
}

//! The bottom square's color, then the top's.
constexpr float kColors[2][4] = {{0.0f, 0.0f, 1.0f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}};

//! Uniform block of the spike's depth shaders: mvp, color, params (x = 1/log2(1 + far)).
constexpr quint32 kUniformBytes = 64 + 16 + 16;

inline bool red(QRgb pixel)
{
    return qRed(pixel) > 128 && qBlue(pixel) < 128;
}
inline bool blue(QRgb pixel)
{
    return qBlue(pixel) > 128 && qRed(pixel) < 128;
}
} // namespace globe3dspike

#endif // OPENSWMMVIS_TESTS_GLOBE3DSPIKE_H
