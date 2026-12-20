/**
 * @file      legendoverlaystyle.cpp
 * @brief     The map legend's look and per-row overrides.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "render/legendoverlaystyle.h"

#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QMetaProperty>
#include <QSettings>

#include <algorithm>

namespace OpenSWMM::Render
{

namespace
{

/** @brief Join a layer key and a class key with '|' (not escaped).
 * @param layerKey Layer identity. @param classKey Row key.
 * @return "layerKey|classKey". */
QString combinedKey(const QString &layerKey, const QString &classKey)
{
    return layerKey + QLatin1Char('|') + classKey;
}

/** @brief JSON for one property value: enums by key name, colors as #AARRGGBB ("" when
 *  invalid), fonts as overlayFontToJson(), other values as JSON numbers, booleans or strings.
 * @param property Property of LegendOverlayStyle.
 * @param value Its current value.
 * @return JSON value. */
QJsonValue propertyToJson(const QMetaProperty &property, const QVariant &value)
{
    if (property.isEnumType())
        return QString::fromLatin1(property.enumerator().valueToKey(value.toInt()));
    switch (value.typeId()) {
    case QMetaType::QColor: {
        const QColor c = value.value<QColor>();
        return c.isValid() ? c.name(QColor::HexArgb) : QString();
    }
    case QMetaType::QFont:
        return overlayFontToJson(value.value<QFont>());
    default:
        return QJsonValue::fromVariant(value);
    }
}

/** @brief Write a saved value into one property through its setter; an unknown enum name or a
 *  value of the wrong JSON type leaves the property unchanged.
 * @param style Style written.
 * @param property Property of LegendOverlayStyle.
 * @param json Saved value. */
void propertyFromJson(LegendOverlayStyle &style, const QMetaProperty &property,
                      const QJsonValue &json)
{
    const QVariant current = property.read(&style);
    if (property.isEnumType()) {
        bool ok = false;
        const int v = property.enumerator().keyToValue(json.toString().toUtf8().constData(), &ok);
        if (ok)
            property.write(&style, v);
        return;
    }
    switch (current.typeId()) {
    case QMetaType::QColor:
        if (json.isString())
            property.write(&style, QColor(json.toString()));
        return;
    case QMetaType::QFont:
        if (json.isObject())
            property.write(&style, overlayFontFromJson(json.toObject(), current.value<QFont>()));
        return;
    case QMetaType::Bool:
        if (json.isBool())
            property.write(&style, json.toBool());
        return;
    case QMetaType::Int:
        if (json.isDouble())
            property.write(&style, json.toInt(current.toInt()));
        return;
    case QMetaType::Double:
        if (json.isDouble())
            property.write(&style, json.toDouble(current.toDouble()));
        return;
    case QMetaType::QString:
        if (json.isString())
            property.write(&style, json.toString());
        return;
    default:
        return;
    }
}

/** @brief The application font at @p scale times its size, so the legend follows the user's
 *  system theme.
 * @param scale Size factor. @param weight Weight. @return Font. */
QFont applicationFont(double scale, QFont::Weight weight)
{
    QFont f;
    if (f.pointSizeF() > 0) // a size in pixels stays as it is
        f.setPointSizeF(qRound(f.pointSizeF() * scale));
    f.setWeight(weight);
    return f;
}

/// Written by toJson() since the Card look; a saved style without it is older.
const QString kStyleVersion = QStringLiteral("styleVersion");

} // namespace

LegendOverlayStyle::LegendOverlayStyle(QObject *parent) : MapBoxStyle(Anchor::BottomRight, parent)
{
    // The Card look (other fonts are default-constructed: the application font). With the usual
    // 13 pt application font: names of bars 16 pt, layer headings 12 pt.
    m_rampTitleFont = applicationFont(16.0 / 13.0, QFont::Bold);
    m_rampValueFont = applicationFont(1.0, QFont::Medium);
    m_layerHeaderFont = applicationFont(12.0 / 13.0, QFont::DemiBold);
    setCardBox();
}

void LegendOverlayStyle::setCardBox()
{
    setPadding(14);
    setMarginBottom(14 - 5); // the last row already has the row spacing below it
    setFrameColor(QColor(10, 28, 46, 36)); // faint, so the card shows on a pale map
    setCornerRadius(10);
    setBackgroundColor(QColor(255, 255, 255, 237));
}

