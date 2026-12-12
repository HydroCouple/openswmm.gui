/**
 * @file      meshlabels.cpp
 * @brief     Phase D, D4: the 2D results' value labels in the 3D view.
 * @author    Caleb Buahin
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "scene/meshlabels.h"

#include "contour/contourchain.h"
#include "contour/marchingtriangles.h"
#include "layers/swmm2dresultslayer.h"
#include "render/sublayers/isolinesublayer.h"
#include "render/sublayers/resultscalarsublayer.h"
#include "scene/meshsnapshot.h"

#include <QFont>
#include <QFontMetricsF>
#include <QImage>
#include <QLineF>
#include <QPainter>
#include <QPainterPath>
#include <QPaintDevice>
#include <QtMath>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <utility>

namespace openswmmvis::scene
{

namespace
{

std::atomic<quint64> g_revision{0};

/*! \brief The bold font 2D draws its labels in. */
QFont labelFont(double fontPt)
{
    QFont font;
    font.setPointSizeF(fontPt);
    font.setBold(true);
    return font;
}

/*!
 * \brief Labels along a stretch of a chain the view draws: \p pixels its points' pixels, \p points
 *        their scene points. 2D's walk (pass 3b) in pixels: a label every kLineLabelSpacing from
 *        max(half of it, the label's width), none on a stretch shorter than 1.5 label widths, the
 *        text turned to the line within +-90 degrees.
 */
void labelStretch(const std::vector<QPointF> &pixels, const std::vector<QPointF> &points,
                  const MeshLabelSet &set, const QString &text, double width,
                  const MeshLabelVisibility &shown, int &budget, std::vector<PlacedMeshLabel> &out)
{
    if (pixels.size() < 2)
        return;
    double total = 0.0;
    for (std::size_t i = 1; i < pixels.size(); ++i)
        total += QLineF(pixels[i - 1], pixels[i]).length();
    if (total < width * 1.5)
        return;
    double along = 0.0;
    double next = std::max(kLineLabelSpacing * 0.5, width);
    for (std::size_t i = 1; i < pixels.size() && budget > 0; ++i) {
        const QPointF a = pixels[i - 1];
        const QPointF b = pixels[i];
        const double length = QLineF(a, b).length();
        if (length <= 0.0)
            continue;
        while (along + length >= next && budget > 0) {
            const double t = (next - along) / length;
            next += kLineLabelSpacing;
            if (shown && !shown(points[i - 1] + t * (points[i] - points[i - 1])))
                continue;
            double angle = qRadiansToDegrees(std::atan2(b.y() - a.y(), b.x() - a.x()));
            if (angle > 90.0)
                angle -= 180.0;
            if (angle < -90.0)
                angle += 180.0;
            out.push_back(
                {text, a + t * (b - a), angle, set.color, set.opacity, set.fontPt, set.halo});
            --budget;
        }
        along += length;
    }
}

} // namespace

QSizeF meshLabelSize(const QString &text, double fontPt)
{
    const QRectF bounds = QFontMetricsF(labelFont(fontPt)).boundingRect(text);
    return {std::ceil(bounds.width()) + 6.0, std::ceil(bounds.height()) + 6.0};
}

std::vector<MeshLevelChains> chainIsolines(const MeshFieldLayer &lines,
                                           const std::vector<std::array<QPointF, 3>> &corners,
                                           const std::vector<std::array<float, 3>> *values)
{
    std::vector<MeshLevelChains> out;
    const std::vector<std::array<float, 3>> &marched = values ? *values : lines.values;
    const std::size_t count = std::min(corners.size(), marched.size());
    if (lines.kind != MeshFieldLayer::Kind::Isolines || count == 0 || lines.levels.empty())
        return out;
    std::vector<std::size_t> triangles(count);
    std::iota(triangles.begin(), triangles.end(), std::size_t(0));
    double left = std::numeric_limits<double>::infinity();
    double right = -left;
    double top = left;
    double bottom = -left;
    for (std::size_t t = 0; t < count; ++t)
        for (const QPointF &p : corners[t]) {
            left = std::min(left, p.x());
            right = std::max(right, p.x());
            top = std::min(top, p.y());
            bottom = std::max(bottom, p.y());
        }
    const std::vector<OpenSWMM::Contour::IsoLineSegment> segments =
        OpenSWMM::Contour::marchingTriangles(triangles, lines.levels,
                                             [&](std::size_t t, QPointF &p0, QPointF &p1,
                                                 QPointF &p2, double &v0, double &v1, double &v2) {
                                                 p0 = corners[t][0];
                                                 p1 = corners[t][1];
                                                 p2 = corners[t][2];
                                                 v0 = double(marched[t][0]);
                                                 v1 = double(marched[t][1]);
                                                 v2 = double(marched[t][2]);
                                             });
    std::map<double, QVector<QLineF>> byLevel;
    for (const OpenSWMM::Contour::IsoLineSegment &segment : segments)
        byLevel[segment.level].append(QLineF(segment.a, segment.b));
    // 2D's snap: shared edges' crossings match up to rounding far below the cell size.
    const double quantum = 1e-9 * std::max({right - left, bottom - top, 1.0});
    for (auto &[level, segs] : byLevel) {
        QVector<QPolygonF> chains = OpenSWMM::Contour::chainIsoSegments(segs, quantum);
        if (!chains.isEmpty())
            out.push_back({level, std::move(chains)});
    }
    return out;
}

