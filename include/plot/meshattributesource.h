/**
 * @file      meshattributesource.h
 * @brief     The 2D mesh's aquifer inputs (Ks, thickness, θs, θr, initial water table) as
 *            static scalars a profile section can sample beside the results: a read-only
 *            IMesh2DSource over SWMM2DMeshLayer::groundwaterCellValue on the results' cells.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_PLOT_MESHATTRIBUTESOURCE_H
#define OPENSWMMVIS_PLOT_MESHATTRIBUTESOURCE_H

#include "layers/swmm2dresultslayer.h"

#include <QPointer>

class SWMM2DMeshLayer;

class MeshAttributeSource : public IMesh2DSource
{
public:
    /*! \brief The section source id its series are saved under. */
    static QString sourceId() { return QStringLiteral("mesh-attributes"); }

    /*!
     * @param[in] mesh The mesh layer whose aquifer inputs are read (guarded).
     * @param[in] cells The results' cell count: the inputs are read on the same cells.
     * @param[in] lengthUnits "m" or "ft": the model's length unit, which the inputs are in.
     */
    MeshAttributeSource(SWMM2DMeshLayer *mesh, int cells, const QString &lengthUnits);

    /*! \brief Whether any cell has an aquifer (else it offers nothing). */
    [[nodiscard]] bool hasAquifer() const;

    int vertexCount() const override { return 0; }
    int triangleCount() const override { return m_cells; }
    int timeCount() const override { return 0; }
    QString sourcePath() const override { return sourceId(); }
    bool readMeshGeometry(std::vector<double> &, std::vector<double> &, std::vector<double> &,
                          std::vector<std::array<int, 3>> &) override
    {
        return false;
    }
    bool readDepthsAt(int, std::vector<float> &) override { return false; }
    QVector<openswmmvis::io::Mesh2DResultVariable>
    faceVariables(QStringList *warnings = nullptr) const override;
    bool readFaceVariableAt(const openswmmvis::io::Mesh2DResultVariable &variable, int timeIdx,
                            std::vector<float> &values,
                            std::vector<openswmmvis::io::Mesh2DValueStatus> &status) override;

private:
    QPointer<SWMM2DMeshLayer> m_mesh;
    int m_cells = 0;
    QString m_length;
};

#endif // OPENSWMMVIS_PLOT_MESHATTRIBUTESOURCE_H
