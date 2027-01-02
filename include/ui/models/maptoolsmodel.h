/**
 * @file      maptoolsmodel.h
 * @brief     Shared state of the map tool wheel: which tools it shows and where it sits.
 *
 * One model per main window; every map canvas shows a MapToolsOverlay view of it, so the tools,
 * whether they are shown and the position stay the same in every project window. The tools are the
 * main window's own QActions: checked state, shortcuts, tooltips and enabled state come from them.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_UI_MODELS_MAPTOOLSMODEL_H
#define OPENSWMMVIS_UI_MODELS_MAPTOOLSMODEL_H

#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QPointF>
#include <QString>

class QAction;

namespace openswmmvis::ui
{

/*! \brief One item on the tool wheel. */
struct MapToolEntry {
    /*! Non-empty: a family whose face is the last-used member and whose press lists the members
     *  (RibbonSplitButton family id, which also keys the persisted last-used member). Empty: one
     *  plain item. */
    QString family;
    /*! The item's action, or the family's members in menu order. Borrowed. */
    QList<QAction *> actions;
    /*! A family's name ("Add Node"): its item's name. Empty for a plain item. */
    QString label = {};
};

class MapToolsModel : public QObject
{
    Q_OBJECT

public:
    /*! \brief Read the visible and position settings saved by the last session. */
    explicit MapToolsModel(QObject *parent = nullptr);

    /*! \brief The tools shown on every ribbon tab. */
    void setCoreTools(const QList<MapToolEntry> &tools);
    QList<MapToolEntry> coreTools() const { return mCore; }

    /*!
     * \brief Tools added while ribbon tab @p context is current (empty list: none); @p title is
     * the tab's caption, shown as "<title> tools" over them.
     */
    void setContextTools(const QString &context, const QList<MapToolEntry> &tools,
                         const QString &title = {});
    /*! \brief The tools of the current context. */
    QList<MapToolEntry> contextTools() const { return mContextTools.value(mContext); }
    /*! \brief The current context's caption ("Model"), or empty. */
    QString contextTitle() const { return mContextTitles.value(mContext); }
    /*! \brief Every action of the core and of every context, each once, core first. */
    QList<QAction *> allActions() const;

    /*!
     * \brief The action of the map's active tool, as the main window mirrors it from the active
     * map (null before that, or for a tool without an action). The hub shows it: a checked latch
     * such as Edit Network is not a tool.
     */
    QAction *currentTool() const;
    /*! \brief Set by the main window whenever the active map's tool changes. */
    void setCurrentTool(QAction *tool);

    /*! \brief The current ribbon tab id. Emits toolsChanged() when the shown tools change. */
    void setContext(const QString &context);
    QString context() const { return mContext; }

    bool isVisible() const { return mVisible; }
    void setVisible(bool visible);

    /*!
     * @brief Where the wheel's hub rests, as fractions of the room the map leaves it: x 0 = left
     * edge, 1 = right edge; y 0 = top, 1 = bottom. The same fractions on every map, whatever its
     * size.
     */
    QPointF position() const { return mPosition; }
    /*! @brief Move the hub; both fractions are clamped to [0, 1]. */
    void setPosition(const QPointF &fractions);
    /*! @brief The first-run position: on the right edge, a quarter of the way down. */
    static QPointF defaultPosition() { return {1.0, 0.25}; }

signals:
    void toolsChanged();
    void currentToolChanged();
    void visibleChanged(bool visible);
    void positionChanged();

private:
    void save() const;

    QList<MapToolEntry> mCore;
    QHash<QString, QList<MapToolEntry>> mContextTools;
    QHash<QString, QString> mContextTitles;
    QString mContext;
    QPointer<QAction> mCurrentTool;
    bool mVisible = true;
    QPointF mPosition = defaultPosition();
};

} // namespace openswmmvis::ui

#endif // OPENSWMMVIS_UI_MODELS_MAPTOOLSMODEL_H