QString LegendOverlayStyle::itemKey(const QObject *layer, const QString &)
{
    // Only the layer half. A property read keeps this file free of layer classes (the unit
    // test links only Qt); map layers have a LayerId the project file keeps.
    if (!layer)
        return {};
    const QString id = layer->property("LayerId").toString();
    return id.isEmpty() ? layer->objectName() : id;
}

LegendOverlayStyle::ItemOverride LegendOverlayStyle::itemOverride(const QString &layerKey,
                                                                  const QString &classKey) const
{
    if (const LegendNode *node = m_tree.itemNode(layerKey, classKey))
        return ItemOverride{node->visible, node->userLabel};
    return legacyItemOverride(layerKey, classKey);
}

LegendOverlayStyle::ItemOverride
LegendOverlayStyle::legacyItemOverride(const QString &objectName, const QString &classKey) const
{
    return m_legacyOverrides.value(combinedKey(objectName, classKey), ItemOverride{});
}

void LegendOverlayStyle::setItemTree(const LegendItemTree &tree)
{
    LegendItemTree next = tree;
    // A default node still shadows an older file's row setting, so keep it while any exist.
    if (m_autoUpdate && m_legacyOverrides.isEmpty())
        next.prune();
    if (next == m_tree)
        return;
    m_tree = next;
    emit itemTreeChanged();
    emit changed();
}

void LegendOverlayStyle::setItemOverride(const QString &layerKey, const QString &classKey,
                                         const ItemOverride &override)
{
    const ItemOverride current = itemOverride(layerKey, classKey);
    const bool hasNode = m_tree.itemNode(layerKey, classKey) != nullptr;
    // While an older file's row settings exist (keyed by object name, which this key cannot
    // match), an edit always records a node so it wins over them.
    if (current.visible == override.visible && current.userLabel == override.userLabel &&
        (hasNode ||
         (override.visible && override.userLabel.isEmpty() && m_legacyOverrides.isEmpty())))
        return;
    LegendItemTree next = m_tree;
    LegendNode &node = next.ensureItemNode(layerKey, classKey);
    node.visible = override.visible;
    node.userLabel = override.userLabel;
    if (m_autoUpdate && m_legacyOverrides.isEmpty())
        next.prune();
    m_tree = next;
    emit itemOverrideChanged(layerKey, classKey);
    emit itemTreeChanged();
    emit changed();
}

void LegendOverlayStyle::setItemVisible(const QString &layerKey, const QString &classKey,
                                        bool visible)
{
    ItemOverride o = itemOverride(layerKey, classKey);
    o.visible = visible;
    setItemOverride(layerKey, classKey, o);
}

void LegendOverlayStyle::setItemUserLabel(const QString &layerKey, const QString &classKey,
                                          const QString &label)
{
    ItemOverride o = itemOverride(layerKey, classKey);
    o.userLabel = label;
    setItemOverride(layerKey, classKey, o);
}

void LegendOverlayStyle::clearItemOverrides()
{
    LegendItemTree next = m_tree;
    const auto clear = [](auto &self, QList<LegendNode> &nodes) -> void {
        for (LegendNode &n : nodes) {
            if (n.type == LegendNode::Type::Item) {
                n.visible = true;
                n.userLabel.clear();
            }
            self(self, n.children);
        }
    };
    clear(clear, next.roots());
    if (m_autoUpdate)
        next.prune();
    if (next == m_tree && m_legacyOverrides.isEmpty())
        return;
    m_tree = next;
    m_legacyOverrides.clear();
    emit itemTreeChanged();
    emit changed();
}

void LegendOverlayStyle::resetToDefaults()
{
    // A default-constructed style's values, written through the setters (each emits).
    const LegendOverlayStyle defaults;
    const QMetaObject &meta = staticMetaObject;
    for (int i = meta.propertyOffset(); i < meta.propertyCount(); ++i) {
        const QMetaProperty property = meta.property(i);
        property.write(this, property.read(&defaults));
    }
    resetBoxToDefaults();
    setCardBox();
}

namespace
{
/** Keys a reusable look leaves out: content, title text, position and size. */
const QStringList &presetExcludedKeys()
{
    static const QStringList keys = {
        QStringLiteral("items"),         QStringLiteral("itemOverrides"),
        QStringLiteral("autoUpdate"),    QStringLiteral("title"),
        QStringLiteral("freeX"),         QStringLiteral("freeY"),
        QStringLiteral("explicitWidth"), QStringLiteral("explicitHeight")};
    return keys;
}
} // namespace

