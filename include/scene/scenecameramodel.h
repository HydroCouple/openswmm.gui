/**
 * @file      scenecameramodel.h
 * @brief     The 3D scene's one camera model: where the eye is, how it looks, and the view mode.
 * @details   Plan sections 4.2 and 4.4. The state is the eye and its orientation in double, in the
 *            world of a GeoFrame. Gestures move that state rigidly, which keeps a pivot or the point
 *            under the cursor exactly where it was on screen; target, range, heading and tilt are
 *            derived from it for the readout and the project file, and lookAt() builds the state
 *            from them with no roll.
 *
 *            Modes (plan section 4.4):
 *            | Mode        | Projection   | Tilt          | Heading                  |
 *            | Perspective | 40 degrees   | 0-89          | free                     |
 *            | Ortho       | orthographic, half height = range x tan(20 degrees) | 0-89 | free |
 *            | Plan        | orthographic | 0             | grid north of the canvas |
 *            Plan locked is Plan that no orbit leaves.
 *
 *            The depth convention and clip matrix follow HydroCoupleComposer's Camera::clipMatrix
 *            (include/scene/camera.h): reversed depth with an infinite far plane in perspective,
 *            composed in double and cast to float once, after an anchor is subtracted.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_SCENECAMERAMODEL_H
#define OPENSWMMVIS_SCENE_SCENECAMERAMODEL_H

#include "scene/geoframe.h"
#include "scene/scenemath.h"

#include <QMatrix4x4>
#include <QObject>
#include <QPointF>
#include <QSize>

#include <optional>

namespace openswmmvis::scene
{

/*! \brief How depth runs in the clip matrix (Composer's DepthConvention). */
enum class DepthConvention {
    Standard, ///< 0 or -1 at the near plane, 1 at the far one.
    Reversed  ///< 1 at the near plane, 0 at the far one (or at infinity in perspective).
};

/*!
 * \struct CameraView
 * \brief An immutable copy of the camera: what the renderer and the tile selection read.
 * \details SceneCameraModel::view() makes one; nothing in it refers back to the model, so it can
 *          cross to the render thread.
 */
class HeightField;

struct CameraView {
    Vec3d eye{0.0, 0.0, 1000.0};   ///< Eye, world; orthographic views back it off along the view.
    Vec3d forward{0.0, 0.0, -1.0}; ///< Unit view direction.
    Vec3d up{0.0, 1.0, 0.0};       ///< Unit screen up.
    QSize viewport{800, 600};      ///< Logical pixels.
    double fieldOfView = 40.0;     ///< Vertical, degrees (perspective).
    bool orthographic = true;      ///< Ortho and Plan.
    double halfHeight = 1.0;       ///< Orthographic half height, world units.
    double nearPlane = 1.0;        ///< Near plane distance.
    double farPlane = 1.0e7;       ///< Far plane distance (orthographic and standard depth).

    /*! \brief Unit screen right. */
    [[nodiscard]] Vec3d right() const { return forward.cross(up); }
    /*! \brief Viewport width over height. */
    [[nodiscard]] double aspect() const;
    /*! \brief Logical pixels per world unit at \p distance in front of the eye. */
    [[nodiscard]] double pixelsPerUnitAt(double distance) const;

    /*! \brief World to eye, in double. */
    [[nodiscard]] Mat4d viewMatrix() const;
    /*!
     * \brief Eye to clip, in double, with the backend's corrections.
     * \param convention    How depth runs.
     * \param clipZeroToOne Whether the backend's clip depth is [0, 1].
     * \param yDown         Whether the backend's normalized y points down.
     */
    [[nodiscard]] Mat4d projectionMatrix(DepthConvention convention, bool clipZeroToOne,
                                         bool yDown) const;
    /*!
     * \brief Clip from anchor-relative coordinates, composed in double and cast once.
     * \param anchor The batch anchor its float vertices are relative to.
     */
    [[nodiscard]] QMatrix4x4 clipFromAnchor(const Vec3d &anchor, DepthConvention convention,
                                            bool clipZeroToOne, bool yDown) const;
    /*!
     * \brief Where a world point appears, in logical pixels.
     * \return Nothing behind the eye.
     */
    [[nodiscard]] std::optional<QPointF> pixelAt(const Vec3d &world) const;
    /*!
     * \brief True when the sphere lies wholly outside the view: behind the eye or past a side.
     * \param marginPixels Logical pixels the sphere's content may reach past its radius on the
     *        screen (a glyph drawn at a point); widened at the sphere's far side, where a pixel is
     *        widest (R32).
     */
    [[nodiscard]] bool outsideFrustum(const Vec3d &center, double radius,
                                      double marginPixels = 0.0) const;
    /*!
     * \brief The ray through a logical pixel.
     * \param pixel     Logical pixel.
     * \param origin    Receives the ray origin (the eye in perspective).
     * \param direction Receives the unit direction.
     */
    void rayAt(const QPointF &pixel, Vec3d &origin, Vec3d &direction) const;
};