std::shared_ptr<const MeshLabelsSnapshot> buildMeshLabels(const SWMM2DResultsLayer &layer,
                                                          const MeshFieldsSnapshot *fields)
{
    using namespace OpenSWMM::Render;
    if (layer.cellCount() <= 0 || !layer.source())
        return nullptr;
    auto out = std::make_shared<MeshLabelsSnapshot>();
    const int time = layer.currentTimeIndex();
    const double layerOpacity = std::clamp(layer.opacity(), 0.0, 1.0);
    const auto shown = [](const ISublayer *row) {
        return row && row->isVisible() && row->opacity() > 0.0;
    };
    // The depth isoline row's labels, along the lines the view draws: its field layer.
    bool lines = false;
    const auto addLines = [&] {
        const IsolineSublayer *row = layer.isolineSublayer();
        if (std::exchange(lines, true) || !fields || !shown(row) || !row->isolineStyle() ||
            !row->isolineStyle()->labels())
            return;
        const auto field = std::find_if(
            fields->layers.begin(), fields->layers.end(), [&](const MeshFieldLayer &candidate) {
                return candidate.kind == MeshFieldLayer::Kind::Isolines &&
                       candidate.rowId == row->id();
            });
        if (field == fields->layers.end())
            return;
        // The depth passes' corners: the scene triangles the corner depths belong to.
        std::vector<std::array<QPointF, 3>> corners;
        corners.reserve(std::size_t(layer.m_sceneTris.size()));
        for (const SWMM2DResultsLayer::SceneTri &tri : layer.m_sceneTris)
            corners.push_back({tri.a, tri.b, tri.c});
        MeshLabelSet set;
        set.kind = MeshLabelSet::Kind::AlongLines;
        set.rowId = row->id();
        // S3: a layer read from the vertex depths on the GPU carries no values: the fast
        // surface's corners are them (its invariant).
        set.levels = chainIsolines(*field, corners,
                                   field->source == MeshFieldLayer::Source::VertexDepth
                                       ? layer.fastSceneCorners()
                                       : nullptr);
        if (set.levels.empty())
            return;
        const IsolineStyle *style = row->isolineStyle();
        set.color = style->color();
        set.opacity = std::clamp(row->opacity(), 0.0, 1.0) * layerOpacity;
        set.fontPt = style->labelFontPt();
        set.halo = style->labelHalo();
        set.decimals = style->labelDecimals();
        out->sets.push_back(std::move(set));
    };
    const ResultScalarSublayer *depthRow = layer.depthResultSublayer();
    // A scalar row's labels as 2D draws them: its contour lines' (not the depth row's), then its
    // cells', in its line style's text.
    const auto addRow = [&](const ResultScalarSublayer &row) {
        const ResultScalarStyle *style = row.fillStyle();
        const IsolineStyle *text = style ? style->contourStyle() : nullptr;
        if (!shown(&row) || !text)
            return;
        const bool depth = &row == depthRow;
        const auto add = [&](MeshLabelSet::Kind kind,
                             const std::shared_ptr<const openswmmvis::io::Mesh2DScalarFrame> &frame,
                             const std::vector<double> &levels) {
            if (!frame || !frame->error.isEmpty())
                return;
            const bool cells = kind == MeshLabelSet::Kind::Cells;
            auto geometry = layer.resultScalarGeometry(frame, levels, cells);
            if (!geometry || !geometry->error.isEmpty() ||
                (cells ? geometry->labels.isEmpty() : geometry->contours.empty()))
                return;
            MeshLabelSet set;
            set.kind = kind;
            set.rowId = row.id();
            set.geometry = std::move(geometry);
            set.color = text->color();
            set.opacity = std::clamp(row.opacity(), 0.0, 1.0) * layerOpacity;
            set.fontPt = text->labelFontPt();
            set.halo = text->labelHalo();
            set.decimals = text->labelDecimals();
            set.units = frame->descriptor.unitsKnown ? frame->descriptor.units : QString();
            out->sets.push_back(std::move(set));
        };
        if (!depth && style->isolines() && text->labels()) {
            const auto frame =
                layer.resultFrame(row.variableKey(), time, style->isolinesNeedWholeRunRange());
            if (frame && frame->error.isEmpty())
                add(MeshLabelSet::Kind::Contours, frame,
                    style->contourLevels(frame->minimum, frame->maximum, frame->samples));
        }
        if (style->cellLabels())
            add(MeshLabelSet::Kind::Cells,
                layer.resultFrame(row.variableKey(), time,
                                  !depth && style->fillNeedsWholeRunRange()),
                {});
    };
    // 2D's order (buildMeshFields' too): the depth row's labels, then its isolines', at its place.
    for (ISublayer *base : layer.sublayers()) {
        if (auto *row = qobject_cast<ResultScalarSublayer *>(base)) {
            addRow(*row);
            if (row == depthRow)
                addLines();
        } else if (!depthRow && base && base == layer.isolineSublayer()) {
            addLines();
        }
    }
    addLines();
    if (out->sets.empty())
        return nullptr;
    out->cells = double(layer.cellCount());
    out->bounds = layer.m_sceneBBox;
    out->revision = ++g_revision;
    return out;
}

