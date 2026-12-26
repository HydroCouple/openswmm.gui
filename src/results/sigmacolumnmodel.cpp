/**
 * @file      sigmacolumnmodel.cpp
 * @brief     The 2D aquifer's soil columns at a time (see sigmacolumnmodel.h).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "results/sigmacolumnmodel.h"

#include "io/mesh2dresultvariable.h"
#include "layers/swmm2dresultslayer.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace openswmmvis::results
{

namespace
{
using Variable = openswmmvis::io::Mesh2DResultVariable;
using Status = openswmmvis::io::Mesh2DValueStatus;

const QString kTable = QStringLiteral("Mesh2_face_gw_table_elev");
const QString kBed = QStringLiteral("Mesh2_face_gw_bed_elev");
const QString kGround = QStringLiteral("Mesh2_face_z");
const QString kTheta = QStringLiteral("Mesh2_face_gw_theta_sigma");

double metresPer(const QString &unit)
{
    const QString u = unit.trimmed().toLower();
    if (u == QLatin1String("ft") || u == QLatin1String("foot") || u == QLatin1String("feet"))
        return 0.3048;
    return 1.0; // the engine writes elevations in metres; unknown units are taken as such
}

struct Catalog {
    const Variable *table = nullptr;
    const Variable *bed = nullptr;
    const Variable *ground = nullptr;
    std::map<int, const Variable *> theta; // by layer
};

Catalog catalogOf(const QVector<Variable> &variables)
{
    Catalog c;
    for (const Variable &v : variables) {
        if (v.derived || !v.species.isEmpty())
            continue;
        if (v.dataset == kTable)
            c.table = &v;
        else if (v.dataset == kBed)
            c.bed = &v;
        else if (v.dataset == kGround && v.domain == Variable::Domain::Surface)
            c.ground = &v;
        else if (v.dataset == kTheta && v.zone == Variable::Zone::Sigma && v.layer >= 0)
            c.theta[v.layer] = &v;
    }
    return c;
}

int frameAt(const IMesh2DSource &source, const QDateTime &requested)
{
    const int count = source.timeCount();
    if (count <= 0)
        return 0;
    if (!requested.isValid())
        return count - 1;
    int frame = 0;
    for (int t = 0; t < count; ++t) {
        const QDateTime at = source.simTimeAt(t);
        if (at.isValid() && at <= requested)
            frame = t;
        else if (at.isValid())
            break;
    }
    return frame;
}
} // namespace

bool SigmaColumnModel::hasGroundwater() const
{
    return m_source && catalogOf(m_source->faceVariables()).table;
}

int SigmaColumnModel::layerCount() const
{
    return m_source ? int(catalogOf(m_source->faceVariables()).theta.size()) : 0;
}

bool SigmaColumnModel::read(const QVector<int> &cells, const QDateTime &requested,
                            QVector<SigmaColumn> &out, QString *error) const
{
    out.clear();
    const auto fail = [error](const QString &text) {
        if (error)
            *error = text;
        return false;
    };
    if (!m_source)
        return fail(QStringLiteral("There are no 2D results."));
    const QVector<Variable> variables = m_source->faceVariables();
    const Catalog catalog = catalogOf(variables);
    if (!catalog.table)
        return fail(QStringLiteral("The 2D results have no water table."));
    const int cellCount = m_source->triangleCount();
    const int frame = frameAt(*m_source, requested);

    // One frame of one variable, converted to the asked units when it is an elevation.
    const auto readInto = [&](const Variable *v, bool elevation, std::vector<double> &values) {
        values.assign(size_t(std::max(cellCount, 0)), SigmaColumn::nan);
        if (!v)
            return true;
        std::vector<float> raw;
        std::vector<Status> status;
        const bool independent =
            v->temporal == Variable::Temporal::Static || v->temporal == Variable::Temporal::Envelope;
        const int at = independent ? 0 : std::min(frame, std::max(v->frameCount - 1, 0));
        if (!m_source->readFaceVariableAt(*v, at, raw, status) || raw.size() != values.size() ||
            status.size() != raw.size())
            return false;
        const double factor =
            elevation ? metresPer(v->units) / metresPer(m_units.isEmpty() ? v->units : m_units)
                      : 1.0;
        for (size_t i = 0; i < raw.size(); ++i)
            if (status[i] == Status::Valid && std::isfinite(raw[i]))
                values[i] = double(raw[i]) * factor;
        return true;
    };

    std::vector<double> table, bed, ground;
    if (!readInto(catalog.table, true, table) || !readInto(catalog.bed, true, bed) ||
        !readInto(catalog.ground, true, ground))
        return fail(QStringLiteral("Could not read a groundwater frame."));
    std::vector<std::vector<double>> theta;
    theta.reserve(catalog.theta.size());
    for (const auto &[layer, v] : catalog.theta) {
        Q_UNUSED(layer);
        theta.emplace_back();
        if (!readInto(v, false, theta.back()))
            return fail(QStringLiteral("Could not read the sigma layers."));
    }

    out.reserve(cells.size());
    for (const int cell : cells) {
        SigmaColumn column;
        if (cell >= 0 && cell < cellCount) {
            const size_t i = size_t(cell);
            column.ground = ground[i];
            column.table = table[i];
            column.bed = bed[i];
            // A cell without sigma layers (another closure) keeps an empty theta.
            bool any = false;
            for (const auto &layer : theta)
                any = any || std::isfinite(layer[i]);
            if (any) {
                column.theta.reserve(int(theta.size()));
                for (const auto &layer : theta)
                    column.theta.append(layer[i]);
            }
            if (m_parameters) {
                double s = SigmaColumn::nan, r = SigmaColumn::nan;
                if (m_parameters(cell, s, r)) {
                    column.thetaS = s;
                    column.thetaR = r;
                }
            }
        }
        out.append(column);
    }
    return true;
}

} // namespace openswmmvis::results
