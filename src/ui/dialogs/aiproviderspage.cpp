/**
 * @file aiproviderspage.cpp
 * @brief Preferences → AI providers.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "ui/dialogs/aiproviderspage.h"
#include "ui/theme/themehelpers.h"
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <iterator>
using openswmmvis::AiConnection;
using openswmmvis::AiConnections;
using openswmmvis::AiModel;
namespace theme = openswmmvis::ui::theme;
namespace
{
/** @brief A provider whose address is filled in. */
struct Provider
{
    const char *name;
    const char *connectionName; ///< Suggested name.
    AiConnection::Format format;
    const char *address;
    bool needsKey;
};
constexpr auto A = AiConnection::Format::Anthropic;
constexpr auto O = AiConnection::Format::OpenAiCompatible;
constexpr auto R = AiConnection::Format::OpenAiResponses;
/// Addresses from the providers' documentation, read December 27, 2026. The last is the user's own.
constexpr Provider kProviders[] = {
    {QT_TRANSLATE_NOOP("AiConnectionDialog", "Claude (Anthropic)"), "Claude", A,
     "https://api.anthropic.com/v1", true},
    {"OpenAI", "OpenAI", R, "https://api.openai.com/v1", true},
    {"Google Gemini", "Gemini", O, "https://generativelanguage.googleapis.com/v1beta/openai", true},
    {"Mistral", "Mistral", O, "https://api.mistral.ai/v1", true},
    {"Groq", "Groq", O, "https://api.groq.com/openai/v1", true},
    {"OpenRouter", "OpenRouter", O, "https://openrouter.ai/api/v1", true},
    {QT_TRANSLATE_NOOP("AiConnectionDialog", "Ollama, on this computer"), "Ollama", O,
     "http://localhost:11434/v1", false},
    {QT_TRANSLATE_NOOP("AiConnectionDialog", "LM Studio, on this computer"), "LM Studio", O,
     "http://localhost:1234/v1", false},
    {QT_TRANSLATE_NOOP("AiConnectionDialog", "Other, OpenAI-compatible"), "", O, "", true},
};
/** @brief The key store's name on this system. @return Name for a sentence. */
QString keyStoreName()
{
#if defined(Q_OS_MACOS)
    return QStringLiteral("macOS Keychain");
#elif defined(Q_OS_WIN)
    return QStringLiteral("Windows Credential Manager");
#else
    return AiProvidersPage::tr("the system's password store");
#endif
}
/** @brief Make a wrapping label. @param[in] text Text. @param[in] name Object name.
 * @param[in] parent Owner. @return Label. */
QLabel *note(const QString &text, const char *name, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setObjectName(QLatin1String(name));
    label->setWordWrap(true);
    return label;
}
}

