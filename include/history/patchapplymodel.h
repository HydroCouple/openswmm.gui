/**
 * @file      patchapplymodel.h
 * @brief     A patch checked against the working copy (screen 04, G10): one row per object, the
 *            conflict mode and the answers to its conflicts.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The rows come from the engine's check (swmm_scn_patch_check, forward): each patch block is one
 * object, and its changes are clean, already in the model, conflicting or skipped. Strict,
 * Interactive and Force show the strict check; Three-way shows the three-way check (against the
 * patch's from revision), when the project's history allows one. The model keeps the mode and
 * an answer per conflict, and derives what the dialog shows from them: each object's status, the
 * counts, whether Apply is allowed and the footer's note. Answering a conflict switches the mode
 * to Interactive (brief, screen 04), except in Three-way, which takes answers too.
 *
 * Matching (screen 18, G18): each row says how its object was found in the target (by ID, the
 * ID map or location, or not at all), an ambiguous match is the engine's one conflict for its
 * object and lists its candidates, and an object found by ID or the map farther than the
 * tolerance from where the patch has it is a far match. A new check of the same patch (another
 * ID map, a pick, answers that let a series go on) keeps the mode and the answers whose change
 * is still in conflict.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef PATCHAPPLYMODEL_H
#define PATCHAPPLYMODEL_H

#include "history/changesetmodel.h"
#include "history/patchdigest.h"
#include "history/scenariohistory.h"

#include <QAbstractListModel>
#include <QHash>
#include <QPointF>
#include <QPolygonF>

#include <optional>

namespace openswmmvis::history
{

class PatchApplyModel : public QAbstractListModel
{
    Q_OBJECT

public:
    /// The engine's apply modes (SWMM_SCN_APPLY_*).
    enum class Mode { Strict = 0, Interactive = 1, ThreeWay = 2, Force = 3 };
    /// An object's outcome.
    enum class Status {
        Clean,    ///< Its changes apply as they are.
        Already,  ///< The target holds every change already; it is skipped.
        Skipped,  ///< The engine leaves it out (geometry in another CRS, ...).
        Conflict, ///< A value the patch expects is not the target's, and it has no answer.
        Resolved, ///< Its conflicts are answered, or Force takes the patch's values.
    };
    enum Role {
        ObjectKindRole = Qt::UserRole + 1,
        ObjectIdRole,
        SummaryRole,
        StatusRole,     ///< int (Status)
        StatusTextRole, ///< "Clean", "Skip", "Conflict", "Resolved"
        ConflictRole,   ///< bool: a change of the object conflicts (shown as a card, not a row)
        MatchedRole,    ///< "MH-1047 · 0.4 ft · by location"; empty when there is nothing to say
        MatchToneRole,  ///< int (MatchTone)
    };
    /// How the Matched text reads.
    enum class MatchTone {
        None,      ///< Nothing to say.
        Plain,     ///< Found by ID, the ID map or location; or new.
        Far,       ///< Found by ID or the map, farther than the tolerance from the patch's place.
        Ambiguous, ///< More than one candidate: the engine picks none.
    };
    /// A line the preview draws from where the patch has a node to a node of the target.
    struct MatchLine {
        enum Kind { Location, Candidate, Far };
        QPointF to;
        Kind kind = Location;
    };

    /// One object of the patch.
    struct Block {
        int block = -1;
        QString objectKind;
        QString objectId;     ///< In the target.
        QString change;       ///< add, remove, modify, rename, move or replace.
        QVector<int> changes; ///< Indices into the report's changes.
        QString summary;      ///< "Diameter 2.5 to 3.0 ft; roughness 0.013 to 0.012"
        QPolygonF now;        ///< After the patch; empty for a removed object.
        QPolygonF old;        ///< A removed object's shape; where a moved object was.
        bool area = false;    ///< A subcatchment's outline.
        QString matched;      ///< MatchedRole.
        MatchTone tone = MatchTone::None;
        bool hasAt = false; ///< A node's place in the patch ("# at", or its geometry) is known.
        QPointF at;         ///< Where the patch has the node.
        QVector<MatchLine> lines; ///< From @c at: its match, its candidates or its far match.
    };

    explicit PatchApplyModel(QObject *parent = nullptr);

    /// The patch @p info, its strict check @p report against @p targetName ("Alt B"; empty for
    /// the working copy on no scenario), and the patch file's @p patchText (rows and geometry of
    /// added objects). @p describer answers for the target's objects. Resets the mode to
    /// Interactive when there are conflicts and Strict otherwise, and drops every answer.
    void setPatch(const PatchInfo &info, const PatchReport &report, const QString &patchText,
                  const QString &targetName, const ObjectDescriber &describer, int flowUnits,
                  const QString &mapUnits);
    /// The patch checked three-way against the same target: Three-way shows @p report.
    void setThreeWay(const PatchReport &report);
    /// The same patch checked again: @p strict, and @p threeWay when not null. Keeps the mode
    /// (Three-way falls back to Interactive without a three-way check) and the answers whose
    /// change (kind, ID, table, column, key) is still in conflict.
    void recheck(const PatchReport &strict, const PatchReport *threeWay = nullptr);
    /// The distance, in map units, within which the check matched by location; 0 when it did
    /// not. The Matched text and far matches read it; set it before setPatch or recheck.
    void setTolerance(double tolerance) { mTolerance = tolerance; }
    double tolerance() const { return mTolerance; }
    /// Three-way cannot be used here: @p reason says why; empty when the project's history does
    /// not hold the patch's from revision.
    void setThreeWayRefused(const QString &reason = {});
    bool canThreeWay() const { return mHasThreeWay; }
    /// Why Three-way cannot be used; empty when it can, when the history lacks the patch's from
    /// revision, or before setThreeWay or setThreeWayRefused.
    QString threeWayRefusal() const { return mThreeWayRefusal; }

    const PatchInfo &info() const { return mInfo; }
    /// The check the current mode shows: the three-way one in Three-way, else the strict one.
    const PatchReport &report() const { return mReport; }
    const QVector<Block> &blocks() const { return mBlocks; }
    QString targetName() const { return mTarget; }
    /// The target's map units ("ft", "m"); empty for none.
    QString mapUnits() const { return mMapUnits; }

    Mode mode() const { return mMode; }
    /// Choosing Three-way, or leaving it, shows the other check's rows and drops every answer.
    /// Three-way is refused until setThreeWay.
    void setMode(Mode mode);
    /// Answer conflict @p change (SWMM_SCN_KEEP_TARGET, _TAKE_PATCH or _USE_VALUE with
    /// @p value in display units); switches the mode to Interactive, except in Three-way.
    void setResolution(int change, int choice, const QString &value = {});
    std::optional<PatchResolution> resolution(int change) const;
    /// The answers as the engine takes them (values in stored units); empty outside Interactive
    /// and Three-way.
    QVector<PatchResolution> resolutions() const;

    /// The conflicting changes, in report order.
    QVector<int> conflicts() const;
    /// The conflict is decided in the current mode (Force, or an answer in Interactive).
    bool isResolved(int change) const;
    /// The conflict can take the patch's value: the model holds something to replace.
    bool canTake(int change) const;
    /// The conflict can take a value a person types: a single value, not a geometry or row.
    bool canValue(int change) const;
    Status status(int row) const;
    /// Objects with @p status; Conflict counts the unresolved ones and Resolved the others.
    int count(Status status) const;
    /// Objects the apply would change, and objects it would leave as they are.
    int toApply() const;
    int toSkip() const;
    bool canApply() const;
    /// The footer's note ("Resolve 1 conflict to continue."); warns() when it says nothing
    /// would be written.
    QString footnote() const;
    bool warns() const;

    /// A change's field ("Invert elevation"), its values in display units and their units.
    QString fieldOf(int change) const;
    QString expectedText(int change) const;
    QString targetText(int change) const;
    QString patchText(int change) const;
    QString unitsOf(int change) const;
    /// An ambiguous match's candidates, nearest first; empty for any other change.
    QVector<MatchCandidate> candidates(int change) const;
    /// Rows whose object was found by ID or the ID map farther than the tolerance from where the
    /// patch has it.
    QVector<int> farRows() const;
    /// "J7 matched by its ID, 312 ft from where the patch has it. ..." for a far row.
    QString farText(int row) const;
    /// "0.4 ft", "312 ft": a distance in map units.
    QString distanceText(double distance) const;
    /// Some row says how its object was matched: the dialog shows the Matched text.
    bool showsMatches() const;

    /// The row of an object; -1 when the patch does not name it.
    int rowOf(const QString &kind, const QString &id) const;
    int rowOfChange(int change) const;

    /// The check as Markdown, for Save report…
    QString toMarkdown() const;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;

signals:
    /// The mode or an answer changed: statuses, counts and the note follow.
    void answersChanged();

private:
    /// One row per object of mReport.
    void rebuildBlocks();
    /// Answers are given in Interactive and Three-way.
    bool takesAnswers() const { return mMode == Mode::Interactive || mMode == Mode::ThreeWay; }
    Change asChange(const PatchChange &c, const QString &oldValue, const QString &newValue) const;
    QString summaryOf(const Block &b) const;
    /// The block's Matched text, tone, place and lines.
    void matchOf(Block &b) const;
    /// "kind\nid\ntable\ncolumn\nkey": a change across checks of the same patch.
    static QString identityOf(const PatchChange &c);
    QString statusText(Status status) const;
    void notifyStatuses();

    PatchInfo mInfo;
    PatchReport mReport; ///< The check shown: mStrict or mThreeWay.
    PatchReport mStrict;
    PatchReport mThreeWay;
    bool mHasThreeWay = false;
    QString mThreeWayRefusal;
    PatchDigest mDigest;
    QString mTarget;
    ObjectDescriber mDescriber;
    ChangeSetModel *mFormat = nullptr; ///< Field labels and display values.
    QString mMapUnits;
    QVector<Block> mBlocks;
    Mode mMode = Mode::Strict;
    QHash<int, PatchResolution> mAnswers;
    double mTolerance = 0.0;
};

} // namespace openswmmvis::history

#endif // PATCHAPPLYMODEL_H
