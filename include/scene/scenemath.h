/**
 * @file      scenemath.h
 * @brief     Double-precision vectors and 4x4 matrices for the 3D scene's camera and frames.
 * @details   The globe is drawn in Earth-centered coordinates of order 10^7 m, where a float keeps
 *            about half a meter. Every position, basis and matrix is therefore held in double and
 *            cast to float once, after a per-batch anchor has been subtracted (plan section 4.4).
 *            Matrices are row-major: m[row][column], acting on column vectors.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_SCENEMATH_H
#define OPENSWMMVIS_SCENE_SCENEMATH_H

#include <QMatrix4x4>

#include <array>
#include <cmath>

namespace openswmmvis::scene
{

/*! \brief Pi, in double. */
constexpr double kPi = 3.14159265358979323846;
/*! \brief Degrees to radians. */
constexpr double kDegree = kPi / 180.0;

/*!
 * \struct Vec3d
 * \brief A 3-vector in double.
 */
struct Vec3d {
    double x = 0.0; ///< First component.
    double y = 0.0; ///< Second component.
    double z = 0.0; ///< Third component.

    constexpr Vec3d() = default;
    constexpr Vec3d(double x_, double y_, double z_) : x(x_), y(y_), z(z_) {}

    constexpr Vec3d operator+(const Vec3d &o) const { return {x + o.x, y + o.y, z + o.z}; }
    constexpr Vec3d operator-(const Vec3d &o) const { return {x - o.x, y - o.y, z - o.z}; }
    constexpr Vec3d operator-() const { return {-x, -y, -z}; }
    constexpr Vec3d operator*(double s) const { return {x * s, y * s, z * s}; }
    constexpr Vec3d operator/(double s) const { return {x / s, y / s, z / s}; }
    Vec3d &operator+=(const Vec3d &o)
    {
        x += o.x;
        y += o.y;
        z += o.z;
        return *this;
    }
    Vec3d &operator-=(const Vec3d &o)
    {
        x -= o.x;
        y -= o.y;
        z -= o.z;
        return *this;
    }

    /*! \brief Dot product. */
    [[nodiscard]] constexpr double dot(const Vec3d &o) const { return x * o.x + y * o.y + z * o.z; }
    /*! \brief Cross product, this x \p o. */
    [[nodiscard]] constexpr Vec3d cross(const Vec3d &o) const
    {
        return {y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x};
    }
    /*! \brief Euclidean length. */
    [[nodiscard]] double length() const { return std::sqrt(dot(*this)); }
    /*! \brief This vector scaled to unit length; the zero vector stays zero. */
    [[nodiscard]] Vec3d normalized() const
    {
        const double l = length();
        return l > 0.0 ? *this / l : Vec3d{};
    }
};

/*! \brief Scalar times vector. */
constexpr Vec3d operator*(double s, const Vec3d &v)
{
    return v * s;
}

/*!
 * \brief Rotates \p v about the unit axis \p axis by \p radians (right-handed, Rodrigues).
 * \param v       Vector to rotate.
 * \param axis    Unit rotation axis.
 * \param radians Angle; positive turns counter-clockwise looking down the axis.
 * \return The rotated vector.
 */
inline Vec3d rotated(const Vec3d &v, const Vec3d &axis, double radians)
{
    const double c = std::cos(radians);
    const double s = std::sin(radians);
    return v * c + axis.cross(v) * s + axis * (axis.dot(v) * (1.0 - c));
}

/*!
 * \struct Mat4d
 * \brief A row-major 4x4 matrix in double, acting on column vectors.
 */
struct Mat4d {
    std::array<std::array<double, 4>, 4> m{}; ///< m[row][column].

    /*! \brief The identity matrix. */
    static Mat4d identity()
    {
        Mat4d r;
        for (int i = 0; i < 4; ++i)
            r.m[i][i] = 1.0;
        return r;
    }

    /*! \brief A translation by \p t. */
    static Mat4d translation(const Vec3d &t)
    {
        Mat4d r = identity();
        r.m[0][3] = t.x;
        r.m[1][3] = t.y;
        r.m[2][3] = t.z;
        return r;
    }

    /*! \brief Matrix product, this * \p o. */
    [[nodiscard]] Mat4d operator*(const Mat4d &o) const
    {
        Mat4d r;
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j) {
                double sum = 0.0;
                for (int k = 0; k < 4; ++k)
                    sum += m[i][k] * o.m[k][j];
                r.m[i][j] = sum;
            }
        return r;
    }

    /*!
     * \brief Applies the matrix to the point (p, 1).
     * \param p Point.
     * \param w Receives the homogeneous w of the result.
     * \return x, y and z of the result, not divided by \p w.
     */
    [[nodiscard]] Vec3d map(const Vec3d &p, double &w) const
    {
        const double v[4] = {p.x, p.y, p.z, 1.0};
        double out[4];
        for (int i = 0; i < 4; ++i)
            out[i] = m[i][0] * v[0] + m[i][1] * v[1] + m[i][2] * v[2] + m[i][3] * v[3];
        w = out[3];
        return {out[0], out[1], out[2]};
    }

    /*! \brief The matrix cast to float, once, for a uniform buffer. */
    [[nodiscard]] QMatrix4x4 toFloat() const
    {
        float f[16];
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j)
                f[i * 4 + j] = float(m[i][j]);
        return QMatrix4x4(f);
    }
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_SCENEMATH_H