AiProvidersPage::AiProvidersPage(AiConnections *connections, QWidget *parent)
    : QWidget(parent), mConnections(connections)
{
    setObjectName(QStringLiteral("aiProvidersPage"));
    auto *layout = new QVBoxLayout(this);
    mNotice = note({}, "aiNotice", this);
    mNotice->setTextFormat(Qt::RichText);
    mNotice->setMargin(8);
    layout->addWidget(mNotice);
    connect(mNotice, &QLabel::linkActivated, this, &AiProvidersPage::networkRequested);

    mList = new QTreeWidget(this);
    mList->setObjectName(QStringLiteral("aiConnections"));
    mList->setAccessibleName(tr("AI connections"));
    mList->setRootIsDecorated(false);
    mList->setHeaderLabels(
        {tr("Connection"), tr("Model"), tr("Key"), tr("Status"), tr("Tokens this month")});
    mList->header()->setStretchLastSection(false);
    layout->addWidget(mList, 1);

    auto *row = new QHBoxLayout;
    const auto button = [&](const QString &text, const char *name) {
        auto *made = new QPushButton(text, this);
        made->setObjectName(QLatin1String(name));
        row->addWidget(made);
        return made;
    };
    auto *add = button(tr("Add…"), "aiAdd");
    mEdit = button(tr("Edit…"), "aiEdit");
    mTest = button(tr("Test"), "aiTest");
    mDefault = button(tr("Make default"), "aiDefault");
    mRemove = button(tr("Remove…"), "aiRemove");
    row->addStretch();
    layout->addLayout(row);
    mError = note({}, "aiError", this);
    mError->setStyleSheet(theme::errorTextStyle());
    mError->hide();
    layout->addWidget(mError);
    mGrantsLabel = note({}, "aiGrantsLabel", this);
    mGrantsLabel->setTextFormat(Qt::PlainText);
    layout->addWidget(mGrantsLabel);
    mGrants = new QListWidget(this);
    mGrants->setObjectName(QStringLiteral("aiGrants"));
    mGrants->setAccessibleName(tr("Extensions allowed to use this connection"));
    mGrants->setMaximumHeight(90);
    layout->addWidget(mGrants);
    layout->addWidget(note(tr("SWMMVis sends a request only when you use a feature that needs one, "
                              "and only to the address shown. What you send is handled under that "
                              "provider's own terms, and the provider bills you. HydroCouple "
                              "receives nothing. Changes on this page are saved at once."),
                           "aiPrivacyNote", this));

    connect(add, &QPushButton::clicked, this, [this] { edit({}); });
    connect(mEdit, &QPushButton::clicked, this, [this] { edit(selected()); });
    connect(mList, &QTreeWidget::itemDoubleClicked, this, [this] { edit(selected()); });
    connect(mTest, &QPushButton::clicked, this, [this] {
        const auto connection = selected();
        mTest->setEnabled(false);
        mList->currentItem()->setText(3, tr("Testing…"));
        // The result arrives as the connection's status.
        mConnections->test(connection, {}, this,
                           [this](const QList<AiModel> &, const QString &) { populate(); });
    });
    connect(mDefault, &QPushButton::clicked, this,
            [this] { mConnections->setDefault(selected().id); });
    connect(mRemove, &QPushButton::clicked, this, &AiProvidersPage::removeSelected);
    connect(mList, &QTreeWidget::currentItemChanged, this, &AiProvidersPage::updateButtons);
    connect(mGrants, &QListWidget::itemChanged, this, [this](QListWidgetItem *item) {
        // Later: the answer rebuilds this list, and the item is still in use here.
        const AiConnections::Grant grant{item->data(Qt::UserRole).toString(), item->text(),
                                         item->checkState() == Qt::Checked};
        QTimer::singleShot(0, this, [this, id = selected().id, grant] {
            mConnections->setPermission(id, grant);
        });
    });
    connect(mConnections, &AiConnections::changed, this, &AiProvidersPage::populate);
    populate();
}

void AiProvidersPage::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    populate(); // Work offline or an environment variable may differ from last time.
}

AiConnection AiProvidersPage::selected() const
{
    const auto *item = mList->currentItem();
    const auto id = item ? item->data(0, Qt::UserRole).toString() : QString();
    for (const auto &connection : mConnections->all())
        if (connection.id == id)
            return connection;
    return {};
}

