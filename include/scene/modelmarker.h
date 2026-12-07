/**
 * @file      modelmarker.h
 * @brief     The model marker's card at globe scale (3D globe viewer design spec section 10).
 * @details   While the model is under 24 px on screen, SceneOverlayWidget draws a dot, a ring and a
 *            leader at the model's place, and this card sits at the leader's end: the project name,
 *            its latitude and longitude, and a "Fly to model" button. The card is a widget of its own
 *            so the button takes focus and clicks; the overlay under it passes the mouse through.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_MODELMARKER_H
#define OPENSWMMVIS_SCENE_MODELMARKER_H

#include <QPushButton>
#include <QWidget>

namespace openswmmvis::scene
{

/*!
 * \class ModelMarker
 * \brief The card beside the model's place; see the file description.
 */
class ModelMarker : public QWidget
{
    Q_OBJECT

public:
    static constexpr double kRadius = 10.0;  ///< Card corner radius.
    static constexpr int kPadX = 12;         ///< Card padding, left and right.
    static constexpr int kPadY = 10;         ///< Card padding, top and bottom.
    static constexpr int kRowGap = 6;        ///< Between rows.
    static constexpr int kButtonHeight = 28; ///< "Fly to model".
    static constexpr int kLeaderGap = 9;     ///< Leader end to the card's left edge.
    static constexpr int kLeaderToTop = 25;  ///< Card top above the leader's end.

    explicit ModelMarker(QWidget *parent = nullptr);

    /*! \brief The project name and the model's center, longitude and latitude in degrees. */
    void setModel(const QString &name, const QPointF &lonLat);
    /*! \brief The coordinates as the card shows them, e.g. "39.7400° N 105.0000° W". */
    [[nodiscard]] static QString formatLonLat(const QPointF &lonLat);
    /*! \brief The card's rectangle in this widget (inside the shadow margin). */
    [[nodiscard]] QRect cardRect() const;
    /*! \brief Moves the widget so its card starts at the leader's end \p leaderEnd (parent pixels). */
    void placeAtLeader(const QPointF &leaderEnd);
    /*! \brief The button. */
    [[nodiscard]] QPushButton *flyButton() const { return m_fly; }

    [[nodiscard]] QSize sizeHint() const override;

signals:
    /*! \brief "Fly to model" was pressed. */
    void flyRequested();

protected:
    void paintEvent(QPaintEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    void relayout();

    QString m_name;
    QString m_coordinates;
    QPushButton *m_fly = nullptr;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_MODELMARKER_H
