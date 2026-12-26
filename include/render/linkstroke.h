// SPDX-License-Identifier: GPL-3.0-or-later

/**
 * @file      linkstroke.h
 * @brief     Link stroke geometry, joins, and miter limits.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMM_RENDER_LINKSTROKE_H
#define OPENSWMM_RENDER_LINKSTROKE_H

#include <QPen>
#include <QPointF>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QVarLengthArray>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>

namespace OpenSWMM::Render
{

// SVG mitres become bevels beyond this multiple of the half-width.
inline constexpr double kLinkMiterLimit = 4.0;
inline constexpr int kLinkCapSegments = 12;

/** @brief Configure round caps and SVG miter joins with the shared limit.
 * @param[in,out] pen Pen whose cap/join/miter fields are changed; width, color,
 * dash, cosmetic state and other properties remain as supplied. */
inline void configureLinkStrokePen(QPen &pen)
{
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::SvgMiterJoin);
    pen.setMiterLimit(kLinkMiterLimit);
}

/// PF9 (owner 2026-12-09): a custom dash pattern holds 1 to this many dash and gap pairs, the
/// bound of the 3D line shader.
inline constexpr int kMaxDashPairs = 4;

/** @brief Whether @p pattern is a custom dash pattern the 2D and 3D lines draw: dash and gap
 * lengths in line widths, alternating (QPen::setDashPattern's rule), 1 to kMaxDashPairs pairs,
 * each finite and above 0. */
[[nodiscard]] inline bool isDrawableDashPattern(const QVector<qreal> &pattern)
{
    if (pattern.isEmpty() || pattern.size() % 2 != 0 || pattern.size() > 2 * kMaxDashPairs)
        return false;
    const auto drawable = [](qreal length) { return std::isfinite(length) && length > 0.0; };
    return std::all_of(pattern.cbegin(), pattern.cend(), drawable);
}

/** @brief A custom dash pattern typed as "4 2 1 2" (spaces or commas between the lengths).
 * @return The lengths, or nullopt when the text is not a drawable pattern. */
[[nodiscard]] inline std::optional<QVector<qreal>> parseDashPattern(const QString &text)
{
    QVector<qreal> pattern;
    const QStringList parts =
        text.split(QRegularExpression(QStringLiteral("[\\s,]+")), Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        bool ok = false;
        const double length = part.toDouble(&ok);
        if (!ok)
            return std::nullopt;
        pattern.append(length);
    }
    if (!isDrawableDashPattern(pattern))
        return std::nullopt;
    return pattern;
}

/** @brief @p pattern as its text field shows it: the lengths, spaces between. */
[[nodiscard]] inline QString formatDashPattern(const QVector<qreal> &pattern)
{
    QStringList parts;
    for (const qreal length : pattern)
        parts << QString::number(length, 'g', 6);
    return parts.join(QLatin1Char(' '));
}

/** @brief A results link row's pen (PF9): @p style, or under Qt::CustomDashLine @p custom's
 * pattern (solid when it is not drawable, as the 3D line draws it); the link joins of
 * configureLinkStrokePen; @p cap at the line's and each dash's ends. */
inline void applyLinkStroke(QPen &pen, Qt::PenStyle style, Qt::PenCapStyle cap,
                            const QVector<qreal> &custom)
{
    if (style == Qt::CustomDashLine && isDrawableDashPattern(custom))
        pen.setDashPattern(custom);
    else
        pen.setStyle(style == Qt::CustomDashLine ? Qt::SolidLine : style);
    configureLinkStrokePen(pen);
    pen.setCapStyle(cap);
}

// Appends an open link as triangles. Most links fit in stack storage. Compute
// offsets in anchored doubles before the caller converts vertices to floats.
// Adjacent segments share a cross-section, so an ordinary bend is painted
// once even when the link is translucent. No full discs overlap its body.
/** @brief Append an anchored triangle tessellation of an open link with round caps.
 * @tparam AppendVertex Callable receiving one QPointF per emitted triangle vertex.
 * @param xy Borrowed interleaved [x0,y0,...] array of at least 2*count doubles.
 * Null input yields no output; coordinates must produce finite anchor-relative
 * positions. Consecutive exact duplicates are removed before tessellation.
 * @param count Number of coordinate pairs; fewer than two distinct points yields no output.
 * @param originX X origin subtracted before constructing double-precision geometry.
 * @param originY Y origin subtracted in the same coordinate system; no Y flip occurs.
 * @param halfWidth Positive finite half-stroke width in those coordinate units;
 * invalid width or any nonfinite anchored input position yields no output.
 * @param appendVertex Callable copied into this call and invoked synchronously,
 * three times per triangle. Positions are anchor-relative; caller applies any
 * float conversion or transform and owns the destination. Round caps have twelve
 * segments, ordinary joins share cross-sections and over-limit miters bevel.
 * The polyline is not clipped or repaired for self-intersection. Callback/
 * allocation exceptions propagate; previously appended output is not rolled back.
 * Callers must keep finite coordinate differences/width products within useful
 * floating-point range; derived arithmetic overflow is not separately rejected. */
