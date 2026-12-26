/**
 * @file      sunpopover.h
 * @brief     3D globe viewer R38: the sun popover of the view controls (owner 2026-12-08).
 * @details   Opens from the Sun button, right edges aligned, 8 above the mode row: the terrain
 *            popover's card (252 wide, padding 12, radius 10, raised, 1 px border, shadow) with
 *            five 26-high rows 8 apart: the header ("Sun", a Reset link at the right), Azimuth
 *            (0 to 359 degrees), Altitude (0 to 90 degrees), Shading (0 to 100 %) and Brightness
 *            (50 to 150 %). It edits the application's lighting preferences (PreferencesManager,
 *            the model Preferences ▸ 3D View ▸ Lighting edits too) live, and follows their
 *            changes. Reset puts R30's sun and full brightness back. Esc or a press outside
 *            closes it.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_UI_WIDGETS_SUNPOPOVER_H
#define OPENSWMMVIS_UI_WIDGETS_SUNPOPOVER_H

#include <QPointer>
#include <QWidget>

class QAbstractButton;
class QSlider;

namespace openswmmvis::ui
{

/*!
 * \class SunPopover
 * \brief The sun popover: a child of the map, shown above the view controls' row.
 */
class SunPopover : public QWidget
{
    Q_OBJECT

public:
    static constexpr int kWidth = 252;     ///< Card width, as the terrain popover's.
    static constexpr int kPadding = 12;    ///< Card padding.
    static constexpr int kRadius = 10;     ///< Card corner radius.
    static constexpr int kRowHeight = 26;  ///< Every row.
    static constexpr int kRowGap = 8;      ///< Between rows.
    static constexpr int kLabelWidth = 86; ///< The slider rows' label.
    static constexpr int kValueWidth = 40; ///< The slider rows' value, right-aligned.
    static constexpr int kGapAbove = 8;    ///< Between the card and the row it opens above.
    static constexpr int kRows = 5;        ///< Header, Azimuth, Altitude, Shading, Brightness.
    static constexpr int kHeight = 2 * kPadding + kRows * kRowHeight + (kRows - 1) * kRowGap;

    enum Row { Header = 0, Azimuth = 1, Altitude = 2, Shading = 3, Brightness = 4 };

    explicit SunPopover(QWidget *map);

    /*! \brief Shows the card with its right edge on \p rowRect's and kGapAbove above it. */
    void openAbove(const QRect &rowRect);
    /*! \brief Hides the card; emits closed() when it was shown. */
    void dismiss();
    /*! \brief A press on this widget (the button that opened the popover) does not close it. */
    void setPassThrough(QWidget *widget) { m_passThrough = widget; }

    /*! \brief The card, in this widget's coordinates. */
    [[nodiscard]] QRect cardRect() const;
    /*! \brief Row \p row's rect inside the card's padding, in this widget's coordinates. */
    [[nodiscard]] QRect rowRect(int row) const;
    [[nodiscard]] QString labelText(int row) const;
    /*! \brief The slider rows' value text ("315°", "65 %"); empty for the header. */
    [[nodiscard]] QString valueText(int row) const;
    /*! \brief The slider of row \p row; null for the header. */
    [[nodiscard]] QSlider *slider(int row) const;
    /*! \brief The header's Reset link. */
    [[nodiscard]] QAbstractButton *resetButton() const { return m_reset; }

signals:
    void closed();

protected:
    void paintEvent(QPaintEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void syncFromModel();
    void relayout();

    QPointer<QWidget> m_map;
    QPointer<QWidget> m_passThrough;
    QSlider *m_sliders[kRows] = {}; ///< By row; none for the header.
    QAbstractButton *m_reset = nullptr;
    bool m_syncing = false;
    bool m_filtering = false;
};

} // namespace openswmmvis::ui

#endif // OPENSWMMVIS_UI_WIDGETS_SUNPOPOVER_H
