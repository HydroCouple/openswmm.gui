/**
 * @file      sectiongisimportdialog.h
 * @brief     Issue #19 — pick a line or polygon feature of a GIS file as a section's boundary.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The section geometry editor's Import… opens this for a GIS file. The user picks a layer and a
 * feature (named by a chosen attribute) and how its points become offset and elevation; the
 * preview draws the boundary the engine would compile, fitted to its piece budget, and says when
 * the fit removed vertices. Coordinates are kept as the file stores them; the layer's unit is
 * shown beside the project's.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_UI_SECTIONVIEW_SECTIONGISIMPORTDIALOG_H
#define OPENSWMMVIS_UI_SECTIONVIEW_SECTIONGISIMPORTDIALOG_H

#include "sectiongeometry/sectionboundarygis.h"

#include <QDialog>

#include <memory>

class QComboBox;
class QLabel;
class QPushButton;
class QStandardItemModel;
class QTableView;

namespace openswmmvis::sectionview
{

class SectionGeometryCanvas;

class SectionGisImportDialog : public QDialog
{
    Q_OBJECT

public:
    /**
     * @param layers The file's layers, from sectiongeometry::readBoundaryLayers(); not empty.
     * @param fileName The file's name, for the title.
     * @param currentOpen The section's open flag now: a polygon keeps it, a line opens it.
     * @param unitSystem The section's unit system (0 US, 1 SI), for the preview.
     * @param projectUnit The project's length unit as the editor labels it, e.g. "m".
     */
    SectionGisImportDialog(QVector<sectiongeometry::GisSectionLayer> layers,
                           const QString &fileName, bool currentOpen, int unitSystem,
                           const QString &projectUnit, QWidget *parent = nullptr);
    ~SectionGisImportDialog() override;

    /** @return The boundary Import gives, fitted to the engine; empty when none compiles. */
    QVector<sectiongeometry::SectionVertex> vertices() const;
    /** @return The section's open flag after the import. */
    bool openChannel() const noexcept;
    /** @return What the preview says: the piece count, the simplification or the refusal. */
    QString message() const;

private:
    void showLayer_();
    void showFeature_();
    void relabel_();
    void refreshPreview_();
    const sectiongeometry::GisSectionLayer *layer_() const;
    const sectiongeometry::GisSectionFeature *feature_() const;

    QVector<sectiongeometry::GisSectionLayer> m_layers;
    bool m_currentOpen;
    QString m_projectUnit;
    QVector<sectiongeometry::SectionVertex> m_vertices; ///< Import's result; empty: disabled.
    bool m_open = false;

    QComboBox *m_layerCombo = nullptr; ///< sectionGisLayer
    QComboBox *m_labelCombo = nullptr; ///< sectionGisLabelField
    QStandardItemModel *m_features = nullptr;
    QTableView *m_featureView = nullptr;       ///< sectionGisFeatures
    QComboBox *m_axesCombo = nullptr;          ///< sectionGisAxes
    QLabel *m_units = nullptr;                 ///< sectionGisUnits
    QLabel *m_message = nullptr;               ///< sectionGisMessage
    QPushButton *m_importButton = nullptr;     ///< sectionGisImportButton
    SectionGeometryCanvas *m_canvas = nullptr; ///< sectionGisPreview
    /// The section the preview draws; never saved.
    std::unique_ptr<sectiongeometry::SectionGeometryProvider> m_preview;
};

} // namespace openswmmvis::sectionview

#endif // OPENSWMMVIS_UI_SECTIONVIEW_SECTIONGISIMPORTDIALOG_H