void AiProvidersPage::populate()
{
    QStringList notices;
    if (mConnections->offline())
        notices += tr("Work offline is on, so nothing is sent, including to a model on this "
                      "computer. <a href=\"network\">Open Network settings</a>");
    if (!mConnections->keepsKeys())
        notices += tr("This computer has no password store that SWMMVis can use. Keys are kept "
                      "until you close SWMMVis and are not written to disk. To avoid typing one "
                      "each time, use an environment variable.");
    mNotice->setText(notices.join(QStringLiteral("<br><br>")));
    mNotice->setStyleSheet(theme::bannerStyle(theme::Banner::Info));
    mNotice->setVisible(!notices.isEmpty());

    const auto current = selected().id;
    const auto standard = mConnections->defaultId();
    const auto &colors = openswmmvis::ui::ThemeManager::instance()->colors();
    const QLocale locale;
    const QSignalBlocker blocker(mList);
    mList->clear();
    for (const auto &connection : mConnections->all()) {
        auto *item = new QTreeWidgetItem(mList);
        item->setData(0, Qt::UserRole, connection.id);
        const auto place = openswmmvis::isThisComputer(connection.address) ? tr("this computer")
                                                                           : connection.address.host();
        item->setText(0, (connection.id == standard ? tr("%1 (default)") : QStringLiteral("%1"))
                                 .arg(connection.name) + QLatin1Char('\n') + place);
        item->setText(1, connection.model);
        item->setText(2, connection.secret == AiConnection::Secret::None ? tr("None needed")
                         : connection.secret == AiConnection::Secret::Environment
                             ? tr("From variable\n%1").arg(connection.environmentVariable)
                         : mConnections->keepsKeys() ? tr("In %1").arg(keyStoreName())
                                                     : tr("Until SWMMVis closes"));
        const auto status = mConnections->status(connection);
        item->setText(3, status.text);
        item->setToolTip(0, connection.address.toString());
        item->setToolTip(3, status.text);
        if (status.kind == AiConnections::Status::Kind::Problem)
            item->setForeground(3, colors.error);
        else if (status.kind == AiConnections::Status::Kind::Works)
            item->setForeground(3, colors.success);
        const auto tokens = mConnections->tokens(connection.id);
        item->setText(4, tokens.input + tokens.output == 0
                             ? tr("none")
                             : tr("%1 in\n%2 out").arg(locale.toString(tokens.input),
                                                        locale.toString(tokens.output)));
        QStringList users;
        const auto byExtension = mConnections->tokensByExtension(connection.id);
        for (auto it = byExtension.begin(); it != byExtension.end(); ++it)
            users += tr("%1: %2 in, %3 out").arg(it.key(), locale.toString(it->input),
                                                 locale.toString(it->output));
        item->setToolTip(4, users.join(QLatin1Char('\n')));
        if (connection.id == current)
            mList->setCurrentItem(item);
    }
    if (!mList->currentItem() && mList->topLevelItemCount() > 0)
        mList->setCurrentItem(mList->topLevelItem(0));
    for (int column = 0; column < mList->columnCount(); ++column) {
        mList->resizeColumnToContents(column);
        mList->setColumnWidth(column, qMin(mList->columnWidth(column), 200));
    }
    mList->header()->setSectionResizeMode(3, QHeaderView::Stretch);
    updateButtons();
}

void AiProvidersPage::updateButtons()
{
    const auto connection = selected();
    const bool any = !connection.id.isEmpty();
    mEdit->setEnabled(any);
    mTest->setEnabled(any && !mConnections->offline());
    mDefault->setEnabled(any && connection.id != mConnections->defaultId());
    mRemove->setEnabled(any);
    const QSignalBlocker blocker(mGrants);
    mGrants->clear();
    for (const auto &grant : mConnections->grants(connection.id)) {
        auto *item = new QListWidgetItem(grant.name, mGrants);
        item->setData(Qt::UserRole, grant.extension);
        item->setToolTip(grant.extension);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(grant.allowed ? Qt::Checked : Qt::Unchecked);
    }
    mGrantsLabel->setText(tr("Extensions that asked to use “%1”. Clear a box to withdraw "
                             "permission.").arg(connection.name));
    mGrantsLabel->setVisible(any && mGrants->count() > 0);
    mGrants->setVisible(any && mGrants->count() > 0);
    // In full, where the list may cut it short.
    const auto status = mConnections->status(connection);
    showProblem(any && status.kind == AiConnections::Status::Kind::Problem ? status.text : QString());
}

void AiProvidersPage::showProblem(const QString &text)
{
    mError->setText(text);
    mError->setVisible(!text.isEmpty());
}

