// GPL-3.0-or-later

/**
 * @file      particletracereportdialog.cpp
 * @brief     A particle trace's report (see particletracereportdialog.h).
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/dialogs/particletracereportdialog.h"
#include "layers/particletracelayer.h"
#include "layers/swmm2dresultslayer.h" // complete for the trace's QPointer member
#include "output/particletracefile.h"
#include "ui/util/numerictablewidgetitem.h"
#include "ui/util/tableclipboard.h"
#include <QDateTime>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimeZone>
#include <QVBoxLayout>
#include <cmath>

namespace openswmmvis::ui
{
using namespace openswmmvis::particles;

namespace
{

QString number(double v)
{
    return QString::number(v, 'g', 6);
}

/** Days since 1899-12-30 as a UTC wall-clock date and time. */
QString dateTime(double days)
{
    return QDateTime(QDate(1899, 12, 30), QTime(0, 0), QTimeZone::UTC)
        .addMSecs(qint64(std::llround(days * 86400000.)))
        .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
}

QTableWidget *table(const QString &name, const QStringList &headers, QWidget *parent)
{
    auto *t = new QTableWidget(0, int(headers.size()), parent);
    t->setObjectName(name);
    t->setHorizontalHeaderLabels(headers);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->verticalHeader()->setVisible(false);
    t->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    TableClipboard::install(t, {.copyOnly = true});
    return t;
}

void addRow(QTableWidget *t, const QStringList &cells)
{
    const int row = t->rowCount();
    t->insertRow(row);
    for (int col = 0; col < cells.size(); ++col)
        t->setItem(row, col, new NumericTableWidgetItem(cells[col]));
}

QString kindName(ReleaseSource::Kind kind)
{
    switch (kind) {
    case ReleaseSource::Kind::Point:
        return ParticleTraceReportDialog::tr("Point");
    case ReleaseSource::Kind::Segment:
        return ParticleTraceReportDialog::tr("Line");
    case ReleaseSource::Kind::Triangle:
        return ParticleTraceReportDialog::tr("Triangle");
    case ReleaseSource::Kind::Cell:
        return ParticleTraceReportDialog::tr("Cell");
    case ReleaseSource::Kind::Polygon:
        return ParticleTraceReportDialog::tr("Polygon");
    }
    return {};
}

} // namespace

