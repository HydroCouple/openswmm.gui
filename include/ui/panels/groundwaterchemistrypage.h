/**
 * @file      groundwaterchemistrypage.h
 * @brief     Reactions, starting values, sorption and dispersion of one aquifer zone.
 *
 * Writes the rows the 2D Groundwater window's tables write, for the cells of the zone chosen in
 * the Groundwater dock, and the zone's [REACTION_SUBSURFACE] laws. A value the zone does not set
 * shows the all-cells value it takes as a hint.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_UI_PANELS_GROUNDWATERCHEMISTRYPAGE_H
#define OPENSWMMVIS_UI_PANELS_GROUNDWATERCHEMISTRYPAGE_H

#include "assignment/groundwaterreactionlaws.h"
#include "ui/dialogs/mesh2dsectionrowmodel.h"
#include <QColor>
#include <QPointer>
#include <QStringList>
#include <QHash>
#include <QSet>
#include <QVector>
#include <QWidget>
#include <functional>

class MapCanvas;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QVBoxLayout;
class SWMM2DMeshLayer;
class SWMMModelLayer;

namespace openswmmvis::ui
{
class FieldGrid;
class PanelButton;

class GroundwaterChemistryPage : public QWidget
{
    Q_OBJECT
public:
    using Section = Mesh2DSectionRowModel::Section;
    /*! The cells a zone stands for, as a row scope: 0 all cells, 1 tag, 2 one row per cell. */
    struct Target {
        int scope = -1;
        QString tag, name;
        QVector<int> cells;
        QStringList cellTags; ///< the tag of each of \p cells, whose rows reach it too
        int others = 0;       ///< cells of other zones that carry \p tag, so take its rows
        int layers = 0;       ///< soil layers the zone is solved with, 0 for one store
        bool layered = false; ///< the species are carried layer by layer as well
    };
    struct Zone {
        QString name;
        QColor color;
    };
    explicit GroundwaterChemistryPage(QWidget *parent = nullptr);

    void setContext(SWMMModelLayer *model, MapCanvas *canvas, SWMM2DMeshLayer *mesh);
    /*! The zones to choose from, and the chosen one. */
    void setZones(const QVector<Zone> &zones, int current);
    void setTarget(const Target &target);
    void refresh(const QString &lockReason);

    /*! Part of the soil the laws and starting values are for: a SubsurfaceLaw::Zone, and the
     *  layer from 1 for Layer. */
    void setPart(int zone, int layer = 1);
    void setSpecies(const QString &species);
    [[nodiscard]] QString species() const;

    /*! Set the law of the current species and part; an empty expression removes it. */
    bool setLaw(const QString &form, const QString &expression);
    /*! Set one value of the zone's row in \p section; NaN removes the zone's row, or clears a
     *  value that may be blank. A starting value is for \p zone, or for the current part. */
    bool setValue(Section section, int index, double value, int zone = -1);

signals:
    void message(const QString &text, bool error);
    void reactionSystemRequested();
    void zoneChosen(int index);

private:
    struct Field {
        Section section;
        int index;
        int zone; ///< SubsurfaceLaw::Saturated or Unsaturated for a starting value, else -1
        QString caption;
        QLabel *label = nullptr;
        QLineEdit *edit = nullptr;
    };
    /*! What a field shows: the zone's own value, or the one it takes from other rows. */
    struct Shown {
        bool own = false, varies = false, inherited = false;
        double value = 0;
        QString from; ///< where an inherited value comes from
    };
    /*! The law a species follows in one part of the soil. */
    struct LawInEffect {
        const assignment::SubsurfaceLaw *law = nullptr;
        bool own = false;
        QString from;
    };
    using Row = Mesh2DSectionRowModel::Row;
    void addField(FieldGrid *grid, Section section, int index, int zone, const QString &caption,
                  const QString &tip);
    /*! The zone and layer a starting value of \p zone is written for. */
    [[nodiscard]] QPair<int, int> startPart(int zone) const;
    [[nodiscard]] bool matches(const Row &row, Section section, int zone) const;
    /*! The tag all cells of the zone share; empty when they have none or differ. */
    [[nodiscard]] QString commonTag() const;
    [[nodiscard]] Shown shown(Section section, int index, int zone) const;
    [[nodiscard]] LawInEffect lawOf(const QString &species, int zone, int layer) const;
    [[nodiscard]] QStringList lawSpecies() const;
    bool setLawOf(const QString &species, const QString &form, const QString &expression);
    void addLaw();
    bool finish(const QString &text, std::function<QString()> redo, std::function<QString()> undo);
    void syncAll();
    void syncSoil();
    void syncLaws();
    void syncFields();
    [[nodiscard]] QString blocked() const;

    QPointer<SWMMModelLayer> m_model;
    QPointer<MapCanvas> m_canvas;
    QPointer<SWMM2DMeshLayer> m_mesh;
    Target m_target;
    QString m_lock;
    QList<Row> m_params, m_sorption, m_start;
    QVector<assignment::SubsurfaceLaw> m_laws;
    QString m_lawError;
    QHash<QString, QString> m_units;
    QSet<QString> m_reactionSpecies; ///< declared bulk species; only these can have a law
    QStringList m_lawContent;        ///< what the law rows were built from
    QStringList m_zoneContent;       ///< what the chips were built from
    QString m_draft;                 ///< species whose new law is being typed
    int m_part = assignment::SubsurfaceLaw::Saturated, m_layerNumber = 1;

    QWidget *m_chips = nullptr;
    QLabel *m_note = nullptr;
    QComboBox *m_species = nullptr;
    PanelButton *m_unsaturated = nullptr;
    PanelButton *m_saturated = nullptr;
    QWidget *m_layerRow = nullptr;
    QComboBox *m_layer = nullptr;
    QLabel *m_lawTitle = nullptr;
    QPushButton *m_addLaw = nullptr;
    QWidget *m_lawHost = nullptr;
    QVBoxLayout *m_lawRows = nullptr;
    QLabel *m_noLaws = nullptr;
    QLabel *m_inherited = nullptr;
    QVector<Field> m_fields;
};
} // namespace openswmmvis::ui
#endif