QJsonObject LegendOverlayStyle::builtinPreset(BuiltinLook look)
{
    QJsonObject j = LegendOverlayStyle().presetJson();
    for (const char *key : {"anchor", "anchorMarginX", "anchorMarginY"})
        j.remove(QLatin1String(key));
    if (look == BuiltinLook::Card)
        return j;
    // Classic: what new legends looked like before Card. Do not change these values: styles
    // saved by those builds are read with them.
    const QJsonObject font = overlayFontToJson(QFont());
    for (const char *key : {"layerHeaderFont", "rampTitleFont", "rampValueFont"})
        j[QLatin1String(key)] = font;
    for (const char *key : {"titleColor", "layerHeaderColor", "subheadingColor", "itemColor",
                            "rampTitleColor", "rampValueColor"})
        j[QLatin1String(key)] = QStringLiteral("#ff141414");
    for (const char *key : {"padding", "marginLeft", "marginTop", "marginRight", "marginBottom"})
        j[QLatin1String(key)] = 8;
    j[QStringLiteral("frameColor")] = QStringLiteral("#b4505050");
    j[QStringLiteral("cornerRadius")] = 6;
    j[QStringLiteral("backgroundColor")] = QStringLiteral("#e1ffffff");
    j[QStringLiteral("rowSpacing")] = 2;
    j[QStringLiteral("groupSpacing")] = 6;
    j[QStringLiteral("headerSpacing")] = 0;
    j[QStringLiteral("rampOrientation")] = QStringLiteral("Vertical");
    j[QStringLiteral("rampLength")] = 120;
    j[QStringLiteral("rampThickness")] = 14;
    j[QStringLiteral("rampShowOutline")] = true;
    j[QStringLiteral("rampShowTickMarks")] = true;
    j[QStringLiteral("rampShowTitle")] = false;
    j[QStringLiteral("rampTitleSpacing")] = 2;
    j[QStringLiteral("rampUnitsInTitle")] = false;
    j[QStringLiteral("rampValueLabels")] = QStringLiteral("Even");
    j[QStringLiteral("rampOpenEndText")] = false;
    return j;
}

namespace
{
/** @brief A saved style with what it lacks filled in: one from before the Card look was drawn
 *  as Classic, its color bars' text in the row font and color.
 * @param saved Object read from a project, a style file or the application settings.
 * @return @p saved itself when it has a style version (or is empty). */
QJsonObject withOlderLook(const QJsonObject &saved)
{
    if (saved.isEmpty() || saved.contains(kStyleVersion))
        return saved;
    QJsonObject j = LegendOverlayStyle::builtinPreset(LegendOverlayStyle::BuiltinLook::Classic);
    for (const char *part : {"Font", "Color"})
        if (const auto v = saved.constFind(QLatin1String("item") + QLatin1String(part));
            v != saved.constEnd())
            for (const char *text : {"rampTitle", "rampValue"})
                j[QLatin1String(text) + QLatin1String(part)] = *v;
    // A file older than the four margins has one padding for all sides.
    if (saved.contains(QStringLiteral("padding")))
        for (const char *key : {"marginLeft", "marginTop", "marginRight", "marginBottom"})
            j.remove(QLatin1String(key));
    for (auto it = saved.constBegin(); it != saved.constEnd(); ++it)
        j[it.key()] = it.value();
    return j;
}
} // namespace

QJsonObject LegendOverlayStyle::presetJson() const
{
    QJsonObject j = toJson();
    for (const QString &key : presetExcludedKeys())
        j.remove(key);
    return j;
}

void LegendOverlayStyle::applyPreset(const QJsonObject &look)
{
    const QJsonObject preset = withOlderLook(look);
    QJsonObject merged = toJson();
    for (auto it = preset.constBegin(); it != preset.constEnd(); ++it) {
        if (presetExcludedKeys().contains(it.key()))
            continue;
        if (it.key() == QLatin1String("anchor") && it.value().toString() == QLatin1String("Free"))
            continue; // a free position belongs to one map
        merged[it.key()] = it.value();
    }
    // An older preset's "padding" must not undo its own four margins.
    if (preset.contains(QStringLiteral("padding")) &&
        !preset.contains(QStringLiteral("marginLeft"))) {
        for (const char *key : {"marginLeft", "marginTop", "marginRight", "marginBottom"})
            merged.remove(QLatin1String(key));
    }
    fromJson(merged);
}

QJsonObject LegendOverlayStyle::defaultPreset()
{
    const QByteArray text =
        QSettings().value(QStringLiteral("legend/defaultStyle")).toString().toUtf8();
    return text.isEmpty() ? QJsonObject() : QJsonDocument::fromJson(text).object();
}

