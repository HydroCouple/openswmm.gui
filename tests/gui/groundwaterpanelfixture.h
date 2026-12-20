/**
 * @file      groundwaterpanelfixture.h
 * @brief     A 12-cell mesh with aquifer rows of every scope, open in a Groundwater dock.
 *
 * Files land under SWMMVIS_GROUNDWATER_PANEL_OUTPUT/<test>.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef GROUNDWATERPANELFIXTURE_H
#define GROUNDWATERPANELFIXTURE_H

#include "assignment/groundwaterzones.h"
#include "core/unitsystem.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "map/mapundostack.h"
#include "mesh/meshobjectref.h"
#include "render/sublayers/meshfillsublayer.h"
#include "selection/selectionmanager.h"
#include "ui/panels/groundwaterpanel.h"
#include "ui/sectionview/aquifercolumnview.h"
#include "ui/theme/chromestyle.h"
#include "ui/theme/thememanager.h"

#include <openswmm/engine/openswmm_2d.h>
#include <openswmm/engine/openswmm_gw2d.h>
#include <openswmm/engine/openswmm_infil2d.h>
#include <openswmm/engine/openswmm_model.h>

#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QStyleFactory>
#include <QTreeWidget>
#include <QtTest>

using namespace openswmmvis::assignment;
using openswmmvis::sectionview::AquiferColumnView;
using openswmmvis::ui::GroundwaterPanel;

namespace groundwatertest
{
constexpr int kColumns = 4, kRows = 3, kCells = kColumns * kRows;
// Cells 0-3 carry SAND, 4-5 CLAY, the rest no tag.
inline QString tagOf(int cell)
{
    return cell < 4 ? QStringLiteral("SAND") : cell < 6 ? QStringLiteral("CLAY") : QString();
}

inline mesh::MeshResult grid()
{
    mesh::MeshResult m;
    for (int j = 0; j <= kRows; ++j)
        for (int i = 0; i <= kColumns; ++i)
            m.vertices.append({QPointF(i * 10, j * 10), 10});
    const int w = kColumns + 1;
    for (int j = 0; j < kRows; ++j)
        for (int i = 0; i < kColumns; ++i) {
            const int a = j * w + i;
            m.triangles.append({a, a + 1, a + w + 1, a + w});
            m.triangles.last().tag = tagOf(m.triangles.size() - 1);
        }
    return m;
}

struct Fixture {
    SWMMModelLayer model{QString()};
    SWMM2DMeshLayer *mesh = new SWMM2DMeshLayer(grid(), QStringLiteral("groundwater-panel.2dm"));
    MapCanvas canvas;
    SelectionManager selection;
    UnitSystem units;
    GroundwaterPanel panel;
    QString dir;
    QByteArray extra;     ///< more sections for the deck, set before open()
    QByteArray reactions; ///< written beside the deck as quality.rxn, set before open()

    ~Fixture() { panel.setProject(nullptr, nullptr, nullptr, nullptr); }

    /*! A grid of 12 quads; \p rows adds an all-cells row, SAND, CLAY and two CELL rows, one of
     *  each scope written twice so that an earlier row is replaced. */
    bool open(bool rows = true)
    {
        dir = qEnvironmentVariable("SWMMVIS_GROUNDWATER_PANEL_OUTPUT",
                                   QDir::currentPath() + "/tests/output/groundwater_panel") +
              "/" + QString::fromLatin1(QTest::currentTestFunction());
        if (!QDir().mkpath(dir))
            return false;
        QFile source(
            qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QDir::currentPath() + "/tests/gui/data") +
            "/mini_2d.inp");
        if (!source.open(QIODevice::ReadOnly))
            return false;
        QByteArray deck = source.readAll();
        deck.truncate(deck.indexOf("[2D_VERTICES]"));
        const mesh::MeshResult m = grid();
        deck += "[2D_VERTICES]\n";
        for (const auto &v : m.vertices)
            deck += QString("%1 %2 10\n").arg(v.xy.x()).arg(v.xy.y()).toUtf8();
        deck += "\n[2D_QUADS]\n";
        for (const auto &t : m.triangles)
            deck += QString("%1 %2 %3 %4 0.03\n")
                        .arg(t.vertex(0)).arg(t.vertex(1)).arg(t.vertex(2)).arg(t.vertex(3))
                        .toUtf8();
        deck += "\n" + extra;
        if (!reactions.isEmpty()) {
            QFile rxn(dir + "/quality.rxn");
            if (!rxn.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
                rxn.write(reactions) != reactions.size())
                return false;
        }
        const QString path = dir + "/model.inp";
        QFile target(path);
        if (!target.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
            target.write(deck) != deck.size())
            return false;
        target.close();
        model.setModelFilePath(path);
        QList<QString> warnings, errors;
        if (!model.loadModel(warnings, errors))
            return false;
        SWMM_Engine e = model.engine();
        for (int c = 0; c < kCells; ++c)
            if (!tagOf(c).isEmpty() &&
                swmm_2d_set_triangle_tag(e, c, tagOf(c).toUtf8().constData()) != SWMM_OK)
                return false;
        const auto add = [e](int scope, const char *tag, int cell, double ks) {
            return swmm_gw2d_row_add(e, scope, tag, cell, ks, 5, .45, .1, 2) == SWMM_OK;
        };
        if (rows && !(add(0, nullptr, -1, 1) && add(1, "SAND", -1, 99) && add(2, nullptr, 7, 77) &&
                      add(1, "SAND", -1, 50) && add(1, "CLAY", -1, .1) &&
                      add(1, "EMPTY", -1, 3) && add(2, nullptr, 0, 5) && add(2, nullptr, 7, 5)))
            return false;
        mesh->setInfiltrationModel(&model);
        mesh->setActiveMesh(true);
        canvas.addLayer(mesh, false); // no undo step: the stack holds groundwater edits only
        panel.setProject(&model, &canvas, &selection, &units);
        panel.show(); // opening the dock starts the coloring and the outline
        return panel.mesh() == mesh;
    }
    void select(const QVector<int> &cells)
    {
        QSet<SWMMObjectRef> refs;
        for (int c : cells)
            refs.insert(mesh::MeshObjectRef::cell(mesh->sourcePath(), c));
        selection.select(refs, SelectionManager::Replace);
    }
    const AquiferZoneMap &zones() const { return mesh->groundwaterZones(); }
    int zoneNamed(const QString &name) const
    {
        for (int i = 0; i < zones().zones.size(); ++i)
            if (zones().zones[i].name == name)
                return i;
        return -1;
    }
    QVector<AquiferRow> rows() const
    {
        AquiferSnapshot s;
        readAquiferSnapshot(model.engine(), &s, nullptr);
        return s.rows;
    }
    QStringList tags() const
    {
        QStringList t;
        readAquiferCellTags(model.engine(), &t);
        return t;
    }
    QStringList layerTags() const
    {
        QStringList t;
        for (const auto &c : mesh->mesh().triangles)
            t << c.tag;
        return t;
    }
    /*! The conductivity the engine would use for a cell. */
    double engineKs(int cell) const
    {
        QVector<int> owners(kCells), row(kCells), conflicts(kCells);
        int written = 0;
        if (swmm_infil2d_get_ownership_bulk(model.engine(), owners.data(), row.data(),
                                            conflicts.data(), kCells, &written) != SWMM_OK ||
            row[cell] < 0)
            return -1;
        return rows()[row[cell]].ks;
    }
    /*! Pictures of the panel as the app draws it, in both themes: <dir>/<name>_light.png, … */
    bool picture(const QString &name, int height)
    {
        using openswmmvis::ui::ThemeManager;
        static const bool styled = [] {
            qApp->setStyle(new openswmmvis::ui::ChromeStyle(QStyleFactory::create("Fusion")));
            return true;
        }();
        bool saved = styled;
        for (const auto mode : {ThemeManager::Mode::Dark, ThemeManager::Mode::Light}) {
            ThemeManager::instance()->setMode(mode);
            ThemeManager::instance()->apply();
            panel.resize(404, height);
            QCoreApplication::processEvents();
            const QString theme = mode == ThemeManager::Mode::Dark ? "_dark.png" : "_light.png";
            saved = saved && panel.grab().save(dir + "/" + name + theme);
        }
        return saved;
    }
    void undo() { canvas.undoStack()->undo(); panel.refresh(); }
    void redo() { canvas.undoStack()->redo(); panel.refresh(); }
    QString message() const { return panel.findChild<QLabel *>("gwPanelMessage")->text(); }
    QLineEdit *field(const char *key) const
    {
        return panel.findChild<QLineEdit *>("gwPanel_" + QString::fromLatin1(key));
    }
    void type(const char *key, const QString &text)
    {
        QLineEdit *edit = field(key);
        edit->selectAll();
        QTest::keyClicks(edit, text);
        if (text.isEmpty())
            QTest::keyClick(edit, Qt::Key_Delete);
        QTest::keyClick(edit, Qt::Key_Return);
    }
};
} // namespace groundwatertest

#endif
