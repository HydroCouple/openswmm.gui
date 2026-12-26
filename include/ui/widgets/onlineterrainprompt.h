/**
 * @file      onlineterrainprompt.h
 * @brief     The question at the map's top center: show online terrain?
 * @details   Shown while TerrainDisplayModel::onlineOffered(): the document has no ground of its
 *            own and the user has not said whether to download one. It says where the area viewed
 *            is sent, on every map width (the text wraps, it is never shortened). "Show" sets the
 *            Online terrain preference to Always, "Not now" puts the question off until the
 *            application starts again. The preference is the only thing it writes: the document
 *            follows that, as it does when the user changes it in Preferences. It sits below the
 *            plan-lock chip's place, and looks like it.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_UI_WIDGETS_ONLINETERRAINPROMPT_H
#define OPENSWMMVIS_UI_WIDGETS_ONLINETERRAINPROMPT_H

#include <QPointer>
#include <QWidget>

class QLabel;
class QPushButton;

namespace openswmmvis::scene
{
class TerrainDisplayModel;
} // namespace openswmmvis::scene

namespace openswmmvis::ui
{

/*!
 * \class OnlineTerrainPrompt
 * \brief See the file description.
 */
class OnlineTerrainPrompt : public QWidget
{
    Q_OBJECT

public:
    explicit OnlineTerrainPrompt(QWidget *map);

    /*! \brief The document's terrain display, borrowed; null hides the question. */
    void setModel(scene::TerrainDisplayModel *model);

    [[nodiscard]] QPushButton *showButton() const { return m_show; }
    [[nodiscard]] QPushButton *notNowButton() const { return m_notNow; }

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void sync();
    void relayout();
    void applyTheme();

    QPointer<QWidget> m_map;
    QPointer<scene::TerrainDisplayModel> m_model;
    QLabel *m_text = nullptr;
    QPushButton *m_show = nullptr;
    QPushButton *m_notNow = nullptr;
};

} // namespace openswmmvis::ui

#endif // OPENSWMMVIS_UI_WIDGETS_ONLINETERRAINPROMPT_H
