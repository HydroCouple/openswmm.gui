/**
 * @file      registryconsentdialog.cpp
 * @brief     The question asked before the plugin catalogue is first requested.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/registryconsentdialog.h"

#include <QDesktopServices>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

RegistryConsentDialog::RegistryConsentDialog(const QString &indexUrl, bool isDefaultAddress,
                                             QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Look for plugins online?"));
    setObjectName(QStringLiteral("RegistryConsentDialog"));

    auto *outer = new QVBoxLayout(this);
    outer->setSpacing(12);

    auto *intro = new QLabel(tr("SWMMVis can download the HydroCouple catalogue of components, "
                                "plugins and assistant skills, so you can browse them here."),
                             this);
    intro->setWordWrap(true);
    outer->addWidget(intro);

    // The host comes from an address the user may have typed, so it is shown as plain text.
    const QString host = QUrl(indexUrl).host();
    auto *box = new QFrame(this);
    box->setFrameShape(QFrame::StyledPanel);
    auto *boxLayout = new QVBoxLayout(box);
    boxLayout->addWidget(new QLabel(tr("<b>What is sent</b>"), box));
    auto *sent = new QLabel(box);
    sent->setObjectName(QStringLiteral("registryConsentWhatIsSent"));
    sent->setTextFormat(Qt::PlainText);
    sent->setWordWrap(true);
    boxLayout->addWidget(sent);
    sent->setText(
        (isDefaultAddress
               ? tr("A request for the catalogue, a public file at %1 which GitHub hosts, and "
                    "one for its signature if this copy of SWMMVis checks it.")
                     .arg(host)
               : tr("A request for the catalogue at %1, the address set in Preferences, and one "
                    "for its signature if this copy of SWMMVis checks it.")
                     .arg(host))
        + QLatin1Char(' ')
        + tr("They carry no account and no identifier, and nothing about you, your computer or "
             "your models. Like any web request, each shows that host your IP address."));
    outer->addWidget(box);

    auto *change = new QLabel(
        tr("You can change this at any time in Preferences, Network. "
           "<a href=\"https://github.com/HydroCouple/openswmm.gui/blob/swmm6_gui/PRIVACY.md\">"
           "Privacy statement</a>"),
        this);
    change->setWordWrap(true);
    // Opens the web browser, and only when the link is clicked.
    connect(change, &QLabel::linkActivated, this,
            [](const QString &link) { QDesktopServices::openUrl(QUrl(link)); });
    outer->addWidget(change);

    // A plain row, so the three answers keep this order on every platform.
    auto *buttons = new QHBoxLayout;
    buttons->addStretch();
    auto *notNow = new QPushButton(tr("Not now"), this);
    auto *daily = new QPushButton(tr("Check daily"), this);
    auto *now = new QPushButton(tr("Check now"), this);
    for (auto *button : {notNow, daily, now})
        buttons->addWidget(button);
    notNow->setObjectName(QStringLiteral("registryConsentNotNow"));
    daily->setObjectName(QStringLiteral("registryConsentDaily"));
    now->setObjectName(QStringLiteral("registryConsentNow"));
    // Enter must not send a request the user did not choose.
    notNow->setDefault(true);
    now->setAutoDefault(false);
    daily->setAutoDefault(false);
    outer->addLayout(buttons);

    connect(notNow, &QPushButton::clicked, this, &QDialog::reject);
    connect(daily, &QPushButton::clicked, this, [this] {
        m_choice = Choice::CheckDaily;
        accept();
    });
    connect(now, &QPushButton::clicked, this, [this] {
        m_choice = Choice::CheckNow;
        accept();
    });
    setMinimumWidth(460);
}

RegistryConsentDialog::Choice RegistryConsentDialog::ask(const QString &indexUrl,
                                                          bool isDefaultAddress, QWidget *parent)
{
    RegistryConsentDialog dialog(indexUrl, isDefaultAddress, parent);
    dialog.exec();
    return dialog.choice();
}
