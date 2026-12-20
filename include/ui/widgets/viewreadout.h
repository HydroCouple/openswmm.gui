/**
 * @file      viewreadout.h
 * @brief     The 3D view's readout at the map's bottom left: scale bar, camera chip and imagery
 *            attribution (design spec sections 1 and 5).
 * @details   14 px from the left and 12 from the bottom, bottoms aligned, 12 px apart:
 *
 *            | Mode | Content |
 *            |---|---|
 *            | Perspective | Chip "Eye 1.24 km · heading 318° · tilt 73°" |
 *            | Ortho | The existing scale bar, then the chip "Heading 318° · tilt 62°" |
 *            | Plan | The existing scale bar only |
 *            | Globe (model under 24 px) | The chip with the eye altitude; no scale bar |
 *
 *            The scale bar is the 2D canvas's, drawn from its ScaleBarSettings at the camera's
 *            scale. The eye altitude is in the project's length units, in km or mi above 1,000 m or
 *            1 mi. The attribution follows when a basemap layer is visible. The readout takes no
 *            input.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_UI_WIDGETS_VIEWREADOUT_H
#define OPENSWMMVIS_UI_WIDGETS_VIEWREADOUT_H

#include <QElapsedTimer>
#include <QPointer>
#include <QTimer>
#include <QWidget>

namespace openswmmvis::scene
{
class GlobeView;
} // namespace openswmmvis::scene

namespace openswmmvis::ui
{

/*!
 * \class ViewReadout
 * \brief See the file description.
 */
class ViewReadout : public QWidget
{
    Q_OBJECT

public:
    static constexpr int kLeft = 14;   ///< From the map's left edge.
    static constexpr int kBottom = 12; ///< From the map's bottom edge.
    static constexpr int kGap = 12;    ///< Between the parts.

    explicit ViewReadout(scene::GlobeView *view);

    /*! \brief True when the scale bar is drawn (Ortho and Plan, not at globe scale). */
    [[nodiscard]] bool showsScaleBar() const;
    /*! \brief The chip's text, empty when there is no chip. */
    [[nodiscard]] QString chipText() const;
    /*! \brief The attribution: the visible basemaps, and online terrain while it is the ground (or
     *         that it cannot be had). Empty without either. */
    [[nodiscard]] QString attribution() const;
    /*! \brief The chip's rectangle, empty when there is none. */
    [[nodiscard]] QRect chipRect() const;
    /*! \brief The scale bar's length and label, as drawn. */
    [[nodiscard]] int scaleBarPixels(QString *label = nullptr) const;

    /*! \brief An eye altitude in \p meters as the readout writes it, in SI or US units. */
    [[nodiscard]] static QString formatAltitude(double meters, bool metric);

protected:
    void paintEvent(QPaintEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    /*!
     * \brief Repaints the strip the readout is drawn in when its text changed, at most every
     *        kRefreshMs while the camera moves. A translucent child's repaint costs the whole
     *        window a raster pass, so a zoom that changes the altitude every frame paints the
     *        readout about ten times a second instead of sixty; the last change always lands.
     */
    void refresh();
    /*! \brief The strip everything is drawn in: the widget's bottom, its full width. */
    [[nodiscard]] QRect paintedStrip() const;
    [[nodiscard]] double metersPerPixel() const;
    [[nodiscard]] bool atGlobeScale() const;

    QPointer<scene::GlobeView> m_view;
    QString m_shown;              ///< What the last repaint was asked to show.
    QElapsedTimer m_sinceRepaint; ///< Since the last repaint the readout asked for.
    QTimer m_refreshTimer;        ///< Holds a change back until kRefreshMs have passed.
};

} // namespace openswmmvis::ui

#endif // OPENSWMMVIS_UI_WIDGETS_VIEWREADOUT_H
