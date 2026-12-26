/**
 * @file      culvertcodedialog.h
 * @brief     The culvert code chooser: every FHWA HDS-5 inlet code as a drawn tile under its
 *            family heading, its HDS-5 source and inlet described beside a large preview.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Opened from a conduit's Culvert Code cell (Properties or the Attribute Table). It only chooses:
 * OK hands selectedCode() back to the caller, which writes it the way that cell always has, so
 * undo and multi-selection stay with the caller. Codes whose HDS-5 chart is for a barrel like the
 * conduit's are drawn normally, the rest dimmed but still selectable (culvertCodeSuitsShape()).
 * Named, so DialogLayoutWatcher keeps its size and splitter between openings.
 * Workplan: workplans/CULVERT_CODE_EDITOR_2026-12-06.md
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef OPENSWMMVIS_UI_DIALOGS_CULVERTCODEDIALOG_H
#define OPENSWMMVIS_UI_DIALOGS_CULVERTCODEDIALOG_H

#include <QDialog>

#include "ui/properties/culvertconduit.h"

class QLabel;
class QListView;
class QPushButton;
class QSplitter;
class QAbstractListModel;

namespace openswmmvis::ui
{

class CulvertCodePreview;

class CulvertCodeDialog : public QDialog
{
    Q_OBJECT

public:
    /*! Roles of the palette's model, beside Qt::DisplayRole (the tile's or heading's text) and
     *  Qt::ToolTipRole (the code's full label). */
    enum Role {
        CodeRole = Qt::UserRole + 1, ///< int: 0..57 on a tile, -1 on a heading
        HeadingRole,                 ///< bool: a family heading row
        SuitedRole                   ///< bool: the code's HDS-5 chart is for the conduit's barrel
    };

    /*! Opens on @p code (0: no culvert; -1: none chosen yet, for conduits whose codes differ, and
     *  OK waits for a tile) for @p conduit. */
    explicit CulvertCodeDialog(int code, const CulvertConduit &conduit = {},
                               QWidget *parent = nullptr);

    /*! @return The code chosen in the palette: the opening code until another tile is chosen. */
    [[nodiscard]] int selectedCode() const { return m_code; }

private:
    void showCode(int code);
    [[nodiscard]] QString details(int code) const;

    CulvertConduit m_conduit;
    int m_code = 0;
    QAbstractListModel *m_model = nullptr;
    QListView *m_palette = nullptr;
    QLabel *m_details = nullptr;
    CulvertCodePreview *m_preview = nullptr;
    QSplitter *m_splitter = nullptr;
    QPushButton *m_ok = nullptr;
};

} // namespace openswmmvis::ui

#endif // OPENSWMMVIS_UI_DIALOGS_CULVERTCODEDIALOG_H
