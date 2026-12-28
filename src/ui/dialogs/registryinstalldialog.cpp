/**
 * @file      registryinstalldialog.cpp
 * @brief     The window an installation from the plugin catalogue goes through.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/registryinstalldialog.h"

#include "ui/dialogs/dialoglayoutwatcher.h"

#include <QCheckBox>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QProgressBar>
#include <QPushButton>
#include <QStackedWidget>
#include <QUrl>
#include <QVBoxLayout>

using openswmmvis::RegistryInstaller;

namespace
{
/// A label for text an author wrote: shown as plain text, never read as markup.
QLabel *plain(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return label;
}

/// The first few of a list of file names, then how many more there are.
QString someOf(const QStringList &names)
{
    const int shown = 4;
    auto text = names.mid(0, shown).join(QStringLiteral(", "));
    if (names.size() > shown)
        text += RegistryInstallDialog::tr(" and %n more", nullptr, int(names.size()) - shown);
    return text;
}
} // namespace

RegistryInstallDialog::RegistryInstallDialog(RegistryInstaller *installer,
                                             const RegistryInstaller::Plan &plan,
                                             const QString &tierLabel, const QString &tierDescription,
                                             QWidget *parent)
    : QDialog(parent), m_installer(installer), m_plan(plan)
{
    setObjectName(QStringLiteral("RegistryInstallDialog"));
    // Each installation starts at the first page, never at the one the last installation ended on.
    setProperty(openswmmvis::ui::kNoLayoutPersistenceProp, true);
    setWindowTitle(tr("Install plugin"));
    setMinimumWidth(560);

    auto *outer = new QVBoxLayout(this);
    m_pages = new QStackedWidget(this);
    m_pages->setObjectName(QStringLiteral("registryInstallPages"));
    m_pages->addWidget(buildBeforePage(tierLabel, tierDescription));
    m_pages->addWidget(buildWorkingPage());
    m_pages->addWidget(buildConsentPage());
    m_pages->addWidget(buildOutcomePage());
    outer->addWidget(m_pages);

    connect(m_installer, &RegistryInstaller::stepChanged, this, [this](RegistryInstaller::Step step) {
        m_step->setText(tr("Step %1 of 8: %2").arg(int(step)).arg(RegistryInstaller::stepName(step)));
    });
    connect(m_installer, &RegistryInstaller::downloadProgress, this, [this](qint64 received, qint64 total) {
        m_progress->setRange(0, 1000);
        m_progress->setValue(total > 0 ? int(1000.0 * double(received) / double(total)) : 0);
    });
    connect(m_installer, &RegistryInstaller::awaitingConsent, this, &RegistryInstallDialog::showConsent);
    connect(m_installer, &RegistryInstaller::finished, this, &RegistryInstallDialog::showOutcome);
}

QWidget *RegistryInstallDialog::buildBeforePage(const QString &tierLabel, const QString &tierDescription)
{
    const auto &component = m_plan.component;
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setSpacing(12);

    auto *title = plain(tr("Install %1 %2?").arg(component.caption, component.version), page);
    auto font = title->font();
    font.setBold(true);
    font.setPointSizeF(font.pointSizeF() * 1.15);
    title->setFont(font);
    layout->addWidget(title);

    auto *facts = new QFormLayout;
    facts->setObjectName(QStringLiteral("registryInstallFacts"));
    facts->addRow(tr("Author"), plain(component.vendor, page));
    facts->addRow(tr("Source"), plain(component.repository, page));
    facts->addRow(tr("Checked how far"),
                  plain(QStringLiteral("%1. %2").arg(tierLabel, tierDescription), page));
    facts->addRow(tr("License"), plain(component.license, page));
    if (!m_plan.replaces.isEmpty())
        facts->addRow(tr("Replaces"), plain(tr("Version %1, which is installed now").arg(
                                                m_plan.replaces.join(QStringLiteral(", "))),
                                            page));
    facts->addRow(tr("Download"),
                  plain(tr("%n file(s), %1 in all", nullptr, int(m_plan.downloads.size()))
                            .arg(QLocale().formattedDataSize(m_plan.bytes)),
                        page));
    layout->addLayout(facts);

    if (component.tier == QLatin1String("community")) {
        auto *warning = plain(tr("Nobody at the HydroCouple Foundation reviewed this plugin's code. "
                                 "Its author and its listing were reviewed, and that is all."),
                              page);
        warning->setObjectName(QStringLiteral("registryInstallCommunityWarning"));
        layout->addWidget(warning);
    }
    for (const auto &sentence : m_plan.leftOut)
        layout->addWidget(plain(sentence, page));

    auto *box = new QFrame(page);
    box->setFrameShape(QFrame::StyledPanel);
    auto *boxLayout = new QVBoxLayout(box);
    boxLayout->addWidget(new QLabel(tr("<b>What is sent</b>"), box));
    auto *sent = plain(tr("A request for each file to github.com, which hands it on to GitHub's release "
                          "servers. The requests carry no account and no identifier, and nothing about "
                          "you, your computer or your models. Like any web request, each shows GitHub "
                          "your IP address, and here also which plugin is being fetched."),
                       box);
    sent->setObjectName(QStringLiteral("registryInstallWhatIsSent"));
    boxLayout->addWidget(sent);
    layout->addWidget(box);

    auto *next = plain(tr("The download is checked against the signed catalogue and unpacked without "
                          "running anything. You are then shown what it holds and asked again before "
                          "it is installed."),
                       page);
    layout->addWidget(next);
    layout->addStretch();

    auto *buttons = new QHBoxLayout;
    buttons->addStretch();
    auto *cancel = new QPushButton(tr("Cancel"), page);
    cancel->setObjectName(QStringLiteral("registryInstallCancel"));
    auto *proceed = new QPushButton(tr("Download and check"), page);
    proceed->setObjectName(QStringLiteral("registryInstallProceed"));
    // Enter must not start a download.
    cancel->setDefault(true);
    proceed->setAutoDefault(false);
    buttons->addWidget(cancel);
    buttons->addWidget(proceed);
    layout->addLayout(buttons);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(proceed, &QPushButton::clicked, this, [this] {
        m_pages->setCurrentIndex(1);
        if (!m_installer->start(m_plan.component.id))
            showOutcome(false, m_installer->message());
    });
    return page;
}

QWidget *RegistryInstallDialog::buildWorkingPage()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    m_step = new QLabel(page);
    m_step->setObjectName(QStringLiteral("registryInstallStep"));
    m_progress = new QProgressBar(page);
    m_progress->setObjectName(QStringLiteral("registryInstallProgress"));
    m_progress->setRange(0, 0);
    layout->addWidget(m_step);
    layout->addWidget(m_progress);
    layout->addStretch();
    auto *buttons = new QHBoxLayout;
    buttons->addStretch();
    auto *cancel = new QPushButton(tr("Cancel"), page);
    cancel->setObjectName(QStringLiteral("registryInstallStop"));
    buttons->addWidget(cancel);
    layout->addLayout(buttons);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    return page;
}

QWidget *RegistryInstallDialog::buildConsentPage()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setSpacing(12);
    layout->addWidget(new QLabel(tr("<b>It passed the checks. This is what it holds:</b>"), page));
    m_contents = plain(QString(), page);
    m_contents->setObjectName(QStringLiteral("registryInstallContents"));
    layout->addWidget(m_contents);
    m_secondAsk = new QCheckBox(tr("I understand that nobody reviewed this plugin's code, and I want "
                                   "to install it"),
                                page);
    m_secondAsk->setObjectName(QStringLiteral("registryInstallSecondAsk"));
    const bool community = m_plan.component.tier == QLatin1String("community");
    m_secondAsk->setVisible(community);
    layout->addWidget(m_secondAsk);
    layout->addStretch();

    auto *buttons = new QHBoxLayout;
    buttons->addStretch();
    auto *cancel = new QPushButton(tr("Do not install"), page);
    cancel->setObjectName(QStringLiteral("registryInstallDecline"));
    m_confirm = new QPushButton(tr("Install"), page);
    m_confirm->setObjectName(QStringLiteral("registryInstallConfirm"));
    cancel->setDefault(true);
    m_confirm->setAutoDefault(false);
    buttons->addWidget(cancel);
    buttons->addWidget(m_confirm);
    layout->addLayout(buttons);
    // A Community plugin is asked about twice: here, the box must be ticked first.
    m_confirm->setEnabled(!community);
    connect(m_secondAsk, &QCheckBox::toggled, m_confirm, &QPushButton::setEnabled);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_confirm, &QPushButton::clicked, this, [this] { m_installer->confirm(); });
    return page;
}

QWidget *RegistryInstallDialog::buildOutcomePage()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    m_outcome = plain(QString(), page);
    m_outcome->setObjectName(QStringLiteral("registryInstallOutcome"));
    layout->addWidget(m_outcome);
    layout->addStretch();
    auto *buttons = new QHBoxLayout;
    buttons->addStretch();
    auto *close = new QPushButton(tr("Close"), page);
    close->setObjectName(QStringLiteral("registryInstallClose"));
    close->setDefault(true);
    buttons->addWidget(close);
    layout->addLayout(buttons);
    connect(close, &QPushButton::clicked, this, [this] {
        if (m_installed)
            accept();
        else
            QDialog::reject();
    });
    return page;
}

void RegistryInstallDialog::showConsent()
{
    const auto &contents = m_installer->contents();
    QStringList lines;
    lines << tr("%n file(s), %1 unpacked.", nullptr, contents.files)
                 .arg(QLocale().formattedDataSize(contents.bytes));
    if (!contents.nativeFiles.isEmpty())
        lines << tr("Native code (%1). Once loaded it runs with your own rights on this computer, "
                    "as SWMMVis itself does: it can read and change your files.")
                     .arg(someOf(contents.nativeFiles));
    if (!contents.pythonFiles.isEmpty())
        lines << tr("Python code (%1). SWMMVis does not run it.").arg(someOf(contents.pythonFiles));
    if (!contents.scripts.isEmpty())
        lines << tr("Scripts (%1). SWMMVis does not run them, now or later.").arg(someOf(contents.scripts));
    if (!contents.skills.isEmpty())
        lines << tr("Assistant skills (%1). A skill is text that an AI assistant follows, using "
                    "the tools and files you have given that assistant.")
                     .arg(someOf(contents.skills));
    if (contents.nativeFiles.isEmpty() && contents.pythonFiles.isEmpty() && contents.scripts.isEmpty() &&
        contents.skills.isEmpty())
        lines << tr("Data files only. Nothing in it is code.");
    lines << tr("The program it attaches to uses it from that program's next start. It can be "
                "removed from the Plugins window.");
    m_contents->setText(lines.join(QStringLiteral("\n\n")));
    m_pages->setCurrentIndex(2);
}

void RegistryInstallDialog::showOutcome(bool ok, const QString &message)
{
    m_installed = ok;
    m_outcome->setText(message);
    m_pages->setCurrentIndex(3);
}

void RegistryInstallDialog::reject()
{
    // Closing the window at any point before the last step installs nothing.
    if (m_installer->busy()) {
        m_installer->disconnect(this);
        m_installer->cancel();
    }
    QDialog::reject();
}