void LegendOverlayStyle::setDefaultPreset(const QJsonObject &preset)
{
    QSettings settings;
    if (preset.isEmpty())
        settings.remove(QStringLiteral("legend/defaultStyle"));
    else
        settings.setValue(QStringLiteral("legend/defaultStyle"),
                          QString::fromUtf8(QJsonDocument(preset).toJson(QJsonDocument::Compact)));
}

QString LegendOverlayStyle::displayLabelFor(const QString &propertyName) const
{
    static const QHash<QString, QString> labels = {
        // Title
        {QStringLiteral("showTitle"), QStringLiteral("Title — Show title")},
        {QStringLiteral("title"), QStringLiteral("Title — Text")},
        {QStringLiteral("titleFont"), QStringLiteral("Title — Font")},
        {QStringLiteral("titleColor"), QStringLiteral("Title — Color")},
        {QStringLiteral("titleAlignment"), QStringLiteral("Title — Alignment")},
        {QStringLiteral("titleSpacing"), QStringLiteral("Title — Space below")},
        // Columns
        {QStringLiteral("columnCount"), QStringLiteral("Columns — Count")},
        {QStringLiteral("equalColumnWidths"), QStringLiteral("Columns — Equal widths")},
        {QStringLiteral("splitLayers"), QStringLiteral("Columns — Split layers")},
        {QStringLiteral("columnSpacing"), QStringLiteral("Columns — Spacing")},
        {QStringLiteral("showColumnSeparators"), QStringLiteral("Columns — Show separators")},
        {QStringLiteral("columnSeparatorColor"), QStringLiteral("Columns — Separator color")},
        {QStringLiteral("columnSeparatorWidth"), QStringLiteral("Columns — Separator width")},
        // Size
        {QStringLiteral("explicitWidth"), QStringLiteral("Size — Width (0 = auto)")},
        {QStringLiteral("explicitHeight"), QStringLiteral("Size — Height (0 = auto)")},
        {QStringLiteral("maxLabelWidth"), QStringLiteral("Text — Max label width")},
        // Text
        {QStringLiteral("layerHeaderFont"), QStringLiteral("Text — Group heading font")},
        {QStringLiteral("layerHeaderColor"), QStringLiteral("Text — Group heading color")},
        {QStringLiteral("layerHeaderAlignment"), QStringLiteral("Text — Group heading alignment")},
        {QStringLiteral("subheadingFont"), QStringLiteral("Text — Sub-heading font")},
        {QStringLiteral("subheadingColor"), QStringLiteral("Text — Sub-heading color")},
        {QStringLiteral("subheadingAlignment"), QStringLiteral("Text — Sub-heading alignment")},
        {QStringLiteral("itemFont"), QStringLiteral("Text — Item font")},
        {QStringLiteral("itemColor"), QStringLiteral("Text — Item color")},
        {QStringLiteral("itemAlignment"), QStringLiteral("Text — Item alignment")},
        {QStringLiteral("labelOverflow"), QStringLiteral("Text — Long labels")},
        {QStringLiteral("wrapString"), QStringLiteral("Text — Wrap on")},
        {QStringLiteral("lineSpacing"), QStringLiteral("Text — Line spacing")},
        // Symbols
        {QStringLiteral("swatchSize"), QStringLiteral("Symbols — Swatch size")},
        {QStringLiteral("symbolWidth"), QStringLiteral("Symbols — Width (0 = swatch)")},
        {QStringLiteral("symbolHeight"), QStringLiteral("Symbols — Height (0 = swatch)")},
        {QStringLiteral("symbolSizeMode"), QStringLiteral("Symbols — Size")},
        {QStringLiteral("minSymbolSize"), QStringLiteral("Symbols — Minimum size")},
        {QStringLiteral("maxSymbolSize"), QStringLiteral("Symbols — Maximum size")},
        {QStringLiteral("symbolPosition"), QStringLiteral("Symbols — Position")},
        {QStringLiteral("symbolLabelSpacing"), QStringLiteral("Symbols — Space to label")},
        {QStringLiteral("linePatchShape"), QStringLiteral("Symbols — Line shape")},
        {QStringLiteral("areaPatchShape"), QStringLiteral("Symbols — Fill shape")},
        {QStringLiteral("showPatchOutline"), QStringLiteral("Symbols — Outline fills")},
        {QStringLiteral("patchOutlineColor"), QStringLiteral("Symbols — Outline color")},
        {QStringLiteral("patchOutlineWidth"), QStringLiteral("Symbols — Outline width")},
        // Spacing
        {QStringLiteral("rowSpacing"), QStringLiteral("Spacing — Below rows")},
        {QStringLiteral("groupSpacing"), QStringLiteral("Spacing — Above groups")},
        {QStringLiteral("headerSpacing"), QStringLiteral("Spacing — Below group headings")},
        {QStringLiteral("subheadingSpacing"), QStringLiteral("Spacing — Above sub-headings")},
        {QStringLiteral("groupIndent"), QStringLiteral("Spacing — Group indent")},
        {QStringLiteral("subheadingIndent"), QStringLiteral("Spacing — Sub-heading indent")},
        {QStringLiteral("itemIndent"), QStringLiteral("Spacing — Item indent")},
        // Content
        {QStringLiteral("autoUpdate"), QStringLiteral("Content — Follow the map")},
        {QStringLiteral("filterByMapExtent"),
         QStringLiteral("Content — Only items in the map view")},
        {QStringLiteral("showFeatureCounts"), QStringLiteral("Content — Feature counts")},
        // Color ramps
        {QStringLiteral("rampDisplay"), QStringLiteral("Color ramps — Show as")},
        {QStringLiteral("rampOrientation"), QStringLiteral("Color ramps — Direction")},
        {QStringLiteral("rampLength"), QStringLiteral("Color ramps — Length")},
        {QStringLiteral("rampThickness"), QStringLiteral("Color ramps — Thickness")},
        {QStringLiteral("rampTickCount"), QStringLiteral("Color ramps — Values")},
        {QStringLiteral("rampHighAtTop"), QStringLiteral("Color ramps — High at top")},
        {QStringLiteral("rampNumberFormat"), QStringLiteral("Color ramps — Number format")},
        {QStringLiteral("rampDecimals"), QStringLiteral("Color ramps — Decimals")},
        {QStringLiteral("rampShowOutline"), QStringLiteral("Color ramps — Outline")},
        {QStringLiteral("rampOutlineColor"), QStringLiteral("Color ramps — Outline color")},
        {QStringLiteral("rampShowTickMarks"), QStringLiteral("Color ramps — Tick marks")},
        {QStringLiteral("rampShowEndCaps"), QStringLiteral("Color ramps — End caps")},
        {QStringLiteral("rampLabelSpacing"), QStringLiteral("Color ramps — Space to values")},
        {QStringLiteral("rampShowTitle"), QStringLiteral("Color ramps — Show title")},
        {QStringLiteral("rampTitleFont"), QStringLiteral("Color ramps — Title font")},
        {QStringLiteral("rampTitleColor"), QStringLiteral("Color ramps — Title color")},
        {QStringLiteral("rampTitleSpacing"), QStringLiteral("Color ramps — Space below title")},
        {QStringLiteral("rampUnitsInTitle"), QStringLiteral("Color ramps — Units in the title")},
        {QStringLiteral("rampValueLabels"), QStringLiteral("Color ramps — Value labels")},
        {QStringLiteral("rampValueFont"), QStringLiteral("Color ramps — Value font")},
        {QStringLiteral("rampValueColor"), QStringLiteral("Color ramps — Value color")},
        {QStringLiteral("rampOpenEndText"), QStringLiteral("Color ramps — Say \"and above\"")},
    };
    const auto it = labels.constFind(propertyName);
    return it != labels.constEnd() ? it.value() : MapBoxStyle::displayLabelFor(propertyName);
}

