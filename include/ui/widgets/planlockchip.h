/**
 * @file      planlockchip.h
 * @brief     The chip at the map's top center while plan view is locked (design spec section 4).
 * @details   Height 30, fully round, `accentSoft` with a 1 px `accent` border and the overlay shadow:
 *            a lock glyph, "Plan view locked · grid north" ("Plan locked" on a map narrower than
 *            520), and a key cap with Lock Plan View's current shortcut. A click unlocks.
 *            P4.5: while unlocked the chip can offer the lock, "Lock plan view for editing?"
 *            ("Lock plan view?" when narrow); a click then asks for it (lockRequested()).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_UI_WIDGETS_PLANLOCKCHIP_H
#define OPENSWMMVIS_UI_WIDGETS_PLANLOCKCHIP_H

#include <QAbstractButton>
#include <QPointer>

namespace openswmmvis::scene
{
class SceneCameraModel;
} // namespace openswmmvis::scene

namespace openswmmvis::ui
{

/*!
 * \class PlanLockChip
 * \brief See the file description.
 */
class PlanLockChip : public QAbstractButton
{
    Q_OBJECT

public:
    static constexpr int kTop = 14;        ///< From the map's top edge.
    static constexpr int kHeight = 30;     ///< Chip height.
    static constexpr int kPadding = 12;    ///< Side padding.
    static constexpr int kGap = 8;         ///< Between parts.
    static constexpr int kGlyph = 15;      ///< Lock glyph.
    static constexpr int kNarrowMap = 520; ///< Below this map width the text shortens.
    static constexpr const char *kLockActionId = "view3d.lockPlan"; ///< Its shortcut is shown.

    PlanLockChip(QWidget *map, scene::SceneCameraModel *camera);

    /*! \brief Whether the chip offers the lock (P4.5); see setOffered(). */
    [[nodiscard]] bool isOffered() const { return m_offered; }
    /*!
     * \brief Offers the lock, or takes the offer away (P4 sub-plan R8).
     * \details The chip shows while plan view is locked or the lock is offered. Locking takes the
     *          offer away.
     */
    void setOffered(bool offered);

    /*! \brief The words shown, by the map's width. */
    [[nodiscard]] QString label() const;
    /*! \brief The key cap's text, empty without a shortcut. */
    [[nodiscard]] QString keyText() const;
    /*! \brief The chip's rectangle, in the map's coordinates. */
    [[nodiscard]] QRect chipRect() const;

    [[nodiscard]] QSize sizeHint() const override;

signals:
    /*! \brief The offer was taken: whoever offered it locks plan view. */
    void lockRequested();

protected:
    void paintEvent(QPaintEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    bool hitButton(const QPoint &pos) const override;

private:
    void relayout();
    void sync();

    QPointer<QWidget> m_map;
    QPointer<scene::SceneCameraModel> m_camera;
    bool m_offered = false;
};

} // namespace openswmmvis::ui

#endif // OPENSWMMVIS_UI_WIDGETS_PLANLOCKCHIP_H