/*!
 * \class SceneCameraModel
 * \brief The camera of one 3D view; every control that moves it edits this model.
 */
class SceneCameraModel : public QObject
{
    Q_OBJECT

public:
    /*! \brief The view mode (plan section 4.4). */
    enum class Mode { Perspective, Ortho, Plan };
    Q_ENUM(Mode)

    static constexpr double kFieldOfView = 40.0;     ///< Vertical field of view, degrees.
    static constexpr double kMaxTilt = 89.0;         ///< Largest tilt, degrees from straight down.
    static constexpr double kMinRangeMeters = 0.5;   ///< Closest the eye comes to the target.
    static constexpr double kMaxRangeMeters = 2.0e7; ///< Farthest the eye goes from the target.

    /*!
     * \struct State
     * \brief The camera as the project file and the mode changes see it.
     * \details On the globe the target is longitude, latitude and height; in the flat frame it is
     *          canvas x, y and height.
     */
    struct State {
        double targetX = 0.0;      ///< Longitude (globe) or canvas x (flat).
        double targetY = 0.0;      ///< Latitude (globe) or canvas y (flat).
        double targetHeight = 0.0; ///< Meters (globe) or canvas units (flat).
        double range = 1000.0;     ///< Eye to target, meters (globe) or canvas units (flat).
        double heading = 0.0;      ///< Degrees clockwise from north.
        double tilt = 0.0;         ///< Degrees from straight down.
        Mode mode = Mode::Plan;    ///< View mode.
        bool planLocked = false;   ///< Plan view locked.
    };

    explicit SceneCameraModel(QObject *parent = nullptr);

    /*!
     * \brief Sets the world frame; the view owns it and outlives the camera's use of it.
     * \param frame The frame; must not be null when any other member is used.
     */
    void setFrame(const GeoFrame *frame);
    /*! \brief The terrain surface worldAt() meets (P3); null for the ellipsoid. Not owned. */
    void setHeightField(const HeightField *field) { m_heightField = field; }
    [[nodiscard]] const HeightField *heightField() const { return m_heightField; }
    /*! \brief The world frame. */
    [[nodiscard]] const GeoFrame *frame() const { return m_frame; }

    /*! \brief Sets the viewport size in logical pixels. */
    void setViewportSize(const QSize &size);
    /*! \brief The viewport size in logical pixels. */
    [[nodiscard]] QSize viewportSize() const { return m_viewport; }

    // ── Derived values ───────────────────────────────────────────────────────

    [[nodiscard]] Vec3d eye() const { return m_eye; }                   ///< Eye, world.
    [[nodiscard]] Vec3d forward() const { return m_forward; }           ///< Unit view direction.
    [[nodiscard]] Vec3d up() const { return m_up; }                     ///< Unit screen up.
    [[nodiscard]] Vec3d right() const { return m_forward.cross(m_up); } ///< Unit screen right.

    /*! \brief The point the view axis meets the surface at (the closest approach if it misses). */
    [[nodiscard]] Vec3d target() const;
    /*! \brief Eye to target distance. */
    [[nodiscard]] double range() const;
    /*! \brief Degrees clockwise from true north, at the target. */
    [[nodiscard]] double heading() const;
    /*! \brief Degrees from straight down, at the target. */
    [[nodiscard]] double tilt() const;
    /*! \brief Height of the eye above the surface: meters (globe) or canvas units (flat). */
    [[nodiscard]] double eyeAltitude() const;
    /*! \brief Half the visible height at the target in the orthographic modes. */
    [[nodiscard]] double orthoHalfHeight() const;
    /*! \brief True in Ortho and Plan. */
    [[nodiscard]] bool isOrthographic() const { return m_mode != Mode::Perspective; }

    /*! \brief The current state, as the project file stores it. */
    [[nodiscard]] State state() const;

    /*! \brief Closest allowed range in world units. */
    [[nodiscard]] double minRange() const;
    /*! \brief Farthest allowed range in world units. */
    [[nodiscard]] double maxRange() const;

    // ── Mode ─────────────────────────────────────────────────────────────────

    [[nodiscard]] Mode mode() const { return m_mode; }               ///< The view mode.
    [[nodiscard]] bool isPlanLocked() const { return m_planLocked; } ///< Plan view locked.

    // ── Setting the camera ───────────────────────────────────────────────────

    /*!
     * \brief Looks at \p target from \p range away, with no roll.
     * \param target  World point.
     * \param range   Distance, clamped to [minRange(), maxRange()].
     * \param heading Degrees clockwise from north.
     * \param tilt    Degrees from straight down, clamped to [0, kMaxTilt].
     */
    void lookAt(const Vec3d &target, double range, double heading, double tilt);
    /*!
     * \brief What to give lookAt(), as the camera is turned now, to see \p target in the middle at
     *        the scale of the range alone. An orthographic scale is range(), counted to height 0,
     *        so a target on high ground adds its height to it: there, the point at height 0
     *        behind the target. \p target itself in perspective.
     */
    [[nodiscard]] Vec3d aimFor(const Vec3d &target) const;

