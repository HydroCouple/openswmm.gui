#ifndef LINKOFFSETDISPLAY_H
#define LINKOFFSETDISPLAY_H

/**
 * @file      linkoffsetdisplay.h
 * @brief     Mode-aware link offset accessors for the editing surfaces.
 *
 * The engine stores every link offset / crest as a DEPTH above the node
 * invert regardless of LINK_OFFSETS (the parser normalizes elevations at open
 * and the .inp writer re-adds the invert on save). Legacy SWMM-GUI shows the
 * user the value as it appears in the file, so in ELEVATION mode the property
 * editor and attribute table must present `depth + invert` and accept an
 * elevation back. These wrappers share the C API signatures so they drop into
 * the same function-pointer slots as the raw `swmm_link_*_offset_*` calls.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_model.h>
#include <openswmm/engine/openswmm_nodes.h>

#include <cstring>
#include <string>
#include <vector>

namespace linkoffsetdisplay
{

/**
 * @brief Inspect the engine LINK_OFFSETS token using the wrapper's supported prefix spellings.
 * @param[in] e Borrowed engine; null/getter failure yields false.
 * @return True for token prefix ELEV or elev; mixed-case prefixes are not normalized.
 */
inline bool elevationMode(SWMM_Engine e)
{
    char buf[32] = {};
    if (!e || swmm_options_get(e, "LINK_OFFSETS", buf, sizeof(buf)) != SWMM_OK)
        return false;
    return std::strncmp(buf, "ELEV", 4) == 0 || std::strncmp(buf, "elev", 4) == 0;
}

// Invert of the node the offset is measured from (0 when unresolved).
/**
 * @brief Read the invert at one link endpoint, with zero fallback on unresolved/read failure.
 * @param[in] e Borrowed engine.
 * @param[in] idx Zero-based link index.
 * @param[in] upstream True selects from-node, false to-node.
 * @return Invert in engine user length units, or zero; failure is not separately reported.
 */
inline double endInvert(SWMM_Engine e, int idx, bool upstream)
{
    int n = -1;
    if (upstream)
        swmm_link_get_from_node(e, idx, &n);
    else
        swmm_link_get_to_node(e, idx, &n);
    double inv = 0.0;
    if (n >= 0)
        swmm_node_get_invert_elev(e, n, &inv);
    return inv;
}

/**
 * @brief Read raw link depth and, in elevation mode, add its endpoint invert.
 * @param[in] e Borrowed engine.
 * @param[in] idx Zero-based link index.
 * @param[out] v Output forwarded to rawGet; converted only after successful raw read when non-null.
 * @param[in] upstream Endpoint used for invert conversion.
 * @param[in] rawGet Required raw getter function pointer.
 * @return Raw getter status unchanged; invert lookup failures use zero and do not alter the status.
 */
inline int getDisplay(SWMM_Engine e, int idx, double *v, bool upstream,
                      int (*rawGet)(SWMM_Engine, int, double *))
{
    const int rc = rawGet(e, idx, v);
    if (rc == SWMM_OK && v && elevationMode(e))
        *v += endInvert(e, idx, upstream);
    return rc;
}

// Legacy GetOffsetDepth clamps a below-invert elevation to depth 0.
/**
 * @brief Convert a displayed elevation to a nonnegative raw depth when elevation mode is active.
 * @param[in] e Borrowed engine.
 * @param[in] idx Zero-based link index.
 * @param[in] v User length value: elevation in elevation mode, depth otherwise.
 * @param[in] upstream Endpoint whose invert is subtracted.
 * @param[in] rawSet Required raw setter function pointer.
 * @return Raw setter status; conversion performs no independent finite check and uses zero invert fallback.
 */
inline int setDisplay(SWMM_Engine e, int idx, double v, bool upstream,
                      int (*rawSet)(SWMM_Engine, int, double))
{
    if (elevationMode(e)) {
        v -= endInvert(e, idx, upstream);
        if (v < 0.0)
            v = 0.0;
    }
    return rawSet(e, idx, v);
}