template <class AppendVertex>
void appendLinkStrokeTriangles(const double *xy, std::size_t count, double originX, double originY,
                               double halfWidth, AppendVertex appendVertex)
{
    if (!xy || count < 2 || !(halfWidth > 0) || !std::isfinite(halfWidth))
        return;
    QVarLengthArray<QPointF, 16> points;
    for (std::size_t i = 0; i < count; ++i) {
        const QPointF p(xy[2 * i] - originX, xy[2 * i + 1] - originY);
        if (!std::isfinite(p.x()) || !std::isfinite(p.y()))
            return;
        if (points.isEmpty() || points.back() != p)
            points.append(p);
    }
    if (points.size() < 2)
        return;

    auto triangle = [&](QPointF a, QPointF b, QPointF c) {
        appendVertex(a);
        appendVertex(b);
        appendVertex(c);
    };
    auto normal = [&](qsizetype a, qsizetype b) {
        const QPointF d = points[b] - points[a];
        const double length = std::hypot(d.x(), d.y());
        return QPointF(-d.y() / length, d.x() / length);
    };
    auto cap = [&](QPointF center, QPointF startNormal) {
        constexpr double pi = 3.14159265358979323846;
        QPointF previous = center + startNormal * halfWidth;
        for (int i = 1; i <= kLinkCapSegments; ++i) {
            const double angle = pi * i / kLinkCapSegments;
            // Fix the final endpoint exactly on the adjoining body edge.
            const QPointF n =
                i == kLinkCapSegments
                    ? -startNormal
                    : QPointF(startNormal.x() * std::cos(angle) - startNormal.y() * std::sin(angle),
                              startNormal.x() * std::sin(angle) +
                                  startNormal.y() * std::cos(angle));
            const QPointF next = center + n * halfWidth;
            triangle(center, previous, next);
            previous = next;
        }
    };
    struct Join {
        QPointF leftIn, rightIn, leftOut, rightOut;
    };
    auto join = [&](qsizetype i) {
        const QPointF p = points[i];
        const QPointF before = normal(i - 1, i);
        const QPointF after = normal(i, i + 1);
        const double denominator = 1.0 + QPointF::dotProduct(before, after);
        Join result{p + before * halfWidth, p - before * halfWidth, p + after * halfWidth,
                    p - after * halfWidth};
        // A complete reversal has no finite mitre; the two bodies meet at p.
        if (denominator <= 1e-12)
            return result;
        const QPointF offset = (before + after) * (halfWidth / denominator);
        const double length = std::hypot(offset.x(), offset.y());
        if (length <= kLinkMiterLimit * halfWidth) {
            result.leftIn = result.leftOut = p + offset;
            result.rightIn = result.rightOut = p - offset;
        } else {
            // The outside uses a bevel. Bound the inside intersection too:
            // nearly reversing or very short edges must not create spikes.
            const double innerLimit = std::min(
                std::hypot((points[i] - points[i - 1]).x(), (points[i] - points[i - 1]).y()),
                std::hypot((points[i + 1] - points[i]).x(), (points[i + 1] - points[i]).y()));
            const QPointF inner = offset * (std::min(length, innerLimit) / length);
            const double turn = before.x() * after.y() - before.y() * after.x();
            if (turn > 0) {
                result.leftIn = result.leftOut = p + inner;
                triangle(result.leftIn, result.rightIn, result.rightOut);
            } else {
                result.rightIn = result.rightOut = p - inner;
                triangle(result.rightIn, result.leftOut, result.leftIn);
            }
        }
        return result;
    };

    const QPointF firstNormal = normal(0, 1);
    QPointF left = points.front() + firstNormal * halfWidth;
    QPointF right = points.front() - firstNormal * halfWidth;
    cap(points.front(), firstNormal);
    for (qsizetype i = 1; i < points.size(); ++i) {
        const QPointF lastNormal = normal(i - 1, i);
        const Join next =
            i + 1 < points.size()
                ? join(i)
                : Join{points[i] + lastNormal * halfWidth, points[i] - lastNormal * halfWidth,
                       points[i] + lastNormal * halfWidth, points[i] - lastNormal * halfWidth};
        triangle(left, right, next.leftIn);
        triangle(next.leftIn, right, next.rightIn);
        left = next.leftOut;
        right = next.rightOut;
    }
    cap(points.back(), -normal(points.size() - 2, points.size() - 1));
}

} // namespace OpenSWMM::Render
#endif
