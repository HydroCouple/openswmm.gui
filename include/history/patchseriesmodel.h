/**
 * @file      patchseriesmodel.h
 * @brief     Patches applied in order (screen 18, G17/G18): one row per patch for the dialog's
 *            strip, the series-wide mode and answers, and how renamed objects are matched.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Each patch has its own PatchApplyModel, checked on the result of the patches before it (engine
 * E18). A check stops at the first patch with a conflict that has no answer: the patches after
 * it are not checked until it is answered, and checkWanted() asks for that check. Answers are
 * numbered across the series in the order the patches apply, as the engine takes them. Strict
 * is all or nothing (Q4). A single patch is a series of one.
 *
 * Matching (G18, M-2 and M-4): the owner's ID map file, matching by location on or off and its
 * tolerance, and the candidates picked for ambiguous matches. A pick is an ID map entry the
 * engine reads on the next check: idMapText() is the owner's map with the picks after it, and
 * matchesText() every match made, as "Save matches as an ID map…" writes it. Changing any of
 * them emits matchingChanged(): the patches are checked again.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef PATCHSERIESMODEL_H
#define PATCHSERIESMODEL_H

#include "history/patchapplymodel.h"

#include <QAbstractListModel>
#include <QMap>
#include <QPointer>

namespace openswmmvis::history
{

class PatchSeriesModel : public QAbstractListModel
{
    Q_OBJECT

public:
    using Mode = PatchApplyModel::Mode;
    /// A patch's outcome on the strip.
    enum class Tone { Clean, Warning, Conflict, NotChecked };
    enum Role {
        NumberRole = Qt::UserRole + 1, ///< int, from 1
        TitleRole,                     ///< The patch's title.
        OutcomeRole,                   ///< "Clean · OF-1 by ID map", "1 ambiguous match"
        ToneRole,                      ///< int (Tone)
        CurrentRole,                   ///< bool
    };
    /// How objects the patch names are found in the target (M-4: remembered per project).
    struct Matching {
        QString idMapPath;       ///< The owner's ID map; empty for none.
        bool byLocation = false; ///< Off by default, as the engine is.
        double tolerance = 2.0;  ///< In the target's map units.
        bool operator==(const Matching &o) const
        {
            return idMapPath == o.idMapPath && byLocation == o.byLocation &&
                   tolerance == o.tolerance;
        }
    };

    explicit PatchSeriesModel(QObject *parent = nullptr);

    /// The patches in order, @p models checked as far as the series went (an empty report for a
    /// patch not checked), with their files. The models become this model's children. The mode
    /// starts at Interactive when a patch has a conflict and at Strict otherwise.
    void setPatches(const QVector<PatchApplyModel *> &models, const QStringList &paths);
    /// The patches checked again: @p report outside Three-way, and @p threeWay for it; null when
    /// three-way cannot be used, for the reason @p refusal (PatchApplyModel::setThreeWayRefused).
    /// Each patch keeps the answers still asked for.
    void setCheck(const SeriesReport &report, const SeriesReport *threeWay = nullptr,
                  const QString &refusal = {});
    /// The check asked for did not run: @p error is the note, and nothing can be applied until
    /// another check.
    void setCheckFailed(const QString &error);
    /// A check was asked for and has not come: what is shown is not what would be applied.
    bool isChecking() const { return mChecking; }

    int patchCount() const { return int(mPatches.size()); }
    bool isSeries() const { return mPatches.size() > 1; }
    PatchApplyModel *patch(int index) const;
    QString path(int index) const;
    QStringList paths() const;
    /// The patch was checked: its rows are known.
    bool isChecked(int index) const;
    /// "Not checked until patch 1's conflicts are answered." for a patch not checked; empty
    /// otherwise.
    QString notChecked(int index) const;
    QString outcome(int index) const;
    Tone tone(int index) const;

    /// The patch the dialog shows.
    int current() const { return mCurrent; }
    void setCurrent(int index);
    PatchApplyModel *currentPatch() const { return patch(mCurrent); }

    Mode mode() const { return mMode; }
    /// Every patch takes @p mode. A series asks for a check: where it stops depends on the mode.
    void setMode(Mode mode);
    /// The answers of every checked patch, numbered across the series.
    QVector<PatchResolution> resolutions() const;
    /// Every patch is checked and can be applied; in Strict, none conflicts.
    bool canApply() const;
    /// The footer's note: the current patch's, or what holds the series.
    QString footnote() const;
    bool warns() const;

    Matching matching() const { return mMatching; }
    void setMatching(const Matching &matching);
    /// The tolerance the engine is given: 0 when matching by location is off.
    double tolerance() const { return mMatching.byLocation ? mMatching.tolerance : 0.0; }
    /// Pick @p target for @p kind / @p source (an ambiguous match's candidate); an empty
    /// @p target takes the pick back.
    void pick(const QString &kind, const QString &source, const QString &target);
    QString picked(const QString &kind, const QString &source) const;
    bool hasPicks() const { return !mPicks.isEmpty(); }
    /// The ID map the engine reads: the owner's file (kind-less lines as ",source,target") and
    /// the picks; empty when there is neither. @p error says why the owner's file was not read.
    QString idMapText(QString *error = nullptr) const;
    /// Every match made, as the engine writes an ID map: the owner's entries and the picks, then
    /// "# matched by location within X" and the matches by location of every checked patch.
    QString matchesText() const;
    /// Matches by location in the checked patches.
    int locationMatches() const;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;

signals:
    /// The ID map, matching by location or a pick changed: check the patches again.
    void matchingChanged();
    /// Answers or a mode let the series past the patch that stopped it: check again.
    void checkWanted();
    /// A patch's answers, the mode or a check changed: counts and notes follow.
    void answersChanged();
    void currentChanged(int index);

private:
    struct Patch {
        QPointer<PatchApplyModel> model;
        QString path;
        QString status; ///< The series check's: clean, already, conflict, model, not checked.
        QString reason;
    };
    /// The first patch that stops the series: not checked, or with an unanswered conflict.
    int stoppedAt() const;
    void onAnswers();
    /// What is shown is out of date until setCheck; then @p signal asks for the check.
    void askForCheck(void (PatchSeriesModel::*signal)());
    void notifyRows();

    QVector<Patch> mPatches;
    int mCurrent = 0;
    Mode mMode = Mode::Strict;
    bool mSyncing = false;
    bool mChecking = false;
    QString mCheckError;
    bool mHasThreeWay = false; ///< The last check could be made three-way.
    Matching mMatching;
    QMap<QPair<QString, QString>, QString> mPicks; ///< (kind, source) to target.
};

} // namespace openswmmvis::history

#endif // PATCHSERIESMODEL_H
