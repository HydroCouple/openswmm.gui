/**
 * @file      swmm2dmeshstylepanel.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Styling panel for a SWMM2DMeshLayer, in the 2D results idiom.
 *
 *         A row tree (the layer's cell, edge and vertex rows under the headings of the Layers
 *         panel — Vertices, Edges, Cells — each listing its rows top of the paint stack first
 *         and then, unchecked, every catalog attribute without a row; then a Layer group: the
 *         display page and the fixed rows) beside the selected item's page. A row's page is a
 *         header (attribute, Show, Opacity) above one tab per display its kind supports: a cell
 *         row Fill / Filled contours / Contour lines / Labels, an edge row Symbology (and Slope
 *         emphasis for the uniform row), a vertex row Symbology. Checking an attribute adds its
 *         row; Remove deletes the selected row. Every control writes live into the owning
 *         sublayer / its style bag and follows it, so edits elsewhere show here.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_UI_DIALOGS_SWMM2DMESHSTYLEPANEL_H
#define OPENSWMMVIS_UI_DIALOGS_SWMM2DMESHSTYLEPANEL_H

#include <QPointer>
#include <QWidget>

class SWMM2DMeshLayer;
class QLineEdit;
class QPushButton;
class QStandardItemModel;
class QTabWidget;
class QTreeView;

namespace OpenSWMM::Render
{
class CoupledCellSublayer;
class ISublayer;
class MeshEdgeSublayer;
class MeshFillSublayer;
class MeshNodeSublayer;
} // namespace OpenSWMM::Render

namespace openswmmvis::ui
{

class Swmm2DMeshStylePanel : public QWidget
{
    Q_OBJECT
public:
    /**
     * @brief Build the GUI-thread row tree, the Remove button and the selected item's page.
     * @param[in,out] layer Nullable borrowed mesh layer, guarded by QPointer; no ownership
     * transfer. Null builds an empty panel. On layer destruction disables the panel, drops the
     * tree's handlers and per-row connections, and detaches the page with its signals blocked and
     * its deletion deferred, silencing callbacks that retain borrowed styles.
     * @param[in] parent Optional Qt widget owner.
     * Controls hydrate before write connections. Edits follow normal layer/style notifications
     * without a local undo snapshot (the style dialog snapshots the layer's style subjects).
     */
    explicit Swmm2DMeshStylePanel(SWMM2DMeshLayer *layer, QWidget *parent = nullptr);
    /**
     * @brief Select an item and, for a legacy display id, the tab that edits it.
     * @param[in] id A row or fixed sublayer id; `mesh.layer` (the layer style subject), shown as
     * the Display item; or a legacy `mesh.contourBands` / `mesh.isolines` id, shown on the first
     * cell row's Filled contours / Contour lines tab.
     * @return True when found and selected/focused; false otherwise, leaving selection unchanged.
     */
    bool focusSublayer(const QString &id);

