/**
 * @file      groundwaterfeaturespage.h
 * @brief     Wells, edge boundaries, node beds and conduit links of the Groundwater dock.
 *
 * Each edit loads the table model the 2D Groundwater window uses, changes one row and commits it,
 * so the rows equal those the tables write and the same checks and reasons apply. The committed
 * model is the undo step.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_UI_PANELS_GROUNDWATERFEATURESPAGE_H
#define OPENSWMMVIS_UI_PANELS_GROUNDWATERFEATURESPAGE_H

#include <QLineF>
#include <QList>
#include <QPair>
#include <QPointF>
#include <QPointer>
#include <QStringList>
#include <QVariant>
#include <QWidget>
#include <functional>
#include <memory>

class MapCanvas;
class OpenSWMMVisMapTool;
class QAbstractTableModel;
class QButtonGroup;
class QCheckBox;
class QLabel;
class QPushButton;
class SelectionManager;
class SWMM2DMeshLayer;
class SWMMModelLayer;
class UnitSystem;

namespace openswmmvis::ui
{
class FeatureDrawing;
class FieldGrid;
class PanelButton;
class PanelRowList;

class GroundwaterFeaturesPage : public QWidget
{
    Q_OBJECT
public:
    enum Kind { Wells, EdgeBoundaries, NodeBeds, ConduitLinks };
    Q_ENUM(Kind)

    explicit GroundwaterFeaturesPage(QWidget *parent = nullptr);
    ~GroundwaterFeaturesPage() override;

    /*! All borrowed; null clears the page. */
    void setContext(SWMMModelLayer *model, MapCanvas *canvas, SWMM2DMeshLayer *mesh,
                    SelectionManager *selection, UnitSystem *units);
    /*! Re-read every kind; a non-empty \p lockReason makes the page read-only. */
    void refresh(const QString &lockReason);
    /*! Update the actions that depend on the map selection. */
    void syncSelection();
    /*! Give the map back when a placing tool of this page has it. */
    void endPlacing();

    [[nodiscard]] Kind kind() const;
    void setKind(Kind kind);
    /*! Show the edge boundaries, on the first one that \p edges (cell, local edge) carry. */
    void focusEdges(const QList<QPair<int, int>> &edges);
    /*! The edges of this mesh selected on the map, as (cell, local edge). */
    [[nodiscard]] QList<QPair<int, int>> selectedEdges() const;
    /*! The table row of the chosen feature (the first one of an edge group), or -1. */
    [[nodiscard]] int currentRow() const;
    void setCurrentRow(int row);

    /*! Where the features of every kind stand on the map, in scene coordinates. */
    struct Mark {
        Kind kind;
        int row;
        QPointF scene;
        QString name;
    };
    [[nodiscard]] const QVector<Mark> &marks() const { return m_marks; }
    /*! The edges that carry a boundary, in scene coordinates. */
    [[nodiscard]] const QVector<QLineF> &boundaryLines() const { return m_lines; }
    /*! What to do on the map while placing; empty otherwise. */
    [[nodiscard]] QString placingHint() const;

    /*! Place a well at a point in project coordinates. */
    bool addWell(const QPointF &point);
    /*! Add a boundary to the eligible ones of \p edges (cell, local edge). */
    bool addBoundaries(const QList<QPair<int, int>> &edges);
    bool addNodeBed(const QString &node);
    bool addConduitLinks(const QStringList &conduits);
    /*! Set one column of the current kind's table. */
    bool setValue(int row, int column, const QVariant &value);
    /*! Set the concentration a well injects, or that enters with water through an edge group.
     *  NaN removes it. */
    bool setConcentration(int row, const QString &species, double value);
    bool removeRow(int row);

signals:
    void message(const QString &text, bool error);
    void tablesRequested();
    /*! The features, the chosen one or the placing state changed. */
    void mapChanged();

private:
    /*! One loaded table with its own way to commit and to go back. */
    struct Draft {
        std::shared_ptr<QAbstractTableModel> model;
        std::function<QString()> commit;
        std::function<QString()> restore;
        QString error;
    };
    /*! One entry of the list: a table row, or the rows of joined edges with equal values. */
    struct Item {
        QVector<int> rows;
        QString name, summary;
    };
    [[nodiscard]] Draft load(Kind kind) const;
    bool edit(Kind kind, const QString &text, int selectRow,
              const std::function<QString(QAbstractTableModel &)> &change);
    [[nodiscard]] QVector<Item> itemsOf(Kind kind, const QAbstractTableModel &model) const;
    [[nodiscard]] QVector<Item> edgeGroups(const QAbstractTableModel &model) const;
    [[nodiscard]] Item itemWith(int row) const;
    void addFromMap();
    void startPlacing();
    void placeAt(const QPointF &scene, double pixel);
    void syncMarks(const Draft (&drafts)[4]);
    void syncList();
    void syncFields();
    void syncActions();
    [[nodiscard]] QStringList selectedConduits() const;
    [[nodiscard]] QPointF toProject(const QPointF &scene) const;
    [[nodiscard]] QString cellText(const QString &name) const;

    QPointer<SWMMModelLayer> m_model;
    QPointer<MapCanvas> m_canvas;
    QPointer<SWMM2DMeshLayer> m_mesh;
    QPointer<SelectionManager> m_selection;
    QPointer<UnitSystem> m_units;
    QPointer<OpenSWMMVisMapTool> m_tool;
    QPointer<OpenSWMMVisMapTool> m_previousTool;
    QString m_lock;
    QStringList m_content; ///< what the fields were built from
    QStringList m_series, m_species;
    Draft m_shown;
    QVector<Item> m_items;
    QVector<Mark> m_marks;
    QVector<QLineF> m_lines;
    bool m_syncing = false;

    QButtonGroup *m_kinds = nullptr;
    QPushButton *m_place = nullptr;
    QPushButton *m_delete = nullptr;
    PanelRowList *m_list = nullptr;
    QWidget *m_detail = nullptr;
    QLabel *m_title = nullptr;
    FeatureDrawing *m_drawing = nullptr;
    FieldGrid *m_fields = nullptr;
    QCheckBox *m_exchange = nullptr;
    QLabel *m_note = nullptr;
    PanelButton *m_more = nullptr;
    QWidget *m_moreBody = nullptr;
    FieldGrid *m_moreFields = nullptr;
};
} // namespace openswmmvis::ui
#endif
