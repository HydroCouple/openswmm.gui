/**
 * @file      onlineterrainrasterdialog.h
 * @brief     Save Online Terrain as Raster: the choices, what they take, and the download.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_UI_ONLINETERRAINRASTERDIALOG_H
#define OPENSWMMVIS_UI_ONLINETERRAINRASTERDIALOG_H

#include "map/mapextent.h"
#include "map/spatialreferencesystem.h"
#include "scene/geoframe.h"
#include "scene/onlineterrainraster.h"

#include <QDialog>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;

namespace openswmmvis::ui
{

/*!
 * \class OnlineTerrainRasterDialog
 * \brief Chooses the area, the detail and the file, and shows the tiles they take. Nothing is asked
 *        of the service before Save, which counts as a yes to that download only. The job is
 *        scene::OnlineTerrainRaster's.
 */
class OnlineTerrainRasterDialog : public QDialog
{
    Q_OBJECT

public:
    static constexpr double kMarginMeters = 500.0; ///< Around the model, in a metric project.
    static constexpr double kMarginFeet = 1500.0;  ///< Around the model, in feet.

    /*! \brief What the dialog needs of the project. */
    struct Context {
        MapExtent model; ///< The model's extent in map coordinates; null without a network.
        MapExtent view;  ///< What the 2D map shows.
        scene::TerrainSource terrain; ///< The project's active terrain; without a path, none.
        QString wkt;     ///< The map's coordinate system.
        QString folder; ///< Where the file goes, the project's.
    };

    explicit OnlineTerrainRasterDialog(const Context &context, QWidget *parent = nullptr);

    /*! \brief The box drawn on the map, after drawRequested(); a null one keeps the last. */
    void setDrawnArea(const MapExtent &box);

    /*! \brief Cancels a running download. */
    void reject() override;

signals:
    /*! \brief The user wants to draw the area: who opened the dialog hides it, has a box drawn on
     *         the map and opens it again with setDrawnArea(). */
    void drawRequested();
    /*! \brief The raster is written and the dialog closes. */
    void saved(const QString &path);

private:
    void refresh();
    void save();
    void setBusy(bool busy);
    void showStatus(const QString &text, bool isError);
    [[nodiscard]] MapExtent area() const;
    /*! \brief The project's terrain when it is to be filled, else none. */
    [[nodiscard]] scene::TerrainSource filled() const;

    Context m_context;
    SpatialReferenceSystem m_srs;
    scene::GeoFrame m_frame;
    scene::OnlineRasterPlan m_plan;
    scene::OnlineTerrainRaster m_raster;
    QString m_path; ///< Being written.

    QWidget *m_choices = nullptr;
    QComboBox *m_area = nullptr;
    QPushButton *m_draw = nullptr;
    MapExtent m_drawn;
    QComboBox *m_contents = nullptr; ///< Null when the project has no terrain.
    QDoubleSpinBox *m_margin = nullptr;
    QComboBox *m_detail = nullptr;
    QDoubleSpinBox *m_add = nullptr;
    QLineEdit *m_pathEdit = nullptr;
    QLabel *m_size = nullptr;
    QLabel *m_status = nullptr;
    QProgressBar *m_progress = nullptr;
    QPushButton *m_save = nullptr;
};

} // namespace openswmmvis::ui

#endif // OPENSWMMVIS_UI_ONLINETERRAINRASTERDIALOG_H
