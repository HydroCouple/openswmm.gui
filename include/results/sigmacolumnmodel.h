/**
 * @file      sigmacolumnmodel.h
 * @brief     The 2D aquifer's soil columns at a time: ground, water table, aquifer base and the
 *            water content of each sigma layer, read once for every view that draws them.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 *
 * The one interpretation of the sigma layout (GW2D V2 plan, D-V8): m equal layers between the
 * ground and the water table, layer 0 at the ground, so layer j spans
 * ground - L*j/m .. ground - L*(j+1)/m with L = ground - table; below the table the soil is
 * saturated. Water content is absolute (theta in [thetaR, thetaS]); the degree of saturation
 * (theta - thetaR)/(thetaS - thetaR) needs the cell's aquifer parameters, which the results do
 * not carry, so they come from the model through setParameters().
 */

#ifndef OPENSWMMVIS_RESULTS_SIGMACOLUMNMODEL_H
#define OPENSWMMVIS_RESULTS_SIGMACOLUMNMODEL_H

#include <QDateTime>
#include <QString>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

class IMesh2DSource;

namespace openswmmvis::results
{

/*! \brief One cell's column, elevations in the units asked for (setElevationUnits). */
struct SigmaColumn {
    static constexpr double nan = std::numeric_limits<double>::quiet_NaN();
    double ground = nan; ///< the cell's ground (the aquifer top)
    double table = nan;  ///< the water table
    double bed = nan;    ///< the aquifer base
    QVector<double> theta; ///< water content per sigma layer, top to bottom; NaN where none
    double thetaS = nan;   ///< saturated water content (the cell's aquifer row)
    double thetaR = nan;   ///< residual water content

    // Inline: the profile painters use the column without the result source behind it.
    /*! \brief Whether the column has a ground and a water table to draw. */
    [[nodiscard]] bool hasTable() const { return std::isfinite(ground) && std::isfinite(table); }
    /*! \brief Layer \p j's top and bottom elevations; NaN without a table. */
    [[nodiscard]] double layerTop(int j) const
    {
        if (!hasTable() || theta.isEmpty())
            return nan;
        const double depth = std::max(ground - table, 0.0);
        return ground - depth * j / theta.size();
    }
    [[nodiscard]] double layerBottom(int j) const
    {
        return layerTop(j + 1); // the last layer's bottom is the water table (or the ground)
    }
    /*! \brief Layer \p j's degree of saturation in [0, 1]; NaN without the water content or the
     *         aquifer parameters. */
    [[nodiscard]] double saturation(int j) const
    {
        if (j < 0 || j >= theta.size() || !std::isfinite(theta[j]) || !std::isfinite(thetaS) ||
            !std::isfinite(thetaR) || thetaS <= thetaR)
            return nan;
        return std::clamp((theta[j] - thetaR) / (thetaS - thetaR), 0.0, 1.0);
    }
};

/*! \brief Reads SigmaColumns from a 2D result source (a saved file or a live run). */
class SigmaColumnModel
{
public:
    /*! \brief A cell's saturated and residual water contents; false when the cell has none. */
    using Parameters = std::function<bool(int cell, double &thetaS, double &thetaR)>;

    explicit SigmaColumnModel(IMesh2DSource *source = nullptr) : m_source(source) {}

    /*! \brief The source read from; borrowed, may be null. */
    void setSource(IMesh2DSource *source) { m_source = source; }
    [[nodiscard]] IMesh2DSource *source() const { return m_source; }
    /*! \brief Where the aquifer parameters come from (the model's mesh layer). */
    void setParameters(Parameters parameters) { m_parameters = std::move(parameters); }
    /*! \brief The units elevations are returned in ("m" or "ft"); the results' own by default. */
    void setElevationUnits(const QString &units) { m_units = units; }

    /*! \brief Whether the source has a water table to draw. */
    [[nodiscard]] bool hasGroundwater() const;
    /*! \brief The number of sigma layers the source reports, 0 for none. */
    [[nodiscard]] int layerCount() const;

    /*!
     * \brief The columns of \p cells at the report at or before \p requested (the latest report
     *        when \p requested is invalid or past the end).
     * @param[out] out One column per cell, in order; a cell outside the source gives an empty
     *   column.
     * @return False with \p error set when the source has no water table or a frame cannot be
     *   read.
     */
    bool read(const QVector<int> &cells, const QDateTime &requested, QVector<SigmaColumn> &out,
              QString *error = nullptr) const;

private:
    IMesh2DSource *m_source = nullptr;
    Parameters m_parameters;
    QString m_units;
};

} // namespace openswmmvis::results

#endif // OPENSWMMVIS_RESULTS_SIGMACOLUMNMODEL_H
