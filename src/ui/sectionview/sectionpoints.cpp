/**
 * @file      sectionpoints.cpp
 * @brief     The boundary the section geometry canvas edits (issue #15, Phase 5d-2).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/sectionview/sectionpoints.h"

#include "sectiongeometry/sectiongeometryundocommands.h"

#include <QUndoCommand>

namespace openswmmvis::sectionview
{

namespace sg = sectiongeometry;

void SectionPoints::setBulgeLive(int, double) {}

QUndoCommand *SectionPoints::bulgeCommand(int, double, double)
{
    return nullptr;
}

void SectionPoints::setMarkerLive(int, double) {}

void SectionPoints::restoreMarker(int, double) {}

QUndoCommand *SectionPoints::markerCommand(int, double)
{
    return nullptr;
}

void SectionPoints::setDimensionLive(int, const QPointF &) {}

void SectionPoints::restoreDimension(int, double) {}

QUndoCommand *SectionPoints::dimensionCommand(int, double)
{
    return nullptr;
}

PolygonPoints::PolygonPoints(sg::SectionGeometryProvider *provider, QObject *parent)
    : SectionPoints(parent), m_provider(provider)
{
    if (!m_provider)
        return;
    connect(m_provider, &sg::SectionGeometryProvider::verticesChanged, this,
            &SectionPoints::pointsChanged);
    connect(m_provider, &sg::SectionGeometryProvider::flagsChanged, this,
            &SectionPoints::pointsChanged);
    connect(m_provider, &sg::SectionGeometryProvider::verticesInserted, this,
            &SectionPoints::pointsRestructured);
    connect(m_provider, &sg::SectionGeometryProvider::verticesRemoved, this,
            &SectionPoints::pointsRestructured);
    connect(m_provider, &sg::SectionSource::sectionChanged, this,
            &sg::SectionSource::sectionChanged);
}

QVector<sg::SectionVertex> PolygonPoints::vertices() const
{
    return m_provider ? m_provider->vertices() : QVector<sg::SectionVertex>{};
}

bool PolygonPoints::isOpen() const
{
    return m_provider && m_provider->isOpen();
}

int PolygonPoints::editableElements() const
{
    // The closing element of an open section is its free top.
    const int n = m_provider ? m_provider->vertexCount() : 0;
    if (n < 2)
        return 0;
    return m_provider->isOpen() ? n - 1 : n;
}

double PolygonPoints::scale() const
{
    return m_provider ? m_provider->scale() : 1.0;
}

bool PolygonPoints::hasSection() const
{
    return m_provider && m_provider->hasSection();
}

void PolygonPoints::setVertexLive(int i, const QPointF &at)
{
    if (m_provider)
        m_provider->setVertexAt(i, at.x(), at.y());
}

void PolygonPoints::setBulgeLive(int i, double bulge)
{
    if (m_provider)
        m_provider->setBulgeAt(i, bulge);
}

QUndoCommand *PolygonPoints::moveCommand(int i, const QPointF &from, const QPointF &to)
{
    if (!m_provider)
        return nullptr;
    return new sg::MoveVertexCommand(m_provider, i, from.x(), from.y(), to.x(), to.y());
}

QUndoCommand *PolygonPoints::nudgeCommand(const QVector<int> &indices, const QPointF &by)
{
    if (!m_provider)
        return nullptr;
    QVector<sg::SectionVertex> moved = m_provider->vertices();
    for (int i : indices) {
        moved[i].x += by.x();
        moved[i].y += by.y();
    }
    return new sg::BulkSetVerticesCommand(m_provider, std::move(moved), tr("Move Vertices"));
}

QUndoCommand *PolygonPoints::insertCommand(int element, const QPointF &at)
{
    if (!m_provider || element < 0)
        return nullptr;
    const int n = m_provider->vertexCount();
    const sg::SectionVertex a = m_provider->vertexAt(element);
    const sg::SectionVertex b = m_provider->vertexAt((element + 1) % n);
    QPointF on;
    double bulgeFirst = 0.0, bulgeSecond = 0.0;
    if (!sg::splitElement(a, b, at, &on, &bulgeFirst, &bulgeSecond))
        return nullptr;
    const sg::SectionVertex added{on.x(), on.y(), bulgeSecond};
    if (a.bulge == 0.0)
        return new sg::InsertVertexCommand(m_provider, element + 1, added);
    // An arc is split into two arcs on the same circle: one undo step.
    auto *split = new QUndoCommand(tr("Insert Vertex"));
    new sg::SetBulgeCommand(m_provider, element, bulgeFirst, split);
    new sg::InsertVertexCommand(m_provider, element + 1, added, split);
    return split;
}

QUndoCommand *PolygonPoints::deleteCommand(const QVector<int> &indices)
{
    if (!m_provider)
        return nullptr;
    return new sg::DeleteVerticesCommand(m_provider, indices);
}

QUndoCommand *PolygonPoints::bulgeCommand(int i, double from, double to)
{
    if (!m_provider)
        return nullptr;
    // SetBulgeCommand reads the old bulge when built: put it back first.
    if (m_provider->vertexAt(i).bulge != from)
        m_provider->setBulgeAt(i, from);
    return new sg::SetBulgeCommand(m_provider, i, to);
}

const sg::SectionValidation &PolygonPoints::validation() const
{
    static const sg::SectionValidation none;
    return m_provider ? m_provider->validation() : none;
}

bool PolygonPoints::fullProperties(sg::SectionFullProperties *out) const
{
    return m_provider && m_provider->fullProperties(out);
}

bool PolygonPoints::propertiesAtDepth(double depth, sg::SectionDepthProperties *out) const
{
    return m_provider && m_provider->propertiesAtDepth(depth, out);
}

} // namespace openswmmvis::sectionview
