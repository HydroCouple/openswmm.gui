/**
 * @file      imagerysymbologypanel.h
 * @brief     The Symbology of an imagery layer (XYZ, WMTS, WMS): where it is draped in 3D.
 * @details   Stream I2 (owner 2026-12-11): a "3D display" group with the "Drape on" drop-down,
 *            editing the layer's SceneSurface. Its rows: follow the 3D Display's Ground, each
 *            terrain of the document by name, the 2D mesh bed, the flat plane, not shown in 3D; a
 *            row that cannot apply is grayed with the reason in its tooltip, and a chosen terrain
 *            that left the project keeps a grayed row so the choice stays shown. The Layer
 *            Properties dialog's Symbology tab and the Layer Styling dock both mount it; the layer
 *            is the one source, so the two follow each other.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_UI_PANELS_IMAGERYSYMBOLOGYPANEL_H
#define OPENSWMMVIS_UI_PANELS_IMAGERYSYMBOLOGYPANEL_H

#include "layers/openswmmvislayer.h"
#include "scene/terraindisplaymodel.h"

#include <QPointer>
#include <QWidget>

class QComboBox;

namespace openswmmvis::ui
{

class ImagerySymbologyPanel : public QWidget
{
    Q_OBJECT
public:
    /*! \brief Edits \p layer's surface (not owned; the panel empties when it goes away). */
    explicit ImagerySymbologyPanel(OpenSWMMVisLayer *layer, QWidget *parent = nullptr);

    /*! \brief The document's 3D display: its terrains and mesh are the rows on offer. Null: a
     *         document without either. */
    void setTerrainDisplay(scene::TerrainDisplayModel *model);

    /*! \brief The "Drape on" drop-down. */
    [[nodiscard]] QComboBox *surfaceCombo() const { return m_combo; }

private:
    /*! \brief Rebuilds the rows from the model's offer and the layer's choice. */
    void refill();
    /*! \brief The user chose \p row: writes the layer. */
    void chosen(int row);

    QPointer<OpenSWMMVisLayer> m_layer;
    QPointer<scene::TerrainDisplayModel> m_model;
    QComboBox *m_combo = nullptr;
    bool m_filling = false;
};

} // namespace openswmmvis::ui

#endif // OPENSWMMVIS_UI_PANELS_IMAGERYSYMBOLOGYPANEL_H
