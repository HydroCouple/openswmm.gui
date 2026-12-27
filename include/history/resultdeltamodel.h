/**
 * @file      resultdeltamodel.h
 * @brief     Result deltas (G11): how one run's results changed from its baseline run.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Holds two runs' summary values for one quantity (peak depth, peak flow, flood volume or
 * surcharge hours), as the runs' reports stored them in the project (result_summary), and
 * gives each object's change in display units. The map overlay and the deltas bar are views of
 * it.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef RESULTDELTAMODEL_H
#define RESULTDELTAMODEL_H

#include <QHash>
#include <QObject>
#include <QString>
#include <QVector>

namespace openswmmvis::history
{

class ResultDeltaModel : public QObject
{
    Q_OBJECT

public:
    /// What is compared; nodes for depth and flooding, links for flow and surcharge.
    enum class Quantity { PeakDepth, PeakFlow, FloodVolume, SurchargeHours };
    Q_ENUM(Quantity)

    /// One object's value in each run and its change, in display units.
    struct Delta {
        QString id;
        double baseline = 0.0;
        double compared = 0.0;
        double change() const { return compared - baseline; }
    };

    explicit ResultDeltaModel(QObject *parent = nullptr);

    static QVector<Quantity> quantities();
    /// "Peak depth", "Peak flow", "Flood volume", "Surcharge hours".
    static QString label(Quantity q);
    /// "node" or "link", as the history names object kinds.
    static QString objectKind(Quantity q);
    /// The result_summary object type ("NODE", "LINK") and variable ("max_depth", ...).
    static QString summaryType(Quantity q);
    static QString summaryVariable(Quantity q);

    Quantity quantity() const { return mQuantity; }
    /// Choose what is compared; the values are cleared until setValues().
    void setQuantity(Quantity q);

    /// The model's flow units (0 CFS ... 5 MLD): they set the display units.
    void setFlowUnits(int flowUnits);
    int flowUnits() const { return mFlowUnits; }
    /// "ft", "cfs", "10⁶ gal", "hours", ... for the current quantity.
    QString unitsText() const;

    /// The two runs, as IDs and as the dock labels them ("Run C").
    void setRuns(const QString &comparedRun, const QString &comparedLabel,
                 const QString &baselineRun, const QString &baselineLabel);
    QString comparedRun() const { return mCompared; }
    QString baselineRun() const { return mBaseline; }
    QString comparedLabel() const { return mComparedLabel; }
    QString baselineLabel() const { return mBaselineLabel; }

    /// The summary values the runs stored, in the engine's internal units (ft, cfs, ft3,
    /// seconds).
    /// Objects missing from either run are left out.
    void setValues(const QHash<QString, double> &baseline, const QHash<QString, double> &compared);
    /// Why there is nothing to show ("No baseline run: ..."); empty when there are values.
    void setMessage(const QString &message);
    QString message() const { return mMessage; }

    /// Objects in both runs, sorted by ID, in display units.
    const QVector<Delta> &deltas() const { return mDeltas; }
    const Delta *delta(const QString &id) const;
    /// The largest change either way; the ramp runs from -this to +this.
    double maxAbsChange() const { return mMaxAbs; }
    /// Objects whose value changed by more than a rounding error.
    int changedCount() const;

    /// "Peak flow change (cfs)".
    QString title() const;
    /// "Run C against Run A"; empty without runs.
    QString subtitle() const;

signals:
    /// Runs, quantity, values or message changed.
    void changed();

private:
    double factor() const;

    Quantity mQuantity = Quantity::PeakFlow;
    int mFlowUnits = 0;
    QString mCompared, mComparedLabel, mBaseline, mBaselineLabel, mMessage;
    QHash<QString, double> mBaselineRaw, mComparedRaw;
    QVector<Delta> mDeltas;
    double mMaxAbs = 0.0;
    void rebuild();
};

} // namespace openswmmvis::history

#endif // RESULTDELTAMODEL_H