/**
 * @brief Read the upstream offset using LINK_OFFSETS display semantics.
 * @param[in] e Borrowed engine.
 * @param[in] i Zero-based link index.
 * @param[out] v Output in user length units: elevation when configured, otherwise raw depth; pointer validity follows the engine getter.
 * @return Underlying engine getter/setter status; endpoint-invert lookup failure is represented by zero rather than a separate error.
 */
inline int getOffsetUp(SWMM_Engine e, int i, double *v)
{
    return getDisplay(e, i, v, true, &swmm_link_get_offset_up);
}
/**
 * @brief Write the upstream offset using LINK_OFFSETS display semantics.
 * @param[in] e Borrowed engine.
 * @param[in] i Zero-based link index.
 * @param[in] v Value in user length units: elevation converts to depth with a zero floor, otherwise passed through as raw depth.
 * @return Underlying engine getter/setter status; endpoint-invert lookup failure is represented by zero rather than a separate error.
 */
inline int setOffsetUp(SWMM_Engine e, int i, double v)
{
    return setDisplay(e, i, v, true, &swmm_link_set_offset_up);
}

/**
 * @brief Read the downstream offset using LINK_OFFSETS display semantics.
 * @param[in] e Borrowed engine.
 * @param[in] i Zero-based link index.
 * @param[out] v Output in user length units: elevation when configured, otherwise raw depth; pointer validity follows the engine getter.
 * @return Underlying engine getter/setter status; endpoint-invert lookup failure is represented by zero rather than a separate error.
 */
inline int getOffsetDn(SWMM_Engine e, int i, double *v)
{
    return getDisplay(e, i, v, false, &swmm_link_get_offset_dn);
}
/**
 * @brief Write the downstream offset using LINK_OFFSETS display semantics.
 * @param[in] e Borrowed engine.
 * @param[in] i Zero-based link index.
 * @param[in] v Value in user length units: elevation converts to depth with a zero floor, otherwise passed through as raw depth.
 * @return Underlying engine getter/setter status; endpoint-invert lookup failure is represented by zero rather than a separate error.
 */
inline int setOffsetDn(SWMM_Engine e, int i, double v)
{
    return setDisplay(e, i, v, false, &swmm_link_set_offset_dn);
}

// Weir / outlet crest is measured from the upstream node.
/**
 * @brief Read the upstream-referenced weir/outlet crest using LINK_OFFSETS display semantics.
 * @param[in] e Borrowed engine.
 * @param[in] i Zero-based link index.
 * @param[out] v Output in user length units: elevation when configured, otherwise raw depth; pointer validity follows the engine getter.
 * @return Underlying engine getter/setter status; endpoint-invert lookup failure is represented by zero rather than a separate error.
 */
inline int getCrestHeight(SWMM_Engine e, int i, double *v)
{
    return getDisplay(e, i, v, true, &swmm_link_get_crest_height);
}
/**
 * @brief Write the upstream-referenced weir/outlet crest using LINK_OFFSETS display semantics.
 * @param[in] e Borrowed engine.
 * @param[in] i Zero-based link index.
 * @param[in] v Value in user length units: elevation converts to depth with a zero floor, otherwise passed through as raw depth.
 * @return Underlying engine getter/setter status; endpoint-invert lookup failure is represented by zero rather than a separate error.
 */
inline int setCrestHeight(SWMM_Engine e, int i, double v)
{
    return setDisplay(e, i, v, true, &swmm_link_set_crest_height);
}

// ---------------------------------------------------------------------------
// ELEVATION mode keeps a link's elevation when its node changes (decision D4)
// ---------------------------------------------------------------------------
// EPA SWMM stores an elevation offset as an absolute elevation, so moving a node invert or
// attaching a link end to another node does not move the pipe. The engine here stores depths
// above the node, so in ELEVATION mode these writers shift the stored depth to keep the
// elevation; a result below zero is clamped to 0, as legacy does at run time. DEPTH mode
// writes are unchanged. Every node-invert and link-end write goes through them
// (tests/tools/offset_raw_call_lint.py).

