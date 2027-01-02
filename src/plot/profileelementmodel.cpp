/**
 * @file      profileelementmodel.cpp
 * @brief     The things a profile draws, one row each: a second view on its display options.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#include "plot/profileelementmodel.h"

#include <QJsonValue>

#include <cmath>
#include <optional>

namespace
{
constexpr double kMaxWidth = 20.0;

bool finite(const QVariant &value, double &out)
{
    bool ok = false;
    out = value.toDouble(&ok);
    return ok && std::isfinite(out);
}

QColor opaque(QColor color)
{
    color.setAlpha(255);
    return color;
}
} // namespace

ProfileElementModel::ProfileElementModel(QObject *parent) : QAbstractListModel(parent) {}

void ProfileElementModel::setElements(QVector<Element> elements)
{
    beginResetModel();
    m_elements = std::move(elements);
    endResetModel();
}

QStringList ProfileElementModel::ids() const
{
    QStringList out;
    out.reserve(m_elements.size());
    for (const auto &e : m_elements)
        out << e.id;
    return out;
}

int ProfileElementModel::rowOf(const QString &id) const
{
    for (int i = 0; i < m_elements.size(); ++i)
        if (m_elements[i].id == id)
            return i;
    return -1;
}

QModelIndex ProfileElementModel::indexOf(const QString &id) const
{
    const int row = rowOf(id);
    return row < 0 ? QModelIndex() : index(row);
}

QVariant ProfileElementModel::value(const QString &id, int role) const
{
    return data(indexOf(id), role);
}

bool ProfileElementModel::setValue(const QString &id, const QVariant &value, int role)
{
    return setData(indexOf(id), value, role);
}

int ProfileElementModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_elements.size());
}

QVariant ProfileElementModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_elements.size())
        return {};
    const Element &e = m_elements[index.row()];
    switch (role) {
    case Qt::DisplayRole:
        return e.name;
    case IdRole:
        return e.id;
    case GroupRole:
        return e.group;
    case KindRole:
        return int(e.kind);
    case HasVisibilityRole:
        return bool(e.visible);
    case VisibleRole:
        return e.visible ? QVariant(e.visible()) : QVariant(true);
    case ColorRole:
        if (!e.color)
            return {};
        if (const QColor c = e.color(); c.isValid())
            return opaque(c);
        return {};
    case WidthRole:
        return e.width ? QVariant(e.width()) : QVariant();
    case PatternRole:
        return e.pattern ? QVariant(int(e.pattern())) : QVariant();
    case PatternsRole: {
        if (!e.pattern)
            return QVariantList();
        QVariantList list;
        for (Pattern p : e.patterns)
            list << int(p);
        return list;
    }
    case HasOpacityRole:
        return bool(e.opacity);
    case OpacityRole:
        return e.opacity ? QVariant(e.opacity()) : QVariant();
    case SwatchRole:
        if (e.swatch)
            return QVariant::fromValue(e.swatch());
        if (e.color && e.color().isValid())
            return QVariant::fromValue(QBrush(opaque(e.color())));
        return QVariant::fromValue(QBrush(Qt::NoBrush));
    case HasTimeAndRangeRole:
        return bool(e.timeRule);
    case TimeRuleRole:
        return e.timeRule ? QVariant(int(e.timeRule())) : QVariant();
    case AutoRangeRole:
        return e.autoRange ? QVariant(e.autoRange()) : QVariant();
    case RangeMinRole:
        return e.range ? QVariant(e.range().first) : QVariant();
    case RangeMaxRole:
        return e.range ? QVariant(e.range().second) : QVariant();
    case RemovableRole:
        return e.removable;
    case MoreLabelRole:
        return e.moreLabel;
    case InLooksRole:
        return e.inLooks;
    default:
        return {};
    }
}

bool ProfileElementModel::setData(const QModelIndex &index, const QVariant &value, int role)
{
    if (!index.isValid() || index.row() >= m_elements.size())
        return false;
    // A copy: a setter may lead its owner to rebuild the rows while it runs.
    const Element e = m_elements[index.row()];
    double number = 0.0;
    switch (role) {
    case VisibleRole:
        if (!e.setVisible || value.typeId() != QMetaType::Bool)
            return false;
        e.setVisible(value.toBool());
        break;
    case ColorRole: {
        const QColor c = value.value<QColor>();
        if (!e.setColor || !c.isValid() || !e.color || !e.color().isValid())
            return false;
        e.setColor(opaque(c));
        break;
    }
    case WidthRole:
        if (!e.setWidth || !finite(value, number) || number <= 0.0 || number > kMaxWidth)
            return false;
        e.setWidth(number);
        break;
    case PatternRole: {
        const auto p = Pattern(value.toInt());
        if (!e.setPattern || p == Pattern::Other || !e.patterns.contains(p))
            return false;
        e.setPattern(p);
        break;
    }
    case OpacityRole:
        if (!e.setOpacity || !finite(value, number) || number < 0.0 || number > 1.0)
            return false;
        e.setOpacity(number);
        break;
    case TimeRuleRole: {
        const int rule = value.toInt();
        if (!e.setTimeRule || (rule != int(TimeRule::Exact) && rule != int(TimeRule::Hold)))
            return false;
        e.setTimeRule(TimeRule(rule));
        break;
    }
    case AutoRangeRole:
        if (!e.setAutoRange || value.typeId() != QMetaType::Bool || !e.autoRange)
            return false;
        e.setAutoRange(value.toBool());
        break;
    case RangeMinRole:
    case RangeMaxRole: {
        if (!e.setRange || !e.range || !finite(value, number))
            return false;
        auto [low, high] = e.range();
        (role == RangeMinRole ? low : high) = number;
        if (!(low < high))
            return false;
        e.setRange(low, high);
        break;
    }
    default:
        return false;
    }
    // The setter's object announces the change (refresh()); this row changed in any case.
    if (index.row() < m_elements.size() && m_elements[index.row()].id == e.id)
        emit dataChanged(this->index(index.row()), this->index(index.row()));
    return true;
}

Qt::ItemFlags ProfileElementModel::flags(const QModelIndex &index) const
{
    return index.isValid() ? Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable
                           : Qt::NoItemFlags;
}

QHash<int, QByteArray> ProfileElementModel::roleNames() const
{
    auto names = QAbstractListModel::roleNames();
    names.insert(IdRole, "elementId");
    names.insert(GroupRole, "group");
    names.insert(KindRole, "kind");
    names.insert(VisibleRole, "shown");
    names.insert(ColorRole, "color");
    names.insert(WidthRole, "width");
    names.insert(PatternRole, "pattern");
    names.insert(OpacityRole, "opacity");
    return names;
}

void ProfileElementModel::refresh()
{
    if (!m_elements.isEmpty())
        emit dataChanged(index(0), index(int(m_elements.size()) - 1));
}

QString ProfileElementModel::patternName(Pattern pattern)
{
    switch (pattern) {
    case Pattern::Solid:
        return QStringLiteral("solid");
    case Pattern::Dashed:
        return QStringLiteral("dashed");
    case Pattern::Dotted:
        return QStringLiteral("dotted");
    case Pattern::Other:
        break;
    }
    return {};
}

ProfileElementModel::Pattern ProfileElementModel::patternOf(Qt::PenStyle style)
{
    switch (style) {
    case Qt::SolidLine:
        return Pattern::Solid;
    case Qt::DashLine:
        return Pattern::Dashed;
    case Qt::DotLine:
        return Pattern::Dotted;
    default:
        return Pattern::Other;
    }
}

Qt::PenStyle ProfileElementModel::penStyleOf(Pattern pattern)
{
    switch (pattern) {
    case Pattern::Dashed:
        return Qt::DashLine;
    case Pattern::Dotted:
        return Qt::DotLine;
    default:
        return Qt::SolidLine;
    }
}

QJsonObject ProfileElementModel::styleOf(bool withVisibility) const
{
    QJsonObject rows;
    for (const Element &e : m_elements) {
        if (!e.inLooks)
            continue;
        QJsonObject row;
        if (e.color && e.setColor && e.color().isValid())
            row.insert(QStringLiteral("color"), opaque(e.color()).name(QColor::HexRgb));
        if (e.width && e.setWidth)
            row.insert(QStringLiteral("width"), e.width());
        if (e.pattern && e.setPattern)
            if (const QString name = patternName(e.pattern()); !name.isEmpty())
                row.insert(QStringLiteral("pattern"), name);
        if (e.opacity && e.setOpacity)
            row.insert(QStringLiteral("opacity"), e.opacity());
        if (withVisibility && e.visible && e.setVisible)
            row.insert(QStringLiteral("visible"), e.visible());
        if (!row.isEmpty())
            rows.insert(e.id, row);
    }
    return QJsonObject{{QStringLiteral("version"), 1}, {QStringLiteral("rows"), rows}};
}

bool ProfileElementModel::applyStyle(const QJsonObject &style, QString *error)
{
    const auto fail = [error](const QString &why) {
        if (error)
            *error = why;
        return false;
    };
    for (auto it = style.begin(); it != style.end(); ++it)
        if (it.key() != QLatin1String("version") && it.key() != QLatin1String("rows"))
            return fail(QStringLiteral("Unknown key \"%1\" in a look").arg(it.key()));
    if (style.value(QStringLiteral("version")).toInt(-1) != 1 ||
        !style.value(QStringLiteral("version")).isDouble())
        return fail(QStringLiteral("A look must have version 1"));
    if (!style.value(QStringLiteral("rows")).isObject())
        return fail(QStringLiteral("A look must have rows"));

    struct Change {
        int row = -1;
        std::optional<QColor> color;
        std::optional<double> width, opacity;
        std::optional<Pattern> pattern;
        std::optional<bool> visible;
    };
    QVector<Change> changes;
    const QJsonObject rows = style.value(QStringLiteral("rows")).toObject();
    for (auto it = rows.begin(); it != rows.end(); ++it) {
        if (!it.value().isObject())
            return fail(QStringLiteral("Look row \"%1\" is not an object").arg(it.key()));
        Change change;
        change.row = rowOf(it.key());
        const QJsonObject row = it.value().toObject();
        for (auto field = row.begin(); field != row.end(); ++field) {
            const QString key = field.key();
            const QJsonValue v = field.value();
            if (key == QLatin1String("color")) {
                const QColor c = QColor::fromString(v.toString());
                if (!v.isString() || !c.isValid())
                    return fail(QStringLiteral("Look row \"%1\": bad color").arg(it.key()));
                change.color = c;
            } else if (key == QLatin1String("width")) {
                if (!v.isDouble() || !(v.toDouble() > 0.0) || v.toDouble() > kMaxWidth)
                    return fail(QStringLiteral("Look row \"%1\": width outside (0, %2]")
                                    .arg(it.key())
                                    .arg(kMaxWidth));
                change.width = v.toDouble();
            } else if (key == QLatin1String("opacity")) {
                if (!v.isDouble() || v.toDouble() < 0.0 || v.toDouble() > 1.0)
                    return fail(QStringLiteral("Look row \"%1\": opacity outside [0, 1]")
                                    .arg(it.key()));
                change.opacity = v.toDouble();
            } else if (key == QLatin1String("pattern")) {
                const QString name = v.toString();
                std::optional<Pattern> p;
                for (Pattern candidate : {Pattern::Solid, Pattern::Dashed, Pattern::Dotted})
                    if (name == patternName(candidate))
                        p = candidate;
                if (!v.isString() || !p)
                    return fail(QStringLiteral("Look row \"%1\": unknown pattern").arg(it.key()));
                change.pattern = p;
            } else if (key == QLatin1String("visible")) {
                if (!v.isBool())
                    return fail(QStringLiteral("Look row \"%1\": visible must be true or false")
                                    .arg(it.key()));
                change.visible = v.toBool();
            } else {
                return fail(QStringLiteral("Look row \"%1\": unknown key \"%2\"")
                                .arg(it.key(), key));
            }
        }
        if (change.row >= 0 && m_elements[change.row].inLooks)
            changes.append(change);
    }

    const QVector<Element> elements = m_elements; // setters may lead to a rebuild
    for (const Change &c : std::as_const(changes)) {
        const Element &e = elements[c.row];
        if (c.color && e.setColor && e.color && e.color().isValid())
            e.setColor(opaque(*c.color));
        if (c.width && e.setWidth)
            e.setWidth(*c.width);
        if (c.pattern && e.setPattern && e.patterns.contains(*c.pattern))
            e.setPattern(*c.pattern);
        if (c.opacity && e.setOpacity)
            e.setOpacity(*c.opacity);
        if (c.visible && e.setVisible)
            e.setVisible(*c.visible);
    }
    refresh();
    return true;
}
