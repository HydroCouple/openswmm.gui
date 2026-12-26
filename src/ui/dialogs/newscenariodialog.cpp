/**
 * @file      newscenariodialog.cpp
 * @brief     New scenario from this run… (screen 02): name a scenario at the revision a run used,
 *            or at the latest revision of that revision's scenario, and optionally switch to it.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/newscenariodialog.h"

#include "history/revisiongraphmodel.h"
#include "history/scenariohistory.h"
#include "ui/theme/themehelpers.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QVBoxLayout>

namespace openswmmvis::ui
{

namespace
{

QFont scaled(QFont f, qreal factor, QFont::Weight weight = QFont::Normal)
{
    f.setPointSizeF(f.pointSizeF() * factor);
    f.setWeight(weight);
    return f;
}

QColor mixed(const QColor &a, const QColor &b, qreal t)
{
    return QColor::fromRgbF(float(a.redF() + (b.redF() - a.redF()) * t),
                            float(a.greenF() + (b.greenF() - a.greenF()) * t),
                            float(a.blueF() + (b.blueF() - a.blueF()) * t));
}

QLabel *fieldLabel(const QString &text, QWidget *buddy, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setFont(scaled(label->font(), 1.0, QFont::DemiBold));
    label->setBuddy(buddy);
    return label;
}

/// A name inside a button's text: an ampersand is shown, not taken as a mnemonic.
QString literal(QString text)
{
    return text.replace(QLatin1Char('&'), QStringLiteral("&&"));
}

/// "Dec 10, 14:02", in local time.
QString when(const QDateTime &utc)
{
    return history::RevisionGraphModel::shortDate(utc) + QStringLiteral(", ") +
           utc.toLocalTime().toString(QStringLiteral("HH:mm"));
}

/// "−0.12", with a minus sign; an error that rounds to zero is "0.00", not "−0.00".
QString percent(double value)
{
    const QString text = QString::number(value, 'f', 2);
    return text == QLatin1String("-0.00") ? text.mid(1)
                                          : QString(text).replace(QLatin1Char('-'), QChar(0x2212));
}

/// The run card's mark, 22 px: a check in a circle for a completed run, "!" for another.
QPixmap runMark(bool completed, const QColor &color, qreal dpr)
{
    QPixmap pixmap(QSize(22, 22) * dpr);
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(22.0 / 24.0, 22.0 / 24.0);
    QPen pen(color, 1.8);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    p.setPen(pen);
    p.drawEllipse(QPointF(12, 12), 9, 9);
    if (completed) {
        p.drawPolyline(QPolygonF({QPointF(8, 12), QPointF(11, 15), QPointF(16, 9)}));
    } else {
        p.drawLine(QPointF(12, 7.5), QPointF(12, 13));
        p.drawPoint(QPointF(12, 16.5));
    }
    return pixmap;
}

} // namespace

NewScenarioDialog::NewScenarioDialog(QWidget *parent) : QDialog(parent)
{
    setObjectName(QStringLiteral("newScenarioDialog"));
    setWindowTitle(tr("New scenario from a run"));

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    const auto rule = [this] {
        auto *line = new QFrame(this);
        line->setFrameShape(QFrame::HLine);
        line->setFrameShadow(QFrame::Plain);
        return line;
    };

    auto *title = mTitle = new QLabel(tr("New scenario from a run"), this);
    title->setObjectName(QStringLiteral("newScenarioTitle"));
    title->setFont(scaled(title->font(), 16.0 / 13.0, QFont::DemiBold));
    // The margins go on a layout, as in the Commit dialog: the label's own contents margins
    // did not show in the built captures.
    auto *header = new QVBoxLayout;
    header->setContentsMargins(20, 16, 20, 16);
    header->addWidget(title);
    root->addLayout(header);
    root->addWidget(rule());

    auto *body = new QVBoxLayout;
    body->setContentsMargins(20, 16, 20, 16);
    body->setSpacing(6);

    // The run: when it ran, its continuity, and the revision it used.
    mCard = new QFrame(this);
    mCard->setObjectName(QStringLiteral("newScenarioRun"));
    auto *card = new QHBoxLayout(mCard);
    card->setContentsMargins(14, 12, 14, 12);
    card->setSpacing(12);
    mCardIcon = new QLabel(mCard);
    mCardIcon->setFixedSize(22, 22);
    card->addWidget(mCardIcon, 0, Qt::AlignTop);
    auto *lines = new QVBoxLayout;
    lines->setSpacing(3);
    mRunTitle = new QLabel(mCard);
    mRunTitle->setObjectName(QStringLiteral("newScenarioRunTitle"));
    mRunTitle->setFont(scaled(mRunTitle->font(), 1.0, QFont::DemiBold));
    mRunDetail = new QLabel(mCard);
    mRunDetail->setObjectName(QStringLiteral("newScenarioRunDetail"));
    mRunDetail->setFont(scaled(mRunDetail->font(), 12.0 / 13.0));
    theme::applyHintRole(mRunDetail);
    mRunRevisionLine = new QLabel(mCard);
    mRunRevisionLine->setObjectName(QStringLiteral("newScenarioRunRevision"));
    mRunRevisionLine->setFont(scaled(mRunRevisionLine->font(), 12.0 / 13.0));
    mRunRevisionLine->setTextFormat(Qt::RichText);
    mRunRevisionLine->setWordWrap(true);
    lines->addWidget(mRunTitle);
    lines->addWidget(mRunDetail);
    lines->addWidget(mRunRevisionLine);
    card->addLayout(lines, 1);
    body->addWidget(mCard);
    body->addSpacing(10);

    mName = new QLineEdit(this);
    mName->setObjectName(QStringLiteral("newScenarioName"));
    body->addWidget(fieldLabel(tr("Scenario &name"), mName, this));
    body->addWidget(mName);
    mNameProblem = new QLabel(this);
    mNameProblem->setObjectName(QStringLiteral("newScenarioNameProblem"));
    mNameProblem->setStyleSheet(theme::errorTextStyle());
    mNameProblem->hide();
    body->addWidget(mNameProblem);
    body->addSpacing(10);

    mDescription = new QPlainTextEdit(this);
    mDescription->setObjectName(QStringLiteral("newScenarioDescription"));
    mDescription->setTabChangesFocus(true);
    mDescription->setFixedHeight(QFontMetrics(mDescription->font()).lineSpacing() * 2 + 18);
    auto *descriptionRow = new QHBoxLayout;
    descriptionRow->setSpacing(4);
    descriptionRow->addWidget(fieldLabel(tr("D&escription"), mDescription, this));
    auto *optional = new QLabel(tr("(optional)"), this);
    theme::applyHintRole(optional);
    descriptionRow->addWidget(optional);
    descriptionRow->addStretch(1);
    body->addLayout(descriptionRow);
    body->addWidget(mDescription);
    body->addSpacing(10);

    // Start from: the run's revision by default, so its results stay comparable.
    mFromRun = new QRadioButton(this);
    mFromRun->setObjectName(QStringLiteral("newScenarioFromRun"));
    mFromRun->setChecked(true);
    mFromLatest = new QRadioButton(this);
    mFromLatest->setObjectName(QStringLiteral("newScenarioFromLatest"));
    mFromLatest->hide();
    auto *start = new QButtonGroup(this);
    start->addButton(mFromRun);
    start->addButton(mFromLatest);
    body->addWidget(fieldLabel(tr("&Start from"), mFromRun, this));
    body->addWidget(mFromRun);
    body->addWidget(mFromLatest);
    body->addSpacing(10);

    // Uncommitted changes: shown only when switching would replace them, as on screen 02.
    mChanges = new QGroupBox(this);
    mChanges->setObjectName(QStringLiteral("newScenarioUncommitted"));
    auto *choices = new QVBoxLayout(mChanges);
    choices->setContentsMargins(14, 8, 14, 10);
    choices->setSpacing(4);
    mChoice = new QButtonGroup(this);
    mCommit = new QRadioButton(mChanges);
    mCommit->setObjectName(QStringLiteral("newScenarioCommit"));
    mMessage = new QLineEdit(mChanges);
    mMessage->setObjectName(QStringLiteral("newScenarioCommitMessage"));
    mMessage->setAccessibleName(tr("Commit message"));
    mMessage->setPlaceholderText(tr("Commit message"));
    mMessage->hide();
    auto *park = new QRadioButton(tr("&Park them as an unnamed revision"), mChanges);
    park->setObjectName(QStringLiteral("newScenarioPark"));
    park->setChecked(true);
    auto *discard = new QRadioButton(tr("&Discard them"), mChanges);
    discard->setObjectName(QStringLiteral("newScenarioDiscard"));
    mChoice->addButton(mCommit, int(Uncommitted::Commit));
    mChoice->addButton(park, int(Uncommitted::Park));
    mChoice->addButton(discard, int(Uncommitted::Discard));
    choices->addWidget(mCommit);
    choices->addWidget(mMessage);
    choices->addWidget(park);
    choices->addWidget(discard);
    body->addWidget(mChanges);
    mChanges->hide();
    body->addSpacing(6);

    mKeepBaseline = new QCheckBox(this);
    mKeepBaseline->setObjectName(QStringLiteral("newScenarioKeepBaseline"));
    mKeepBaseline->setChecked(true);
    mSwitch = new QCheckBox(tr("S&witch to the new scenario now"), this);
    mSwitch->setObjectName(QStringLiteral("newScenarioSwitch"));
    mSwitch->setChecked(true);
    body->addWidget(mKeepBaseline);
    body->addWidget(mSwitch);
    root->addLayout(body, 1);
    root->addWidget(rule());

    auto *footer = new QHBoxLayout;
    footer->setContentsMargins(20, 14, 20, 14);
    footer->setSpacing(10);
    footer->addStretch(1);
    auto *cancel = new QPushButton(tr("Cancel"), this);
    cancel->setObjectName(QStringLiteral("newScenarioCancel"));
    cancel->setAutoDefault(false);
    mCreate = new QPushButton(tr("C&reate scenario"), this);
    mCreate->setObjectName(QStringLiteral("newScenarioCreate"));
    mCreate->setDefault(true);
    footer->addWidget(cancel);
    footer->addWidget(mCreate);
    root->addLayout(footer);

    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(mCreate, &QPushButton::clicked, this, &QDialog::accept);
    connect(mName, &QLineEdit::textChanged, this, [this] { validate(); });
    connect(mFromRun, &QRadioButton::toggled, this, [this] { validate(); });
    connect(mSwitch, &QCheckBox::toggled, this, [this] { validate(); });
    connect(mCommit, &QRadioButton::toggled, this, [this](bool on) {
        mMessage->setVisible(on);
        if (on)
            mMessage->setFocus();
        validate();
    });
    connect(mMessage, &QLineEdit::textChanged, this, [this] { validate(); });
    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this,
            &NewScenarioDialog::applyTheme);

    setTabOrder(mName, mDescription);
    setTabOrder(mDescription, mFromRun);
    setTabOrder(mFromRun, mFromLatest);
    setTabOrder(mFromLatest, mCommit);
    setTabOrder(mCommit, mMessage);
    setTabOrder(mMessage, park);
    setTabOrder(park, discard);
    setTabOrder(discard, mKeepBaseline);
    setTabOrder(mKeepBaseline, mSwitch);
    setTabOrder(mSwitch, cancel);
    setTabOrder(cancel, mCreate);

    applyTheme();
    validate();
    resize(520, sizeHint().height());
}

void NewScenarioDialog::setRun(const history::State &state, const QString &runId)
{
    using namespace history;
    const Run *run = state.run(runId);
    const QString label = run ? run->label : runId;
    mCompleted = run && run->finishedAt.isValid();
    if (mCompleted)
        mRunTitle->setText(tr("%1 · completed %2").arg(label, when(run->finishedAt)));
    else if (run && run->createdAt.isValid())
        mRunTitle->setText(tr("%1 · not completed, started %2").arg(label, when(run->createdAt)));
    else
        mRunTitle->setText(label);
    // "Engine 6.0.0-alpha.4 · continuity error: runoff −0.12%, flow 0.08%", as mocked; either
    // part alone when the run did not record the other.
    QString detail;
    if (run && !run->engineVersion.isEmpty())
        detail = tr("Engine %1").arg(run->engineVersion);
    if (run && run->hasContinuity)
        detail = detail.isEmpty()
                     ? tr("Continuity error: runoff %1%, flow %2%")
                           .arg(percent(run->runoffError), percent(run->flowError))
                     : tr("%1 · continuity error: runoff %2%, flow %3%")
                           .arg(detail, percent(run->runoffError), percent(run->flowError));
    mRunDetail->setText(detail);
    mRunDetail->setVisible(!detail.isEmpty());

    const Revision *used = run ? state.revision(run->revisionId) : nullptr;
    mRunRevision = used ? used->id : QString();
    mLatestRevision.clear();
    if (!used) {
        mRunRevisionLine->setText(
            tr("No revision: the run is older than the project's history.").toHtmlEscaped());
        mFromRun->setText(tr("No revision to start from"));
        mFromLatest->hide();
        mKeepBaseline->setText(
            tr("&Keep %1 as the baseline for result comparisons").arg(literal(label)));
        applyTheme();
        validate();
        return;
    }

    // The scenario whose line holds the revision: the first, in lane order, that reaches it
    // first-parent (as the revision graph draws it); none for parked changes or a run's own
    // snapshot.
    const QVector<ScenarioRef> scenarios = scenariosInLaneOrder(state);
    const int lane = revisionLanes(state).value(used->id, -1);
    const ScenarioRef line = lane >= 0 && lane < scenarios.size() ? scenarios[lane] : ScenarioRef{};
    const QString usedLabel = state.revisionLabel(used->id);
    const QString message = used->message.section(QLatin1Char('\n'), 0, 0);
    QString text = tr("Used revision <b>%1</b>").arg(usedLabel.toHtmlEscaped());
    if (!message.isEmpty())
        text += QStringLiteral(" “%1”").arg(message.toHtmlEscaped());
    if (!line.name.isEmpty())
        text += tr(" on <b>%1</b>").arg(line.name.toHtmlEscaped());
    if (!used->modelHash.isEmpty())
        text += tr(" · model hash %1…").arg(used->modelHash.left(6).toHtmlEscaped());
    mRunRevisionLine->setText(text);

    mFromRun->setText(tr("%1, the revision %2 used (results stay comparable)")
                          .arg(literal(usedLabel), literal(label)));
    // The line's head, when it is newer: count the revisions from it back to the run's.
    int newer = 0;
    for (const Revision *r = state.revision(line.revisionId); r && r->id != used->id;
         r = r->parents.isEmpty() ? nullptr : state.revision(r->parents.first()))
        ++newer;
    const Revision *head = newer > 0 ? state.revision(line.revisionId) : nullptr;
    if (head) {
        mLatestRevision = head->id;
        const QString headMessage = head->message.section(QLatin1Char('\n'), 0, 0);
        QString why = newer == 1 ? tr("1 revision newer") : tr("%1 revisions newer").arg(newer);
        if (!headMessage.isEmpty())
            why = newer == 1 ? tr("%1: %2").arg(why, headMessage)
                             : tr("%1, the newest: %2").arg(why, headMessage);
        mFromLatest->setText(
            tr("%1, the latest %2 (%3)")
                .arg(literal(state.revisionLabel(head->id)), literal(line.name), literal(why)));
    }
    mFromLatest->setVisible(head != nullptr);
    mFromRun->setChecked(true);
    mKeepBaseline->setText(
        tr("&Keep %1 as the baseline for result comparisons").arg(literal(label)));
    applyTheme();
    validate();
}

void NewScenarioDialog::setSource(const history::State &state)
{
    setWindowTitle(tr("New scenario"));
    mTitle->setText(tr("New scenario"));
    mCard->hide();
    mKeepBaseline->setChecked(false);
    mKeepBaseline->hide();
    mFromLatest->hide();
    mLatestRevision.clear();
    mRunRevision = state.status.baseRevisionId;
    const QString label = state.revisionLabel(mRunRevision);
    const history::Revision *base = state.revision(mRunRevision);
    const QString message = base ? base->message.section(QLatin1Char('\n'), 0, 0) : QString();
    QString text = message.isEmpty()
                       ? tr("%1, the working copy's revision").arg(label)
                       : tr("%1 “%2”, the working copy's revision").arg(label, message);
    if (state.status.dirty)
        text += tr(", with its uncommitted changes");
    mFromRun->setText(literal(text));
    mFromRun->setChecked(true);
    validate();
}

void NewScenarioDialog::setTakenNames(const QStringList &names)
{
    mTaken = names;
    validate();
}

void NewScenarioDialog::setUncommitted(int count, const QString &scenario,
                                       const QString &baseRevision, const QString &draft)
{
    mUncommitted = count;
    mBaseRevision = baseRevision;
    const QString changes =
        count == 1 ? tr("1 uncommitted change") : tr("%1 uncommitted changes").arg(count);
    mChanges->setTitle(scenario.isEmpty() ? tr("The working copy has %1").arg(changes)
                                          : tr("%1 has %2").arg(scenario, changes));
    mCommit->setText(scenario.isEmpty() ? tr("&Commit them first")
                                        : tr("&Commit them to %1 first").arg(literal(scenario)));
    mMessage->setText(draft.trimmed());
    validate();
}

QString NewScenarioDialog::name() const
{
    return mName->text().trimmed();
}

QString NewScenarioDialog::description() const
{
    return mDescription->toPlainText().trimmed();
}

QString NewScenarioDialog::startRevision() const
{
    return mFromLatest->isVisibleTo(this) && mFromLatest->isChecked() ? mLatestRevision
                                                                      : mRunRevision;
}

NewScenarioDialog::Uncommitted NewScenarioDialog::uncommitted() const
{
    return mChanges->isVisibleTo(this) ? Uncommitted(mChoice->checkedId()) : Uncommitted::None;
}

QString NewScenarioDialog::commitMessage() const
{
    return mMessage->text().trimmed();
}

bool NewScenarioDialog::keepRunAsBaseline() const
{
    return mKeepBaseline->isChecked();
}

bool NewScenarioDialog::switchNow() const
{
    return mSwitch->isChecked();
}

void NewScenarioDialog::validate()
{
    const QString n = name();
    const bool taken = mTaken.contains(n);
    mNameProblem->setText(taken ? tr("A scenario or milestone is already named %1.").arg(n)
                                : QString());
    mNameProblem->setVisible(taken);
    const QString start = startRevision();
    const bool ask =
        mUncommitted > 0 && mSwitch->isChecked() && !start.isEmpty() && start != mBaseRevision;
    if (ask != mChanges->isVisibleTo(this)) {
        mChanges->setVisible(ask);
        resize(width(), sizeHint().height());
    }
    const bool needsMessage = uncommitted() == Uncommitted::Commit;
    mCreate->setEnabled(!n.isEmpty() && !taken && !start.isEmpty() &&
                        (!needsMessage || !commitMessage().isEmpty()));
}

void NewScenarioDialog::applyTheme()
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    mCard->setStyleSheet(
        QStringLiteral("QFrame#newScenarioRun { background-color: %1; border: 1px solid %2;"
                       " border-radius: 8px; }")
            .arg(c.surfaceSunken.name(), c.border.name()));
    mCardIcon->setPixmap(
        runMark(mCompleted, mCompleted ? c.success : c.warning, devicePixelRatioF()));
    mChanges->setStyleSheet(
        QStringLiteral("QGroupBox#newScenarioUncommitted { background-color: %1; border: 1px"
                       " solid %2; border-radius: 8px; margin-top: 1.4em; padding-top: 4px; }"
                       " QGroupBox#newScenarioUncommitted::title { subcontrol-origin: margin;"
                       " left: 12px; padding: 0 4px; font-weight: 600; }")
            .arg(mixed(c.surfaceRaised, c.warning, 0.08).name(),
                 mixed(c.surfaceRaised, c.warning, 0.45).name()));
}

} // namespace openswmmvis::ui
