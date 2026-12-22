/**
 * @file      test_profileoptions_json.cpp
 * @brief     Saved-profile JSON of the 1D profile, attribute-track and groundwater options.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#include "plot/groundwatersectionstyle.h"
#include "plot/meshprofileplotoptions.h"
#include "plot/profileattributetrackoptions.h"
#include "plot/profileplotoptions.h"
#include "plot/propertyjson.h"

#include <QBrush>
#include <QFont>
#include <QJsonObject>
#include <QMetaEnum>
#include <QMetaProperty>
#include <QPen>
#include <QPointF>
#include <QSignalSpy>
#include <QtTest>

#include <functional>
#include <memory>

namespace
{
using Factory = std::function<std::unique_ptr<QObject>()>;

/**
 * @brief Change every writable property to another value of its own type.
 * @return Names of properties whose type this helper cannot change (should be none).
 */
QStringList perturbAll(QObject &object)
{
    QStringList unsupported;
    const QMetaObject *meta = object.metaObject();
    for (int i = meta->propertyOffset(); i < meta->propertyCount(); ++i) {
        const QMetaProperty property = meta->property(i);
        if (!property.isWritable())
            continue;
        QVariant value = property.read(&object);
        const QMetaType type = property.metaType();
        if (type == QMetaType::fromType<bool>()) {
            value = !value.toBool();
        } else if (property.isEnumType()) {
            const QMetaEnum e = property.enumerator();
            for (int k = 0; k < e.keyCount(); ++k)
                if (e.value(k) != value.toInt()) {
                    value = e.value(k);
                    break;
                }
        } else if (type == QMetaType::fromType<int>()) {
            value = value.toInt() + 1;
        } else if (type == QMetaType::fromType<double>()) {
            value = value.toDouble() * 0.5 + 0.25;
        } else if (type == QMetaType::fromType<QColor>()) {
            value = QColor(0x12, 0x34, 0x56, 200);
        } else if (type == QMetaType::fromType<QPen>()) {
            const QPen pen = value.value<QPen>();
            value = QVariant::fromValue(
                QPen(QColor(0x65, 0x43, 0x21), pen.widthF() + 0.5,
                     pen.style() == Qt::DashLine ? Qt::DotLine : Qt::DashLine));
        } else if (type == QMetaType::fromType<QBrush>()) {
            const QBrush brush = value.value<QBrush>();
            value = QVariant::fromValue(
                QBrush(QColor(0x22, 0x88, 0x44, 128),
                       brush.style() == Qt::SolidPattern ? Qt::Dense4Pattern : Qt::SolidPattern));
        } else if (type == QMetaType::fromType<QFont>()) {
            QFont font = value.value<QFont>();
            font.setPointSizeF(font.pointSizeF() > 0 ? font.pointSizeF() + 1 : 11);
            font.setBold(!font.bold());
            value = font;
        } else if (type == QMetaType::fromType<QPointF>()) {
            value = value.toPointF() + QPointF(0.125, -0.25);
        } else if (type == QMetaType::fromType<QString>()) {
            value = value.toString() + QStringLiteral("x");
        } else {
            unsupported.append(QString::fromLatin1(property.name()));
            continue;
        }
        property.write(&object, value);
    }
    return unsupported;
}

/** @brief The first writable QPen property, used to plant a malformed value. */
QString firstPenProperty(const QObject &object)
{
    const QMetaObject *meta = object.metaObject();
    for (int i = meta->propertyOffset(); i < meta->propertyCount(); ++i)
        if (meta->property(i).isWritable() &&
            meta->property(i).metaType() == QMetaType::fromType<QPen>())
            return QString::fromLatin1(meta->property(i).name());
    return {};
}

QJsonObject toJson(QObject &object)
{
    if (auto *o = qobject_cast<ProfilePlotOptions *>(&object))
        return o->toJson();
    if (auto *o = qobject_cast<ProfileAttributeTrackOptions *>(&object))
        return o->toJson();
    if (auto *o = qobject_cast<GroundwaterSectionStyle *>(&object))
        return o->toJson();
    return {};
}

bool fromJson(QObject &object, const QJsonObject &json, QString *error)
{
    if (auto *o = qobject_cast<ProfilePlotOptions *>(&object))
        return o->fromJson(json, error);
    if (auto *o = qobject_cast<ProfileAttributeTrackOptions *>(&object))
        return o->fromJson(json, error);
    if (auto *o = qobject_cast<GroundwaterSectionStyle *>(&object))
        return o->fromJson(json, error);
    return false;
}
} // namespace

class TestProfileOptionsJson : public QObject
{
    Q_OBJECT

    void addClassRows()
    {
        QTest::addColumn<int>("which");
        QTest::newRow("1D profile options") << 0;
        QTest::newRow("attribute tracks") << 1;
        QTest::newRow("groundwater style") << 2;
    }

