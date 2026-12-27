/**
 * @file      registryconsentdialog.h
 * @brief     The question asked before the plugin catalogue is first requested.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef REGISTRYCONSENTDIALOG_H
#define REGISTRYCONSENTDIALOG_H

#include <QDialog>

/**
 * @brief Says what a catalogue request sends and to whom, and takes one of three answers.
 * @note A view only: it makes no request and writes no setting. The caller acts on choice().
 */
class RegistryConsentDialog : public QDialog
{
    Q_OBJECT

public:
    /** @brief The user's answer. Closing the dialog any other way is NotNow. */
    enum class Choice { NotNow, CheckDaily, CheckNow };

    /**
     * @param[in] indexUrl The catalogue address a check would request; its host is named.
     * @param[in] isDefaultAddress True if that address is the one the project publishes.
     * @param[in] parent Optional QWidget owner.
     */
    RegistryConsentDialog(const QString &indexUrl, bool isDefaultAddress, QWidget *parent = nullptr);

    Choice choice() const { return m_choice; }

    /** @brief Show the question modally and return the answer. */
    static Choice ask(const QString &indexUrl, bool isDefaultAddress, QWidget *parent);

private:
    Choice m_choice = Choice::NotNow;
};

#endif // REGISTRYCONSENTDIALOG_H
