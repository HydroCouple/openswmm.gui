/**
 * @file      sectiongeometryeditor.h
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Issue #15 — the section geometry editor: the canvas over the depth scrubber, the
 *            vertex table and the properties chart, and the status strip, on one provider.
 *
 * The host owns the provider (usually a draft copy) and the undo stack; every view shows the one
 * provider and edits it through the one stack. Undo and Redo act on that stack with the standard
 * shortcuts while the focus is inside the editor, so a field elsewhere keeps its own Ctrl+Z.
 *
 * A boundary's Vertices tab has Import and Export buttons: a CSV or DXF file (sectionboundaryio.h).
 *
 * A parametric shape (ParametricSection) is shown the same way without the Vertices tab: the
 * drawing, the depth scrubber, the Properties tab and the status strip.
 *
 * Any other point source (SectionPoints, e.g. a transect's stations) is shown with the host's own
 * table in the Vertices tab's place, under the host's title; row i of that table is vertex i.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_UI_SECTIONVIEW_SECTIONGEOMETRYEDITOR_H
#define OPENSWMMVIS_UI_SECTIONVIEW_SECTIONGEOMETRYEDITOR_H

#include <QPointer>
#include <QWidget>

class QAbstractItemModel;
class QAction;
class QPushButton;
class QTableView;
class QTabWidget;
class QUndoStack;

namespace openswmmvis::sectiongeometry
{
class SectionGeometryProvider;
class SectionSource;
} // namespace openswmmvis::sectiongeometry

namespace openswmmvis::ui
{
class SectionPropertiesChartView;
class SectionVertexTableModel;
} // namespace openswmmvis::ui

namespace openswmmvis::sectionview
{

class ParametricSection;
class SectionDepthScrubber;
class SectionPoints;
class SectionGeometryCanvas;
class SectionStatusStrip;

class SectionGeometryEditor : public QWidget
{
    Q_OBJECT

public:
    explicit SectionGeometryEditor(QWidget *parent = nullptr);
    ~SectionGeometryEditor() override;

    /** @brief Show and edit \p provider (borrowed; null shows nothing). The view is fitted to it. */
    void setProvider(sectiongeometry::SectionGeometryProvider *provider);
    sectiongeometry::SectionGeometryProvider *provider() const;
    /** @brief Show \p section (borrowed; null shows nothing) in place of a provider, without the
     *  Vertices tab; the Properties tab comes to the front. */
    void setParametricSection(ParametricSection *section);
    /** @brief Show and edit \p points (borrowed; null shows nothing) with \p table (borrowed; row
     *  i is vertex i) in the Vertices tab's place, titled \p title. The host gives \p table its
     *  undo stack and units. A null \p table hides the tab (a street has no points; the
     *  Properties tab comes to the front). The view is fitted to the points. */
    void setPoints(SectionPoints *points, QAbstractItemModel *table, const QString &title);
    /** @return The section shown: the provider, the parametric section, the points, or null. */
    sectiongeometry::SectionSource *source() const;
    /** @brief Edits become commands on \p stack (borrowed; null edits the provider directly), and
     *  Undo / Redo act on it. */
    void setUndoStack(QUndoStack *stack);
    /** @brief Length unit for every label, e.g. "m"; empty for none. */
    void setUnitsSuffix(const QString &suffix);
    /** @brief Hand a vertex value still being typed in the table to the provider. */
    void commitOpenEditor();
    /**
     * @brief Replace the boundary with the one in the file \p path, as one Undo step.
     *
     * A name ending in .dxf is read as DXF (the user picks one of several polylines); a GIS file
     * (GeoPackage, shapefile, GeoJSON, KML, GML, FlatGeobuf, SpatiaLite) opens a dialog to pick a
     * line or polygon feature, fitted to the engine's piece budget, and a line opens the channel
     * in the same step (see sectionboundarygis.h); any other file is read as CSV (see
     * sectionboundaryio.h). The drawing is fitted to the new boundary.
     * @param[in] path The file.
     * @param[out] error Receives the reason when nothing is imported; empty when the user canceled.
     * @return True when the boundary was replaced; otherwise it is unchanged.
     */
    bool importBoundary(const QString &path, QString *error);
    /**
     * @brief Write the outline shown to the file \p path: DXF for a name ending in .dxf, CSV
     *  otherwise.
     *
     * A boundary is written as its vertices. Any other section is written as drawn, in project
     * length units, each corner once: a standard shape's engine outline, a transect's stations
     * times its station multiplier, a shape curve at the conduit's full depth, a street's
     * cross-section.
     * @param[in] path The file, replaced when it exists.
     * @param[out] error Receives the reason when nothing is written.
     * @return True when the file was written.
     */
    bool exportBoundary(const QString &path, QString *error);
    /** @return The properties chart (owned by the editor). */
    ui::SectionPropertiesChartView *propertiesChart() const noexcept { return m_chart; }
    /** @return The drawing (owned by the editor). */
    SectionGeometryCanvas *canvas() const noexcept { return m_canvas; }

private:
    /** @brief The Vertices tab shows \p model under \p title; the drawing shares its selection. */
    void showTable_(QAbstractItemModel *model, const QString &title);
    /** @brief Import for a boundary only, Export for any section; neither without one. */
    void updateFileButtons_();
    /** @brief Ask for a file and import it; a failure is shown in a message box. */
    void importFromFile_();
    /** @brief Ask for a file name and export to it; a failure is shown in a message box. */
    void exportToFile_();
    /** @brief importBoundary() for a GIS file: pick a feature, then one Undo step. */
    bool importGisBoundary_(const QString &path, QString *error);

    QPointer<sectiongeometry::SectionGeometryProvider> m_provider;
    QPointer<ParametricSection> m_parametric;
    QPointer<SectionPoints> m_points; ///< shown by setPoints()
    SectionGeometryCanvas *m_canvas = nullptr;
    SectionDepthScrubber *m_scrubber = nullptr;
    ui::SectionVertexTableModel *m_table = nullptr;
    QTableView *m_tableView = nullptr;
    QWidget *m_verticesPage = nullptr;     ///< the Vertices tab: m_tableView
    QWidget *m_fileButtons = nullptr;      ///< Import and Export, in the tab bar's corner
    QPushButton *m_importButton = nullptr; ///< shown for a boundary only
    QPointer<QUndoStack> m_undoStack;
    QString m_unitsSuffix; ///< the project's length unit, as setUnitsSuffix() gave it
    ui::SectionPropertiesChartView *m_chart = nullptr;
    QTabWidget *m_tabs = nullptr;
    SectionStatusStrip *m_strip = nullptr;
    QAction *m_undo = nullptr;
    QAction *m_redo = nullptr;
};

} // namespace openswmmvis::sectionview

#endif // OPENSWMMVIS_UI_SECTIONVIEW_SECTIONGEOMETRYEDITOR_H