/** One link end's stored depth (offset or crest height), recorded so an undo can put it back. */
struct LinkEndDepth {
    std::string link;     ///< Link name: indices shift when other links are deleted.
    bool upstream = true; ///< From-node end (offset up or crest height); false is offset down.
    double depth = 0.0;   ///< Stored depth above that end's node.
};

/** @brief A link's name, empty when the engine has none for @p link. */
inline std::string linkName(SWMM_Engine e, int link)
{
    const char *id = swmm_link_id(e, link);
    return id ? std::string(id) : std::string();
}

/**
 * @brief Collects, while it is alive, the link ends the writers below set to 0, so the edit that
 *   caused them can tell the user (SWMMModelLayer::reportClampedLinkEnds). GUI thread only.
 */
class ClampLog
{
public:
    ClampLog() : m_outer(current()) { current() = this; }
    ~ClampLog() { current() = m_outer; }
    ClampLog(const ClampLog &) = delete;
    ClampLog &operator=(const ClampLog &) = delete;

    std::vector<std::string> links; ///< The link of each clamped end, in write order.

    /** @brief The innermost live log, or null. */
    static ClampLog *&current()
    {
        static ClampLog *log = nullptr;
        return log;
    }

private:
    ClampLog *m_outer;
};

/**
 * @brief The getter and setter of one link end's depth, by link type.
 * @return False for a pump, a weir/outlet/orifice downstream end, or an unknown link.
 */
inline bool endDepthAccess(SWMM_Engine e, int link, bool upstream,
                           int (**get)(SWMM_Engine, int, double *),
                           int (**set)(SWMM_Engine, int, double))
{
    int type = -1;
    if (swmm_link_get_type(e, link, &type) != SWMM_OK || type == SWMM_LINK_PUMP)
        return false;
    if (type == SWMM_LINK_WEIR || type == SWMM_LINK_OUTLET) {
        *get = &swmm_link_get_crest_height;
        *set = &swmm_link_set_crest_height;
        return upstream;
    }
    if (upstream) {
        *get = &swmm_link_get_offset_up;
        *set = &swmm_link_set_offset_up;
        return true;
    }
    *get = &swmm_link_get_offset_dn;
    *set = &swmm_link_set_offset_dn;
    return type == SWMM_LINK_CONDUIT;
}

/**
 * @brief Shift one link end's stored depth by @p delta, clamping at 0; a clamped end is added to
 *   the live ClampLog.
 */
inline void shiftEndDepth(SWMM_Engine e, int link, bool upstream, double delta)
{
    int (*get)(SWMM_Engine, int, double *) = nullptr;
    int (*set)(SWMM_Engine, int, double) = nullptr;
    double depth = 0.0;
    if (!endDepthAccess(e, link, upstream, &get, &set) || get(e, link, &depth) != SWMM_OK)
        return;
    double next = depth + delta;
    if (next < 0.0) {
        next = 0.0;
        if (ClampLog *log = ClampLog::current())
            log->links.push_back(linkName(e, link));
    }
    if (next != depth)
        set(e, link, next);
}

/**
 * @brief The stored depths of every link end attached to @p node (for an exact undo).
 * @return One entry per conduit end, orifice offset and weir/outlet crest on the node.
 */
inline std::vector<LinkEndDepth> linkEndDepthsAt(SWMM_Engine e, int node)
{
    std::vector<LinkEndDepth> out;
    const int n = e ? swmm_link_count(e) : 0;
    for (int i = 0; i < n; ++i) {
        int from = -1, to = -1;
        swmm_link_get_from_node(e, i, &from);
        swmm_link_get_to_node(e, i, &to);
        for (const bool up : {true, false}) {
            int (*get)(SWMM_Engine, int, double *) = nullptr;
            int (*set)(SWMM_Engine, int, double) = nullptr;
            double depth = 0.0;
            if ((up ? from : to) == node && endDepthAccess(e, i, up, &get, &set) &&
                get(e, i, &depth) == SWMM_OK)
                out.push_back({linkName(e, i), up, depth});
        }
    }
    return out;
}