QJsonObject LegendOverlayStyle::toJson() const
{
    QJsonObject j;
    j[kStyleVersion] = 2; // 1: before the Card look, not written
    writeBoxJson(j);
    // Every legend property, saved under its property name.
    const QMetaObject &meta = staticMetaObject;
    for (int i = meta.propertyOffset(); i < meta.propertyCount(); ++i) {
        const QMetaProperty property = meta.property(i);
        j[QString::fromLatin1(property.name())] = propertyToJson(property, property.read(this));
    }

    // The legend tree, and row settings read from an older file (kept for it).
    if (!m_tree.roots().isEmpty())
        j[QStringLiteral("items")] = m_tree.toJson();
    if (!m_legacyOverrides.isEmpty()) {
        QJsonObject overrides;
        for (auto it = m_legacyOverrides.constBegin(); it != m_legacyOverrides.constEnd(); ++it) {
            QJsonObject entry;
            if (!it.value().visible)
                entry[QStringLiteral("visible")] = false;
            if (!it.value().userLabel.isEmpty())
                entry[QStringLiteral("userLabel")] = it.value().userLabel;
            overrides[it.key()] = entry;
        }
        j[QStringLiteral("itemOverrides")] = overrides;
    }
    return j;
}

void LegendOverlayStyle::fromJson(const QJsonObject &saved)
{
    const QJsonObject j = withOlderLook(saved);
    readBoxJson(j);
    const QMetaObject &meta = staticMetaObject;
    for (int i = meta.propertyOffset(); i < meta.propertyCount(); ++i) {
        const QMetaProperty property = meta.property(i);
        const QString key = QString::fromLatin1(property.name());
        if (j.contains(key))
            propertyFromJson(*this, property, j.value(key));
    }
    // A legend saved before these settings existed drew sub-headings in the item font and
    // color, and spaced the title by the row spacing.
    const auto has = [&saved](const char *key) { return saved.contains(QLatin1String(key)); };
    if (!has("subheadingFont") && has("itemFont"))
        setSubheadingFont(m_itemFont);
    if (!has("subheadingColor") && has("itemColor"))
        setSubheadingColor(m_itemColor);
    if (!has("titleSpacing") && has("rowSpacing"))
        setTitleSpacing(m_rowSpacing);

    // The tree and the older row settings are replaced as a whole. An older file keyed rows by
    // the layer's object name ("name|classKey"); those apply until the row is edited here.
    m_tree = has("items") ? LegendItemTree::fromJson(j.value(QStringLiteral("items")).toArray())
                          : LegendItemTree{};
    if (m_autoUpdate)
        m_tree.prune();
    m_legacyOverrides.clear();
    const QJsonObject obj = j.value(QStringLiteral("itemOverrides")).toObject();
    for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
        const QJsonObject entry = it.value().toObject();
        ItemOverride o;
        o.visible = entry.value(QStringLiteral("visible")).toBool(true);
        o.userLabel = entry.value(QStringLiteral("userLabel")).toString();
        if (!o.visible || !o.userLabel.isEmpty())
            m_legacyOverrides.insert(it.key(), o);
    }
    // A bulk load: one notification covers it, no per-row signal.
    emit itemTreeChanged();
    emit changed();
}

