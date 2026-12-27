/**
 * @file      groundwaterpanelwidgets.cpp
 * @brief     The controls of the Groundwater dock, drawn as in its approved mockup.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/panels/groundwaterpanelwidgets.h"

#include "layers/speciesattributes.h"
#include "ui/theme/themehelpers.h"
#include "ui/theme/thememanager.h"
#include "ui/widgets/overlaychrome.h"

#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIconEngine>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QStyledItemDelegate>
#include <QStylePainter>
#include <QSvgRenderer>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

namespace openswmmvis::ui
{
namespace
{
constexpr double kDisabledShare = 0.42;
constexpr int kRowHeight = 27, kRowGap = 1;
constexpr int kComboInset = 7; ///< more than the app's combo boxes leave before their text

const ThemeColors &tokens()
{
    return ThemeManager::instance()->colors();
}

QString strokePath(const char *path, const QColor &color, double width)
{
    return QStringLiteral("<path d=\"%1\" fill=\"none\" stroke=\"%2\" stroke-opacity=\"%3\" "
                          "stroke-width=\"%4\" stroke-linecap=\"round\" stroke-linejoin=\"round\"/>")
        .arg(QLatin1String(path), color.name(QColor::HexRgb))
        .arg(color.alphaF())
        .arg(width);
}

void renderSvg(QPainter &painter, const QRectF &target, const QSizeF &size, const QString &body)
{
    QSvgRenderer svg(QStringLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\" "
                                    "viewBox=\"0 0 %1 %2\">%3</svg>")
                         .arg(size.width())
                         .arg(size.height())
                         .arg(body)
                         .toUtf8());
    svg.render(&painter, target);
}

/*! A stroke icon whose color follows the theme. */
class StrokeIconEngine final : public QIconEngine
{
public:
    StrokeIconEngine(const char *path, bool onAccent) : m_path(path), m_onAccent(onAccent) {}
    QIconEngine *clone() const override { return new StrokeIconEngine(m_path, m_onAccent); }
    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State) override
    {
        QColor color = m_onAccent && mode != QIcon::Disabled ? tokens().accentText : tokens().text;
        if (mode == QIcon::Disabled)
            color.setAlphaF(kDisabledShare);
        const int side = std::min(rect.width(), rect.height()); // at the left, see kButtonIcon
        paintStroke(*painter, QRect(rect.left(), rect.center().y() - (side - 1) / 2, side, side),
                    m_path, color);
    }
    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override
    {
        return scaledPixmap(size, mode, state, 1.0);
    }
    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state,
                         qreal scale) override
    {
        QPixmap pixmap(size * scale);
        pixmap.setDevicePixelRatio(scale);
        pixmap.fill(Qt::transparent);
        QPainter p(&pixmap);
        paint(&p, QRect(QPoint(0, 0), size), mode, state);
        return pixmap;
    }

private:
    const char *m_path;
    bool m_onAccent;
};

/*! The keyboard, not the mouse, put the focus on \p widget. */
bool keyboardFocus(const QWidget *widget)
{
    return widget->hasFocus() && widget->window()->testAttribute(Qt::WA_KeyboardFocusChange);
}

