/**
 * @file      changesetmodel.h
 * @brief     The current compare as a table: one row per change, filtered by change kind.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * One model serves the change overlay on the map, the Changes table and the Change details
 * panel: hiding a kind hides it in all three, and the selected object is the same in all three.
 * Values arrive as the engine stores them (internal units: ft, ft², cfs; cross-section sizes in
 * display units) and are shown in the model's display units.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef CHANGESETMODEL_H
#define CHANGESETMODEL_H

#include "history/patchdigest.h"
#include "history/scenariohistory.h"

#include <QAbstractTableModel>
#include <QPointF>
#include <QPolygonF>

#include <functional>
#include <optional>

namespace openswmmvis::history
{

/// The four kinds the overlay and the chips show. A rename shows as modified.
enum class ChangeKind { Added = 0, Removed, Modified, Moved };
constexpr int kChangeKindCount = 4;

ChangeKind changeKindOf(const Change &c);
QString changeKindName(ChangeKind kind); ///< "Added", "Removed", "Modified", "Moved"
/// @p s as a CSV field, quoted when it needs to be.
QString csvField(const QString &s);

/// What the model can ask the open model about an object; every member may be left empty.
struct ObjectDescriber {
    /// "Conduit", "Junction", ... for an object of the working copy.
    std::function<QString(const QString &kind, const QString &id)> typeName;
    /// "J9 to J4, 1.5 ft circular" for an object of the working copy.
    std::function<QString(const QString &kind, const QString &id)> summary;
    /// "J9 to J3" for a removed object, from what the working copy still holds.
    std::function<QString(const Change &removed)> removedSummary;
    /// The object's position in the working copy (a node's point).
    std::function<std::optional<QPointF>(const QString &kind, const QString &id)> position;
    /// The cross-section shape of a link ("CIRCULAR", ...).
    std::function<QString(const QString &linkId)> linkShape;
    /// The object's shape in the working copy, in model coordinates: a node's point, a link's
    /// line from its inlet to its outlet, a subcatchment's outline. Empty when it has none.
    std::function<QPolygonF(const QString &kind, const QString &id)> geometry;
    /// The objects connected to one in the working copy, each (kind, ID): its nodes (a link's two
    /// ends, a node itself, a subcatchment's outlet), every link with an end at one of them and
    /// every subcatchment whose outlet is one of them; the object itself is left out.
    std::function<QVector<QPair<QString, QString>>(const QString &kind, const QString &id)>
        connected;
};

/// One changed object, as the commit dialog lists it.
struct ObjectChange {
    ChangeKind kind = ChangeKind::Modified;
    QString objectKind;
    QString objectId;
    QString summary; ///< "Conduit, J9 to J4", "Diameter, roughness", "26 ft east-northeast"
};

class ChangeSetModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    enum Column {
        ChangeColumn = 0,
        ObjectColumn,
        KindColumn,
        FieldColumn,
        BaseColumn,
        TargetColumn,
        UnitsColumn,
        ColumnCount
    };
    enum Role {
        ChangeKindRole = Qt::UserRole + 1, ///< int (ChangeKind)
        ObjectKindRole,                    ///< node, link, ...
        ObjectIdRole,
        HasExtentRole,
        ExtentRole,   ///< QRectF in model coordinates
        SelectedRole, ///< bool: the row's object is the selected one
    };

    explicit ChangeSetModel(QObject *parent = nullptr);

    /// Replace the compare. @p baseLabel and @p targetLabel head the value columns
    /// ("R5 (base)", "Working copy"); @p patch is the patch text between the same two states,
    /// which describes removed objects and holds the journal's notes.
    void setChanges(const QVector<Change> &changes, const QString &baseLabel,
                    const QString &targetLabel, const QString &patch = {});
    const QVector<Change> &allChanges() const { return mAll; }
    QString baseLabel() const { return mBaseLabel; }
    QString targetLabel() const { return mTargetLabel; }

    void setDescriber(const ObjectDescriber &describer);
    const ObjectDescriber &describer() const { return mDescriber; }
    /// Flow units as the engine numbers them (0 CFS ... 5 MLD); 3 and up are SI.
    void setFlowUnits(int flowUnits);
    /// Units of the map's coordinates ("ft", "m"), for positions.
    void setMapUnits(const QString &units);

    void setKindVisible(ChangeKind kind, bool visible);
    bool isKindVisible(ChangeKind kind) const { return mVisible[int(kind)]; }
    /// Objects with a change of @p kind, whether shown or not (the chips' counts).
    int objectCount(ChangeKind kind) const;
    /// Changes of the kinds shown, in table order.
    const QVector<Change> &visibleChanges() const { return mRows; }
    /// Every change of one object, shown or not.
    QVector<Change> changesOf(const QString &kind, const QString &id) const;
    /// The object's block in the compare's patch; null when the patch does not name it.
    const PatchObject *patchObject(const QString &kind, const QString &id) const
    {
        return mPatch.find(kind, id);
    }
    /// The journal entries that changed the object, oldest first.
    QStringList notesOf(const QString &kind, const QString &id) const;

    void setSelectedObject(const QString &kind, const QString &id);
    QString mapUnits() const { return mMapUnits; }
    /// Where a moved node was, from the change's extent; nullopt when it cannot tell.
    std::optional<QPointF> oldPosition(const Change &c) const;
    QString selectedKind() const { return mSelectedKind; }
    QString selectedId() const { return mSelectedId; }

    /// A field's label and its display units ("Invert elevation", "ft").
    QString fieldLabel(const Change &c) const;
    QString unitsOf(const Change &c) const;
    /// Display value = stored value × this factor (1 for a value without units).
    double displayFactor(const Change &c) const;
    /// The old and new values as the table shows them.
    QString baseText(const Change &c) const;
    QString targetText(const Change &c) const;
    QString kindText(const Change &c) const;
    /// Every changed object once, shown or not, in the order of its first change.
    QVector<ObjectChange> objectChanges() const;

    QString toCsv() const;
    QString toMarkdown() const;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation,
                        int role = Qt::DisplayRole) const override;

signals:
    void filtersChanged();
    void selectedObjectChanged(const QString &kind, const QString &id);

private:
    enum class Quantity { None, Length, LandArea, Area, Flow };
    Quantity quantityOf(const Change &c) const;
    QString displayValue(const Change &c, const QString &stored) const;
    /// "J9 to J3, 1.25 ft circular" for a removed link, from the patch's rows.
    QString removedSummary(const Change &c) const;
    void rebuildRows();

    QVector<Change> mAll;
    QVector<Change> mRows;
    QString mBaseLabel;
    QString mTargetLabel;
    PatchDigest mPatch;
    ObjectDescriber mDescriber;
    int mFlowUnits = 0;
    QString mMapUnits;
    bool mVisible[kChangeKindCount] = {true, true, true, true};
    QString mSelectedKind;
    QString mSelectedId;
};

} // namespace openswmmvis::history

#endif // CHANGESETMODEL_H