    static std::unique_ptr<QObject> make(int which)
    {
        if (which == 0)
            return std::make_unique<ProfilePlotOptions>();
        if (which == 1)
            return std::make_unique<ProfileAttributeTrackOptions>();
        return std::make_unique<GroundwaterSectionStyle>();
    }

private slots:
    void everyPropertyRoundTrips_data() { addClassRows(); }
    /**
     * @brief Every writable property is changed, saved and restored into a fresh object, which
     * then saves the same JSON (setter clamps and couplings included).
     */
    void everyPropertyRoundTrips()
    {
        QFETCH(int, which);
        auto source = make(which);
        const QJsonObject defaults = toJson(*source);
        QCOMPARE(defaults.value("version").toInt(), 1);
        QVERIFY(defaults.value("values").isObject());
        QCOMPARE(perturbAll(*source), QStringList{});
        const QJsonObject saved = toJson(*source);
        QVERIFY(saved != defaults);
        auto restored = make(which);
        QString error;
        QVERIFY2(fromJson(*restored, saved, &error), qPrintable(error));
        const auto want = saved.value("values").toObject();
        const auto got = toJson(*restored).value("values").toObject();
        QStringList differing;
        for (auto it = want.begin(); it != want.end(); ++it)
            if (got.value(it.key()) != it.value())
                differing.append(it.key());
        QCOMPARE(differing, QStringList{});
    }

    void defaultsRoundTrip_data() { addClassRows(); }
    /**
     * @brief The defaults, saved and restored over changed values, come back as they were:
     * dashed pens keep their pattern, cap and join (the 1D EGL line and virtual junction outline).
     */
    void defaultsRoundTrip()
    {
        QFETCH(int, which);
        auto source = make(which);
        const QJsonObject defaults = toJson(*source);
        auto restored = make(which);
        QCOMPARE(perturbAll(*restored), QStringList{});
        QString error;
        QVERIFY2(fromJson(*restored, defaults, &error), qPrintable(error));
        QCOMPARE(toJson(*restored), defaults);
        if (which != 0)
            return;
        const auto &want = static_cast<ProfilePlotOptions &>(*source);
        const auto &got = static_cast<ProfilePlotOptions &>(*restored);
        for (const auto &[pen, back] : {std::pair{want.eglLinePen(), got.eglLinePen()},
                                        std::pair{want.virtualJunctionOutlinePen(),
                                                  got.virtualJunctionOutlinePen()}}) {
            QCOMPARE(back.style(), Qt::CustomDashLine);
            QCOMPARE(back.dashPattern(), pen.dashPattern());
            QCOMPARE(back.capStyle(), pen.capStyle());
            QCOMPARE(back.joinStyle(), pen.joinStyle());
            QCOMPARE(back, pen);
        }
    }

    void malformedValueChangesNothing_data() { addClassRows(); }
    /** @brief A malformed recognized value refuses the whole payload, names it, emits nothing. */
    void malformedValueChangesNothing()
    {
        QFETCH(int, which);
        auto object = make(which);
        const QString pen = firstPenProperty(*object);
        QVERIFY(!pen.isEmpty());
        auto source = make(which);
        perturbAll(*source);
        QJsonObject json = toJson(*source);
        QJsonObject values = json.value("values").toObject();
        values[pen] = QJsonObject{{"color", "not a colour"}, {"width", 1}, {"style", 1}};
        json["values"] = values;
        const QJsonObject before = toJson(*object);
        QSignalSpy changed(object.get(), SIGNAL(changed()));
        QString error;
        QVERIFY(!fromJson(*object, json, &error));
        QVERIFY2(error.contains(pen), qPrintable(error));
        QCOMPARE(toJson(*object), before);
        QCOMPARE(changed.count(), 0);
    }

    void emptyVersionAndUnknownKeys_data() { addClassRows(); }
    /**
     * @brief An empty object is a no-op, another version is refused, unknown keys are ignored,
     * and a nonempty payload emits changed() once.
     */
    void emptyVersionAndUnknownKeys()
    {
        QFETCH(int, which);
        auto object = make(which);
        QSignalSpy changed(object.get(), SIGNAL(changed()));
        QString error;
        QVERIFY(fromJson(*object, {}, &error));
        QCOMPARE(changed.count(), 0);
        QVERIFY(!fromJson(*object, QJsonObject{{"version", 2}, {"values", QJsonObject{}}}, &error));
        QCOMPARE(changed.count(), 0);
        auto source = make(which);
        perturbAll(*source);
        QJsonObject json = toJson(*source);
        QJsonObject values = json.value("values").toObject();
        values["noSuchProperty"] = 7;
        json["values"] = values;
        QVERIFY2(fromJson(*object, json, &error), qPrintable(error));
        QCOMPARE(changed.count(), 1);
    }

    /**
     * @brief The helper writes the same shape as the 2D options' own toJson, defaults and changed
     * values alike, so both profile kinds store options one way.
     */
    void sameShapeAsTheMeshOptions()
    {
        MeshProfilePlotOptions mesh;
        QCOMPARE(PropertyJson::toJson(mesh), mesh.toJson());
        QCOMPARE(perturbAll(mesh), QStringList{});
        QCOMPARE(PropertyJson::toJson(mesh), mesh.toJson());
    }
};

QTEST_MAIN(TestProfileOptionsJson)
#include "test_profileoptions_json.moc"