/*! Draws a row of PanelRowList: one rounded band under all its columns. */
class RowDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const QFontMetrics metrics(fontOf(option, index));
        const int text = metrics.horizontalAdvance(index.data().toString());
        return {text + (index.column() ? 16 : 40), kRowHeight + kRowGap};
    }
    void paint(QPainter *p, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        const auto *view = static_cast<const QAbstractItemView *>(option.widget);
        const bool selected = option.state & QStyle::State_Selected;
        const bool hovered = option.state & QStyle::State_MouseOver;
        const QRectF cell(option.rect.adjusted(0, 0, 0, -kRowGap));
        const QRectF row(0.5, cell.top() + 0.5, view->viewport()->width() - 1, cell.height() - 1);
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        p->setClipRect(option.rect);
        if (selected || hovered) {
            p->setPen(selected && keyboardFocus(view) ? QPen(tokens().focusRing, 2) : Qt::NoPen);
            p->setBrush(selected ? tokens().selectionFill : tokens().accentSoft);
            p->drawRoundedRect(row, 6, 6);
        }
        QRectF text = cell.adjusted(index.column() ? 0 : 8, 0, -8, 0);
        const QVariant swatch = index.column() ? QVariant() : index.data(Qt::UserRole);
        if (swatch.canConvert<QColor>()) {
            p->setPen(Qt::NoPen);
            p->setBrush(swatch.value<QColor>());
            p->drawRoundedRect(QRectF(text.left(), cell.center().y() - 6.5, 13, 13), 3, 3);
            text.setLeft(text.left() + 21);
        }
        p->setFont(fontOf(option, index));
        p->setPen(index.column() == 1 ? tokens().hintText
                  : selected          ? tokens().selectionText
                                      : tokens().text);
        p->drawText(text,
                    (index.column() ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter |
                        Qt::TextSingleLine,
                    p->fontMetrics().elidedText(index.data().toString(), Qt::ElideRight,
                                                int(text.width()) + 1));
        p->restore();
    }

private:
    static QFont fontOf(const QStyleOptionViewItem &, const QModelIndex &index)
    {
        return index.column() == 2   ? overlayFixedFont(11.5)
               : index.column() == 1 ? overlayFont(11.5)
                                     : overlayFont(12.5);
    }
};

class RuleLine final : public QWidget
{
public:
    RuleLine() { setFixedHeight(1); }

protected:
    void paintEvent(QPaintEvent *) override { QPainter(this).fillRect(rect(), tokens().border); }
};
} // namespace

void paintStroke(QPainter &painter, const QRectF &box, const char *path, const QColor &color,
                 double width)
{
    renderSvg(painter, box, {24, 24}, strokePath(path, color, width));
}

QIcon strokeIcon(const char *path, bool onAccent)
{
    return QIcon(new StrokeIconEngine(path, onAccent));
}

QString messageStripStyle(bool error)
{
    return theme::bannerStyle(error ? theme::Banner::Error : theme::Banner::Info) +
           QStringLiteral("border-radius: 8px; padding: 7px 10px;");
}

QLabel *captionLabel(const QString &text)
{
    auto *label = new QLabel(text);
    label->setFont(overlayFont(11.5));
    theme::applyHintRole(label);
    return label;
}

QLabel *headingLabel(const char *objectName)
{
    auto *label = new QLabel;
    label->setObjectName(QLatin1String(objectName));
    label->setFont(overlayFont(12.5, QFont::DemiBold));
    return label;
}

QWidget *ruleLine()
{
    return new RuleLine;
}

QString concentrationUnit(const QString &species, const QString &native)
{
    static const QHash<QString, QString> perLiter{{"MG", "mg/L"},     {"UG", "ug/L"},
                                                  {"G", "g/L"},       {"MOLE", "mol/L"},
                                                  {"MMOLE", "mmol/L"}};
    return OpenSWMMVis::Species::speciesUnitLabel(species,
                                                  perLiter.value(native.toUpper(), native));
}

// ── PanelComboBox ────────────────────────────────────────────────────────────

PanelComboBox::PanelComboBox(QWidget *parent, int height) : QComboBox(parent)
{
    setFixedHeight(height);
}

QSize PanelComboBox::sizeHint() const
{
    return QComboBox::sizeHint() + QSize(kComboInset, 0);
}

void PanelComboBox::paintEvent(QPaintEvent *)
{
    QStylePainter p(this);
    p.setPen(palette().color(QPalette::Text));
    QStyleOptionComboBox option;
    initStyleOption(&option);
    p.drawComplexControl(QStyle::CC_ComboBox, option);
    if (currentIndex() < 0 && !placeholderText().isEmpty()) {
        option.palette.setBrush(QPalette::ButtonText, option.palette.placeholderText());
        option.currentText = placeholderText();
    }
    option.rect.setWidth(option.rect.width() - kComboInset);
    p.translate(kComboInset, 0);
    p.drawControl(QStyle::CE_ComboBoxLabel, option);
}

