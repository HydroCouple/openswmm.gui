/**
 * @file      aquifercolumnview.h
 * @brief     A soil column drawn to scale whose water table and base can be dragged.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SECTIONVIEW_AQUIFERCOLUMNVIEW_H
#define OPENSWMMVIS_SECTIONVIEW_AQUIFERCOLUMNVIEW_H
#include <QString>
#include <QWidget>

namespace openswmmvis::sectionview
{
/*! \brief Ground, unsaturated soil, water table, saturated soil and base of one aquifer zone.
 *
 *  Dragging the water table or the base previews the value (dragged()) and reports it once on
 *  release (edited()); Esc while dragging puts the old value back. The water table stays between
 *  the base and the ground, and the base below the water table. The fields beside the view set
 *  the same values, so the view takes no keyboard focus.
 */
class AquiferColumnView : public QWidget
{
    Q_OBJECT
public:
    enum class Handle { None, WaterTable, Base };
    explicit AquiferColumnView(QWidget *parent = nullptr);

    /*! \param thickness Column thickness (zs); not above zero draws nothing.
     *  \param water Water table height above the base.
     *  \param layers Unsaturated layers to mark, 0 for none.
     *  \param unit Length unit text. */
    void setColumn(double thickness, double water, int layers, const QString &unit);
    void setEditable(bool editable);
    [[nodiscard]] double thickness() const { return m_thickness; }
    [[nodiscard]] double water() const { return m_water; }
    /*! Widget y of a depth below ground. */
    [[nodiscard]] double yOfDepth(double depth) const;
    [[nodiscard]] QSize sizeHint() const override { return {372, 167}; }
    [[nodiscard]] QSize minimumSizeHint() const override { return {220, 140}; }

signals:
    void dragged(double thickness, double water);
    void edited(openswmmvis::sectionview::AquiferColumnView::Handle handle, double thickness,
                double water);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    [[nodiscard]] Handle handleAt(double y) const;
    [[nodiscard]] double step() const; ///< round dragged values to this
    double m_thickness = 0, m_water = 0;
    double m_startThickness = 0, m_startWater = 0;
    double m_extent = 1; ///< depth at the bottom of the scale
    int m_layers = 0;
    QString m_unit;
    bool m_editable = false;
    Handle m_drag = Handle::None;
};
} // namespace openswmmvis::sectionview
#endif
