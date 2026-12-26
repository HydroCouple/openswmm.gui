/**
 * @file      propertyjson.h
 * @brief     Save and restore an options object's declared Qt properties as versioned JSON.
 *
 * Writes the same {version: 1, values: {...}} shape as MeshProfilePlotOptions::toJson, so every
 * saved profile stores its options one way. Header-only so the test targets that compile the
 * option classes need no extra source.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#ifndef OPENSWMMVIS_PROPERTYJSON_H
#define OPENSWMMVIS_PROPERTYJSON_H

#include <QBrush>
#include <QColor>
#include <QCoreApplication>
#include <QFont>
#include <QJsonArray>
#include <QJsonObject>
#include <QMetaEnum>
#include <QMetaObject>
#include <QMetaProperty>
#include <QPair>
#include <QPen>
#include <QPointF>
#include <QSignalBlocker>
#include <QVector>

namespace PropertyJson
{
/**
 * @brief Serialize the properties an object's own class declares.
 * @param[in] object Options object; properties inherited from QObject are not written.
 * @return Owned {version 1, values} object. Pens keep color/width/style, brushes color/style,
 *         colors ARGB hex, fonts QFont text, points two-number arrays and enums their integer.
 */
inline QJsonObject toJson(const QObject &object)
{
    const QMetaObject *meta = object.metaObject();
    QJsonObject values;
    for (int i = meta->propertyOffset(); i < meta->propertyCount(); ++i) {
        const QMetaProperty property = meta->property(i);
        const QVariant value = property.read(&object);
        QJsonValue json;
        if (value.metaType() == QMetaType::fromType<QPen>()) {
            const QPen pen = value.value<QPen>();
            QJsonObject o{{"color", pen.color().name(QColor::HexArgb)},
                          {"width", pen.widthF()},
                          {"style", int(pen.style())}};
            // A dashed pen keeps its pattern; cap and join only when not QPen's defaults.
            if (pen.style() == Qt::CustomDashLine) {
                QJsonArray dashes;
                for (const qreal dash : pen.dashPattern())
                    dashes.append(dash);
                o["dashes"] = dashes;
            }
            if (pen.capStyle() != Qt::SquareCap)
                o["cap"] = int(pen.capStyle());
            if (pen.joinStyle() != Qt::BevelJoin)
                o["join"] = int(pen.joinStyle());
            json = o;
        } else if (value.metaType() == QMetaType::fromType<QBrush>()) {
            const QBrush brush = value.value<QBrush>();
            json = QJsonObject{{"color", brush.color().name(QColor::HexArgb)},
                               {"style", int(brush.style())}};
        } else if (value.metaType() == QMetaType::fromType<QColor>())
            json = value.value<QColor>().name(QColor::HexArgb);
        else if (value.metaType() == QMetaType::fromType<QFont>())
            json = value.value<QFont>().toString();
        else if (value.metaType() == QMetaType::fromType<QPointF>()) {
            const QPointF point = value.toPointF();
            json = QJsonArray{point.x(), point.y()};
        } else if (property.isEnumType())
            json = value.toInt();
        else
            json = QJsonValue::fromVariant(value);
        values.insert(QString::fromLatin1(property.name()), json);
    }
    return QJsonObject{{"version", 1}, {"values", values}};
}

/**
 * @brief Decode every recognized value before applying any, then emit the object's changed().
 * @param[in,out] object Options object with a changed() signal; untouched on failure.
 * @param[in] json Empty is a successful no-op; otherwise version 1 with an object of values.
 *                 Missing properties keep their values; unknown keys are ignored.
 * @param[out] error Optional diagnostic naming the first malformed property; cleared on entry.
 * @return False before any write for a malformed recognized value or another version. True
 *         writes the staged values with signals blocked, then emits changed() once.
 * @note Limits pen width to [0, 100], pen style to [0, 6] (6, a custom dash, needs an even list
 *       of dashes in (0, 1000]), pen cap and join to Qt's values, and brush style to [0, 14]; enums
 *       must name a key. Other values convert through QVariant and the class's setter clamps.
 */
