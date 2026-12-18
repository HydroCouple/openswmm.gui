/**
 * @file      section_gis_dialog_driver.h
 * @brief     Issue #19 — answer the GIS boundary import dialog the editor's Import… opens.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_TESTS_SECTION_GIS_DIALOG_DRIVER_H
#define OPENSWMMVIS_TESTS_SECTION_GIS_DIALOG_DRIVER_H

#include "ui/sectionview/sectiongisimportdialog.h"

#include <QApplication>
#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <QTableView>
#include <QTimer>

namespace sectiongisfixture
{

/*! What the dialog showed once the layer and feature were picked. */
struct DialogSeen {
    bool shown = false;
    QStringList layers;   ///< The layer list.
    QStringList features; ///< The feature list's first column.
    int axes = -1;        ///< The coordinates choice (GisSectionAxes).
    bool distanceZEnabled = false;
    QString units;   ///< The units line.
    QString message; ///< The preview's message.
    bool importEnabled = false;
};

/**
 * @brief When the next modal dialog opens, pick \p layer and feature row \p row, record what it
 *        shows into \p seen, then press Import (when \p accept and enabled) or close it.
 *
 * The dialog is always closed, so a failed check cannot leave the test waiting on it.
 */
inline void answerGisImport(const QString &layer, int row, bool accept, DialogSeen *seen)
{
    QTimer::singleShot(0, [=] {
        auto *dialog = qobject_cast<openswmmvis::sectionview::SectionGisImportDialog *>(
            QApplication::activeModalWidget());
        if (!dialog) {
            if (QWidget *other = QApplication::activeModalWidget())
                other->close();
            return;
        }
        seen->shown = true;
        auto *layers = dialog->findChild<QComboBox *>(QStringLiteral("sectionGisLayer"));
        auto *view = dialog->findChild<QTableView *>(QStringLiteral("sectionGisFeatures"));
        auto *axes = dialog->findChild<QComboBox *>(QStringLiteral("sectionGisAxes"));
        auto *units = dialog->findChild<QLabel *>(QStringLiteral("sectionGisUnits"));
        auto *button = dialog->findChild<QPushButton *>(QStringLiteral("sectionGisImportButton"));
        if (!layers || !view || !axes || !units || !button) {
            dialog->reject();
            return;
        }
        for (int i = 0; i < layers->count(); ++i)
            seen->layers << layers->itemText(i);
        layers->setCurrentIndex(layers->findText(layer));
        for (int r = 0; r < view->model()->rowCount(); ++r)
            seen->features << view->model()->index(r, 0).data().toString();
        view->selectRow(row);
        seen->axes = axes->currentData().toInt();
        const int distanceZ =
            axes->findData(int(openswmmvis::sectiongeometry::GisSectionAxes::DistanceZ));
        seen->distanceZEnabled =
            distanceZ >= 0 && axes->model()->index(distanceZ, 0).flags() & Qt::ItemIsEnabled;
        seen->units = units->text();
        seen->message = dialog->message();
        seen->importEnabled = button->isEnabled();
        if (accept && button->isEnabled())
            button->click();
        else
            dialog->reject();
    });
}

} // namespace sectiongisfixture

#endif // OPENSWMMVIS_TESTS_SECTION_GIS_DIALOG_DRIVER_H
