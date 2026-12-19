/**
 * @file      sectiongeometryundocommands.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Issue #15 — QUndoCommand subclasses for SectionGeometryProvider.
 *
 * Each command works on one borrowed provider that must outlive it. Commands do no UI work; the
 * provider's signals redraw every view, so undo and redo stay symmetric.
 *
 * A drag follows the transect editor's pattern: the view moves the vertex live with
 * setVertexAt() on every mouse move and pushes one MoveVertexCommand on release, whose first
 * redo() finds the vertex already in place.
 *
 * A command the provider refuses on its first redo() marks itself obsolete, so QUndoStack::push()
 * drops it and the stack gains no empty step.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_SECTIONGEOMETRY_SECTIONGEOMETRYUNDOCOMMANDS_H
#define OPENSWMMVIS_SECTIONGEOMETRY_SECTIONGEOMETRYUNDOCOMMANDS_H

#include "sectiongeometry/sectiongeometryprovider.h"

#include <QString>
#include <QUndoCommand>
#include <QVector>

#include <utility>

namespace openswmmvis::sectiongeometry
{

/*! \brief Move one vertex (a drag's release, or a typed X / Y). */
class MoveVertexCommand : public QUndoCommand
{
public:
    MoveVertexCommand(SectionGeometryProvider *provider, int index, double oldX, double oldY,
                      double newX, double newY, QUndoCommand *parent = nullptr);
    void undo() override;
    void redo() override;

private:
    SectionGeometryProvider *m_provider;
    int m_index;
    double m_oldX, m_oldY, m_newX, m_newY;
};

/*! \brief Insert one vertex before index \p at. */
class InsertVertexCommand : public QUndoCommand
{
public:
    InsertVertexCommand(SectionGeometryProvider *provider, int at, const SectionVertex &vertex,
                        QUndoCommand *parent = nullptr);
    void undo() override;
    void redo() override;

private:
    SectionGeometryProvider *m_provider;
    int m_at;
    SectionVertex m_vertex;
};

/*! \brief Delete vertices; undo puts each back at its index with its bulge. */
class DeleteVerticesCommand : public QUndoCommand
{
public:
    /** @param[in] indices Vertices to delete; duplicates and indices out of range are ignored. */
    DeleteVerticesCommand(SectionGeometryProvider *provider, QVector<int> indices,
                          QUndoCommand *parent = nullptr);
    void undo() override;
    void redo() override;

private:
    SectionGeometryProvider *m_provider;
    QVector<std::pair<int, SectionVertex>> m_removed; ///< Ascending by index.
};

/*! \brief Set the bulge of the element leaving one vertex. */
class SetBulgeCommand : public QUndoCommand
{
public:
    SetBulgeCommand(SectionGeometryProvider *provider, int index, double bulge,
                    QUndoCommand *parent = nullptr);
    void undo() override;
    void redo() override;

private:
    SectionGeometryProvider *m_provider;
    int m_index;
    double m_oldBulge = 0.0;
    double m_newBulge;
};

/*! \brief Make the element leaving one vertex an arc of a given radius. */
class SetArcRadiusCommand : public QUndoCommand
{
public:
    SetArcRadiusCommand(SectionGeometryProvider *provider, int index, double radius,
                        QUndoCommand *parent = nullptr);
    void undo() override;
    void redo() override;

private:
    SectionGeometryProvider *m_provider;
    int m_index;
    double m_oldBulge = 0.0;
    double m_radius;
};

/*! \brief Set the scale and the open flag the section is evaluated with. */
class SetSectionFlagsCommand : public QUndoCommand
{
public:
    SetSectionFlagsCommand(SectionGeometryProvider *provider, double scale, bool open,
                           QUndoCommand *parent = nullptr);
    void undo() override;
    void redo() override;

private:
    SectionGeometryProvider *m_provider;
    double m_oldScale, m_newScale;
    bool m_oldOpen, m_newOpen;
};

/*! \brief Replace every vertex at once (paste, import, mirror, a standard shape). */
class BulkSetVerticesCommand : public QUndoCommand
{
public:
    BulkSetVerticesCommand(SectionGeometryProvider *provider, QVector<SectionVertex> vertices,
                           const QString &text, QUndoCommand *parent = nullptr);
    void undo() override;
    void redo() override;

private:
    SectionGeometryProvider *m_provider;
    QVector<SectionVertex> m_old, m_new;
};

} // namespace openswmmvis::sectiongeometry

#endif // OPENSWMMVIS_SECTIONGEOMETRY_SECTIONGEOMETRYUNDOCOMMANDS_H
