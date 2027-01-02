/**
 * @file      groundwaterpanelwidgets.h
 * @brief     The controls of the Groundwater dock, drawn as in its approved mockup.
 *
 * workplans/GROUNDWATER_WORKSPACE_GUI_PLAN_2026-12-19.md, "Fidelity pass". Everything here paints
 * with the theme tokens read at paint time, so a theme change needs no more than a repaint.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_UI_PANELS_GROUNDWATERPANELWIDGETS_H
#define OPENSWMMVIS_UI_PANELS_GROUNDWATERPANELWIDGETS_H

#include <QAbstractButton>
#include <QColor>
#include <QComboBox>
#include <QIcon>
#include <QTreeWidget>
#include <QWidget>

class QGridLayout;
class QLabel;

namespace openswmmvis::ui
{
/*! Icon path data on a 24 grid, round strokes. */
namespace gwglyph
{
inline constexpr char kWell[] = "M12 3v13M8 12l4 4 4-4M5 20h14M8 3h8";
inline constexpr char kEdge[] = "M6 4v16M10 12h10M16 8l4 4-4 4";
inline constexpr char kBed[] = "M12 14a5 5 0 1 0 0-10 5 5 0 0 0 0 10zM5 18h14M8 21h8";
inline constexpr char kLink[] = "M4 14 20 8M8 16v4M13 14v5M18 12v5";
inline constexpr char kPlus[] = "M12 5v14M5 12h14";
inline constexpr char kTable[] = "M4 5h16v14H4zM4 10h16M10 10v9";
inline constexpr char kChevron[] = "M8 10l4 4 4-4";
} // namespace gwglyph

/*! Draw \p path (a 24 grid) into \p box. */
void paintStroke(QPainter &painter, const QRectF &box, const char *path, const QColor &color,
                 double width = 1.5);
/*! The size of a strokeIcon() on a button: a 14 px drawing with room before the text. */
inline constexpr QSize kButtonIcon{20, 14};
/*! \p path as a button icon in the text color, or the color of text on the accent. */
QIcon strokeIcon(const char *path, bool onAccent = false);
/*! A rounded message strip's stylesheet, for an error or a notice. */
QString messageStripStyle(bool error);

/*! A small caption in the hint color. */
QLabel *captionLabel(const QString &text);
/*! A semibold heading. */
QLabel *headingLabel(const char *objectName);
/*! A 1 px line in the border color. */
QWidget *ruleLine();

/*! The concentration unit of a species: a reaction file names the mass alone, per liter. */
QString concentrationUnit(const QString &species, const QString &native);

/*! A combo box with the mockup's height and room before its text. */
class PanelComboBox final : public QComboBox
{
public:
    explicit PanelComboBox(QWidget *parent = nullptr, int height = 26);
    [[nodiscard]] QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
};

/*! One of the mockup's buttons that no Qt button looks like. */
class PanelButton : public QAbstractButton
{
    Q_OBJECT
public:
    enum Look {
        Segment,    ///< one part of the Zones / Features / Chemistry switch
        Kind,       ///< icon, label and count
        Chip,       ///< a color and a name
        Soil,       ///< a band of soil: title, a line under it and a text at the right
        Disclosure, ///< a chevron that shows or hides what follows
    };
    explicit PanelButton(Look look, const QString &text = {}, QWidget *parent = nullptr);
    void setGlyph(const char *path) { m_glyph = path; }
    void setColor(const QColor &color); ///< chip swatch, or the band of soil
    void setDetail(const QString &text); ///< the count, or a band's right text
    void setSubtitle(const QString &text);
    [[nodiscard]] QString detail() const { return m_detail; }
    [[nodiscard]] QString subtitle() const { return m_subtitle; }
    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    Look m_look;
    const char *m_glyph = nullptr;
    QColor m_color;
    QString m_detail, m_subtitle;
};

/*! The sunken track under segment buttons. */
class SegmentTrack : public QWidget
{
public:
    explicit SegmentTrack(QWidget *parent = nullptr);
    void addSegment(PanelButton *button);

protected:
    void paintEvent(QPaintEvent *event) override;
};

/*! A rounded card on the window color. */
class PanelCard : public QWidget
{
public:
    using QWidget::QWidget;

protected:
    void paintEvent(QPaintEvent *event) override;
};

/*! Rows of a name, a note and a number, as tall as its rows. The last two columns may be empty;
 *  a row's swatch is the Qt::UserRole color of its first column. */
class PanelRowList : public QTreeWidget
{
public:
    explicit PanelRowList(int columns, QWidget *parent = nullptr);
    /*! Take the height of the rows, or of \p most of them and scroll. */
    void fitRows(int most = 9);
};

/*! Fields with their captions above them, in equal columns; hidden ones leave no hole. */
class FieldGrid : public QWidget
{
public:
    FieldGrid(int columns, int rowGap, QWidget *parent = nullptr);
    /*! \return The caption, whose buddy is \p field. */
    QLabel *add(const QString &caption, QWidget *field);
    void setShown(QWidget *field, bool shown);
    void clear();
    [[nodiscard]] bool isEmpty() const { return m_stacks.isEmpty(); }

private:
    void arrange();
    QGridLayout *m_grid;
    int m_columns;
    QVector<QWidget *> m_stacks;
};

/*! A feature in the ground: what stands in the soil and which way its water goes. */
class FeatureDrawing : public QWidget
{
    Q_OBJECT
public:
    explicit FeatureDrawing(QWidget *parent = nullptr);
    /*! \param shape,arrows Path data on the mockup's 372 x 132 drawing.
     *  \param atEdge Keep the shape at the left edge, not in the middle. */
    void setPaths(const char *shape, const char *arrows, bool atEdge);
    [[nodiscard]] QSize sizeHint() const override { return {372, 132}; }
    [[nodiscard]] QSize minimumSizeHint() const override { return {200, 132}; }
    [[nodiscard]] const char *arrows() const { return m_arrows; }

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    const char *m_shape = nullptr, *m_arrows = nullptr;
    bool m_atEdge = false;
};
} // namespace openswmmvis::ui
#endif
