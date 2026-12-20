/**
 * @file      resultdeltamodel.cpp
 * @brief     Result deltas (G11): how one run's results changed from its baseline run.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "history/resultdeltamodel.h"

#include <QCoreApplication>

#include <algorithm>
#include <cmath>

namespace openswmmvis::history
{

namespace
{
bool siUnits(int flowUnits)
{
    return flowUnits >= 3; // CMS, LPS, MLD
}

QString tr(const char *text)
{
    return QCoreApplication::translate("ResultDeltaModel", text);
}

/// A change bigger than the stored values' rounding.
bool isChange(const ResultDeltaModel::Delta &d)
{
    return std::abs(d.change()) >
           1e-9 + 1e-6 * std::max(std::abs(d.baseline), std::abs(d.compared));
}
} // namespace

ResultDeltaModel::ResultDeltaModel(QObject *parent) : QObject(parent) {}

QVector<ResultDeltaModel::Quantity> ResultDeltaModel::quantities()
{
    return {Quantity::PeakDepth, Quantity::PeakFlow, Quantity::FloodVolume,
            Quantity::SurchargeHours};
}

QString ResultDeltaModel::label(Quantity q)
{
    switch (q) {
    case Quantity::PeakDepth:
        return tr("Peak depth");
    case Quantity::PeakFlow:
        return tr("Peak flow");
    case Quantity::FloodVolume:
        return tr("Flood volume");
    case Quantity::SurchargeHours:
        return tr("Surcharge hours");
    }
    return {};
}

QString ResultDeltaModel::objectKind(Quantity q)
{
    return q == Quantity::PeakFlow || q == Quantity::SurchargeHours ? QStringLiteral("link")
                                                                    : QStringLiteral("node");
}

QString ResultDeltaModel::summaryType(Quantity q)
{
    return objectKind(q) == QLatin1String("link") ? QStringLiteral("LINK") : QStringLiteral("NODE");
}

QString ResultDeltaModel::summaryVariable(Quantity q)
{
    switch (q) {
    case Quantity::PeakDepth:
        return QStringLiteral("max_depth");
    case Quantity::PeakFlow:
        return QStringLiteral("max_flow");
    case Quantity::FloodVolume:
        return QStringLiteral("volume_flooded");
    case Quantity::SurchargeHours:
        return QStringLiteral("time_surcharged");
    }
    return {};
}

void ResultDeltaModel::setQuantity(Quantity q)
{
    if (q == mQuantity)
        return;
    mQuantity = q;
    mBaselineRaw.clear();
    mComparedRaw.clear();
    rebuild();
}

void ResultDeltaModel::setFlowUnits(int flowUnits)
{
    if (flowUnits == mFlowUnits)
        return;
    mFlowUnits = flowUnits;
    rebuild();
}

QString ResultDeltaModel::unitsText() const
{
    switch (mQuantity) {
    case Quantity::PeakDepth:
        return siUnits(mFlowUnits) ? QStringLiteral("m") : QStringLiteral("ft");
    case Quantity::PeakFlow: {
        static const char *names[] = {"CFS", "GPM", "MGD", "CMS", "LPS", "MLD"};
        return QString::fromLatin1(names[std::clamp(mFlowUnits, 0, 5)]);
    }
    case Quantity::FloodVolume: // as SWMM's Node Flooding Summary
        return siUnits(mFlowUnits) ? QStringLiteral("10⁶ L") : QStringLiteral("10⁶ gal");
    case Quantity::SurchargeHours:
        return tr("hours");
    }
    return {};
}

double ResultDeltaModel::factor() const
{
    switch (mQuantity) {
    case Quantity::PeakDepth:
        return siUnits(mFlowUnits) ? 0.3048 : 1.0;
    case Quantity::PeakFlow: {
        // From cfs, as the engine's Qcf (UnitConversion.hpp), so values match its reports.
        static const double fromCfs[] = {1.0, 448.831, 0.64632, 0.02832, 28.317, 2.4466};
        return fromCfs[std::clamp(mFlowUnits, 0, 5)];
    }
    case Quantity::FloodVolume: // ft3 to 10^6 gal or 10^6 L, as the report's Vcf
        return siUnits(mFlowUnits) ? 28.317e-6 : 7.48e-6;
    case Quantity::SurchargeHours: // seconds, as the engine counts them (its report divides)
        return 1.0 / 3600.0;
    }
    return 1.0;
}

void ResultDeltaModel::setRuns(const QString &comparedRun, const QString &comparedLabel,
                               const QString &baselineRun, const QString &baselineLabel)
{
    mCompared = comparedRun;
    mComparedLabel = comparedLabel;
    mBaseline = baselineRun;
    mBaselineLabel = baselineLabel;
    mBaselineRaw.clear();
    mComparedRaw.clear();
    rebuild();
}

void ResultDeltaModel::setValues(const QHash<QString, double> &baseline,
                                 const QHash<QString, double> &compared)
{
    mBaselineRaw = baseline;
    mComparedRaw = compared;
    mMessage.clear();
    rebuild();
}

void ResultDeltaModel::setMessage(const QString &message)
{
    mMessage = message;
    emit changed();
}

const ResultDeltaModel::Delta *ResultDeltaModel::delta(const QString &id) const
{
    const auto it = std::lower_bound(mDeltas.cbegin(), mDeltas.cend(), id,
                                     [](const Delta &d, const QString &key) { return d.id < key; });
    return it != mDeltas.cend() && it->id == id ? &*it : nullptr;
}

int ResultDeltaModel::changedCount() const
{
    return int(std::count_if(mDeltas.cbegin(), mDeltas.cend(), isChange));
}

QString ResultDeltaModel::title() const
{
    return tr("%1 change (%2)").arg(label(mQuantity), unitsText());
}

QString ResultDeltaModel::subtitle() const
{
    if (mCompared.isEmpty() || mBaseline.isEmpty())
        return {};
    return tr("%1 against %2").arg(mComparedLabel, mBaselineLabel);
}

void ResultDeltaModel::rebuild()
{
    mDeltas.clear();
    mMaxAbs = 0.0;
    const double f = factor();
    for (auto it = mComparedRaw.cbegin(); it != mComparedRaw.cend(); ++it) {
        const auto base = mBaselineRaw.constFind(it.key());
        if (base == mBaselineRaw.cend())
            continue;
        Delta d;
        d.id = it.key();
        d.baseline = *base * f;
        d.compared = *it * f;
        mDeltas.push_back(d);
        if (isChange(d))
            mMaxAbs = std::max(mMaxAbs, std::abs(d.change()));
    }
    std::sort(mDeltas.begin(), mDeltas.end(),
              [](const Delta &a, const Delta &b) { return a.id < b.id; });
    emit changed();
}

} // namespace openswmmvis::history