    /*!
     * \brief Sets every value of \p state. In Plan the tilt is 0 and the heading grid north.
     * \return False when the target cannot be placed in the frame.
     */
    bool setState(const State &state);

    /*!
     * \brief Changes the mode; Perspective and Ortho unlock, Plan levels the camera to grid north.
     * \details The camera keeps its target and range.
     */
    void setMode(Mode mode);

    /*! \brief Locks or unlocks plan view; locking switches to Plan. */
    void setPlanLocked(bool locked);

    /*!
     * \brief Plan view's heading at the current target: grid north of the canvas CRS.
     */
    [[nodiscard]] double planHeading() const;

    // ── Gestures (SceneNavigationController calls these) ─────────────────────

    /*!
     * \brief Zooms by \p factor keeping the surface point under \p pixel where it is.
     * \param pixel  Logical pixel.
     * \param factor New range / old range; < 1 moves in. The range is clamped.
     */
    void zoomAbout(const QPointF &pixel, double factor);

    /*!
     * \brief Moves the camera so the world point \p anchor lies under \p pixel (a grab pan).
     * \details On the globe the camera turns about the Earth's center; in the flat frame it
     *          translates. In Plan the level and grid north are restored about the target.
     */
    void grab(const Vec3d &anchor, const QPointF &pixel);

    /*!
     * \brief Orbits about \p pivot: heading about the pivot's up, tilt about the screen's right.
     * \param pivot        World point that stays where it is on screen.
     * \param headingDelta Degrees; positive turns the view clockwise seen from above.
     * \param tiltDelta    Degrees; positive tilts toward the horizon. Tilt stays in [0, kMaxTilt].
     * \details Ignored while plan view is locked; in Plan the mode becomes Ortho first.
     */
    void orbitAbout(const Vec3d &pivot, double headingDelta, double tiltDelta);

    // ── Projection ───────────────────────────────────────────────────────────

    /*! \brief Near plane distance from view().eye. */
    [[nodiscard]] double nearPlane() const;
    /*! \brief Far plane distance from view().eye (orthographic modes and the standard convention). */
    [[nodiscard]] double farPlane() const;

    /*!
     * \brief The camera as an immutable copy.
     * \details In Ortho and Plan the copy's eye is backed off along the view until the lowest ray on
     *          screen starts above the surface: the orthographic scale does not depend on it.
     */
    [[nodiscard]] CameraView view() const;

    /*! \brief World to eye; view().viewMatrix(). */
    [[nodiscard]] Mat4d viewMatrix() const { return view().viewMatrix(); }
    /*! \brief Eye to clip; view().projectionMatrix(). */
    [[nodiscard]] Mat4d projectionMatrix(DepthConvention convention, bool clipZeroToOne,
                                         bool yDown) const
    {
        return view().projectionMatrix(convention, clipZeroToOne, yDown);
    }
    /*! \brief Clip from anchor-relative coordinates; view().clipFromAnchor(). */
    [[nodiscard]] QMatrix4x4 clipFromAnchor(const Vec3d &anchor, DepthConvention convention,
                                            bool clipZeroToOne, bool yDown) const
    {
        return view().clipFromAnchor(anchor, convention, clipZeroToOne, yDown);
    }
    /*! \brief Where a world point appears, in logical pixels; nothing behind the eye. */
    [[nodiscard]] std::optional<QPointF> pixelAt(const Vec3d &world) const
    {
        return view().pixelAt(world);
    }
    /*! \brief The ray through a logical pixel; view().rayAt(). */
    void rayAt(const QPointF &pixel, Vec3d &origin, Vec3d &direction) const
    {
        view().rayAt(pixel, origin, direction);
    }

    /*!
     * \brief The surface point under a logical pixel.
     * \param height Surface height (the frame's units).
     * \return Nothing where the ray misses the surface.
     */
    [[nodiscard]] std::optional<Vec3d> worldAt(const QPointF &pixel, double height = 0.0) const;

    /*! \brief Logical pixels per world unit at the target, along the screen. */
    [[nodiscard]] double pixelsPerUnitAtTarget() const;

signals:
    /*! \brief The camera moved, turned or changed projection. */
    void changed();
    /*! \brief The mode changed. */
    void modeChanged(openswmmvis::scene::SceneCameraModel::Mode mode);
    /*! \brief Plan view was locked or unlocked. */
    void planLockedChanged(bool locked);

private:
    void setOrientation(const Vec3d &eye, const Vec3d &forward, const Vec3d &up);
    void applyRotation(const Vec3d &center, const Vec3d &axis, double radians);
    void keepOrthographicRange(double range);
    void levelToPlan();

    const GeoFrame *m_frame = nullptr;
    const HeightField *m_heightField = nullptr;
    QSize m_viewport{800, 600};
    Vec3d m_eye{0.0, 0.0, 1000.0};
    Vec3d m_forward{0.0, 0.0, -1.0};
    Vec3d m_up{0.0, 1.0, 0.0};
    Mode m_mode = Mode::Plan;
    bool m_planLocked = false;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_SCENECAMERAMODEL_H
