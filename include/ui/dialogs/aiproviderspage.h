/**
 * @file aiproviderspage.h
 * @brief Preferences → AI providers: the user's connections, and the window that adds or edits one.
 * @details Views of AiConnections. Unlike the other pages, a change here is made at once: a key
 * goes straight into the key store and does not wait for Apply.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#pragma once
#include "ai/aiconnections.h"
#include <QDialog>
#include <QWidget>
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QRadioButton;
class QListWidget;
class QTreeWidget;

/** @brief The list of connections and what can be done with them. */
class AiProvidersPage : public QWidget
{
    Q_OBJECT
public:
    /** @brief Build the page. @param[in] connections Borrowed model; must outlive this.
     * @param[in] parent Optional owner. */
    explicit AiProvidersPage(openswmmvis::AiConnections *connections, QWidget *parent = nullptr);
signals:
    /** @brief The user asked to see the Network page, where Work offline is. */
    void networkRequested();

protected:
    void showEvent(QShowEvent *event) override;

private:
    void populate();
    void updateButtons();
    void showProblem(const QString &text);
    openswmmvis::AiConnection selected() const;
    void edit(const openswmmvis::AiConnection &connection);
    void removeSelected();
    openswmmvis::AiConnections *mConnections;
    QLabel *mNotice; ///< No key store, or Work offline.
    QLabel *mError;  ///< The selected connection's problem, or why the last action failed.
    QTreeWidget *mList;
    QLabel *mGrantsLabel;
    QListWidget *mGrants; ///< Extensions the user was asked about, for the selected connection.
    QPushButton *mEdit, *mTest, *mDefault, *mRemove;
};

/** @brief Adds or edits one connection. */
class AiConnectionDialog : public QDialog
{
    Q_OBJECT
public:
    /** @brief Build the window. @param[in] connections Borrowed model.
     * @param[in] connection Connection to edit; an empty id adds one. @param[in] parent Owner. */
    AiConnectionDialog(openswmmvis::AiConnections *connections,
                       const openswmmvis::AiConnection &connection, QWidget *parent = nullptr);

private:
    openswmmvis::AiConnection edited() const;
    void chooseProvider(int index);
    void refresh();
    void test();
    void save();
    openswmmvis::AiConnections *mConnections;
    openswmmvis::AiConnection mOriginal;
    bool mBusy = false; ///< Whether an answer is awaited.
    QFormLayout *mForm = nullptr;
    QComboBox *mProvider = nullptr, *mModel = nullptr;
    QLineEdit *mName = nullptr, *mAddress = nullptr, *mKey = nullptr, *mVariable = nullptr;
    QRadioButton *mStored = nullptr, *mEnvironment = nullptr, *mNone = nullptr;
    QLabel *mKeyHint = nullptr, *mResult = nullptr;
    QPushButton *mTest = nullptr, *mSave = nullptr; ///< mSave is made last.
};
