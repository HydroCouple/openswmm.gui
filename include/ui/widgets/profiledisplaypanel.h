/**
 * @file      profiledisplaypanel.h
 * @brief     The profile Display panel: one row per drawn element, opened in place.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#pragma once

#include <QJsonObject>
#include <QPointer>
#include <QStringList>
#include <QVector>
#include <QWidget>

class ProfileDisplayRow;
class ProfileElementModel;
class QLineEdit;
class QToolButton;
class QVBoxLayout;

/**
 * @brief A view on a ProfileElementModel: eye, swatch and name per row, grouped; a row opens in
 * place with only its own settings. Looks restyle every row at once.
 *
 * Children are named for tests and accessibility: "findRows", "resetLook", "lookButton" (menu
 * actions "look:<name>" and "saveLook"), rows "row:<id>" with "header", "eye", "swatch", "name",
 * "note" and, when open, "editor" holding "color:#rrggbb", "customColor", "width:<px>",
 * "pattern:<solid|dashed|dotted>", "opacity", "time:<exact|hold>", "autoRange", "rangeMin",
 * "rangeMax", "more" and "remove"; group labels "group:<group>".
 */
class ProfileDisplayPanel : public QWidget
{
    Q_OBJECT
public:
    struct Look {
        QString name;
        QJsonObject style; ///< ProfileElementModel::applyStyle shape
    };

    explicit ProfileDisplayPanel(QWidget *parent = nullptr);

    /** @brief Show \p model's rows (not owned; must outlive the panel or be replaced first). */
    void setModel(ProfileElementModel *model);
    [[nodiscard]] ProfileElementModel *model() const;

    /**
     * @brief The looks to offer and what Reset applies.
     * @param[in] kind Names this profile kind's saved looks ("section", "network").
     * @param[in] builtIn Built-in looks in menu order.
     * @param[in] resetStyle Style with visibility applied by Reset.
     */
    void setLooks(const QString &kind, const QVector<Look> &builtIn, const QJsonObject &resetStyle);
    /** @brief Apply a built-in or saved look by name; false if there is none by that name. */
    bool applyLook(const QString &name);
    /** @brief Save the rows' current style as this user's look \p name (replacing one of that name). */
    bool saveCurrentLook(const QString &name);
    /** @brief Apply the reset style (Standard and the default visibility). */
    void reset();
    /** @brief This user's saved looks of \p kind, by name. */
    [[nodiscard]] static QStringList savedLookNames(const QString &kind);

    /** @brief Open \p id's row (closing any other) and scroll to it; empty closes all. */
    void selectElement(const QString &id);
    [[nodiscard]] QString selectedElement() const;

    /** @brief Add an owner's control at the panel's foot (Add scalar, All properties, ...). */
    void addFooterWidget(QWidget *widget);

signals:
    /** @brief A row's extra-settings button (Element::moreLabel) was pressed. */
    void moreRequested(const QString &id, QWidget *anchor);
    /** @brief A removable row's Remove was pressed. */
    void removeRequested(const QString &id);

private:
    void rebuildRows();
    void refreshRows();
    void applyFilter();
    void rebuildLookMenu();
    [[nodiscard]] static QJsonObject savedLooks(const QString &kind);

    QPointer<ProfileElementModel> m_model;
    QLineEdit *m_find = nullptr;
    QToolButton *m_lookButton = nullptr;
    QWidget *m_rowsHost = nullptr;
    QVBoxLayout *m_rowsLayout = nullptr;
    QVBoxLayout *m_footerLayout = nullptr;
    QVector<ProfileDisplayRow *> m_rows;
    QVector<QWidget *> m_groupLabels; ///< parallel to the first row of each group
    QString m_selected;
    QString m_kind;
    QVector<Look> m_builtIn;
    QJsonObject m_resetStyle;
    QVector<QMetaObject::Connection> m_modelConnections;
};