/** @brief The stored depths of both ends of @p link (for an exact undo). */
inline std::vector<LinkEndDepth> linkEndDepthsOf(SWMM_Engine e, int link)
{
    std::vector<LinkEndDepth> out;
    for (const bool up : {true, false}) {
        int (*get)(SWMM_Engine, int, double *) = nullptr;
        int (*set)(SWMM_Engine, int, double) = nullptr;
        double depth = 0.0;
        if (e && endDepthAccess(e, link, up, &get, &set) && get(e, link, &depth) == SWMM_OK)
            out.push_back({linkName(e, link), up, depth});
    }
    return out;
}

/** @brief Put recorded link-end depths back by link name; missing links are skipped. */
inline void restoreLinkEndDepths(SWMM_Engine e, const std::vector<LinkEndDepth> &depths)
{
    for (const LinkEndDepth &d : depths) {
        const int link = e ? swmm_link_index(e, d.link.c_str()) : -1;
        int (*get)(SWMM_Engine, int, double *) = nullptr;
        int (*set)(SWMM_Engine, int, double) = nullptr;
        if (link >= 0 && endDepthAccess(e, link, d.upstream, &get, &set))
            set(e, link, d.depth);
    }
}

/**
 * @brief Write a node invert. In ELEVATION mode, and when @p keepLinkElevations, every attached
 *   link end keeps its elevation: depth' = depth + oldInvert - newInvert, clamped at 0.
 * @param[in] keepLinkElevations False restores a recorded state (an undo), with no shift.
 * @return The engine status of the invert write.
 */
inline int writeNodeInvert(SWMM_Engine e, int node, double invert, bool keepLinkElevations = true)
{
    double before = 0.0;
    const bool keep = keepLinkElevations && elevationMode(e) &&
                      swmm_node_get_invert_elev(e, node, &before) == SWMM_OK;
    const int rc = swmm_node_set_invert_elev(e, node, invert);
    double after = invert;
    if (rc != SWMM_OK || !keep || swmm_node_get_invert_elev(e, node, &after) != SWMM_OK ||
        after == before)
        return rc;
    const int n = swmm_link_count(e);
    for (int i = 0; i < n; ++i) {
        int from = -1, to = -1;
        swmm_link_get_from_node(e, i, &from);
        swmm_link_get_to_node(e, i, &to);
        if (from == node)
            shiftEndDepth(e, i, true, before - after);
        if (to == node)
            shiftEndDepth(e, i, false, before - after);
    }
    return rc;
}

/**
 * @brief Attach @p link to the nodes @p from and @p to. In ELEVATION mode an end that moves to
 *   another node keeps its elevation: depth' = oldInvert + depth - newInvert, clamped at 0.
 * @return The engine status of the attach.
 */
inline int writeLinkNodes(SWMM_Engine e, int link, int from, int to)
{
    int oldFrom = -1, oldTo = -1;
    swmm_link_get_from_node(e, link, &oldFrom);
    swmm_link_get_to_node(e, link, &oldTo);
    const auto invertOf = [e](int node) {
        double v = 0.0;
        if (node >= 0)
            swmm_node_get_invert_elev(e, node, &v);
        return v;
    };
    const double shiftUp = invertOf(oldFrom) - invertOf(from);
    const double shiftDn = invertOf(oldTo) - invertOf(to);
    const int rc = swmm_link_set_nodes(e, link, from, to);
    if (rc != SWMM_OK || !elevationMode(e))
        return rc;
    if (from != oldFrom && oldFrom >= 0)
        shiftEndDepth(e, link, true, shiftUp);
    if (to != oldTo && oldTo >= 0)
        shiftEndDepth(e, link, false, shiftDn);
    return rc;
}

} // namespace linkoffsetdisplay

#endif // LINKOFFSETDISPLAY_H
