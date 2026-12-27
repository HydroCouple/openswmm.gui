/**
 * @file      patchpreviewview.h
 * @brief     The Apply patch dialog's dry run preview (screen 04): the target's network in muted
 *            colors and a mark on each object of the patch, by its outcome.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Added or changed objects are drawn dashed in the added color, removed ones dashed in the
 * removed color, objects the target already holds get a grey ring, conflicts a ring with "!" and
 * resolved conflicts a ring with a check. Each kind also differs in line style or glyph, so none
 * rests on color alone. A legend runs along the bottom. When the check matched objects (screen
 * 18), a white diamond marks where the patch has each node, with a dashed grey line to its match
 * by location, dashed orange lines to the candidates of an ambiguous match and a dotted line to a
 * far ID match; the legend gains a row for them.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef PATCHPREVIEWVIEW_H
#define PATCHPREVIEWVIEW_H

#include "history/engineobjectdescriber.h"

#include <QPointer>
#include <QWidget>

namespace openswmmvis::history
{
class PatchApplyModel;
}

namespace openswmmvis::ui
{

class PatchPreviewView : public QWidget
{
    Q_OBJECT

public:
    explicit PatchPreviewView(QWidget *parent = nullptr);

    void setModel(history::PatchApplyModel *model);
    /// The target's network, drawn under the marks.
    void setNetwork(const history::NetworkSketch &network);
    /// "Dry run preview on Alt B".
    void setCaption(const QString &caption);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    void describe();

    QPointer<history::PatchApplyModel> mModel;
    history::NetworkSketch mNetwork;
    QString mCaption;
};

} // namespace openswmmvis::ui

#endif // PATCHPREVIEWVIEW_H
