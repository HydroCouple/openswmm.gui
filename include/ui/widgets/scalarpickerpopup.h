/**
 * @file      scalarpickerpopup.h
 * @brief     "Plot a scalar along the section": the 2D profile's popup, opened from its
 *            Add scalar button, that ticks the scalars drawn as tracks under the section.
 *            Three columns (surface results, groundwater, attributes) and a search box.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_UI_WIDGETS_SCALARPICKERPOPUP_H
#define OPENSWMMVIS_UI_WIDGETS_SCALARPICKERPOPUP_H

#include <QColor>
#include <QFrame>
#include <QSet>
#include <QVector>

class QLabel;
class QLineEdit;
class QSortFilterProxyModel;
class QStandardItem;
class QStandardItemModel;
class QTreeView;

class ScalarPickerPopup : public QFrame
{
    Q_OBJECT
public:
    /*! \brief The three groups, top to bottom. */
    enum Group { SurfaceResults = 0, Groundwater = 1, Attributes = 2 };
    /*! \brief One scalar on offer. */
    struct Entry {
        QString id;    ///< Unique: the source and the variable's key.
        QString label; ///< As listed and as the track's title.
        QString units; ///< Empty or "–" for a ratio.
        QString tag;   ///< "max", "static" or empty, shown beside the label.
        Group group = SurfaceResults;
    };

    explicit ScalarPickerPopup(QWidget *parent = nullptr);

    /*! \brief The scalars on offer and which are drawn; keeps the search text and the
     *         collapsed groups. The same scalars again only update the ticks. */
    void setEntries(const QVector<Entry> &entries, const QSet<QString> &drawn);
    /*! \brief Open under \p anchor's bottom-left corner, kept on its screen. */
    void popUpBelow(QWidget *anchor);

signals:
    /*! \brief The user ticked (\p on) or unticked the scalar \p id. */
    void toggled(const QString &id, bool on);

protected:
    void changeEvent(QEvent *event) override;

private:
    void rebuildList();
    void syncTicks();
    void fitToContents();
    void restyle();

    QVector<Entry> m_entries;
    QSet<QString> m_drawn;
    QFrame *m_card = nullptr;
    QLabel *m_count = nullptr;
    QLineEdit *m_search = nullptr;
    QTreeView *m_view = nullptr; ///< One scrolling list: a row per scalar under its group
    QStandardItemModel *m_model = nullptr;
    QSortFilterProxyModel *m_filter = nullptr;
    QLabel *m_empty = nullptr; ///< "No scalar matches the search." and the like
    bool m_restyling = false;
    bool m_syncing = false; ///< ticks being set from m_drawn, not by the user
};

#endif // OPENSWMMVIS_UI_WIDGETS_SCALARPICKERPOPUP_H