void AiProvidersPage::edit(const AiConnection &connection)
{
    auto *dialog = new AiConnectionDialog(mConnections, connection, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->open();
}

void AiProvidersPage::removeSelected()
{
    const auto connection = selected();
    const bool stored = connection.secret == AiConnection::Secret::Stored;
    auto *box = new QMessageBox(
        QMessageBox::Question, tr("Remove connection"),
        (stored ? tr("Remove “%1” and delete its key from %2?")
                      .arg(connection.name, mConnections->keepsKeys() ? keyStoreName()
                                                                      : tr("this session"))
                : tr("Remove “%1”?").arg(connection.name)),
        QMessageBox::Cancel, this);
    if (stored)
        box->setInformativeText(tr("The key itself stays valid. Revoke it on the provider's site "
                                   "if you no longer need it."));
    auto *remove = box->addButton(tr("Remove"), QMessageBox::AcceptRole);
    box->setDefaultButton(QMessageBox::Cancel);
    box->setAttribute(Qt::WA_DeleteOnClose);
    connect(box, &QMessageBox::finished, this, [this, box, remove, id = connection.id] {
        if (box->clickedButton() != remove)
            return;
        mConnections->remove(id, this, [this](const QString &error) {
            if (!error.isEmpty())
                showProblem(error);
        });
    });
    box->open();
}

AiConnectionDialog::AiConnectionDialog(AiConnections *connections, const AiConnection &connection,
                                       QWidget *parent)
    : QDialog(parent), mConnections(connections), mOriginal(connection)
{
    const bool adding = connection.id.isEmpty();
    setObjectName(QStringLiteral("aiConnectionDialog"));
    setWindowTitle(adding ? tr("Add connection") : tr("Edit connection"));
    auto *layout = new QVBoxLayout(this);
    mForm = new QFormLayout;
    mForm->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    layout->addLayout(mForm);
    const auto line = [this](const char *name) {
        auto *made = new QLineEdit(this);
        made->setObjectName(QLatin1String(name));
        connect(made, &QLineEdit::textChanged, this, &AiConnectionDialog::refresh);
        return made;
    };
    const auto radio = [this](const QString &text, const char *name) {
        auto *made = new QRadioButton(text, this);
        made->setObjectName(QLatin1String(name));
        connect(made, &QRadioButton::toggled, this, &AiConnectionDialog::refresh);
        return made;
    };
    mProvider = new QComboBox(this);
    mProvider->setObjectName(QStringLiteral("aiProvider"));
    for (const auto &provider : kProviders)
        mProvider->addItem(tr(provider.name));
    mName = line("aiName");
    mAddress = line("aiAddress");
    mStored = radio(mConnections->keepsKeys() ? tr("Keep it in %1").arg(keyStoreName())
                                              : tr("Keep it until SWMMVis closes"), "aiStored");
    mEnvironment = radio(tr("Read it from an environment variable"), "aiEnvironment");
    mNone = radio(tr("None needed"), "aiNone");
    auto *sources = new QVBoxLayout;
    for (auto *source : {mStored, mEnvironment, mNone})
        sources->addWidget(source);
    mKey = line("aiKey");
    mKey->setEchoMode(QLineEdit::Password);
    mKey->setAccessibleName(tr("Key"));
    mVariable = line("aiVariable");
    mVariable->setPlaceholderText(tr("Variable name"));
    mVariable->setAccessibleName(tr("Environment variable name"));
    mKeyHint = note({}, "aiKeyHint", this);
    theme::applyHintRole(mKeyHint);
    mModel = new QComboBox(this);
    mModel->setObjectName(QStringLiteral("aiModel"));
    mModel->setEditable(true);
    mModel->setInsertPolicy(QComboBox::NoInsert);
    for (auto *box : {mProvider, mModel})
        box->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    connect(mModel, &QComboBox::editTextChanged, this, &AiConnectionDialog::refresh);
    auto *modelHint = note(tr("Test fills this list from the provider. You can also type one."),
                           "aiModelHint", this);
    theme::applyHintRole(modelHint);
    mForm->addRow(tr("Provider"), mProvider);
    mForm->addRow(tr("Name"), mName);
    mForm->addRow(tr("Address"), mAddress);
    mForm->addRow(tr("Key"), sources);
    mForm->addRow(QString(), mKey);
    mForm->addRow(QString(), mVariable);
    mForm->addRow(QString(), mKeyHint);
    mForm->addRow(tr("Model"), mModel);
    mForm->addRow(QString(), modelHint);

    mResult = note({}, "aiResult", this);
    layout->addWidget(mResult);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel | QDialogButtonBox::Save, this);
    mTest = buttons->addButton(tr("Test"), QDialogButtonBox::ActionRole);
    mTest->setObjectName(QStringLiteral("aiDialogTest"));
    mTest->setAutoDefault(false);
    mSave = buttons->button(QDialogButtonBox::Save);
    mSave->setObjectName(QStringLiteral("aiSave"));
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(mSave, &QPushButton::clicked, this, &AiConnectionDialog::save);
    connect(mTest, &QPushButton::clicked, this, &AiConnectionDialog::test);

    if (adding) {
        chooseProvider(0);
    } else {
        // The provider is only a way to fill in an address, so an edit shows the address itself.
        mForm->setRowVisible(mProvider, false);
        mName->setText(connection.name);
        mAddress->setText(connection.address.toString());
        mVariable->setText(connection.environmentVariable);
        mModel->setEditText(connection.model);
        (connection.secret == AiConnection::Secret::Environment ? mEnvironment
         : connection.secret == AiConnection::Secret::None      ? mNone
                                                                : mStored)->setChecked(true);
    }
    connect(mProvider, &QComboBox::currentIndexChanged, this, &AiConnectionDialog::chooseProvider);
    resize(480, sizeHint().height());
    refresh();
}