// ── PanelButton ──────────────────────────────────────────────────────────────

PanelButton::PanelButton(Look look, const QString &text, QWidget *parent)
    : QAbstractButton(parent), m_look(look)
{
    setText(text);
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::TabFocus);
    setSizePolicy(look == Chip || look == Disclosure ? QSizePolicy::Fixed : QSizePolicy::Expanding,
                  QSizePolicy::Fixed);
}

void PanelButton::setColor(const QColor &color)
{
    m_color = color;
    update();
}

void PanelButton::setDetail(const QString &text)
{
    m_detail = text;
    update();
}

void PanelButton::setSubtitle(const QString &text)
{
    m_subtitle = text;
    setAccessibleDescription(text);
    update();
}

QSize PanelButton::sizeHint() const
{
    const auto advance = [this](const QFont &f) {
        return QFontMetrics(f).size(Qt::TextShowMnemonic | Qt::TextSingleLine, text()).width();
    };
    switch (m_look) {
    case Segment:
        return {advance(overlayFont(12.5, QFont::DemiBold)) + 24, 26};
    case Kind:
        return {advance(overlayFont(12.5)) + 70, 34};
    case Chip:
        return {advance(overlayFont(12.5)) + 36, 26};
    case Soil:
        return {240, 74};
    case Disclosure:
        break;
    }
    return {advance(overlayFont(12.5, QFont::DemiBold)) + 24, 26};
}

QSize PanelButton::minimumSizeHint() const
{
    return m_look == Chip || m_look == Disclosure ? sizeHint() : QSize(40, sizeHint().height());
}

void PanelButton::enterEvent(QEnterEvent *event)
{
    update();
    QAbstractButton::enterEvent(event);
}

void PanelButton::leaveEvent(QEvent *event)
{
    update();
    QAbstractButton::leaveEvent(event);
}

