/**
 * @file      terrainpopover.h
 * @brief     3D globe viewer P3: the terrain popover of the view controls (design spec section 3).
 * @details   Opens from the Terrain button, right edges aligned, 8 above the mode row: a 252-wide
 *            card (padding 12, radius 10, raised, 1 px border, shadow) with four 26-high rows
 *            8 apart: the header ("Terrain", the active terrain's name at the right or "(none)"),
 *            Exaggeration (1x to 50x), Opacity (0 to 100 %) and Hillshade (a toggle). The sliders
 *            and the toggle are the application's own, styled by the chrome style; the texts are
 *            painted in the overlay fonts. Changes apply to the TerrainDisplayModel live, and the
 *            model's changes show at once. Esc or a press outside closes it.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_UI_WIDGETS_TERRAINPOPOVER_H
#define OPENSWMMVIS_UI_WIDGETS_TERRAINPOPOVER_H

#include "scene/terraindisplaymodel.h"

#include <QPointer>
#include <QWidget>

class QCheckBox;
class QSlider;

namespace openswmmvis::ui
{

/*!
 * \class TerrainPopover
 * \brief The terrain popover: a child of the map, shown above the view controls' row.
 */
class TerrainPopover : public QWidget
{
    Q_OBJECT

public:
    static constexpr int kWidth = 252;     ///< Card width.
    static constexpr int kPadding = 12;    ///< Card padding.
    static constexpr int kRadius = 10;     ///< Card corner radius.
    static constexpr int kRowHeight = 26;  ///< Every row.
    static constexpr int kRowGap = 8;      ///< Between rows.
    static constexpr int kLabelWidth = 86; ///< The slider rows' label.
    static constexpr int kValueWidth = 40; ///< The slider rows' value, right-aligned.
    static constexpr int kGapAbove = 8;    ///< Between the card and the row it opens above.
    static constexpr int kRows = 4;        ///< Header, Exaggeration, Opacity, Hillshade.
    static constexpr int kHeight = 2 * kPadding + kRows * kRowHeight + (kRows - 1) * kRowGap;
    static constexpr int kToggleWidth = 30; ///< The hillshade toggle (refresh spec section 4).
    static constexpr int kToggleHeight = 16;

    enum Row { Header = 0, Exaggeration = 1, Opacity = 2, Hillshade = 3 };

    TerrainPopover(QWidget *map, scene::TerrainDisplayModel *model);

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
    /*! \brief The slider rows' value text ("3.0x", "45 %"); empty for the other rows. */
    [[nodiscard]] QString valueText(int row) const;
    /*! \brief The header's right text: the source's name, or "(none)". */
    [[nodiscard]] QString sourceText() const;

    [[nodiscard]] QSlider *exaggerationSlider() const { return m_exaggeration; }
    [[nodiscard]] QSlider *opacitySlider() const { return m_opacity; }
    [[nodiscard]] QCheckBox *hillshadeToggle() const { return m_hillshade; }
    [[nodiscard]] scene::TerrainDisplayModel *model() const { return m_model; }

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
    QPointer<scene::TerrainDisplayModel> m_model;
    QPointer<QWidget> m_passThrough;
    QSlider *m_exaggeration = nullptr;
    QSlider *m_opacity = nullptr;
    QCheckBox *m_hillshade = nullptr;
    bool m_syncing = false;
    bool m_filtering = false;
};

} // namespace openswmmvis::ui

#endif // OPENSWMMVIS_UI_WIDGETS_TERRAINPOPOVER_H
