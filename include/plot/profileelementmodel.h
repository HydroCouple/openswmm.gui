/**
 * @file      profileelementmodel.h
 * @brief     The things a profile draws, one row each: a second view on its display options.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#pragma once

#include <QAbstractListModel>
#include <QBrush>
#include <QColor>
#include <QJsonObject>
#include <QPair>
#include <QStringList>
#include <QVector>

#include <functional>

/**
 * @brief List model with one row per drawn element (ground line, water surface, legend, ...).
 *
 * The options objects stay the model of record: each row reads and writes their existing
 * properties through the get/set functions of its Element, so the plot, this model and the
 * property tree stay in step through the objects' own change signals (connect them with watch()).
 */
class ProfileElementModel : public QAbstractListModel
{
    Q_OBJECT
public:
    /** @brief What a row styles: a line, a fill, a ramp shading, or only shows and hides. */
    enum class Kind { Line, Fill, Shading, Toggle };
    /** @brief A line's pattern; Other is any pen style the panel does not offer. */
    enum class Pattern { Solid, Dashed, Dotted, Other };
    /** @brief A scalar track's time rule: the exact report time, or the last value held. */
    enum class TimeRule { Exact, Hold };

    enum Role {
        IdRole = Qt::UserRole + 1, ///< QString
        GroupRole,                 ///< QString, empty = same group as the row above
        KindRole,                  ///< int(Kind)
        HasVisibilityRole,         ///< bool: the row has an eye
        VisibleRole,               ///< bool (editable when HasVisibilityRole)
        ColorRole,                 ///< QColor, always opaque; fills keep their alpha as opacity
        WidthRole,                 ///< double, px (lines)
        PatternRole,               ///< int(Pattern) (lines)
        PatternsRole,              ///< QVariantList of int(Pattern) the row accepts
        HasOpacityRole,            ///< bool
        OpacityRole,               ///< double 0..1
        SwatchRole,                ///< QBrush to show as the row's swatch
        HasTimeAndRangeRole,       ///< bool: a scalar track
        TimeRuleRole,              ///< int(TimeRule)
        AutoRangeRole,             ///< bool
        RangeMinRole,              ///< double
        RangeMaxRole,              ///< double
        RemovableRole,             ///< bool
        MoreLabelRole,             ///< QString: label of a button asking for more settings
        InLooksRole                ///< bool: looks and Reset restyle the row
    };

    /**
     * @brief One drawn element and how to read and write its existing properties.
     * @note An empty getter means the row lacks that setting; a getter without its setter makes it
     * read only. Setters write the options object, whose change signal refreshes the model.
     */
    struct Element {
        QString id, name, group;
        Kind kind = Kind::Toggle;
        bool inLooks = true;
        std::function<bool()> visible;
        std::function<void(bool)> setVisible;
        std::function<QColor()> color;
        std::function<void(const QColor &)> setColor;
        std::function<double()> width;
        std::function<void(double)> setWidth;
        std::function<Pattern()> pattern;
        std::function<void(Pattern)> setPattern;
        QList<Pattern> patterns{Pattern::Solid, Pattern::Dashed, Pattern::Dotted};
        std::function<double()> opacity;
        std::function<void(double)> setOpacity;
        std::function<QBrush()> swatch; ///< overrides the color swatch (a ramp)
        std::function<TimeRule()> timeRule;
        std::function<void(TimeRule)> setTimeRule;
        std::function<bool()> autoRange;
        std::function<void(bool)> setAutoRange;
        std::function<QPair<double, double>()> range;
        std::function<void(double, double)> setRange; ///< refused unless minimum < maximum
        QString moreLabel;
        bool removable = false;
    };

    explicit ProfileElementModel(QObject *parent = nullptr);

    /** @brief Replace every row (a model reset). */
    void setElements(QVector<Element> elements);
    [[nodiscard]] QStringList ids() const;
    [[nodiscard]] int rowOf(const QString &id) const; ///< -1 when absent
    [[nodiscard]] QModelIndex indexOf(const QString &id) const;
    [[nodiscard]] QVariant value(const QString &id, int role) const;
    bool setValue(const QString &id, const QVariant &value, int role);

    /** @brief Refresh every row whenever \p sender emits \p signal. */
    template <typename Sender, typename Signal> void watch(Sender *sender, Signal signal)
    {
        connect(sender, signal, this, &ProfileElementModel::refresh, Qt::UniqueConnection);
    }

    [[nodiscard]] int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    [[nodiscard]] QVariant data(const QModelIndex &index, int role) const override;
    bool setData(const QModelIndex &index, const QVariant &value, int role) override;
    [[nodiscard]] Qt::ItemFlags flags(const QModelIndex &index) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    /**
     * @brief The style of every row that looks restyle: {"version":1,"rows":{id:{...}}}.
     * @param[in] withVisibility Also record each row's visibility (Reset uses it).
     * @return Per row: "color" (#rrggbb), "width", "pattern" (solid|dashed|dotted), "opacity" and
     * "visible", each only where the row has it. A pattern the panel does not offer is left out.
     */
    [[nodiscard]] QJsonObject styleOf(bool withVisibility = false) const;
    /**
     * @brief Apply a style from styleOf() or a saved look.
     * @param[in] style Version-1 style object. Rows the model does not have, and settings a row
     * lacks or a pattern it does not accept, are skipped.
     * @param[out] error Why a malformed style was refused (unknown key, bad color, width outside
     * (0, 20], opacity outside [0, 1], unknown pattern, wrong version).
     * @return False and nothing changed for a malformed style.
     */
    bool applyStyle(const QJsonObject &style, QString *error = nullptr);

    [[nodiscard]] static QString patternName(Pattern pattern);
    [[nodiscard]] static Pattern patternOf(Qt::PenStyle style);
    [[nodiscard]] static Qt::PenStyle penStyleOf(Pattern pattern);

public slots:
    /** @brief Tell the views every row may have changed. */
    void refresh();

private:
    QVector<Element> m_elements;
};