// Each setter: clamp, ignore an equal value, store, emit its own signal, then changed().
#define LEGEND_SETTER(Type, name, member, signal, clampExpr)                                       \
    void LegendOverlayStyle::set##name(Type v)                                                     \
    {                                                                                              \
        const auto value = clampExpr;                                                              \
        if (member == value)                                                                       \
            return;                                                                                \
        member = value;                                                                            \
        emit signal(member);                                                                       \
        emit changed();                                                                            \
    }

using TextAlignment = LegendOverlayStyle::TextAlignment;

LEGEND_SETTER(bool, ShowTitle, m_showTitle, showTitleChanged, v)
LEGEND_SETTER(const QString &, Title, m_title, titleChanged, v)
LEGEND_SETTER(const QFont &, TitleFont, m_titleFont, titleFontChanged, v)
LEGEND_SETTER(const QColor &, TitleColor, m_titleColor, titleColorChanged, v)
LEGEND_SETTER(TextAlignment, TitleAlignment, m_titleAlignment, titleAlignmentChanged, v)
LEGEND_SETTER(int, TitleSpacing, m_titleSpacing, titleSpacingChanged, std::clamp(v, 0, 200))
LEGEND_SETTER(int, ColumnCount, m_columnCount, columnCountChanged, std::clamp(v, 1, 12))
LEGEND_SETTER(bool, EqualColumnWidths, m_equalColumnWidths, equalColumnWidthsChanged, v)
LEGEND_SETTER(bool, SplitLayers, m_splitLayers, splitLayersChanged, v)
LEGEND_SETTER(int, ColumnSpacing, m_columnSpacing, columnSpacingChanged, std::clamp(v, 0, 200))
LEGEND_SETTER(bool, ShowColumnSeparators, m_showColumnSeparators, showColumnSeparatorsChanged, v)
LEGEND_SETTER(const QColor &, ColumnSeparatorColor, m_columnSeparatorColor,
              columnSeparatorColorChanged, v)
LEGEND_SETTER(qreal, ColumnSeparatorWidth, m_columnSeparatorWidth, columnSeparatorWidthChanged,
              std::clamp<qreal>(v, 0.0, 10.0))
// A fixed size keeps a usable minimum so the box cannot vanish; 0 = fit the content.
LEGEND_SETTER(int, ExplicitWidth, m_explicitWidth, explicitWidthChanged,
              v <= 0 ? 0 : std::max(v, 80))
