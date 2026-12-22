/**
 * @file      meshprofileplotoptions.cpp
 * @brief     mesh longitudinal profile plot.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "plot/meshprofileplotoptions.h"

#include "core/preferencesmanager.h"

#include <QFontDatabase>
#include <QHash>

#include <algorithm>

#define SET_PRIM(field, value)                                                                     \
    do {                                                                                           \
        if (field != (value)) {                                                                    \
            field = (value);                                                                       \
            emit changed();                                                                        \
        }                                                                                          \
    } while (0)

#define SET_OBJ(field, value)                                                                      \
    do {                                                                                           \
        if (!(field == (value))) {                                                                 \
            field = (value);                                                                       \
            emit changed();                                                                        \
        }                                                                                          \
    } while (0)

MeshProfilePlotOptions::MeshProfilePlotOptions(QObject *parent)
    : QObject(parent), m_legendFont(QFontDatabase::systemFont(QFontDatabase::GeneralFont)),
      m_timeLabelFont(QFontDatabase::systemFont(QFontDatabase::GeneralFont))
{
    // Inherit the global default axis precision; per-plot edits override it.
    auto *prefs = PreferencesManager::instance();
    m_xLabelMode = static_cast<LabelFormatMode>(prefs->plotXAxisFormatMode());
    m_xLabelPrecision = prefs->plotXAxisPrecision();
    m_yLabelMode = static_cast<LabelFormatMode>(prefs->plotYAxisFormatMode());
    m_yLabelPrecision = prefs->plotYAxisPrecision();
    m_xLabelFormatStr = prefs->plotXAxisCustomFormat();
    m_yLabelFormatStr = prefs->plotYAxisCustomFormat();
    // The drawing styles' fonts.
    m_readoutFont.setPixelSize(11);
    m_readoutFont.setWeight(QFont::Normal);
}

QString MeshProfilePlotOptions::displayLabelFor(const QString &propertyName) const
{
    static const QHash<QString, QString> kLabels = {
        {QStringLiteral("showDepthFill"), QObject::tr("Show depth fill")},
        {QStringLiteral("showWseLine"), QObject::tr("Show water-surface line")},
        {QStringLiteral("showMaxEnvelopeFill"), QObject::tr("Show max-depth band")},
        {QStringLiteral("showMaxEnvelopeLine"), QObject::tr("Show max-depth line")},
        {QStringLiteral("showCellBoundaries"), QObject::tr("Show cell boundaries")},
        {QStringLiteral("cellBoundaryColor"), QObject::tr("Cell boundary color")},
        {QStringLiteral("soilFill"), QObject::tr("Soil fill")},
        {QStringLiteral("groundLinePen"), QObject::tr("Ground line pen")},
        {QStringLiteral("depthFillBrush"), QObject::tr("Depth fill brush")},
        {QStringLiteral("wseLinePen"), QObject::tr("Water-surface line pen")},
        {QStringLiteral("maxEnvelopePen"), QObject::tr("Max-depth line pen")},
        {QStringLiteral("maxEnvelopeBrush"), QObject::tr("Max-depth band brush")},
        {QStringLiteral("xLabelFormatMode"), QObject::tr("X Axis — Number format")},
        {QStringLiteral("xLabelPrecision"), QObject::tr("X Axis — Decimals")},
        {QStringLiteral("xLabelFormat"), QObject::tr("X Axis — Custom format")},
        {QStringLiteral("yLabelFormatMode"), QObject::tr("Y Axis — Number format")},
        {QStringLiteral("yLabelPrecision"), QObject::tr("Y Axis — Decimals")},
        {QStringLiteral("yLabelFormat"), QObject::tr("Y Axis — Custom format")},
        {QStringLiteral("legendVisible"), QObject::tr("Show legend")},
        {QStringLiteral("legendPosition"), QObject::tr("Legend position")},
        {QStringLiteral("legendFont"), QObject::tr("Legend font")},
        {QStringLiteral("legendOpacity"), QObject::tr("Legend opacity")},
        {QStringLiteral("legendOffset"), QObject::tr("Legend offset (px)")},
        {QStringLiteral("showTimeLabel"), QObject::tr("Show timestamp")},
        {QStringLiteral("timeLabelPosition"), QObject::tr("Timestamp position")},
        {QStringLiteral("timeLabelColor"), QObject::tr("Timestamp color")},
        {QStringLiteral("timeLabelFont"), QObject::tr("Timestamp font")},
        {QStringLiteral("timeLabelFormat"), QObject::tr("Timestamp format")},
        {QStringLiteral("timeLabelOffset"), QObject::tr("Timestamp offset (px)")},
        {QStringLiteral("groundEdgePen"), QObject::tr("Ground line white edge")},
        {QStringLiteral("cursorLinePen"), QObject::tr("Marker line pen")},
        {QStringLiteral("cursorHandleColor"), QObject::tr("Marker handle color")},
        {QStringLiteral("readoutFillBrush"), QObject::tr("Marker readout fill")},
        {QStringLiteral("readoutTextColor"), QObject::tr("Marker readout text color")},
        {QStringLiteral("readoutFont"), QObject::tr("Marker readout font")},
    };
    return kLabels.value(propertyName, propertyName);
}

void MeshProfilePlotOptions::setShowDepthFill(bool v)
{
    SET_PRIM(m_showDepthFill, v);
}
void MeshProfilePlotOptions::setShowWseLine(bool v)
{
    SET_PRIM(m_showWseLine, v);
}
void MeshProfilePlotOptions::setShowMaxEnvelopeFill(bool v)
{
    SET_PRIM(m_showMaxEnvelopeFill, v);
}
void MeshProfilePlotOptions::setShowMaxEnvelopeLine(bool v)
{
    SET_PRIM(m_showMaxEnvelopeLine, v);
}
void MeshProfilePlotOptions::setShowCellBoundaries(bool v)
{
    SET_PRIM(m_showCellBoundaries, v);
}
void MeshProfilePlotOptions::setCellBoundaryColor(const QColor &c)
{
    SET_OBJ(m_cellBoundaryColor, c);
}

void MeshProfilePlotOptions::setSoilFill(const QBrush &b)
{
    SET_OBJ(m_soilFill, b);
}
void MeshProfilePlotOptions::setGroundLinePen(const QPen &p)
{
    SET_OBJ(m_groundLinePen, p);
}
void MeshProfilePlotOptions::setDepthFillBrush(const QBrush &b)
{
    SET_OBJ(m_depthFillBrush, b);
}
void MeshProfilePlotOptions::setWseLinePen(const QPen &p)
{
    SET_OBJ(m_wseLinePen, p);
}
void MeshProfilePlotOptions::setMaxEnvelopePen(const QPen &p)
{
    SET_OBJ(m_maxEnvelopePen, p);
}
void MeshProfilePlotOptions::setMaxEnvelopeBrush(const QBrush &b)
{
    SET_OBJ(m_maxEnvelopeBrush, b);
}

void MeshProfilePlotOptions::setXLabelFormatMode(LabelFormatMode m)
{
    SET_PRIM(m_xLabelMode, m);
}
void MeshProfilePlotOptions::setXLabelPrecision(int count)
{
    const int c = std::clamp(count, 0, 10);
    SET_PRIM(m_xLabelPrecision, c);
}
void MeshProfilePlotOptions::setXLabelFormat(const QString &spec)
{
    SET_OBJ(m_xLabelFormatStr, spec);
}
void MeshProfilePlotOptions::setYLabelFormatMode(LabelFormatMode m)
{
    SET_PRIM(m_yLabelMode, m);
}
void MeshProfilePlotOptions::setYLabelPrecision(int count)
{
    const int c = std::clamp(count, 0, 10);
    SET_PRIM(m_yLabelPrecision, c);
}
void MeshProfilePlotOptions::setYLabelFormat(const QString &spec)
{
    SET_OBJ(m_yLabelFormatStr, spec);
}

void MeshProfilePlotOptions::setLegendVisible(bool v)
{
    SET_PRIM(m_legendVisible, v);
}
void MeshProfilePlotOptions::setLegendPosition(LegendPosition p)
{
    SET_PRIM(m_legendPosition, p);
}
void MeshProfilePlotOptions::setLegendFont(const QFont &f)
{
    SET_OBJ(m_legendFont, f);
}
void MeshProfilePlotOptions::setLegendOpacity(double a)
{
    a = std::clamp(a, 0.0, 1.0);
    SET_PRIM(m_legendOpacity, a);
}
void MeshProfilePlotOptions::setLegendOffset(const QPointF &p)
{
    SET_OBJ(m_legendOffset, p);
}

void MeshProfilePlotOptions::setShowTimeLabel(bool v)
{
    SET_PRIM(m_showTimeLabel, v);
}
void MeshProfilePlotOptions::setTimeLabelPosition(TimeLabelPosition p)
{
    SET_PRIM(m_timeLabelPosition, p);
}
void MeshProfilePlotOptions::setTimeLabelColor(const QColor &c)
{
    SET_OBJ(m_timeLabelColor, c);
}
void MeshProfilePlotOptions::setTimeLabelFont(const QFont &f)
{
    SET_OBJ(m_timeLabelFont, f);
}
void MeshProfilePlotOptions::setTimeLabelFormat(const QString &fmt)
{
    SET_OBJ(m_timeLabelFormat, fmt);
}
void MeshProfilePlotOptions::setTimeLabelOffset(const QPointF &p)
{
    SET_OBJ(m_timeLabelOffset, p);
}

// ── Profile drawing styles (2026-12-21) ──
void MeshProfilePlotOptions::setGroundEdgePen(const QPen &v)
{
    SET_OBJ(m_groundEdgePen, v);
}
void MeshProfilePlotOptions::setCursorLinePen(const QPen &v)
{
    SET_OBJ(m_cursorLinePen, v);
}
void MeshProfilePlotOptions::setCursorHandleColor(const QColor &v)
{
    SET_OBJ(m_cursorHandleColor, v);
}
void MeshProfilePlotOptions::setReadoutFillBrush(const QBrush &v)
{
    SET_OBJ(m_readoutFillBrush, v);
}
void MeshProfilePlotOptions::setReadoutTextColor(const QColor &v)
{
    SET_OBJ(m_readoutTextColor, v);
}
void MeshProfilePlotOptions::setReadoutFont(const QFont &v)
{
    SET_OBJ(m_readoutFont, v);
}

// The saved section owns these options; application preferences remain defaults.
#include <QMetaProperty>
#include <QMetaEnum>
#include <QJsonArray>
#include <QSignalBlocker>
namespace
{
/**
 * @brief Read an axis saved as the old one-dropdown preset (xAxisNumberFormat) as the format
 *        rows.
 * @param[in,out] values Saved option values. @param[in] axis "x" or "y".
 * @note A valid custom spec used to win over the preset, so it loads as Custom.
 */
