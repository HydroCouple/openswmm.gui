/**
 * @file toolrunspanel.cpp
 * @brief Run cards, a tool's latest run, filtering, cancellation and validated output navigation.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "ui/panels/toolrunspanel.h"
#include "plugins/extensiontoolruns.h"
#include "ui/theme/themetokens.h"
#include <QAction>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QLabel>
#include <QMainWindow>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

using namespace OpenSWMM::Sdk;
namespace openswmmvis
{
namespace
{
QString statusText(const ToolRunState &state)
{
    if (!state.isFinished())
        return state.cancelRequested ? QObject::tr("Canceling") : QObject::tr("Running");
    switch (state.outcome) {
    case ToolRunOutcome::Succeeded: return QObject::tr("Completed");
    case ToolRunOutcome::Warning: return QObject::tr("Completed with warnings");
    case ToolRunOutcome::Failed: return QObject::tr("Failed");
    case ToolRunOutcome::Cancelled: return QObject::tr("Canceled");
    }
    return {};
}
/** @brief The theme's colors for a palette: the scheme whose window and text colors it carries,
 *  else light or dark by the window's lightness (as under a test's default palette). */
const ui::ThemeColors &themeColors(const QPalette &palette)
{
    const QColor window = palette.color(QPalette::Window);
    const QColor text = palette.color(QPalette::WindowText);
    for (const ui::ThemeColors *colors :
         {&ui::lightColors(), &ui::darkColors(), &ui::highContrastLightColors(),
          &ui::highContrastDarkColors()})
        if (colors->surfaceWindow == window && colors->text == text)
            return *colors;
    return window.lightness() < 128 ? ui::darkColors() : ui::lightColors();
}
/** @brief Give a label's text a color of its own. */
void setTextColor(QWidget *widget, const QColor &color)
{
    QPalette palette = widget->palette();
    palette.setColor(QPalette::WindowText, color);
    widget->setPalette(palette);
}
/** @brief A wrapping plain-text label. */
QLabel *textLabel(const QString &name, QWidget *parent)
{
    auto *label = new QLabel(parent);
    label->setObjectName(name);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    return label;
}
}
/** @brief One run, updated in place by setRun. Its History layout has the tool's title, the state
 *  on the right, progress, a details line with Cancel, values and output links, the terminal detail,
 *  a Messages expander, and Remove entry in its context menu. Its Tool layout puts the results and
 *  messages under Results and Messages tabs, with the state beside them. */