LEGEND_SETTER(int, ExplicitHeight, m_explicitHeight, explicitHeightChanged,
              v <= 0 ? 0 : std::max(v, 48))
LEGEND_SETTER(const QFont &, LayerHeaderFont, m_layerHeaderFont, layerHeaderFontChanged, v)
LEGEND_SETTER(const QColor &, LayerHeaderColor, m_layerHeaderColor, layerHeaderColorChanged, v)
LEGEND_SETTER(TextAlignment, LayerHeaderAlignment, m_layerHeaderAlignment,
              layerHeaderAlignmentChanged, v)
LEGEND_SETTER(const QFont &, SubheadingFont, m_subheadingFont, subheadingFontChanged, v)
LEGEND_SETTER(const QColor &, SubheadingColor, m_subheadingColor, subheadingColorChanged, v)
LEGEND_SETTER(TextAlignment, SubheadingAlignment, m_subheadingAlignment, subheadingAlignmentChanged,
              v)
LEGEND_SETTER(const QFont &, ItemFont, m_itemFont, itemFontChanged, v)
LEGEND_SETTER(const QColor &, ItemColor, m_itemColor, itemColorChanged, v)
LEGEND_SETTER(TextAlignment, ItemAlignment, m_itemAlignment, itemAlignmentChanged, v)
LEGEND_SETTER(LegendOverlayStyle::LabelOverflow, LabelOverflow, m_labelOverflow,
              labelOverflowChanged, v)
LEGEND_SETTER(int, MaxLabelWidth, m_maxLabelWidth, maxLabelWidthChanged, std::clamp(v, 60, 1200))
LEGEND_SETTER(const QString &, WrapString, m_wrapString, wrapStringChanged, v)
LEGEND_SETTER(int, LineSpacing, m_lineSpacing, lineSpacingChanged, std::clamp(v, 0, 50))
LEGEND_SETTER(int, SwatchSize, m_swatchSize, swatchSizeChanged, std::clamp(v, 1, 200))
LEGEND_SETTER(int, SymbolWidth, m_symbolWidth, symbolWidthChanged, std::clamp(v, 0, 200))
LEGEND_SETTER(int, SymbolHeight, m_symbolHeight, symbolHeightChanged, std::clamp(v, 0, 200))
LEGEND_SETTER(LegendOverlayStyle::SymbolSizeMode, SymbolSizeMode, m_symbolSizeMode,
              symbolSizeModeChanged, v)
LEGEND_SETTER(qreal, MinSymbolSize, m_minSymbolSize, minSymbolSizeChanged,
              std::clamp<qreal>(v, 0.0, 200.0))
LEGEND_SETTER(qreal, MaxSymbolSize, m_maxSymbolSize, maxSymbolSizeChanged,
              std::clamp<qreal>(v, 0.0, 200.0))
LEGEND_SETTER(LegendOverlayStyle::SymbolPosition, SymbolPosition, m_symbolPosition,
              symbolPositionChanged, v)
LEGEND_SETTER(int, SymbolLabelSpacing, m_symbolLabelSpacing, symbolLabelSpacingChanged,
              std::clamp(v, 0, 100))
LEGEND_SETTER(LegendOverlayStyle::LinePatchShape, LinePatchShape, m_linePatchShape,
              linePatchShapeChanged, v)
LEGEND_SETTER(LegendOverlayStyle::AreaPatchShape, AreaPatchShape, m_areaPatchShape,
              areaPatchShapeChanged, v)
LEGEND_SETTER(bool, ShowPatchOutline, m_showPatchOutline, showPatchOutlineChanged, v)
LEGEND_SETTER(const QColor &, PatchOutlineColor, m_patchOutlineColor, patchOutlineColorChanged,
              v.isValid() ? v : QColor())
LEGEND_SETTER(qreal, PatchOutlineWidth, m_patchOutlineWidth, patchOutlineWidthChanged,
              std::clamp<qreal>(v, 0.0, 10.0))
LEGEND_SETTER(int, RowSpacing, m_rowSpacing, rowSpacingChanged, std::clamp(v, 0, 200))
LEGEND_SETTER(int, GroupSpacing, m_groupSpacing, groupSpacingChanged, std::clamp(v, 0, 200))
LEGEND_SETTER(int, HeaderSpacing, m_headerSpacing, headerSpacingChanged, std::clamp(v, 0, 200))
LEGEND_SETTER(int, SubheadingSpacing, m_subheadingSpacing, subheadingSpacingChanged,
              std::clamp(v, 0, 200))
