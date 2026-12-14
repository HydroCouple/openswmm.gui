/**
 * @file      sectiongeometryundocommands.cpp
 * @brief     Undo commands over one SectionGeometryProvider.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "sectiongeometry/sectiongeometryundocommands.h"

#include <QCoreApplication>

#include <algorithm>

namespace openswmmvis::sectiongeometry
{

namespace
{
QString label(const char *source)
{
    return QCoreApplication::translate("sectiongeometry", source);
}
} // namespace

// ── MoveVertexCommand ───────────────────────────────────────────────────────

MoveVertexCommand::MoveVertexCommand(SectionGeometryProvider *provider, int index, double oldX,
                                     double oldY, double newX, double newY, QUndoCommand *parent)
    : QUndoCommand(label("Move Vertex"), parent), m_provider(provider), m_index(index),
      m_oldX(oldX), m_oldY(oldY), m_newX(newX), m_newY(newY)
{
}

void MoveVertexCommand::redo()
{
    if (!m_provider || !m_provider->setVertexAt(m_index, m_newX, m_newY))
        setObsolete(true);
}

void MoveVertexCommand::undo()
{
    if (m_provider)
        m_provider->setVertexAt(m_index, m_oldX, m_oldY);
}

// ── InsertVertexCommand ─────────────────────────────────────────────────────

InsertVertexCommand::InsertVertexCommand(SectionGeometryProvider *provider, int at,
                                         const SectionVertex &vertex, QUndoCommand *parent)
    : QUndoCommand(label("Insert Vertex"), parent), m_provider(provider), m_at(at), m_vertex(vertex)
{
}

void InsertVertexCommand::redo()
{
    if (!m_provider || m_provider->insertVertex(m_at, m_vertex) < 0)
        setObsolete(true);
}

void InsertVertexCommand::undo()
{
    if (m_provider)
        m_provider->removeVerticesAt({m_at});
}

// ── DeleteVerticesCommand ───────────────────────────────────────────────────

DeleteVerticesCommand::DeleteVerticesCommand(SectionGeometryProvider *provider,
                                             QVector<int> indices, QUndoCommand *parent)
    : QUndoCommand(label("Delete Vertices"), parent), m_provider(provider)
{
    std::sort(indices.begin(), indices.end());
    indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
    for (int i : std::as_const(indices))
        if (provider && i >= 0 && i < provider->vertexCount())
            m_removed.push_back({i, provider->vertexAt(i)});
}

void DeleteVerticesCommand::redo()
{
    if (!m_provider || m_removed.isEmpty()) {
        setObsolete(true);
        return;
    }
    QVector<int> indices;
    for (const auto &r : std::as_const(m_removed))
        indices.push_back(r.first);
    m_provider->removeVerticesAt(indices);
}

void DeleteVerticesCommand::undo()
{
    if (!m_provider)
        return;
    for (const auto &r : std::as_const(m_removed)) // ascending: each lands at its own index
        m_provider->insertVertex(r.first, r.second);
}

// ── SetBulgeCommand ─────────────────────────────────────────────────────────

SetBulgeCommand::SetBulgeCommand(SectionGeometryProvider *provider, int index, double bulge,
                                 QUndoCommand *parent)
    : QUndoCommand(label("Set Bulge"), parent), m_provider(provider), m_index(index),
      m_newBulge(bulge)
{
    if (provider && index >= 0 && index < provider->vertexCount())
        m_oldBulge = provider->vertexAt(index).bulge;
}

void SetBulgeCommand::redo()
{
    if (!m_provider || !m_provider->setBulgeAt(m_index, m_newBulge))
        setObsolete(true);
}

void SetBulgeCommand::undo()
{
    if (m_provider)
        m_provider->setBulgeAt(m_index, m_oldBulge);
}

// ── SetArcRadiusCommand ─────────────────────────────────────────────────────

SetArcRadiusCommand::SetArcRadiusCommand(SectionGeometryProvider *provider, int index,
                                         double radius, QUndoCommand *parent)
    : QUndoCommand(label("Set Arc Radius"), parent), m_provider(provider), m_index(index),
      m_radius(radius)
{
    if (provider && index >= 0 && index < provider->vertexCount())
        m_oldBulge = provider->vertexAt(index).bulge;
}

void SetArcRadiusCommand::redo()
{
    if (!m_provider || !m_provider->setArcRadiusAt(m_index, m_radius))
        setObsolete(true);
}

void SetArcRadiusCommand::undo()
{
    if (m_provider)
        m_provider->setBulgeAt(m_index, m_oldBulge);
}

// ── SetSectionFlagsCommand ──────────────────────────────────────────────────

SetSectionFlagsCommand::SetSectionFlagsCommand(SectionGeometryProvider *provider, double scale,
                                               bool open, QUndoCommand *parent)
    : QUndoCommand(label("Set Scale and Open Flag"), parent), m_provider(provider),
      m_oldScale(provider ? provider->scale() : 1.0), m_newScale(scale),
      m_oldOpen(provider && provider->isOpen()), m_newOpen(open)
{
}

void SetSectionFlagsCommand::redo()
{
    if (!m_provider || !m_provider->setSectionFlags(m_newScale, m_newOpen))
        setObsolete(true);
}

void SetSectionFlagsCommand::undo()
{
    if (m_provider)
        m_provider->setSectionFlags(m_oldScale, m_oldOpen);
}

// ── BulkSetVerticesCommand ──────────────────────────────────────────────────

BulkSetVerticesCommand::BulkSetVerticesCommand(SectionGeometryProvider *provider,
                                               QVector<SectionVertex> vertices, const QString &text,
                                               QUndoCommand *parent)
    : QUndoCommand(text, parent), m_provider(provider),
      m_old(provider ? provider->vertices() : QVector<SectionVertex>()), m_new(std::move(vertices))
{
}

void BulkSetVerticesCommand::redo()
{
    if (!m_provider || !m_provider->setAllVertices(m_new))
        setObsolete(true);
}

void BulkSetVerticesCommand::undo()
{
    if (m_provider)
        m_provider->setAllVertices(m_old);
}

} // namespace openswmmvis::sectiongeometry