class ToolRunCard final : public QFrame
{
    Q_OBJECT
public:
    enum class Layout { History, Tool };
    ToolRunCard(ToolRunStore *store, Layout layout, QWidget *parent);
    /** @brief Show a run; a null ID shows that the tool has no run yet. */
    void setRun(const ToolRunState &state);
    /** @brief Refresh the details line's timing and its timestamps tooltip. */
    void updateTiming();
    /** @brief Whether the shown run is still active. */
    bool running() const { return !mId.isNull() && !mFinishedAt.isValid(); }

protected:
    void changeEvent(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    enum class Tone { Muted, Running, Good, Caution, Bad };
    void applyColors();
    void showResults(const ToolRunState &state);
    void showAvailability();
    void showMessages(const ToolRunState &state);
    QPointer<ToolRunStore> mStore;
    Layout mLayout;
    QUuid mId;
    QDateTime mStartedAt;
    QDateTime mFinishedAt;
    QString mDetails; ///< The details line without its timing.
    Tone mTone = Tone::Muted;
    QLabel *mTitle = nullptr;
    QLabel *mState = nullptr;
    QProgressBar *mProgress = nullptr;
    QLabel *mDetailsLabel = nullptr;
    QPushButton *mCancel = nullptr;
    QGridLayout *mResults = nullptr;
    QList<QPair<QLabel *, ToolResult>> mOutputs;
    qsizetype mShownResults = -1;
    QLabel *mNote = nullptr;
    QToolButton *mMessagesToggle = nullptr;
    QPlainTextEdit *mMessages = nullptr;
    QString
        mShownMessages; ///< Signature of the shown messages: count, truncation and the last one.
    QAction *mRemove = nullptr;
};
ToolRunCard::ToolRunCard(ToolRunStore *store, Layout layout, QWidget *parent)
    : QFrame(parent), mStore(store), mLayout(layout)
{
    setObjectName(QStringLiteral("toolRunCard"));
    auto *column = new QVBoxLayout(this);
    column->setSpacing(4);
    mState = textLabel(QStringLiteral("toolRunState"), this);
    QFont semibold = mState->font();
    semibold.setWeight(QFont::DemiBold);
    mState->setFont(semibold);
    mProgress = new QProgressBar(this);
    mProgress->setObjectName(QStringLiteral("toolRunProgress"));
    mProgress->setTextVisible(false);
    mProgress->setAccessibleName(tr("Run progress"));
    mDetailsLabel = textLabel(QStringLiteral("toolRunDetails"), this);
    mResults = new QGridLayout;
    mResults->setContentsMargins(0, 0, 0, 0);
    mResults->setHorizontalSpacing(12);
    mResults->setVerticalSpacing(2);
    mResults->setColumnStretch(1, 1);
    mNote = textLabel(QStringLiteral("toolRunNote"), this);
    mMessages = new QPlainTextEdit(this);
    mMessages->setObjectName(QStringLiteral("toolRunMessages"));
    mMessages->setReadOnly(true);
    mMessages->setMaximumBlockCount(1100);
    if (layout == Layout::History) {
        column->setContentsMargins(12, 10, 12, 10);
        mTitle = textLabel(QStringLiteral("toolRunTitle"), this);
        QFont bold = mTitle->font();
        bold.setBold(true);
        mTitle->setFont(bold);
        mState->setAlignment(Qt::AlignRight | Qt::AlignTop);
        auto *top = new QHBoxLayout;
        top->addWidget(mTitle, 1);
        top->addWidget(mState, 1);
        column->addLayout(top);
        column->addWidget(mProgress);
        mCancel = new QPushButton(tr("Cancel"), this);
        mCancel->setObjectName(QStringLiteral("cancelToolRun"));
        auto *details = new QHBoxLayout;
        details->addWidget(mDetailsLabel, 1);
        details->addWidget(mCancel, 0, Qt::AlignTop);
        column->addLayout(details);
        column->addLayout(mResults);
        column->addWidget(mNote);
        mMessagesToggle = new QToolButton(this);
        mMessagesToggle->setObjectName(QStringLiteral("toolRunMessagesToggle"));
        mMessagesToggle->setCheckable(true);
        mMessagesToggle->setAutoRaise(true);
        mMessagesToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        mMessagesToggle->setArrowType(Qt::RightArrow);
        mMessagesToggle->setAccessibleName(tr("Show this run's messages"));
        column->addWidget(mMessagesToggle, 0, Qt::AlignLeft);
        mMessages->setMaximumHeight(mMessages->fontMetrics().lineSpacing() * 8 + 12);
        mMessages->hide();
        column->addWidget(mMessages);
        connect(mMessagesToggle, &QToolButton::toggled, this, [this](bool open) {
            mMessagesToggle->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
            mMessages->setVisible(open);
        });
        connect(mCancel, &QPushButton::clicked, this, [this] {
            if (mStore)
                mStore->requestCancel(mId);
        });
        mRemove = new QAction(tr("Remove entry"), this);
        mRemove->setObjectName(QStringLiteral("removeToolRun"));
        addAction(mRemove);
        setContextMenuPolicy(Qt::ActionsContextMenu);
        connect(mRemove, &QAction::triggered, this, [this] {
            if (mStore)
                mStore->remove(mId);
        });
    } else {
        column->setContentsMargins(0, 0, 0, 0);
        column->addWidget(mProgress);
        column->addWidget(mDetailsLabel);
        auto *tabs = new QTabWidget(this);
        tabs->setObjectName(QStringLiteral("toolRunTabs"));
        tabs->setDocumentMode(true);
        auto *results = new QWidget(tabs);
        auto *resultsColumn = new QVBoxLayout(results);
        resultsColumn->setContentsMargins(0, 6, 0, 0);
        resultsColumn->addLayout(mResults);
        resultsColumn->addWidget(mNote);
        resultsColumn->addStretch(1);
        tabs->addTab(results, tr("Results"));
        tabs->addTab(mMessages, tr("Messages"));
        mState->setWordWrap(false);
        mState->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        tabs->setCornerWidget(mState, Qt::TopRightCorner);
        column->addWidget(tabs, 1);
    }
}
void ToolRunCard::setRun(const ToolRunState &state)
{
    if (state.id != mId) {
        mShownResults = -1;
        mShownMessages.clear();
    }
    mId = state.id;
    setProperty("runId", state.id);
    setProperty("pluginId", state.pluginId);
    setProperty("toolId", state.request.toolId);
    mStartedAt = state.startedAt;
    mFinishedAt = state.finishedAt;
    QString text;
    if (state.id.isNull()) {
        mTone = Tone::Muted;
        mProgress->hide();
        mDetails.clear();
        mDetailsLabel->setText(tr("No runs of this tool yet."));
        mDetailsLabel->setToolTip({});
    } else {
        text = statusText(state);
        if (!state.isFinished()) {
            if (!state.cancelRequested && !state.stage.isEmpty())
                text += QStringLiteral(" · ") + state.stage;
        } else if (state.outcome == ToolRunOutcome::Succeeded ||
                   state.outcome == ToolRunOutcome::Warning) {
            text +=
                QStringLiteral(" · ") +
                toolRunDuration(state.startedAt, state.finishedAt).section(QLatin1Char('.'), 0, 0);
        }
        mTone = !state.isFinished()                          ? Tone::Running
                : state.outcome == ToolRunOutcome::Succeeded ? Tone::Good
                : state.outcome == ToolRunOutcome::Failed    ? Tone::Bad
                                                             : Tone::Caution;
        mProgress->setVisible(!state.isFinished());
        if (state.fraction < 0.) {
            mProgress->setRange(0, 0);
        } else {
            mProgress->setRange(0, 1000);
            mProgress->setValue(qRound(state.fraction * 1000.));
        }
        QStringList parts;
        for (const auto &part : {state.request.title, state.modelTitle, state.request.inputs})
            if (!part.trimmed().isEmpty())
                parts << part.trimmed();
        parts << tr("started %1")
                     .arg(state.startedAt.toLocalTime().toString(QStringLiteral("HH:mm:ss")));
        mDetails = parts.join(QStringLiteral(" · "));
        updateTiming();
    }
    mState->setText(text);
    // A finished run's stage is "<outcome> — <detail>"; the note shows the detail.
    const auto dash = state.stage.indexOf(QStringLiteral(" — "));
    mNote->setText(state.isFinished() && dash >= 0 ? state.stage.mid(dash + 3) : QString());
    mNote->setVisible(!mNote->text().isEmpty());
    if (mTitle) {
        const auto title = mStore ? mStore->toolTitle(state) : state.request.toolId;
        mTitle->setText(title);
        setAccessibleName(tr("%1, %2").arg(title, text));
    }
    if (mCancel) {
        mCancel->setVisible(!state.isFinished() && state.cancellable);
        mCancel->setEnabled(!state.cancelRequested);
    }
    if (mRemove)
        mRemove->setEnabled(state.isFinished());
    applyColors();
    showResults(state);
    showMessages(state);
}
void ToolRunCard::updateTiming()
{
    if (mId.isNull())
        return;
    QString details = mDetails;
    QString tip = tr("Started %1").arg(toolRunTimestamp(mStartedAt));
    if (mFinishedAt.isValid()) {
        tip += tr("\nFinished %1\nDuration %2")
                   .arg(toolRunTimestamp(mFinishedAt), toolRunDuration(mStartedAt, mFinishedAt));
    } else {
        const auto elapsed = toolRunDuration(mStartedAt, QDateTime::currentDateTimeUtc());
        details += tr(" · elapsed %1").arg(elapsed.section(QLatin1Char('.'), 0, 0));
        tip += tr("\nElapsed %1").arg(elapsed);
    }
    mDetailsLabel->setText(details);
    mDetailsLabel->setToolTip(tip);
}
void ToolRunCard::changeEvent(QEvent *event)
{
    QFrame::changeEvent(event);
    if (event->type() == QEvent::PaletteChange)
        applyColors();
}
void ToolRunCard::paintEvent(QPaintEvent *event)
{
    QFrame::paintEvent(event);
    if (mLayout != Layout::History)
        return;
    QPainter painter(this);
    painter.setPen(themeColors(palette()).border);
    painter.drawLine(0, height() - 1, width(), height() - 1);
}
void ToolRunCard::applyColors()
{
    const auto &colors = themeColors(palette());
    setTextColor(mState, mTone == Tone::Running   ? colors.accentInk
                         : mTone == Tone::Good    ? colors.success
                         : mTone == Tone::Caution ? colors.warning
                         : mTone == Tone::Bad     ? colors.error
                                                  : colors.hintText);
    setTextColor(mDetailsLabel, colors.hintText);
    setTextColor(mNote, colors.hintText);
    update();
}
void ToolRunCard::showResults(const ToolRunState &state)
{
    // Results only grow within a run; a new run resets the count.
    if (state.results.size() != mShownResults) {
        while (auto *item = mResults->takeAt(0)) {
            delete item->widget();
            delete item;
        }
        mOutputs.clear();
        int row = 0;
        for (const auto &result : state.results) {
            auto *title = textLabel(QStringLiteral("toolRunResultTitle"), this);
            title->setText(result.title);
            mResults->addWidget(title, row, 0, Qt::AlignTop);
            QLabel *value = nullptr;
            if (result.kind == ToolResultKind::Value) {
                value = textLabel(QStringLiteral("toolRunValue"), this);
                value->setText(result.value);
                if (mLayout == Layout::Tool) {
                    QFont bold = value->font();
                    bold.setBold(true);
                    value->setFont(bold);
                }
            } else {
                value = new QLabel(this);
                value->setObjectName(QStringLiteral("toolRunOutput"));
                value->setTextFormat(Qt::RichText);
                value->setWordWrap(true);
                value->setTextInteractionFlags(Qt::LinksAccessibleByMouse |
                                               Qt::LinksAccessibleByKeyboard);
                connect(value, &QLabel::linkActivated, this, [this, result] {
                    if (mStore)
                        mStore->navigate(result, true);
                    showAvailability();
                });
                mOutputs.append({value, result});
            }
            value->setProperty("resultTitle", result.title);
            value->setProperty("resultValue", result.path.isEmpty() ? result.value : result.path);
            value->setAlignment(Qt::AlignRight | Qt::AlignTop);
            mResults->addWidget(value, row++, 1);
        }
        mShownResults = state.results.size();
    }
    showAvailability();
}
void ToolRunCard::showAvailability()
{
    for (const auto &[link, result] : std::as_const(mOutputs)) {
        const bool available = mStore && mStore->navigate(result);
        const QString name = result.kind == ToolResultKind::File ? QFileInfo(result.path).fileName()
                             : result.value.isEmpty()            ? tr("Show in Layers")
                                                                 : result.value;
        const QString text = (name.isEmpty() ? result.title : name).toHtmlEscaped();
        link->setText(available ? QStringLiteral("<a href=\"#output\">%1</a>").arg(text) : text);
        link->setEnabled(available);
        link->setToolTip(
            !available
                ? tr("This output is currently unavailable. Its saved description is retained.")
            : result.kind == ToolResultKind::File
                ? tr("Reveal %1 in its folder.").arg(QDir::toNativeSeparators(result.path))
                : tr("Show this layer in Layers."));
    }
}
void ToolRunCard::showMessages(const ToolRunState &state)
{
    const QString shown = state.messages.isEmpty()
                              ? QString()
                              : QStringLiteral("%1 %2 %3 %4")
                                    .arg(state.messages.size())
                                    .arg(state.messagesTruncated)
                                    .arg(state.messages.last().at.toMSecsSinceEpoch())
                                    .arg(state.messages.last().text);
    if (shown == mShownMessages)
        return;
    mShownMessages = shown;
    QStringList lines;
    if (state.messagesTruncated)
        lines.append(tr("Earlier messages were removed from this bounded history."));
    for (const auto &message : state.messages)
        lines.append(QStringLiteral("%1 [%2] %3")
                         .arg(toolRunTimestamp(message.at), message.level, message.text));
    mMessages->setPlainText(lines.join('\n'));
    if (mMessagesToggle) {
        mMessagesToggle->setText(tr("Messages (%1)").arg(state.messages.size()));
        mMessagesToggle->setVisible(!state.messages.isEmpty());
    }
}
ToolRunsPanel::ToolRunsPanel(ToolRunStore *store, const QString &pluginId,
                             const QString &toolId, QWidget *parent)
    : QWidget(parent), mStore(store), mPluginId(pluginId), mToolId(toolId)
{
    setObjectName("toolRunsPanel");
    auto *layout = new QVBoxLayout(this);
    mElapsedTimer = new QTimer(this);
    mElapsedTimer->setObjectName("toolRunElapsedTimer");
    mElapsedTimer->setInterval(1000);
    connect(mElapsedTimer, &QTimer::timeout, this, &ToolRunsPanel::tick);
    if (!toolId.isEmpty()) {
        // The style's margins, as the tool's own panel above it has.
        mLatest = new ToolRunCard(store, ToolRunCard::Layout::Tool, this);
        layout->addWidget(mLatest);
    } else {
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        auto *filters = new QHBoxLayout;
        filters->setContentsMargins(12, 10, 12, 10);
        mToolFilter = new QComboBox(this);
        mToolFilter->setObjectName("toolRunToolFilter");
        mToolFilter->setAccessibleName(tr("Filter history by tool"));
        mToolFilter->setVisible(pluginId.isEmpty());
        filters->addWidget(mToolFilter);
        mProjectFilter = new QComboBox(this);
        mProjectFilter->setObjectName("toolRunProjectFilter");
        mProjectFilter->setAccessibleName(tr("Filter history by model"));
        mProjectFilter->setVisible(pluginId.isEmpty());
        filters->addWidget(mProjectFilter);
        filters->addStretch(1);
        layout->addLayout(filters);
        auto *scroll = new QScrollArea(this);
        scroll->setObjectName("toolRunCards");
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto *column = new QWidget(scroll);
        mCards = new QVBoxLayout(column);
        mCards->setContentsMargins(0, 0, 0, 0);
        mCards->setSpacing(0);
        mEmpty = textLabel("toolRunEmpty", column);
        mEmpty->setText(tr("No runs yet. Open a tool and choose Preview, Download or Run."));
        mEmpty->setContentsMargins(12, 10, 12, 10);
        mCards->addWidget(mEmpty);
        mCards->addStretch(1);
        scroll->setWidget(column);
        layout->addWidget(scroll, 1);
        connect(mToolFilter, &QComboBox::currentIndexChanged, this, &ToolRunsPanel::refresh);
        connect(mProjectFilter, &QComboBox::currentIndexChanged, this, &ToolRunsPanel::refresh);
    }
    if (mStore)
        connect(mStore, &ToolRunStore::changed, this, &ToolRunsPanel::refresh);
    refresh();
}
void ToolRunsPanel::refresh()
{
    if (!mStore)
        return;
    const auto states = mStore->runs();
    QString tool;
    QUuid project;
    if (mToolFilter) {
        tool = mToolFilter->currentData().toString();
        const QSignalBlocker toolBlocker(mToolFilter);
        mToolFilter->clear();
        mToolFilter->addItem(tr("All tools"), QString{});
        for (const auto &state : states) {
            const auto key = state.pluginId + '\n' + state.request.toolId;
            if (mToolFilter->findData(key) < 0)
                mToolFilter->addItem(mStore->toolTitle(state), key);
        }
        mToolFilter->setCurrentIndex(qMax(0, mToolFilter->findData(tool)));
        tool = mToolFilter->currentData().toString();
        project = mProjectFilter->currentData().toUuid();
        const QSignalBlocker projectBlocker(mProjectFilter);
        mProjectFilter->clear();
        mProjectFilter->addItem(tr("All models"), QUuid{});
        for (const auto &state : states) {
            const auto session = state.request.sessionId;
            if (!session.isNull() && mProjectFilter->findData(session) < 0)
                mProjectFilter->addItem(
                    state.modelTitle.isEmpty()
                        ? tr("Model %1").arg(session.toString(QUuid::WithoutBraces).left(8))
                        : state.modelTitle,
                    session);
        }
        mProjectFilter->setCurrentIndex(qMax(0, mProjectFilter->findData(project)));
        project = mProjectFilter->currentData().toUuid();
    }
    QList<ToolRunState> shown;
    for (const auto &state : states)
        if ((mPluginId.isEmpty() || state.pluginId == mPluginId) &&
            (mToolId.isEmpty() || state.request.toolId == mToolId) &&
            (tool.isEmpty() || state.pluginId + '\n' + state.request.toolId == tool) &&
            (project.isNull() || state.request.sessionId == project))
            shown.append(state);
    if (mLatest) {
        mLatest->setRun(shown.isEmpty() ? ToolRunState{} : shown.first());
        updateTimer();
        return;
    }
    QSet<QUuid> kept;
    for (int index = 0; index < shown.size(); ++index) {
        const auto &state = shown.at(index);
        auto *card = mCardsById.value(state.id);
        if (!card) {
            card = new ToolRunCard(mStore, ToolRunCard::Layout::History, mEmpty->parentWidget());
            mCardsById.insert(state.id, card);
        }
        card->setRun(state);
        if (mCards->indexOf(card) != index) {
            mCards->removeWidget(card);
            mCards->insertWidget(index, card);
        }
        card->show();
        kept.insert(state.id);
    }
    for (auto it = mCardsById.begin(); it != mCardsById.end();) {
        if (kept.contains(it.key())) {
            ++it;
            continue;
        }
        // Deleted later: the card's own Remove entry may be on the stack.
        auto *card = it.value();
        mCards->removeWidget(card);
        card->setParent(nullptr);
        card->deleteLater();
        it = mCardsById.erase(it);
    }
    mEmpty->setVisible(shown.isEmpty());
    updateTimer();
}
void ToolRunsPanel::tick()
{
    if (mLatest)
        mLatest->updateTiming();
    for (auto *card : std::as_const(mCardsById))
        if (card->running())
            card->updateTiming();
}
void ToolRunsPanel::updateTimer()
{
    bool running = mLatest && mLatest->running();
    for (auto *card : std::as_const(mCardsById))
        running = running || card->running();
    if (!running || !isVisible())
        mElapsedTimer->stop();
    else if (!mElapsedTimer->isActive())
        mElapsedTimer->start();
}
void ToolRunsPanel::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    tick();
    updateTimer();
}
void ToolRunsPanel::hideEvent(QHideEvent *event)
{
    mElapsedTimer->stop();
    QWidget::hideEvent(event);
}
QWidget *createToolRunsPanel(QMainWindow *window, const QString &pluginId,
                            const QString &toolId, QWidget *parent)
{
    return new ToolRunsPanel(ToolRunStore::forWindow(window), pluginId, toolId, parent);
}
}
#include "toolrunspanel.moc"
