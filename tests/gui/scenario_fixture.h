/**
 * @file      scenario_fixture.h
 * @brief     Builds a GeoPackage project with history from text edits of an .inp model.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Each save writes the edited model over the project in place, as SWMMVis's Save does
 * (swmm_model_write_with_plugin into the existing file), so the project keeps its history.
 * Commits, scenarios, switches and runs go through the engine.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef SCENARIO_FIXTURE_H
#define SCENARIO_FIXTURE_H

#include "history/scenariohistory.h"

#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_model.h>
#include <openswmm/engine/openswmm_scenario.h>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QThread>
#include <QRegularExpression>
#include <QString>

#include <functional>

namespace scenario_fixture
{

inline constexpr const char *kGeoPackagePlugin = "org.hydrocouple.openswmm.plugins.geopackage";

/// One replacement in the model's text: a multi-line regular expression and its replacement.
struct Edit {
    QString pattern;
    QString replacement;
};

inline QString readText(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};
    return QString::fromUtf8(f.readAll());
}

inline bool writeText(const QString &path, const QString &text)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        return false;
    return f.write(text.toUtf8()) >= 0;
}

/// @p text with every edit applied; an edit that matches nothing leaves an error in @p error.
inline QString edited(QString text, const QVector<Edit> &edits, QString *error)
{
    for (const Edit &e : edits) {
        const QRegularExpression re(e.pattern, QRegularExpression::MultilineOption);
        if (!re.match(text).hasMatch()) {
            if (error)
                *error = QStringLiteral("no match for %1").arg(e.pattern);
            return text;
        }
        text.replace(re, e.replacement);
    }
    return text;
}

/// Wait for the next whole second: the history stamps revisions and runs to the second, and
/// revisions in different seconds number the same way on every machine.
inline void nextSecond()
{
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    while (QDateTime::currentSecsSinceEpoch() == now)
        QThread::msleep(20);
}

class Builder
{
public:
    /// @p dir is emptied and holds the work files and the project, @p fileName.
    Builder(const QString &dir, const QString &baseInp,
            const QString &fileName = QStringLiteral("project.gpkg"))
        : mDir(dir)
    {
        QDir(mDir).removeRecursively();
        QDir().mkpath(mDir);
        mText = readText(baseInp);
        mGpkg = QDir(mDir).filePath(fileName);
        if (mText.isEmpty())
            mError = QStringLiteral("cannot read ") + baseInp;
    }

    QString project() const { return mGpkg; }
    QString error() const { return mError; }
    bool ok() const { return mError.isEmpty(); }
    QString text() const { return mText; }
    void setText(const QString &text) { mText = text; }

    /// Edit the model's text and save it over the project.
    bool save(const QVector<Edit> &edits = {})
    {
        if (!ok())
            return false;
        QString why;
        const QString next = edited(mText, edits, &why);
        if (!why.isEmpty()) {
            mError = why;
            return false;
        }
        mText = next;
        const QString inp = QDir(mDir).filePath(QStringLiteral("work.inp"));
        if (!writeText(inp, mText)) {
            mError = QStringLiteral("cannot write ") + inp;
            return false;
        }
        SWMM_Engine e = swmm_engine_create();
        int rc = swmm_engine_open(e, inp.toUtf8().constData(), nullptr, nullptr, nullptr);
        if (rc == SWMM_OK)
            rc = swmm_model_write_with_plugin(e, mGpkg.toUtf8().constData(), kGeoPackagePlugin);
        if (rc != SWMM_OK) {
            const char *msg = swmm_get_last_error_msg(e);
            mError = QStringLiteral("save: %1").arg(QString::fromUtf8(msg ? msg : ""));
        }
        swmm_engine_close(e);
        swmm_engine_destroy(e);
        return rc == SWMM_OK;
    }

    /// Commit the working copy; returns the revision ID.
    QString commit(const QString &message, const QString &author = QStringLiteral("Ada Modeler"),
                   const QString &agent = {})
    {
        if (!ok())
            return {};
        nextSecond();
        openswmmvis::history::Actor who;
        who.author = author;
        who.agentSession = agent;
        who.app = QStringLiteral("scenario_fixture");
        const auto r = openswmmvis::history::engine::commit(mGpkg, message, who);
        if (!r.ok())
            mError = QStringLiteral("commit: ") + r.error;
        return r.value;
    }

    bool createScenario(const QString &name, const QString &from, const QString &description = {})
    {
        const auto r = openswmmvis::history::engine::createScenario(mGpkg, name, from, description);
        if (!r.ok())
            mError = QStringLiteral("create: ") + r.error;
        return r.ok();
    }

    bool tag(const QString &name, const QString &ref)
    {
        const auto r = openswmmvis::history::engine::tagMilestone(mGpkg, name, ref, {});
        if (!r.ok())
            mError = QStringLiteral("tag: ") + r.error;
        return r.ok();
    }

    /// Switch to @p ref, discarding nothing (the working copy must be clean); @p text is the
    /// model text of that ref, which the next save starts from.
    bool switchTo(const QString &ref, const QString &text)
    {
        const auto r = openswmmvis::history::engine::switchTo(mGpkg, ref, SWMM_SCN_REFUSE, {});
        if (!r.ok()) {
            mError = QStringLiteral("switch: ") + r.error;
            return false;
        }
        mText = text;
        return true;
    }

    /// Run the project's working copy into the project itself: its options name the
    /// GeoPackage output and report writers and the project as their path, or, with
    /// @p namedWriters, the run names them as SWMMVis does (swmm_engine_set_run_writers) and the
    /// model names none. @p atStep is called after each step with the elapsed days.
    bool run(bool namedWriters = false, const std::function<void(SWMM_Engine, double)> &atStep = {})
    {
        nextSecond();
        const QString rpt = QDir(mDir).filePath(QStringLiteral("run.rpt"));
        // Named writers keep the .out given here, so it must not be the project.
        const QString out = namedWriters ? QDir(mDir).filePath(QStringLiteral("run.out")) : mGpkg;
        SWMM_Engine e = swmm_engine_create();
        int rc = swmm_engine_open(e, mGpkg.toUtf8().constData(), rpt.toUtf8().constData(),
                                  out.toUtf8().constData(), kGeoPackagePlugin);
        if (rc == SWMM_OK && namedWriters)
            rc = swmm_engine_set_run_writers(e, kGeoPackagePlugin, kGeoPackagePlugin,
                                             mGpkg.toUtf8().constData());
        if (rc == SWMM_OK)
            rc = swmm_engine_initialize(e);
        if (rc == SWMM_OK)
            rc = swmm_engine_start(e, 1);
        double elapsed = 0.0;
        while (rc == SWMM_OK) {
            rc = swmm_engine_step(e, &elapsed);
            if (rc != SWMM_OK || elapsed <= 0.0)
                break;
            if (atStep)
                atStep(e, elapsed);
        }
        if (rc == SWMM_OK)
            rc = swmm_engine_end(e);
        if (rc == SWMM_OK)
            rc = swmm_engine_report(e);
        if (rc != SWMM_OK) {
            const char *msg = swmm_get_last_error_msg(e);
            mError = QStringLiteral("run: %1").arg(QString::fromUtf8(msg ? msg : ""));
        }
        swmm_engine_close(e);
        swmm_engine_destroy(e);
        return rc == SWMM_OK;
    }

    /// The options that send a run's results and its report (with the continuity errors) into
    /// the project.
    QVector<Edit> outputToProject() const
    {
        return {{QStringLiteral("^\\[OPTIONS\\]\\n"),
                 QStringLiteral("[OPTIONS]\nIO_OUTPUT_WRITER     %1\nIO_OUTPUT_PATH       \"%2\"\n"
                                "IO_REPORT_WRITER     %1\nIO_REPORT_PATH       \"%2\"\n")
                     .arg(QLatin1String(kGeoPackagePlugin), mGpkg)}};
    }

private:
    QString mDir;
    QString mGpkg;
    QString mText;
    QString mError;
};

} // namespace scenario_fixture

#endif // SCENARIO_FIXTURE_H
