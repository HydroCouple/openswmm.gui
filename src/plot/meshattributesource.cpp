/**
 * @file      meshattributesource.cpp
 * @brief     The mesh's aquifer inputs as static section scalars (see meshattributesource.h).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "plot/meshattributesource.h"

#include "layers/swmm2dmeshlayer.h"

#include <QCoreApplication>

#include <algorithm>
#include <cmath>

namespace
{
using V = openswmmvis::io::Mesh2DResultVariable;

struct Input {
    const char *key;   ///< SWMM2DMeshLayer::groundwaterCellValue's key.
    const char *label; ///< As the picker lists it.
    int kind;          ///< 0 a length, 1 a rate, 2 a ratio.
};
const Input kInputs[] = {
    {"gw.Ks", QT_TRANSLATE_NOOP("MeshAttributeSource", "Aquifer conductivity, Ks"), 1},
    {"gw.thetaS", QT_TRANSLATE_NOOP("MeshAttributeSource", "Porosity, \u03B8s"), 2},
    {"gw.thetaR", QT_TRANSLATE_NOOP("MeshAttributeSource", "Residual water content, \u03B8r"), 2},
    {"gw.zs", QT_TRANSLATE_NOOP("MeshAttributeSource", "Aquifer thickness"), 0},
    {"gw.hg0", QT_TRANSLATE_NOOP("MeshAttributeSource", "Initial water table height"), 0},
};
} // namespace

MeshAttributeSource::MeshAttributeSource(SWMM2DMeshLayer *mesh, int cells,
                                         const QString &lengthUnits)
    : m_mesh(mesh), m_cells(std::max(0, cells)), m_length(lengthUnits)
{
}

bool MeshAttributeSource::hasAquifer() const
{
    if (!m_mesh)
        return false;
    for (int c = 0; c < m_cells; ++c)
        if (std::isfinite(m_mesh->groundwaterCellValue(c, QByteArrayLiteral("gw.Ks"))))
            return true;
    return false;
}

QVector<V> MeshAttributeSource::faceVariables(QStringList *) const
{
    QVector<V> out;
    if (!hasAquifer())
        return out;
    const bool si = m_length != QLatin1String("ft");
    for (const Input &input : kInputs) {
        V v;
        v.dataset = QString::fromLatin1(input.key);
        v.label = QCoreApplication::translate("MeshAttributeSource", input.label);
        v.units = input.kind == 0   ? (si ? QStringLiteral("m") : QStringLiteral("ft"))
                  : input.kind == 1 ? (si ? QStringLiteral("mm/hr") : QStringLiteral("in/hr"))
                                    : QStringLiteral("\u2013");
        v.unitsKnown = true;
        v.domain = V::Domain::Groundwater;
        v.temporal = V::Temporal::Static;
        out.append(v);
    }
    return out;
}

bool MeshAttributeSource::readFaceVariableAt(const V &variable, int,
                                             std::vector<float> &values,
                                             std::vector<openswmmvis::io::Mesh2DValueStatus> &status)
{
    values.clear();
    status.clear();
    if (!m_mesh || variable.temporal != V::Temporal::Static)
        return false;
    const QByteArray key = variable.dataset.toLatin1();
    values.resize(size_t(m_cells));
    status.resize(size_t(m_cells));
    for (int c = 0; c < m_cells; ++c) {
        const double v = m_mesh->groundwaterCellValue(c, key);
        values[size_t(c)] = float(v);
        status[size_t(c)] = std::isfinite(v) ? openswmmvis::io::Mesh2DValueStatus::Valid
                                             : openswmmvis::io::Mesh2DValueStatus::Missing;
    }
    return true;
}
