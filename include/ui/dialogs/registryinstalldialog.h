/**
 * @file      registryinstalldialog.h
 * @brief     The window an installation from the plugin catalogue goes through.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 *
 * Four pages in order: what will be fetched and from where (nothing is requested before the
 * user presses Download and check); progress; what the checked package holds, with the
 * question whether to install it; and the outcome. The window only shows and asks. Every
 * check is made by RegistryInstaller, which this window drives and does not own.
 */
#pragma once

#include "plugins/registryinstaller.h"

#include <QDialog>

class QCheckBox;
class QLabel;
class QProgressBar;
class QPushButton;
class QStackedWidget;

class RegistryInstallDialog : public QDialog
{
    Q_OBJECT
public:
    /// `tierLabel` and `tierDescription` are the catalogue's words for the listing's tier.
    RegistryInstallDialog(openswmmvis::RegistryInstaller *installer,
                          const openswmmvis::RegistryInstaller::Plan &plan, const QString &tierLabel,
                          const QString &tierDescription, QWidget *parent = nullptr);
    /// True once the component was installed.
    bool installed() const { return m_installed; }

    void reject() override;

private:
    QWidget *buildBeforePage(const QString &tierLabel, const QString &tierDescription);
    QWidget *buildWorkingPage();
    QWidget *buildConsentPage();
    QWidget *buildOutcomePage();
    void showConsent();
    void showOutcome(bool ok, const QString &message);

    openswmmvis::RegistryInstaller *m_installer; ///< Borrowed.
    openswmmvis::RegistryInstaller::Plan m_plan;
    bool m_installed = false;
    QStackedWidget *m_pages = nullptr;
    QLabel *m_step = nullptr;
    QProgressBar *m_progress = nullptr;
    QLabel *m_contents = nullptr;
    QCheckBox *m_secondAsk = nullptr;
    QPushButton *m_confirm = nullptr;
    QLabel *m_outcome = nullptr;
};