void PanelButton::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const ThemeColors &c = tokens();
    if (!isEnabled())
        p.setOpacity(kDisabledShare);
    const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    const bool on = isChecked(), hovered = isEnabled() && underMouse();
    const int mnemonic = style()->styleHint(QStyle::SH_UnderlineShortcut, nullptr, this)
                             ? Qt::TextShowMnemonic : Qt::TextHideMnemonic; // as every Qt button
    const int center = Qt::AlignVCenter | mnemonic | Qt::TextSingleLine;
    switch (m_look) {
    case Segment:
        if (on) {
            p.setPen(Qt::NoPen);
            p.setBrush(c.surfaceRaised);
            p.drawRoundedRect(rect(), 6, 6);
        }
        p.setFont(overlayFont(12.5, QFont::DemiBold));
        p.setPen(on || hovered ? c.accentInk : c.hintText);
        p.drawText(rect(), center | Qt::AlignHCenter, text());
        break;
    case Kind: {
        p.setPen(on ? c.accent : c.border);
        p.setBrush(on || hovered ? QBrush(c.accentSoft) : Qt::NoBrush);
        p.drawRoundedRect(box, 7, 7);
        const QColor ink = on ? c.accentInk : c.text;
        if (m_glyph)
            paintStroke(p, QRectF(9, (height() - 18) / 2., 18, 18), m_glyph, ink, 1.6);
        p.setPen(ink);
        p.setFont(overlayFixedFont(11.5));
        const int count = p.fontMetrics().horizontalAdvance(m_detail);
        p.drawText(rect().adjusted(0, 0, -9, 0), Qt::AlignRight | Qt::AlignVCenter, m_detail);
        p.setFont(overlayFont(12.5));
        p.drawText(rect().adjusted(35, 0, -(count + 13), 0), center | Qt::AlignLeft, text());
        break;
    }
    case Chip:
        p.setPen(on ? c.accent : c.border);
        p.setBrush(on ? QBrush(c.selectionFill) : hovered ? QBrush(c.accentSoft) : Qt::NoBrush);
        p.drawRoundedRect(box, 13, 13);
        p.setPen(Qt::NoPen);
        p.setBrush(m_color);
        p.drawRoundedRect(QRectF(10, height() / 2. - 5, 10, 10), 3, 3);
        p.setPen(on ? c.selectionText : c.text);
        p.setFont(overlayFont(12.5));
        p.drawText(rect().adjusted(26, 0, -6, 0), center | Qt::AlignLeft, text());
        break;
    case Soil: {
        // Sand and water keep their colors in the dark theme, so their text stays dark too.
        const QColor ink(0x0A, 0x1C, 0x2E);
        if (parentWidget()) { // inside the rounded corners of the box of bands
            QPainterPath corners;
            corners.addRoundedRect(QRectF(parentWidget()->rect()).translated(-pos()), 8, 8);
            p.setClipPath(corners);
        }
        p.setPen(Qt::NoPen);
        p.setBrush(m_color);
        p.drawRect(rect());
        if (on) {
            p.setPen(QPen(ink, 3, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
            p.setBrush(Qt::NoBrush);
            p.drawRect(QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5));
        }
        p.setPen(ink);
        const QFont body = overlayFont(12.5);
        const int line = QFontMetrics(body).height() + 1;
        const QRect inner = rect().adjusted(12, 0, -12, 0);
        p.setFont(body);
        const int aside = p.fontMetrics().horizontalAdvance(m_detail) + 12;
        p.drawText(inner, Qt::AlignRight | Qt::AlignVCenter, m_detail);
        const QRect left = inner.adjusted(0, 0, -aside, 0);
        p.drawText(QRect(left.left(), height() / 2, left.width(), line),
                   Qt::AlignLeft | Qt::AlignVCenter,
                   p.fontMetrics().elidedText(m_subtitle, Qt::ElideRight, left.width()));
        p.setFont(overlayFont(12.5, QFont::Bold));
        p.drawText(QRect(left.left(), height() / 2 - line, left.width(), line),
                   center | Qt::AlignLeft, text());
        break;
    }
    case Disclosure: {
        p.save();
        p.translate(7, height() / 2.);
        p.rotate(on ? 0 : -90);
        paintStroke(p, QRectF(-7, -7, 14, 14), gwglyph::kChevron, c.text);
        p.restore();
        p.setPen(c.text);
        p.setFont(overlayFont(12.5, QFont::DemiBold));
        p.drawText(rect().adjusted(20, 0, 0, 0), center | Qt::AlignLeft, text());
        break;
    }
    }
    if (keyboardFocus(this)) {
        p.setOpacity(1);
        p.setPen(QPen(c.focusRing, 2));
        p.setBrush(Qt::NoBrush);
        const double radius = m_look == Chip ? 13 : m_look == Soil ? 0 : 6;
        p.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), radius, radius);
    }
}

// ── SegmentTrack, PanelCard ──────────────────────────────────────────────────

SegmentTrack::SegmentTrack(QWidget *parent) : QWidget(parent)
{
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(2);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void SegmentTrack::addSegment(PanelButton *button)
{
    layout()->addWidget(button);
}

void SegmentTrack::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(tokens().surfaceSunken);
    p.drawRoundedRect(rect(), 8, 8);
}

void PanelCard::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(tokens().border);
    p.setBrush(tokens().surfaceWindow);
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
}

// ── PanelRowList ─────────────────────────────────────────────────────────────

PanelRowList::PanelRowList(int columns, QWidget *parent) : QTreeWidget(parent)
{
    setColumnCount(columns);
    setHeaderHidden(true);
    setRootIsDecorated(false);
    setIndentation(0);
    setUniformRowHeights(true);
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setMouseTracking(true);
    setItemDelegate(new RowDelegate(this));
    setStyleSheet(QStringLiteral("QTreeWidget { background: transparent; border: none; }"));
    header()->setStretchLastSection(false);
    header()->setMinimumSectionSize(0);
    header()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int c = 1; c < columns; ++c)
        header()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
}

