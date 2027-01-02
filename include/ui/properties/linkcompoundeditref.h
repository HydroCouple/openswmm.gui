/**
 * @file      linkcompoundeditref.h
 * @brief     Compound-attribute cell value for the link Property Browser.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Slice SC.1 — Compound-attribute cell value for the link Property
 * Browser. Mirror of `NodeCompoundEditRef` (Slice DB.2) for link-side
 * compound concepts: cross section (shape + geoms + barrels) and inlet
 * usage (`[INLETS]` per-conduit rows). Each of these legacy SWMM
 * concepts has its own dedicated sub-dialog page hosted by
 * `LinkCompoundEditDialog`. (Culvert code moved to its own cell,
 * `CulvertCodeEditButton` — ATTRIBUTE_EDITOR_WIRING Phase 0.)
 *
 * Registered as a Qt metatype so QPropertyModel can store it via
 * `QVariant::fromValue(...)` and the matching custom editor creator
 * (`LinkCompoundEditButton`) is instantiated by the delegate when the
 * cell goes into edit mode. A `QMetaType` string converter is also
 * installed so the read-only display state shows the `summary`
 * string rather than `QVariant<LinkCompoundEditRef>`.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef LINKCOMPOUNDEDITREF_H
#define LINKCOMPOUNDEDITREF_H

#include <QMetaType>
#include <QString>
#include <QStringList>
#include <QPointer>
#include <QUndoStack>

#include <openswmm/engine/openswmm_callbacks.h> // SWMM_Engine typedef

class SWMMModelLayer;

/*! Identifies one editable compound attribute on a single link. */
struct LinkCompoundEditRef {
    /*! Which legacy SWMM concept this cell wraps. Order matches the
     *  visual layout of `ConduitProps` rows 5/20 in
     *  `SWMM-GUI/Epaswmm5/objprops.txt` (Shape, Inlets). */
    enum Kind {
        XSection = 0, ///< `[XSECTIONS]` per-link shape + geom1..4 + barrels
        InletUsage,   ///< `[INLET_USAGE]` per-conduit assignments
    };

    SWMM_Engine engine = nullptr; ///< Engine handle (borrow, not owned)
    QString linkName;             ///< Owning link id
    Kind kind = XSection;
    QString summary; ///< Short text shown in the cell
    /*! Owning model layer (borrow). Slice SC.1 — needed so the dialog's
     *  pages can route writes through `applyLinkXsect` /
     *  `applyLinkCulvertCode` so the Map + Attribute Table refresh via
     *  `attributeChanged(linkName)` without a second source of truth. */
    SWMMModelLayer *layer = nullptr;
    QStringList linkNames; ///< Captured inlet host scope; empty uses linkName.
    QPointer<QUndoStack> undoStack;

    /**
     * @brief Compare reference identity and every cached display/value field.
     * @param[in] other Reference to compare without dereferencing borrowed engine/model pointers.
     * @return True only when all stored fields match; equality does not verify current engine state.
     */
    bool operator==(const LinkCompoundEditRef &other) const noexcept
    {
        return engine == other.engine && linkName == other.linkName && kind == other.kind &&
               summary == other.summary && layer == other.layer && linkNames == other.linkNames &&
               undoStack == other.undoStack;
    }
};

Q_DECLARE_METATYPE(LinkCompoundEditRef)

/*! Install the `LinkCompoundEditRef → QString` metatype converter so
 *  the read-only DisplayRole path on QPropertyModel renders `summary`
 *  in the cell when the user isn't actively editing. Idempotent — safe
 *  to call multiple times from different initializers.
 * @details Installs the Qt value-to-QString converter once using a local registration flag. Call during GUI startup before concurrent use; no engine ownership is acquired.
 */
void registerLinkCompoundEditRefConverter();

#endif // LINKCOMPOUNDEDITREF_H
