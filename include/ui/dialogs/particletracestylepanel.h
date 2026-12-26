// GPL-3.0-or-later

/**
 * @file      particletracestylepanel.h
 * @brief     Symbology of a particle trace layer: its rows beside the selected row's tabs.
 *
 * The rows are the trace's sublayers (Particles, Release geometry while it is part of the trace,
 * and Concentration). A row's Symbology tab is contextual, as the 2D mesh rows': Color by picks
 * the attribute; a numeric one opens the graduated class editor, a categorical one the category
 * editor, none a single color. The Size tab sizes markers (and release lines) by a numeric
 * attribute; the Particles row has a 3D tab. The Concentration row has the class editor alone, as
 * a 2D results variable. Every control edits the row's style object, which
 * the map, the 3D view and the legend read (CLAUDE.md §5.1).
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#pragma once
#include <QByteArray>
#include <QPointer>
#include <QString>
#include <QWidget>

class QListWidget;
class QTabWidget;
class QVBoxLayout;

namespace openswmmvis::particles
{
class ParticleTraceLayer;
}

namespace openswmmvis::ui
{

class ParticleTraceStylePanel : public QWidget
{
    Q_OBJECT
public:
    explicit ParticleTraceStylePanel(openswmmvis::particles::ParticleTraceLayer *layer,
                                     QWidget *parent = nullptr);
    /** @brief Select the row of sublayer @p id ("particles", "release", "concentration").
     *  @return False when the trace has no such row. */
    bool focusSublayer(const QString &id);

private:
    void rebuildRows();
    /** Rebuild the selected row's tabs, keeping the shown tab. */
    void rebuildPage();
    /** Rebuild the page once control returns to the event loop (a control may be signaling). */
    void rebuildPageLater();
    void buildParticleTabs(QTabWidget *tabs);
    void buildReleaseTabs(QTabWidget *tabs);
    void buildConcentrationTabs(QTabWidget *tabs);

    QPointer<openswmmvis::particles::ParticleTraceLayer> m_layer;
    QListWidget *m_rows = nullptr;
    QWidget *m_pageHost = nullptr;
    QVBoxLayout *m_pageLayout = nullptr;
    QTabWidget *m_tabs = nullptr;
    QString m_rowId;      ///< the row the page shows
    QByteArray m_pageKey; ///< the color attribute the page was built for
    QString m_lastTab;    ///< object name of the last shown tab
    bool m_rebuildQueued = false;
};

} // namespace openswmmvis::ui