inline bool fromJson(QObject &object, const QJsonObject &json, QString *error = nullptr)
{
    if (error)
        error->clear();
    if (json.isEmpty())
        return true;
    const auto fail = [&](const QString &field) {
        if (error)
            *error = QCoreApplication::translate("PropertyJson", "Invalid saved display option: %1")
                         .arg(field);
        return false;
    };
    if (json.value("version").toInt() != 1 || !json.value("values").isObject())
        return fail(QCoreApplication::translate("PropertyJson", "version"));
    const QJsonObject values = json.value("values").toObject();
    const QMetaObject *meta = object.metaObject();
    QVector<QPair<int, QVariant>> pending;
    for (int i = meta->propertyOffset(); i < meta->propertyCount(); ++i) {
        const QMetaProperty property = meta->property(i);
        const QString name = QString::fromLatin1(property.name());
        if (!values.contains(name))
            continue;
        const QJsonValue value = values.value(name);
        QVariant result;
        const auto type = property.metaType();
        if (type == QMetaType::fromType<QPen>() || type == QMetaType::fromType<QBrush>()) {
            if (!value.isObject())
                return fail(name);
            const auto o = value.toObject();
            const QColor color(o.value("color").toString());
            if (!color.isValid() || !o.value("style").isDouble())
                return fail(name);
            const int style = o.value("style").toInt(-1);
            if (type == QMetaType::fromType<QPen>()) {
                if (!o.value("width").isDouble() || o.value("width").toDouble() < 0 ||
                    o.value("width").toDouble() > 100 || style < 0 ||
                    style > int(Qt::CustomDashLine))
                    return fail(name);
                QPen pen(color, o.value("width").toDouble(), Qt::PenStyle(style));
                if (style == int(Qt::CustomDashLine)) {
                    const QJsonArray dashes = o.value("dashes").toArray();
                    if (dashes.isEmpty() || dashes.size() % 2 != 0)
                        return fail(name);
                    QList<qreal> pattern;
                    for (const QJsonValue &dash : dashes) {
                        if (!dash.isDouble() || dash.toDouble() <= 0 || dash.toDouble() > 1000)
                            return fail(name);
                        pattern.append(dash.toDouble());
                    }
                    pen.setDashPattern(pattern);
                }
                if (o.contains("cap")) {
                    const int cap = o.value("cap").toInt(-1);
                    if (!o.value("cap").isDouble() ||
                        (cap != Qt::FlatCap && cap != Qt::SquareCap && cap != Qt::RoundCap))
                        return fail(name);
                    pen.setCapStyle(Qt::PenCapStyle(cap));
                }
                if (o.contains("join")) {
                    const int join = o.value("join").toInt(-1);
                    if (!o.value("join").isDouble() ||
                        (join != Qt::MiterJoin && join != Qt::BevelJoin && join != Qt::RoundJoin &&
                         join != Qt::SvgMiterJoin))
                        return fail(name);
                    pen.setJoinStyle(Qt::PenJoinStyle(join));
                }
                result = QVariant::fromValue(pen);
            } else {
                if (style < 0 || style > 14)
                    return fail(name);
                result = QVariant::fromValue(QBrush(color, Qt::BrushStyle(style)));
            }
        } else if (type == QMetaType::fromType<QColor>()) {
            const QColor color(value.toString());
            if (!color.isValid())
                return fail(name);
            result = color;
        } else if (type == QMetaType::fromType<QFont>()) {
            QFont font;
            if (!value.isString() || !font.fromString(value.toString()))
                return fail(name);
            result = font;
        } else if (type == QMetaType::fromType<QPointF>()) {
            const auto array = value.toArray();
            if (array.size() != 2 || !array[0].isDouble() || !array[1].isDouble())
                return fail(name);
            result = QPointF(array[0].toDouble(), array[1].toDouble());
        } else if (property.isEnumType()) {
            const int number = value.toInt(-999);
            if (!value.isDouble() || !property.enumerator().valueToKey(number))
                return fail(name);
            result = number;
        } else {
            result = value.toVariant();
            if (!result.convert(type))
                return fail(name);
        }
        pending.append({i, result});
    }
    {
        const QSignalBlocker blocker(&object);
        for (const auto &entry : pending)
            meta->property(entry.first).write(&object, entry.second);
    }
    QMetaObject::invokeMethod(&object, "changed", Qt::DirectConnection);
    return true;
}
} // namespace PropertyJson

#endif // OPENSWMMVIS_PROPERTYJSON_H