ParticleTraceReportDialog *ParticleTraceReportDialog::showFor(ParticleTraceLayer *trace,
                                                              QWidget *parent)
{
    ParticleTraceReader reader;
    ParticleTraceReport report;
    QString error;
    if (!trace || !reader.open(trace->sourceDescription(), &error) ||
        !buildParticleTraceReport(reader, report, &error)) {
        QMessageBox::warning(parent, tr("Particle Trace Report"),
                             tr("Cannot read the particle trace: %1").arg(error));
        return nullptr;
    }
    auto *dialog = new ParticleTraceReportDialog(trace->name(), report, parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->show();
    return dialog;
}

ParticleTraceReportDialog::ParticleTraceReportDialog(const QString &name,
                                                     const ParticleTraceReport &report,
                                                     QWidget *parent)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("particleTraceReportDialog"));
    setWindowTitle(tr("Particle Trace Report — %1").arg(name));
    resize(860, 520);
    auto *layout = new QVBoxLayout(this);

    // The summary: the release, the end of the run, the warnings.
    const ReleaseSchedule &s = report.schedule;
    QStringList lines;
    lines << tr("%1 particles released as a %2 of mass %3, starting %4 h after the results "
                "start%5, into %6.")
                 .arg(s.particleCount)
                 .arg(s.mode == ReleaseMode::Pulse ? tr("pulse") : tr("constant release"))
                 .arg(number(s.totalMass()))
                 .arg(number(s.start / 3600.))
                 .arg(s.duration > 0 ? tr(" over %1 h").arg(number(s.duration / 3600.)) : QString())
                 .arg(report.resultsPath);
    bool missing = report.unplaced < 0;
    for (const auto &source : report.sources)
        missing = missing || source.particles < 0;
    for (const auto &arrival : report.arrivals)
        missing = missing || arrival.mass < 0;
    if (!report.balance.empty()) {
        const int last = int(report.balance.size()) - 1;
        const TracerBalance &b = report.balance.back();
        lines << tr("At the end (%1): released %2; still moving %3, stranded %4, left through the "
                    "boundary %5, into the 1D network %6, decayed %7, expired %8; closure %9.")
                     .arg(dateTime(report.timesDays[size_t(last)]), number(b[Released]),
                          number(b[ActiveMass]), number(b[StrandedMass]),
                          number(b[ExitedBoundaryMass]), number(b[Exited1DMass]),
                          number(b[DecayedMass]), number(b[ExpiredMass]),
                          number(report.closure(last)));
    }
    if (report.unplaced > 0)
        lines << tr("%n particle(s) started outside the mesh and were never released.", nullptr,
                    report.unplaced);
    if (report.heldWarnings > 0)
        lines << tr("%n particle step(s) stopped at the step or reflection cap and held in place.",
                    nullptr, report.heldWarnings);
    if (!report.arrivals.empty())
        lines << tr("Arrivals are timed to the end of the tracking step that reached the target; "
                    "travel time runs from each particle's release.");
    if (missing)
        lines << tr("Values shown as — were not stored by the version that wrote this trace.");
    auto *summary = new QLabel(lines.join('\n'), this);
    summary->setObjectName(QStringLiteral("particleTraceReportSummary"));
    summary->setWordWrap(true);
    summary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(summary);

    auto *tabs = new QTabWidget(this);
    layout->addWidget(tabs, 1);

    auto *balance = table(QStringLiteral("particleTraceBalanceTable"),
                          {tr("Time"), tr("Released"), tr("Moving"), tr("Stranded"),
                           tr("Left through the boundary"), tr("Into the 1D network"),
                           tr("Decayed"), tr("Expired"), tr("Closure")},
                          tabs);
    for (size_t f = 0; f < report.balance.size(); ++f) {
        const TracerBalance &b = report.balance[f];
        QStringList cells{dateTime(report.timesDays[f])};
        for (int term = 0; term < BalanceTermCount; ++term)
            cells << number(b[size_t(term)]);
        cells << number(report.closure(int(f)));
        addRow(balance, cells);
    }
    balance->resizeColumnsToContents();
    tabs->addTab(balance, tr("Mass balance"));

    const QString none = QStringLiteral("—");
    auto *sources = table(QStringLiteral("particleTraceSourcesTable"),
                          {tr("Source"), tr("Kind"), tr("Particles"), tr("Mass")}, tabs);
    for (const auto &source : report.sources)
        addRow(sources, {QString::number(source.sourceId), kindName(source.kind),
                         source.particles >= 0 ? QString::number(source.particles) : none,
                         source.particles >= 0 ? number(source.mass) : none});
    sources->resizeColumnsToContents();
    tabs->addTab(sources, tr("Release sources"));

    auto *arrivals = table(QStringLiteral("particleTraceArrivalsTable"),
                           {tr("Target"), tr("Cells"), tr("Particles"), tr("% of released"),
                            tr("Mass on arrival"), tr("First (h)"), tr("Median (h)"),
                            tr("Mean (h)"), tr("Last (h)")},
                           tabs);
    for (const auto &a : report.arrivals) {
        const bool any = a.particles > 0;
        addRow(arrivals, {a.name, QString::number(a.cells), QString::number(a.particles),
                          number(100 * a.share), a.mass >= 0 ? number(a.mass) : none,
                          any ? number(a.firstHours) : none, any ? number(a.medianHours) : none,
                          any ? number(a.meanHours) : none, any ? number(a.lastHours) : none});
    }
    arrivals->resizeColumnsToContents();
    tabs->addTab(arrivals, tr("Arrivals"));

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

} // namespace openswmmvis::ui