std::vector<PlacedMeshLabel> placeMeshLabels(const MeshLabelsSnapshot &labels,
                                             const QRectF &footprint,
                                             const MeshLabelProjector &project,
                                             const MeshLabelVisibility &shown,
                                             const QRectF &viewport)
{
    std::vector<PlacedMeshLabel> out;
    if (labels.sets.empty() || !project)
        return out;
    // The cells in view as 2D's level of detail estimates them: the mesh's, by the share of its
    // bounds in view.
    const double area = labels.bounds.width() * labels.bounds.height();
    const QRectF seen = footprint.intersected(labels.bounds);
    const double share = area > 0.0 ? seen.width() * seen.height() / area : 1.0;
    if (labels.cells * share > kMaxLabeledCells)
        return out;
    const MeshLabelProjector inView = [&](const QPointF &scene) -> std::optional<QPointF> {
        if (!footprint.contains(scene))
            return std::nullopt;
        return project(scene);
    };
    for (const MeshLabelSet &set : labels.sets) {
        if (set.kind != MeshLabelSet::Kind::AlongLines) {
            if (!set.geometry)
                continue;
            // 2D's at most 256 per row and kind.
            const QVector<OpenSWMM::Render::ResultScalarPlacedLabel> placed =
                OpenSWMM::Render::placeResultScalarLabels(
                    *set.geometry, inView, viewport, labelFont(set.fontPt), set.decimals, set.units,
                    set.kind == MeshLabelSet::Kind::Contours, 256, shown);
            for (const auto &label : placed)
                out.push_back({label.text, label.rect.center(), 0.0, set.color, set.opacity,
                               set.fontPt, set.halo});
            continue;
        }
        int budget = kMaxLineLabels;
        for (const MeshLevelChains &level : set.levels) {
            if (budget <= 0)
                break;
            const QString text = QString::number(level.level, 'f', set.decimals);
            const double width = meshLabelSize(text, set.fontPt).width();
            for (const QPolygonF &chain : level.chains) {
                // The chain's stretches the view draws, split where it does not.
                std::vector<QPointF> pixels;
                std::vector<QPointF> points;
                for (const QPointF &point : chain) {
                    if (const std::optional<QPointF> pixel = inView(point)) {
                        pixels.push_back(*pixel);
                        points.push_back(point);
                        continue;
                    }
                    labelStretch(pixels, points, set, text, width, shown, budget, out);
                    pixels.clear();
                    points.clear();
                }
                labelStretch(pixels, points, set, text, width, shown, budget, out);
            }
        }
    }
    return out;
}

void paintMeshLabels(QPainter &painter, const std::vector<PlacedMeshLabel> &labels)
{
    const double dpr = painter.device() ? painter.device()->devicePixelRatioF() : 1.0;
    for (const PlacedMeshLabel &label : labels) {
        // 2D's rasteriseLabel: the text 3 px in, the halo under it, the image at the label's
        // opacity, centered on its pixel and turned with it.
        const QFont font = labelFont(label.fontPt);
        const QRectF bounds = QFontMetricsF(font).boundingRect(label.text);
        const QSizeF size = meshLabelSize(label.text, label.fontPt);
        QImage image(int(size.width() * dpr), int(size.height() * dpr),
                     QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(dpr);
        image.fill(Qt::transparent);
        {
            QPainter text(&image);
            text.setRenderHint(QPainter::Antialiasing, true);
            text.setRenderHint(QPainter::TextAntialiasing, true);
            QPainterPath path;
            path.addText(3.0 - bounds.left(), 3.0 - bounds.top(), font, label.text);
            if (label.halo) {
                QPen halo(QColor(255, 255, 255, 230));
                halo.setWidthF(3.0);
                halo.setJoinStyle(Qt::RoundJoin);
                halo.setCapStyle(Qt::RoundCap);
                text.setPen(halo);
                text.setBrush(Qt::NoBrush);
                text.drawPath(path);
            }
            text.setPen(Qt::NoPen);
            text.setBrush(label.color);
            text.drawPath(path);
        }
        painter.save();
        painter.setOpacity(painter.opacity() * std::clamp(label.opacity, 0.0, 1.0));
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        painter.translate(label.center);
        painter.rotate(label.angle);
        painter.drawImage(QRectF(QPointF(-0.5 * size.width(), -0.5 * size.height()), size), image);
        painter.restore();
    }
}

} // namespace openswmmvis::scene