void PanelRowList::fitRows(int most)
{
    const int rows = std::min(topLevelItemCount(), most);
    setFixedHeight(rows * (kRowHeight + kRowGap));
    setVerticalScrollBarPolicy(topLevelItemCount() > most ? Qt::ScrollBarAsNeeded
                                                          : Qt::ScrollBarAlwaysOff);
}

// ── FieldGrid ────────────────────────────────────────────────────────────────

FieldGrid::FieldGrid(int columns, int rowGap, QWidget *parent)
    : QWidget(parent), m_grid(new QGridLayout(this)), m_columns(columns)
{
    m_grid->setContentsMargins(0, 0, 0, 0);
    m_grid->setHorizontalSpacing(10);
    m_grid->setVerticalSpacing(rowGap);
    for (int c = 0; c < columns; ++c)
        m_grid->setColumnStretch(c, 1);
}

QLabel *FieldGrid::add(const QString &caption, QWidget *field)
{
    auto *stack = new QWidget;
    stack->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed); // the columns stay equal
    auto *layout = new QVBoxLayout(stack);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);
    QLabel *label = captionLabel(caption);
    label->setBuddy(field);
    layout->addWidget(label);
    layout->addWidget(field);
    m_stacks.append(stack);
    arrange();
    return label;
}

namespace
{
/*! Hidden by a call. A widget that has not been shown yet also answers isHidden(). */
bool hiddenOnPurpose(const QWidget *widget)
{
    return widget->isHidden() && widget->testAttribute(Qt::WA_WState_ExplicitShowHide);
}
} // namespace

void FieldGrid::setShown(QWidget *field, bool shown)
{
    if (hiddenOnPurpose(field) != shown)
        return;
    field->setVisible(shown);
    field->parentWidget()->setVisible(shown);
    arrange();
}

void FieldGrid::clear()
{
    qDeleteAll(std::exchange(m_stacks, {}));
}

void FieldGrid::arrange()
{
    int place = 0;
    for (QWidget *stack : std::as_const(m_stacks)) {
        m_grid->removeWidget(stack);
        if (!hiddenOnPurpose(stack)) {
            m_grid->addWidget(stack, place / m_columns, place % m_columns);
            ++place;
        }
    }
}

// ── FeatureDrawing ───────────────────────────────────────────────────────────

FeatureDrawing::FeatureDrawing(QWidget *parent) : QWidget(parent)
{
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void FeatureDrawing::setPaths(const char *shape, const char *arrows, bool atEdge)
{
    m_shape = shape;
    m_arrows = arrows;
    m_atEdge = atEdge;
    update();
}

void FeatureDrawing::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const ThemeColors &c = tokens();
    // Sand and water keep their colors in the dark theme, so the arrows stay dark on them.
    p.fillRect(QRectF(0, 34, width(), 40), QColor(0xE8, 0xC9, 0x8F));
    p.fillRect(QRectF(0, 74, width(), 58), QColor(0x6A, 0xA9, 0xDB));
    p.setPen(QPen(c.success, 3));
    p.drawLine(QPointF(0, 34), QPointF(width(), 34));
    p.setPen(QPen(QColor(0x0F, 0x4C, 0x81), 2));
    p.drawLine(QPointF(0, 74), QPointF(width(), 74));
    if (!m_shape)
        return;
    const QString body =
        QStringLiteral("<path d=\"%1\" fill=\"%2\" stroke=\"%3\" stroke-width=\"2\" "
                       "stroke-linejoin=\"round\"/>")
            .arg(QLatin1String(m_shape), c.surfaceRaised.name(), c.text.name()) +
        strokePath(m_arrows, QColor(0x0A, 0x1C, 0x2E), 2.4);
    renderSvg(p, QRectF(m_atEdge ? 0 : (width() - 372) / 2., 0, 372, 132), {372, 132}, body);
}
} // namespace openswmmvis::ui
