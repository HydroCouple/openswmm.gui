/**
 * @file      exportseriesmodel.cpp
 * @brief     The patches Export patch's "One patch per revision" would write (screen 17, G17).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "history/exportseriesmodel.h"

#include <QFont>
#include <QFontDatabase>
#include <QLocale>

#include <algorithm>

namespace openswmmvis::history
{

ExportSeriesModel::ExportSeriesModel(QObject *parent) : QAbstractTableModel(parent) {}

void ExportSeriesModel::setState(const State &state)
{
    beginResetModel();
    mState = state;
    mRows.clear();
    mProblem.clear();
    endResetModel();
}

void ExportSeriesModel::setRange(const QString &fromRevision, const QString &toRevision)
{
    beginResetModel();
    mRows.clear();
    mProblem.clear();
    if (fromRevision.isEmpty() || toRevision.isEmpty()) {
        mProblem = tr("A series needs a From and a To revision.");
    } else if (fromRevision == toRevision) {
        mProblem = tr("From and To are the same revision: there is nothing to export.");
    } else {
        // Walk To's first parents back to From; the rows are the walk, oldest first.
        QVector<Row> walk;
        QString at = toRevision;
        while (!at.isEmpty() && at != fromRevision) {
            const Revision *r = mState.revision(at);
            if (!r)
                break;
            walk.push_back({*r, -1, 0});
            at = r->parents.isEmpty() ? QString() : r->parents.front();
        }
        if (at != fromRevision)
            mProblem = tr("From must be an earlier revision on To's line.");
        else
            mRows = QVector<Row>(walk.crbegin(), walk.crend());
    }
    renumber();
    endResetModel();
}

void ExportSeriesModel::setObjectCount(const QString &revisionId, int objects)
{
    for (Row &row : mRows)
        if (row.revision.id == revisionId)
            row.objects = objects;
    renumber();
    if (!mRows.isEmpty())
        emit dataChanged(index(0, 0), index(rowCount() - 1, ColumnCount - 1));
}

QStringList ExportSeriesModel::revisionIds() const
{
    QStringList out;
    for (const Row &row : mRows)
        out << row.revision.id;
    return out;
}

QString ExportSeriesModel::parentOf(const QString &revisionId) const
{
    const Revision *r = mState.revision(revisionId);
    return r && !r->parents.isEmpty() ? r->parents.front() : QString();
}

int ExportSeriesModel::patchCount() const
{
    return int(
        std::count_if(mRows.cbegin(), mRows.cend(), [](const Row &row) { return row.number > 0; }));
}

int ExportSeriesModel::objectCount() const
{
    int n = 0;
    for (const Row &row : mRows)
        n += std::max(0, row.objects);
    return n;
}

QString ExportSeriesModel::fileName(int number, const QString &title)
{
    return QStringLiteral("%1-%2.swmmpatch")
        .arg(number, 4, 10, QLatin1Char('0'))
        .arg(ExportSeriesModel::slug(title));
}

QString ExportSeriesModel::slug(const QString &title)
{
    QString slug;
    for (const QChar c : title) {
        if (c.unicode() < 128 && c.isLetterOrNumber())
            slug += c.toLower();
        else if (!slug.isEmpty() && !slug.endsWith(QLatin1Char('-')))
            slug += QLatin1Char('-');
        if (slug.size() >= 48)
            break;
    }
    while (slug.endsWith(QLatin1Char('-')))
        slug.chop(1);
    return slug.isEmpty() ? QStringLiteral("revision") : slug;
}

void ExportSeriesModel::renumber()
{
    int n = 0;
    for (Row &row : mRows)
        row.number = row.objects == 0 ? 0 : ++n;
}

int ExportSeriesModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(mRows.size());
}

int ExportSeriesModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant ExportSeriesModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= mRows.size())
        return {};
    const Row &row = mRows[index.row()];
    const Revision &r = row.revision;
    const QString message = r.message.section(QLatin1Char('\n'), 0, 0);
    switch (role) {
    case RevisionIdRole:
        return r.id;
    case LabelRole:
        return mState.revisionLabel(r.id);
    case MessageRole:
        return message;
    case SkippedRole:
        return row.number == 0;
    case Qt::FontRole:
        if (index.column() == FileColumn) {
            QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
            mono.setPointSizeF(QFont().pointSizeF() * 12.0 / 13.0);
            return mono;
        }
        return {};
    case DetailRole: {
        QStringList parts;
        if (!r.author.isEmpty())
            parts << r.author;
        if (r.createdAt.isValid())
            parts << QLocale().toString(r.createdAt.toLocalTime().date(), QStringLiteral("MMM d"));
        if (row.objects == 0)
            parts << tr("no change, skipped");
        else if (row.objects > 0)
            parts << (row.objects == 1 ? tr("1 object") : tr("%1 objects").arg(row.objects));
        return parts.join(QStringLiteral(" · "));
    }
    case Qt::AccessibleTextRole:
    case Qt::DisplayRole:
        switch (index.column()) {
        case NumberColumn:
            return row.number > 0 ? QStringLiteral("%1").arg(row.number, 4, 10, QLatin1Char('0'))
                                  : QStringLiteral("—");
        case RevisionColumn:
            return QStringLiteral("%1 %2").arg(mState.revisionLabel(r.id), message);
        case FileColumn:
            return row.number > 0 ? fileName(row.number, r.message) : tr("(none)");
        default:
            return {};
        }
    default:
        return {};
    }
}

QVariant ExportSeriesModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return {};
    switch (section) {
    case NumberColumn:
        return tr("#");
    case RevisionColumn:
        return tr("Revision");
    case FileColumn:
        return tr("File");
    default:
        return {};
    }
}

} // namespace openswmmvis::history
