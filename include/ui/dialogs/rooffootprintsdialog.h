/**
 * @file      rooffootprintsdialog.h
 * @brief     Create one roof subcatchment per building polygon, each delivering its runoff to the
 *            2D mesh cells around the building. One undo step.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_UI_DIALOGS_ROOFFOOTPRINTSDIALOG_H
#define OPENSWMMVIS_UI_DIALOGS_ROOFFOOTPRINTSDIALOG_H

#include <QDialog>
#include <QStringList>

class GISVectorLayer;
class MapCanvas;
class QComboBox;
class QDoubleSpinBox;
class QLineEdit;
class QPushButton;
class SWMMModelLayer;

namespace openswmmvis::ui
{

class RoofFootprintsDialog : public QDialog
{
    Q_OBJECT
public:
    RoofFootprintsDialog(SWMMModelLayer *model, MapCanvas *canvas, QWidget *parent = nullptr);

    /*! Create the roofs. @return Their names, or none with @p error set. */
    QStringList create(QString *error);
    /*! What the last create() left out, or empty. */
    [[nodiscard]] QString note() const { return m_note; }

private:
    [[nodiscard]] GISVectorLayer *source() const;
    void refreshFields();

    SWMMModelLayer *m_model = nullptr;
    MapCanvas *m_canvas = nullptr;
    QString m_note;
    QComboBox *m_layer = nullptr;
    QComboBox *m_nameField = nullptr;
    QLineEdit *m_prefix = nullptr;
    QComboBox *m_gage = nullptr;
    QDoubleSpinBox *m_slope = nullptr;
    QDoubleSpinBox *m_roughness = nullptr;
    QDoubleSpinBox *m_storage = nullptr;
    QPushButton *m_create = nullptr;
};

} // namespace openswmmvis::ui

#endif // OPENSWMMVIS_UI_DIALOGS_ROOFFOOTPRINTSDIALOG_H
