/**
 * @file      groundwaterdisplaypopup.h
 * @brief     "Groundwater display": the popup the profiles open from their Groundwater button or
 *            their color bar to style the water table, the saturation shading and the color bar.
 *            A view of the shared GroundwaterSectionStyle: every profile's popup shows the same.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_UI_WIDGETS_GROUNDWATERDISPLAYPOPUP_H
#define OPENSWMMVIS_UI_WIDGETS_GROUNDWATERDISPLAYPOPUP_H

#include <QFrame>
#include <QPointer>
#include <QVector>

class GroundwaterSectionStyle;
class QAbstractButton;
class QButtonGroup;
class QCheckBox;
class QDoubleSpinBox;
class QLabel;

class GroundwaterDisplayPopup : public QFrame
{
    Q_OBJECT
public:
    /*!
     * @param[in] style The style edited (borrowed).
     * @param[in] alongPipes A 1D path's popup, which says where its values come from.
     */
    GroundwaterDisplayPopup(GroundwaterSectionStyle *style, bool alongPipes,
                            QWidget *parent = nullptr);

    /*! \brief Open under \p anchor's bottom-left corner, kept on its screen. */
    void popUpBelow(QWidget *anchor);
    /*! \brief Open with its top-left corner at \p global, kept on the screen. */
    void popUpAt(const QPoint &global);

protected:
    void changeEvent(QEvent *event) override;

private:
    void build(bool alongPipes);
    void restyle();
    void syncFromStyle();

    QPointer<GroundwaterSectionStyle> m_style;
    QFrame *m_card = nullptr;
    QCheckBox *m_showTable = nullptr;
    QButtonGroup *m_tableColors = nullptr;
    QButtonGroup *m_dash = nullptr;
    QCheckBox *m_shade = nullptr;
    QButtonGroup *m_maps = nullptr;
    QDoubleSpinBox *m_from = nullptr;
    QDoubleSpinBox *m_to = nullptr;
    QCheckBox *m_reverse = nullptr;
    QButtonGroup *m_classes = nullptr;
    QCheckBox *m_showBar = nullptr;
    QButtonGroup *m_barPlace = nullptr;
    QVector<QLabel *> m_headings;
    QVector<QWidget *> m_segments; ///< segmented-control frames
    QLabel *m_note = nullptr;
    bool m_restyling = false;
};

#endif // OPENSWMMVIS_UI_WIDGETS_GROUNDWATERDISPLAYPOPUP_H
