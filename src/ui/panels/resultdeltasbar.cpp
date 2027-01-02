/**
 * @file      resultdeltasbar.cpp
 * @brief     The result deltas bar above the map (G11): which run, against which, showing what.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/panels/resultdeltasbar.h"

#include "history/resultdeltamodel.h"
#include "history/scenarioservice.h"
#include "map/resultdeltasoverlay.h"
#include "ui/panels/changestyle.h"
#include "ui/theme/thememanager.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QToolButton>

namespace openswmmvis::ui
{

using history::ResultDeltaModel;
using history::ScenarioService;

namespace
{

/// "Run C · R5", or "Run D · R5 with changes" for a run of uncommitted changes.
QString runText(const history::State &state, const history::Run &run)
{
    if (state.revision(run.revisionId))
        return ResultDeltasBar::tr("%1 · %2").arg(run.label, state.revisionLabel(run.revisionId));
    if (!run.parentRevisionId.isEmpty())
        return ResultDeltasBar::tr("%1 · %2 with changes")
            .arg(run.label, state.revisionLabel(run.parentRevisionId));
    return run.label;
}

} // namespace

ResultDeltasBar::ResultDeltasBar(QWidget *parent)
    : QWidget(parent), mModel(new ResultDeltaModel(this)),
      mOverlay(std::make_unique<ResultDeltasOverlay>(mModel))
{
    setObjectName(QStringLiteral("resultDeltasBar"));
    setAttribute(Qt::WA_StyledBackground);
    auto *row = new QHBoxLayout(this);
    row->setContentsMargins(12, 6, 8, 6);
    row->setSpacing(8);

    auto *showing = new QLabel(tr("Result deltas of"), this);
    mCompared = new QComboBox(this);
    mCompared->setObjectName(QStringLiteral("deltasCompared"));
    mCompared->setAccessibleName(tr("Run shown"));
    mCompared->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    showing->setBuddy(mCompared);
    auto *against = new QLabel(tr("against"), this);
    mBaseline = new QComboBox(this);
    mBaseline->setObjectName(QStringLiteral("deltasBaseline"));
    mBaseline->setAccessibleName(tr("Baseline run"));
    mBaseline->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    against->setBuddy(mBaseline);
    auto *what = new QLabel(tr("&Show"), this);
    mQuantity = new QComboBox(this);
    mQuantity->setObjectName(QStringLiteral("deltasQuantity"));
    mQuantity->setAccessibleName(tr("Result compared"));
    for (ResultDeltaModel::Quantity q : ResultDeltaModel::quantities())
        mQuantity->addItem(ResultDeltaModel::label(q), int(q));
    mQuantity->setCurrentIndex(mQuantity->findData(int(mModel->quantity())));
    what->setBuddy(mQuantity);
    row->addWidget(showing);
    row->addWidget(mCompared);
    row->addWidget(against);
    row->addWidget(mBaseline);
    row->addSpacing(8);
    row->addWidget(what);
    row->addWidget(mQuantity);
    row->addStretch(1);
    mClose = new QToolButton(this);
    mClose->setObjectName(QStringLiteral("deltasClose"));
    mClose->setAutoRaise(true);
    mClose->setText(QStringLiteral("×"));
    mClose->setToolTip(tr("Hide the result deltas on the map"));
    mClose->setAccessibleName(tr("Hide the result deltas on the map"));
    row->addWidget(mClose);

    connect(mCompared, &QComboBox::currentIndexChanged, this, [this] {
        if (mFilling || !mService)
            return;
        // A new run shown takes its own baseline.
        fillBaselines(mService->baselineFor(mCompared->currentData().toString()));
        load();
    });
    connect(mBaseline, &QComboBox::currentIndexChanged, this, [this] {
        if (!mFilling)
            load();
    });
    connect(mQuantity, &QComboBox::currentIndexChanged, this, [this] {
        mModel->setQuantity(ResultDeltaModel::Quantity(mQuantity->currentData().toInt()));
        load();
    });
    connect(mClose, &QToolButton::clicked, this, &ResultDeltasBar::closeRequested);
    connect(mModel, &ResultDeltaModel::changed, this, [this] {
        mOverlay->rebuild();
        emit overlayChanged();
    });
    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] {
        applyTheme();
        emit overlayChanged();
    });
    mOverlay->setVisible(false);
    applyTheme();
}

ResultDeltasBar::~ResultDeltasBar() = default;

void ResultDeltasBar::setService(ScenarioService *service)
{
    if (mService == service)
        return;
    if (mService)
        disconnect(mService, nullptr, this, nullptr);
    mService = service;
    if (service)
        connect(service, &ScenarioService::stateChanged, this, &ResultDeltasBar::onStateChanged);
    showLatest();
}

void ResultDeltasBar::setObjectIds(std::function<QStringList(const QString &)> ids)
{
    mIds = std::move(ids);
}

void ResultDeltasBar::setFlowUnits(std::function<int()> flowUnits)
{
    mFlowUnits = std::move(flowUnits);
}

void ResultDeltasBar::showLatest()
{
    mFilling = true;
    mCompared->clear();
    mLatest = mService ? mService->latestRun() : QString();
    if (mService) {
        const history::State &state = mService->state();
        for (auto it = state.runs.crbegin(); it != state.runs.crend(); ++it)
            if (!it->revisionId.isEmpty())
                mCompared->addItem(runText(state, *it), it->id);
        mCompared->setCurrentIndex(qMax(0, mCompared->findData(mLatest)));
    }
    mCompared->setEnabled(mCompared->count() > 1);
    mFilling = false;
    fillBaselines(mService ? mService->baselineFor(mCompared->currentData().toString())
                           : QString());
    load();
}

void ResultDeltasBar::onStateChanged()
{
    // A new run (or a switch to another line) is shown at once; otherwise the choices made here
    // stay while they exist.
    if (!mService)
        return;
    const QString compared = mCompared->currentData().toString();
    const QString baseline = mBaseline->currentData().toString();
    const history::State &state = mService->state();
    if (compared.isEmpty() || !state.run(compared) || mService->latestRun() != mLatest) {
        showLatest();
        return;
    }
    fillBaselines(state.run(baseline) ? baseline : mService->baselineFor(compared));
    load();
}

void ResultDeltasBar::fillBaselines(const QString &select)
{
    mFilling = true;
    mBaseline->clear();
    if (mService) {
        const history::State &state = mService->state();
        const QString compared = mCompared->currentData().toString();
        const QString automatic = mService->baselineFor(compared);
        mBaseline->addItem(tr("Choose a run"), QString());
        for (auto it = state.runs.crbegin(); it != state.runs.crend(); ++it) {
            if (it->id == compared || it->revisionId.isEmpty())
                continue;
            QString text = runText(state, *it);
            if (it->id == automatic)
                text = tr("%1 (baseline)").arg(text);
            mBaseline->addItem(text, it->id);
        }
        mBaseline->setCurrentIndex(qMax(0, mBaseline->findData(select)));
    }
    mBaseline->setEnabled(mBaseline->count() > 1);
    mFilling = false;
}

void ResultDeltasBar::load()
{
    // Hidden, the bar reads nothing: it catches up when shown.
    if (isHidden()) {
        mStale = true;
        return;
    }
    mStale = false;
    if (mFlowUnits)
        mModel->setFlowUnits(mFlowUnits());
    const QString compared = mCompared->currentData().toString();
    const QString baseline = mBaseline->currentData().toString();
    const history::State *state = mService ? &mService->state() : nullptr;
    const history::Run *c = state ? state->run(compared) : nullptr;
    const history::Run *b = state ? state->run(baseline) : nullptr;
    mModel->setRuns(compared, c ? c->label : QString(), baseline, b ? b->label : QString());
    const int request = ++mRequest;
    if (!c) {
        mModel->setMessage(tr("No runs kept in this project yet: run the model to compare "
                              "results."));
        return;
    }
    if (!b) {
        mModel->setMessage(tr("No earlier run on this line: choose a run to compare against."));
        return;
    }
    const ResultDeltaModel::Quantity q = mModel->quantity();
    const QStringList ids = mIds ? mIds(ResultDeltaModel::objectKind(q)) : QStringList();
    mModel->setMessage(tr("Reading %1 and %2…").arg(b->label, c->label));
    const QPointer<ResultDeltasBar> self(this);
    mService->readRunSummaries(
        baseline, compared, ResultDeltaModel::summaryType(q), ResultDeltaModel::summaryVariable(q),
        ids,
        [self, request, q](const history::Result &r, const QHash<QString, double> &before,
                           const QHash<QString, double> &after) {
            if (!self || request != self->mRequest || self->mModel->quantity() != q)
                return;
            if (!r.ok()) {
                self->mModel->setMessage(r.error);
                return;
            }
            self->mModel->setValues(before, after);
            if (self->mModel->deltas().isEmpty())
                self->mModel->setMessage(
                    tr("These runs kept no %1 values.").arg(ResultDeltaModel::label(q).toLower()));
        });
}

void ResultDeltasBar::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    mOverlay->setVisible(true);
    if (mStale)
        onStateChanged();
    emit overlayChanged();
}

void ResultDeltasBar::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);
    mOverlay->setVisible(false);
    emit overlayChanged();
}

void ResultDeltasBar::applyTheme()
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    const QFont small = scaledFont(font(), 12.0 / 13.0);
    setStyleSheet(QStringLiteral("QWidget#resultDeltasBar { background: %1; border-bottom: "
                                 "1px solid %2; }")
                      .arg(c.surfaceWindow.name(), c.border.name()));
    for (QLabel *label : findChildren<QLabel *>(QString(), Qt::FindDirectChildrenOnly)) {
        label->setFont(small);
        QPalette p = label->palette();
        p.setColor(QPalette::WindowText, c.hintText);
        label->setPalette(p);
    }
}

} // namespace openswmmvis::ui
