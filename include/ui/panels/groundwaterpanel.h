/**
 * @file      groundwaterpanel.h
 * @brief     The Groundwater dock: aquifer zones edited beside the map.
 *
 * workplans/GROUNDWATER_WORKSPACE_GUI_PLAN_2026-12-19.md. The [2D_AQUIFER] rows are listed as the
 * zones they form on the mesh; the zone chosen here is outlined on the map, and cells selected on
 * the map choose their zone here. Every edit is applied at once, is one undo step on the map's
 * stack, and reaches the other views through SWMMModelLayer::markEdited().
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_UI_PANELS_GROUNDWATERPANEL_H
#define OPENSWMMVIS_UI_PANELS_GROUNDWATERPANEL_H

#include "assignment/groundwaterzones.h"
#include <QColor>
#include <QDockWidget>
#include <QHash>
#include <QPointer>
#include <functional>
#include <memory>

class IMapSurface;
class MapCanvas;
class QButtonGroup;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QRadioButton;
class SelectionManager;
class SWMM2DMeshLayer;
class SWMMModelLayer;
class UnitSystem;

namespace openswmmvis::sectionview
{
class AquiferColumnView;
}

namespace openswmmvis::ui
{
class FieldGrid;
class GroundwaterChemistryPage;
class GroundwaterFeaturesPage;
class PanelCard;
class PanelRowList;

class GroundwaterPanel : public QDockWidget
{
    Q_OBJECT
public:
    enum class Part { Zones, Features, Chemistry };
    explicit GroundwaterPanel(QWidget *parent = nullptr);
    ~GroundwaterPanel() override;

    /*! Follow one project; all borrowed, and null model or canvas shows the empty panel. */
    void setProject(SWMMModelLayer *model, MapCanvas *canvas, SelectionManager *selection,
                    UnitSystem *units);
    [[nodiscard]] Part part() const { return m_part; }
    void showPart(Part part);
    [[nodiscard]] GroundwaterFeaturesPage *features() const { return m_features; }
    [[nodiscard]] GroundwaterChemistryPage *chemistry() const { return m_chemistry; }
    /*! The active mesh of the project, or null. */
    [[nodiscard]] SWMM2DMeshLayer *mesh() const { return m_mesh; }
    /*! Index into mesh()->groundwaterZones().zones, or -1. */
    [[nodiscard]] int currentZone() const { return m_zone; }
    void setCurrentZone(int zone);
    /*! Cells of mesh() selected on the map, in cell order. */
    [[nodiscard]] QVector<int> selectedCells() const;
    /*! The cells selected on the map or, without any, those of the current zone. */
    [[nodiscard]] QList<int> workingCells() const;
    /*! The line shown at the bottom of the map while the panel is open. */
    [[nodiscard]] QString mapHint() const;
    /*! The color the current zone list and the map give a zone. */
    [[nodiscard]] QColor zoneColor(int zone) const;
    /*! Set one value of the current zone; NaN returns HG0, SOIL_CHAR, CLOSURE or M_LAYERS to the
     *  model default. False when refused; the reason is shown. */
    bool setZoneValue(const QString &key, double value);
    /*! Give the selected cells a record of their own, starting from the values they use now. An
     *  empty \p tag writes one row per cell. Without a selection or any row it makes the
     *  all-cells row. */
    bool createZone(const QString &tag);
    bool addSelectedCells();
    bool deleteZone();

public slots:
    /*! Re-read the rows, the zones and the map coloring. */
    void refresh();

signals:
    void tablesRequested();
    void reactionSystemRequested();
    /*! The panel was opened (true) or closed: the map should pick mesh cells, or stop. */
    void cellToolRequested(bool on);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    class MapMarks;
    struct Field {
        QString key;
        QString unitKind;
        QLabel *label = nullptr;
        QLineEdit *edit = nullptr;
    };
    /*! What identifies a zone across an edit, whose index may move. */
    struct ZoneId {
        int scope = -1;
        QString name;
        int cell = -1;
    };
    void buildUi();
    void buildNewZoneCard();
    void styleStrips();
    void addField(FieldGrid *grid, const QString &key, const QString &label,
                  const QString &unitKind, const QString &tip);
    void attachMesh();
    void scheduleRefresh();
    void syncOpen();
    void syncColorRow();
    void syncOutline();
    void syncMap();
    [[nodiscard]] IMapSurface *mapView() const;
    void syncSelection();
    void syncZoneList();
    void syncZoneFields();
    void syncActions();
    void syncPart();
    void syncFeatures();
    void openNewZone();
    void closeNewZone();
    void createFromCard();
    /*! Let go of the cells an edit used, so that the map shows their new zone. */
    void releaseCells();
    [[nodiscard]] int layersOf(const assignment::AquiferZone &zone) const;
    [[nodiscard]] int markAt(const QPointF &pixel) const;
    bool commit(assignment::AquiferRowsEdit edit, const ZoneId &then);
    [[nodiscard]] ZoneId idOf(int zone) const;
    [[nodiscard]] QString lockReason() const;
    [[nodiscard]] QString unitText(const QString &kind) const;
    /*! An error goes in the strip under the switch, a result in the line on the map. */
    void showMessage(const QString &text, bool error);

    QPointer<SWMMModelLayer> m_model;
    QPointer<MapCanvas> m_canvas;
    QPointer<SelectionManager> m_selection;
    QPointer<UnitSystem> m_units;
    QPointer<SWMM2DMeshLayer> m_mesh;
    std::unique_ptr<MapMarks> m_marks;
    QString m_note; ///< what the last action did, until the next one
    QHash<int, QColor> m_assigned; ///< zone colors this panel gave, unlike the user's own
    int m_zone = -1;
    Part m_part = Part::Zones;
    bool m_open = false;
    bool m_refreshQueued = false;
    bool m_syncing = false;
    bool m_eatRelease = false;

    QLabel *m_banner = nullptr;
    QWidget *m_body = nullptr;
    QButtonGroup *m_parts = nullptr;
    GroundwaterFeaturesPage *m_features = nullptr;
    GroundwaterChemistryPage *m_chemistry = nullptr;
    QWidget *m_zonesPart = nullptr;
    QComboBox *m_colorBy = nullptr;
    PanelRowList *m_zones = nullptr;
    QLabel *m_empty = nullptr;
    QWidget *m_zoneButtons = nullptr;
    QPushButton *m_newZone = nullptr;
    QPushButton *m_addCells = nullptr;
    PanelCard *m_newZoneCard = nullptr;
    QLabel *m_newZoneCaption = nullptr;
    QLineEdit *m_newZoneName = nullptr;
    QRadioButton *m_byCell = nullptr;
    QRadioButton *m_byTag = nullptr;
    QLabel *m_tagNote = nullptr;
    QWidget *m_zoneBody = nullptr;
    QLabel *m_zoneSwatch = nullptr;
    QLabel *m_zoneTitle = nullptr;
    QPushButton *m_deleteZone = nullptr;
    sectionview::AquiferColumnView *m_column = nullptr;
    QVector<Field> m_fields;
    FieldGrid *m_soilGrid = nullptr;
    QComboBox *m_soil = nullptr;
    QComboBox *m_closure = nullptr;
    QLabel *m_message = nullptr;
};
} // namespace openswmmvis::ui
#endif