LEGEND_SETTER(int, GroupIndent, m_groupIndent, groupIndentChanged, std::clamp(v, 0, 200))
LEGEND_SETTER(int, SubheadingIndent, m_subheadingIndent, subheadingIndentChanged,
              std::clamp(v, 0, 200))
LEGEND_SETTER(int, ItemIndent, m_itemIndent, itemIndentChanged, std::clamp(v, 0, 200))

LEGEND_SETTER(LegendOverlayStyle::RampDisplay, RampDisplay, m_rampDisplay, rampDisplayChanged, v)
LEGEND_SETTER(LegendOverlayStyle::RampOrientation, RampOrientation, m_rampOrientation,
              rampOrientationChanged, v)
LEGEND_SETTER(int, RampLength, m_rampLength, rampLengthChanged, std::clamp(v, 40, 600))
LEGEND_SETTER(int, RampThickness, m_rampThickness, rampThicknessChanged, std::clamp(v, 4, 80))
LEGEND_SETTER(int, RampTickCount, m_rampTickCount, rampTickCountChanged, std::clamp(v, 2, 15))
LEGEND_SETTER(bool, RampHighAtTop, m_rampHighAtTop, rampHighAtTopChanged, v)
LEGEND_SETTER(LegendOverlayStyle::NumberFormat, RampNumberFormat, m_rampNumberFormat,
              rampNumberFormatChanged, v)
LEGEND_SETTER(int, RampDecimals, m_rampDecimals, rampDecimalsChanged, std::clamp(v, 0, 10))
LEGEND_SETTER(bool, RampShowOutline, m_rampShowOutline, rampShowOutlineChanged, v)
LEGEND_SETTER(const QColor &, RampOutlineColor, m_rampOutlineColor, rampOutlineColorChanged, v)
LEGEND_SETTER(bool, RampShowTickMarks, m_rampShowTickMarks, rampShowTickMarksChanged, v)
LEGEND_SETTER(bool, RampShowEndCaps, m_rampShowEndCaps, rampShowEndCapsChanged, v)
LEGEND_SETTER(int, RampLabelSpacing, m_rampLabelSpacing, rampLabelSpacingChanged,
              std::clamp(v, 0, 50))
LEGEND_SETTER(bool, RampShowTitle, m_rampShowTitle, rampShowTitleChanged, v)
LEGEND_SETTER(const QFont &, RampTitleFont, m_rampTitleFont, rampTitleFontChanged, v)
LEGEND_SETTER(const QColor &, RampTitleColor, m_rampTitleColor, rampTitleColorChanged, v)
LEGEND_SETTER(int, RampTitleSpacing, m_rampTitleSpacing, rampTitleSpacingChanged,
              std::clamp(v, 0, 50))
LEGEND_SETTER(bool, RampUnitsInTitle, m_rampUnitsInTitle, rampUnitsInTitleChanged, v)
LEGEND_SETTER(LegendOverlayStyle::ValueLabels, RampValueLabels, m_rampValueLabels,
              rampValueLabelsChanged, v)
LEGEND_SETTER(const QFont &, RampValueFont, m_rampValueFont, rampValueFontChanged, v)
LEGEND_SETTER(const QColor &, RampValueColor, m_rampValueColor, rampValueColorChanged, v)
LEGEND_SETTER(bool, RampOpenEndText, m_rampOpenEndText, rampOpenEndTextChanged, v)

QString LegendOverlayStyle::formatRampValue(double value) const
{
    switch (m_rampNumberFormat) {
    case NumberFormat::Fixed:
        return QString::number(value, 'f', m_rampDecimals);
    case NumberFormat::Scientific:
        return QString::number(value, 'e', m_rampDecimals);
    case NumberFormat::Auto:
        break;
    }
    return QString::number(value, 'g', 4);
}

LEGEND_SETTER(bool, FilterByMapExtent, m_filterByMapExtent, filterByMapExtentChanged, v)
LEGEND_SETTER(bool, ShowFeatureCounts, m_showFeatureCounts, showFeatureCountsChanged, v)

void LegendOverlayStyle::setAutoUpdate(bool on)
{
    if (m_autoUpdate == on)
        return;
    m_autoUpdate = on;
    emit autoUpdateChanged(on);
    if (on) {
        // Following the map again: the order, groups and text lines go; settings stay.
        LegendItemTree next = m_tree;
        next.flattenToLayers();
        if (!(next == m_tree)) {
            m_tree = next;
            emit itemTreeChanged();
        }
    }
    emit changed();
}

#undef LEGEND_SETTER

} // namespace OpenSWMM::Render