private:
    /**
     * @brief Bring the row tree and the page up to date with the layer.
     * No-op without layer/tree. Rebuilds the tree only when the rows, their groups, keys or
     * order changed (under the suppress flag, keeping the selection, else the pending neighbor,
     * else the first cell row, else the first row, else the first offer, else Display), then
     * rebuilds the page when its signature changed.
     */
    void refreshRows();
    /** @brief Recreate the row tree: per heading the rows (checked when shown) then, unchecked,
     *   every catalog attribute without a row (edges and vertices also offer a uniform row);
     *   then the Layer group. Reapplies the filter. */
    void rebuildTree();
    /**
     * @brief Add the row of a listed attribute (a checked offer) and select it. Other rows are
     *   untouched: attributes are drawn together.
     * @param[in] group Heading index (SWMM2DMeshLayer::sublayerGroups()).
     * @param[in] key Catalog key; empty for a uniform edge / vertex row.
     */
    void addRow(int group, const QByteArray &key);
    /** @brief Hide items whose label or key does not contain the filter text, and headings left
     *   without a visible item. */
    void applyRowFilter();
    /**
     * @brief Rebuild the page when what it is built from changed: the selected item or its key.
     * @return True when the page was rebuilt.
     */
    bool rebuildPageIfStale();
    /**
     * @brief Postpone page swaps while a modal window other than the dialog (a color or ramp
     * picker opened from the page) runs its own event loop.
     * @return True when a modal window is open; a retry of refreshRows() is then scheduled.
     */
    bool deferWhileModal();
    /** @return The signature rebuildPageIfStale() compares. */
    [[nodiscard]] QString pageSignature() const;
    /** @return The selected tree item's id, or empty. */
    [[nodiscard]] QString currentItemId() const;
    /**
     * @brief Select the tree item with this id.
     * @return False when absent, leaving selection unchanged.
     */
    bool selectItem(const QString &id);
    /** @brief Show the current page's tab named @p page, when it has one. */
    void selectTab(const QString &page);
    /**
     * @brief Replace the page with the current item's. Immediately hides/disables/detaches the
     * old page before deferred deletion. Restores the last shown tab by page name.
     */
    void rebuildDetails();
    /**
     * @brief Detach the page for deferred deletion.
     * @param[in] silence Also block every child's signals (layer teardown).
     */
    void detachPage(bool silence);
    /**
     * @brief The header of a row page: attribute label, Show (row visibility) and opacity.
     * @param[in] row Selected cell, edge or vertex row.
     * @param[in] parent Owner widget.
     * @return New parent-owned header.
     */
    [[nodiscard]] QWidget *buildRowHeader(OpenSWMM::Render::ISublayer *row, QWidget *parent);
    /**
     * @brief Fill a cell row's tabs: Fill (no-data color, hillshade strength, the classification
     * or category editor), Filled contours (band classes, interpolation), Contour lines (levels,
     * classes, stroke, labels) and Labels. A categorical attribute disables the contour tabs.
     * @param[in] row Selected cell row.
     * @param[in,out] tabs Page tab widget.
     */
    void buildCellTabs(OpenSWMM::Render::MeshFillSublayer *row, QTabWidget *tabs);
    /**
     * @brief Fill an edge row's tabs: Symbology (uniform color or the attribute's classes, width,
     * stroke, width by a numeric attribute) and, for the uniform row, Slope emphasis.
     * @param[in] row Selected edge row.
     * @param[in,out] tabs Page tab widget.
     */
    void buildEdgeTabs(OpenSWMM::Render::MeshEdgeSublayer *row, QTabWidget *tabs);
    /**
     * @brief Fill a vertex row's Symbology tab: uniform color or the attribute's classes, marker
     * size, shape, outline and size by a numeric attribute.
     * @param[in] row Selected vertex row.
     * @param[in,out] tabs Page tab widget.
     */
    void buildVertexTabs(OpenSWMM::Render::MeshNodeSublayer *row, QTabWidget *tabs);
    /**
     * @brief Build the layer's display page: sun lighting (azimuth, altitude, exaggeration,
     * shadow floor) and the edge / vertex zoom thresholds, all layer Q_PROPERTYs.
     * @param[in] parent Owner of the new page.
     * @return New parent-owned page.
     */
    [[nodiscard]] QWidget *buildDisplayPage(QWidget *parent);
    /**
     * @brief Build per-type boundary visibility/colors/pixel widths.
     * Each edit marks the BC style customized against future preference reseeding; wall/interior
     * edges inherit wireframe width while other widths span 0.1..20 pixels. Absent mesh types
     * remain editable.
     * @param[in] parent Owner of the new page.
     * @return New parent-owned page with controls only when the style exists.
     */
    [[nodiscard]] QWidget *buildBcTab(QWidget *parent);
    /**
     * @brief Build coupled-vertex visibility, color and 0.5..40-pixel marker-size controls.
     * The renderer uses the mesh-vertex zoom threshold for these markers.
     * @param[in] parent Owner of the new page.
     * @return New parent-owned page with controls only when the style exists.
     */
    [[nodiscard]] QWidget *buildCoupledNodeTab(QWidget *parent);
    /** @brief Build the coupled-cell footprint controls (fill, outline color and width).
     * @param parent Owner of the returned page. @return New page widget. */
    [[nodiscard]] QWidget *buildCoupledCellTab(QWidget *parent,
                                               OpenSWMM::Render::CoupledCellSublayer *sub);
    /** @brief Build the R7 Groundwater Markers page ([GW_SOURCES] / [2D_AQUIFER_NODE]).
     * @param parent Owner of the returned page. @return New page widget. */
    [[nodiscard]] QWidget *buildGroundwaterMarkerTab(QWidget *parent);

    QTreeView *m_tree = nullptr;
    QStandardItemModel *m_model = nullptr;
    QLineEdit *m_filter = nullptr;
    QPushButton *m_remove = nullptr;
    QWidget *m_detailHost = nullptr;
    QObject *m_rowBindings = nullptr; ///< context of the tree's per-row connections
    QString m_treeSignature;
    QString m_pageSignature;
    QString m_lastTab;   ///< page name of the last shown tab
    QString m_pendingId; ///< item to select when the selected one disappears
    bool m_suppressEdits = false;
    bool m_retryPending = false; ///< a deferWhileModal() retry is scheduled
    QPointer<SWMM2DMeshLayer> m_layer;
};

} // namespace openswmmvis::ui

#endif // OPENSWMMVIS_UI_DIALOGS_SWMM2DMESHSTYLEPANEL_H