void migrateLegacyAxisPreset(QJsonObject &values, const QString &axis)
{
    using openswmmvis::plot::NumberFormat;
    using openswmmvis::plot::NumberFormatMode;
    const QString preset = axis + QStringLiteral("AxisNumberFormat");
    const QString mode = axis + QStringLiteral("LabelFormatMode");
    if (!values.contains(preset) || values.contains(mode))
        return;
    const NumberFormat format =
        openswmmvis::plot::numberFormatForLegacyPreset(values.take(preset).toInt());
    const NumberFormat saved{NumberFormatMode::Custom, 0,
                             values.value(axis + QStringLiteral("LabelFormat")).toString()};
    values.insert(mode, int(saved.hasValidCustom() ? NumberFormatMode::Custom : format.mode));
    values.insert(axis + QStringLiteral("LabelPrecision"), format.count);
}
} // namespace
QJsonObject MeshProfilePlotOptions::toJson() const
{
    QJsonObject values;
    for (int i = staticMetaObject.propertyOffset(); i < staticMetaObject.propertyCount(); ++i) {
        const QMetaProperty property = staticMetaObject.property(i);
        const QVariant value = property.read(this);
        QJsonValue json;
        if (value.metaType() == QMetaType::fromType<QPen>()) {
            const QPen pen = value.value<QPen>();
            json = QJsonObject{{"color", pen.color().name(QColor::HexArgb)},
                               {"width", pen.widthF()},
                               {"style", int(pen.style())}};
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
bool MeshProfilePlotOptions::fromJson(const QJsonObject &json, QString *error)
{
    if (error)
        error->clear();
    if (json.isEmpty())
        return true;
    const auto fail = [&](const QString &field) {
        if (error)
            *error = tr("Invalid saved display option: %1").arg(field);
        return false;
    };
    if (json.value("version").toInt() != 1 || !json.value("values").isObject())
        return fail(tr("version"));
    QJsonObject values = json.value("values").toObject();
    migrateLegacyAxisPreset(values, QStringLiteral("x"));
    migrateLegacyAxisPreset(values, QStringLiteral("y"));
    QVector<QPair<int, QVariant>> pending;
    for (int i = staticMetaObject.propertyOffset(); i < staticMetaObject.propertyCount(); ++i) {
        const QMetaProperty property = staticMetaObject.property(i);
        const QString name = QString::fromLatin1(property.name());
        if (!values.contains(name))
            continue;
        const QJsonValue value = values.value(name);
        QVariant result;
        const auto type = property.metaType();
        if (type == QMetaType::fromType<QPen>() || type == QMetaType::fromType<QBrush>()) {
            if (!value.isObject())
                return fail(name);
            const auto object = value.toObject();
            const QColor color(object.value("color").toString());
            if (!color.isValid() || !object.value("style").isDouble())
                return fail(name);
            const int style = object.value("style").toInt(-1);
            if (type == QMetaType::fromType<QPen>()) {
                if (!object.value("width").isDouble() || object.value("width").toDouble() < 0 ||
                    object.value("width").toDouble() > 100 || style < 0 || style > 5)
                    return fail(name);
                result = QVariant::fromValue(
                    QPen(color, object.value("width").toDouble(), Qt::PenStyle(style)));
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
        const QSignalBlocker blocker(this);
        for (const auto &entry : pending)
            staticMetaObject.property(entry.first).write(this, entry.second);
    }
    emit changed();
    return true;
}