void AiConnectionDialog::chooseProvider(int index)
{
    const auto &provider = kProviders[index];
    mOriginal.format = provider.format;
    mName->setText(QString::fromLatin1(provider.connectionName));
    mAddress->setText(QString::fromLatin1(provider.address));
    mKey->clear(); // A key typed for one provider is not offered to another.
    (provider.needsKey ? mStored : mNone)->setChecked(true);
    mModel->clear();
    mModel->clearEditText();
}

AiConnection AiConnectionDialog::edited() const
{
    auto connection = mOriginal;
    connection.name = mName->text().trimmed();
    connection.address = QUrl(mAddress->text().trimmed(), QUrl::StrictMode);
    connection.model = mModel->currentText().trimmed();
    connection.secret = mEnvironment->isChecked() ? AiConnection::Secret::Environment
                        : mNone->isChecked()      ? AiConnection::Secret::None
                                                  : AiConnection::Secret::Stored;
    connection.environmentVariable = mEnvironment->isChecked() ? mVariable->text().trimmed()
                                                               : QString();
    return connection;
}

void AiConnectionDialog::refresh()
{
    if (!mSave)
        return; // Still being built.
    const auto connection = edited();
    mForm->setRowVisible(mKey, mStored->isChecked());
    mForm->setRowVisible(mKeyHint, mStored->isChecked());
    mForm->setRowVisible(mVariable, mEnvironment->isChecked());
    const bool needsKey = mConnections->needsKey(connection);
    const bool moved = needsKey && !mOriginal.id.isEmpty()
                       && mOriginal.secret == AiConnection::Secret::Stored;
    mKey->setPlaceholderText(needsKey ? QString() : tr("Stored. Type to replace it."));
    mKeyHint->setText(moved ? tr("The address is another server, so its key must be entered.")
                            : tr("Once saved, the key is not shown again. It can be replaced or "
                                 "removed."));
    auto missing = connection.problem();
    if (missing.isEmpty() && needsKey && mKey->text().trimmed().isEmpty())
        missing = tr("Enter the key.");
    mTest->setEnabled(!mBusy && missing.isEmpty() && !mConnections->offline());
    mTest->setToolTip(mConnections->offline() ? tr("Work offline is on.") : missing);
    if (missing.isEmpty() && connection.name.isEmpty())
        missing = tr("Enter a name.");
    if (missing.isEmpty() && connection.model.isEmpty())
        missing = tr("Choose or type a model.");
    mSave->setEnabled(!mBusy && missing.isEmpty());
    mSave->setToolTip(missing);
}

void AiConnectionDialog::test()
{
    mBusy = true;
    refresh();
    mResult->setStyleSheet({});
    mResult->setText(tr("Testing…"));
    mConnections->test(edited(), mKey->text().trimmed(), this,
                       [this](const QList<AiModel> &models, const QString &error) {
        mBusy = false;
        const auto &colors = openswmmvis::ui::ThemeManager::instance()->colors();
        mResult->setStyleSheet(
            QStringLiteral("color: %1;").arg((error.isEmpty() ? colors.success : colors.error).name()));
        mResult->setText(error.isEmpty() ? tr("Works. Models listed: %1").arg(models.size())
                                         : error);
        if (!models.isEmpty()) {
            const auto typed = mModel->currentText();
            mModel->clear();
            for (const auto &model : models)
                mModel->addItem(model.id);
            mModel->setCurrentIndex(-1);
            mModel->setEditText(typed);
        }
        refresh();
    });
}

void AiConnectionDialog::save()
{
    mBusy = true;
    refresh();
    mConnections->save(edited(), mStored->isChecked() ? mKey->text().trimmed() : QString(), this,
                       [this](const QString &error) {
        mBusy = false;
        if (error.isEmpty()) {
            accept();
            return;
        }
        mResult->setStyleSheet(theme::errorTextStyle());
        mResult->setText(error);
        refresh();
    });
}
