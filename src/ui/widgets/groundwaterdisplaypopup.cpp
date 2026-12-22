/**
 * @file      groundwaterdisplaypopup.cpp
 * @brief     "Groundwater display" popup (see groundwaterdisplaypopup.h).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/widgets/groundwaterdisplaypopup.h"

#include "plot/groundwatersectionstyle.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QGraphicsDropShadowEffect>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLinearGradient>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace
{
using ColorMap = GroundwaterSectionStyle::ColorMap;

const QList<QColor> kTableColors{QColor(0x0B, 0x5C, 0xAD), QColor(0x0E, 0x7C, 0x66),
                                 QColor(0x1F, 0x23, 0x28)};
const QList<ColorMap> kMaps{ColorMap::DrySoilToWater, ColorMap::Blues, ColorMap::Viridis,
                            ColorMap::Grey};

QColor mix(const QColor &a, const QColor &b, double t)
{
    return QColor::fromRgbF(float(a.redF() + (b.redF() - a.redF()) * t),
                            float(a.greenF() + (b.greenF() - a.greenF()) * t),
                            float(a.blueF() + (b.blueF() - a.blueF()) * t));
}

// A round swatch: the color in a white ring, ringed again in \p ring when chosen.
QIcon swatchIcon(const QColor &color, const QColor &ring)
{
    QIcon icon;
    for (const bool on : {false, true}) {
        QPixmap pm(48, 48);
        pm.setDevicePixelRatio(2.0);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);
        if (on) {
            p.setPen(QPen(ring, 2.0));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(QPointF(12, 12), 11, 11);
        }
        p.setPen(QPen(Qt::white, 2.0));
        p.setBrush(color);
        p.drawEllipse(QPointF(12, 12), 9, 9);
        p.end();
        icon.addPixmap(pm, QIcon::Normal, on ? QIcon::On : QIcon::Off);
    }
    return icon;
}

QPixmap rampPixmap(ColorMap map, const QSize &size, const QColor &frame)
{
    QPixmap pm(size * 2);
    pm.setDevicePixelRatio(2.0);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    QLinearGradient g(0, 0, size.width(), 0);
    g.setStops(GroundwaterSectionStyle::rampOf(map));
    p.setPen(QPen(frame, 1.0));
    p.setBrush(g);
    p.drawRect(QRectF(0.5, 0.5, size.width() - 1.0, size.height() - 1.0));
    return pm;
}

QPushButton *segment(const QString &text, QWidget *parent)
{
    auto *b = new QPushButton(text, parent);
    b->setCheckable(true);
    b->setFlat(true);
    b->setCursor(Qt::PointingHandCursor);
    b->setFixedHeight(22);
    return b;
}
} // namespace

GroundwaterDisplayPopup::GroundwaterDisplayPopup(GroundwaterSectionStyle *style, bool alongPipes,
                                                 QWidget *parent)
    : QFrame(parent, Qt::Popup | Qt::FramelessWindowHint), m_style(style)
{
    setObjectName(QStringLiteral("groundwaterDisplayPopup"));
    setAttribute(Qt::WA_TranslucentBackground);
    build(alongPipes);
    restyle();
    syncFromStyle();
    if (m_style)
        connect(m_style, &GroundwaterSectionStyle::changed, this,
                &GroundwaterDisplayPopup::syncFromStyle);
}

void GroundwaterDisplayPopup::build(bool alongPipes)
{
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(14, 6, 14, 22); // room for the shadow
    m_card = new QFrame(this);
    m_card->setObjectName(QStringLiteral("card"));
    m_card->setFixedWidth(330);
    auto *shadow = new QGraphicsDropShadowEffect(m_card);
    shadow->setBlurRadius(24);
    shadow->setOffset(0, 8);
    shadow->setColor(QColor(0, 0, 0, 51));
    m_card->setGraphicsEffect(shadow);
    outer->addWidget(m_card);

    auto *v = new QVBoxLayout(m_card);
    v->setContentsMargins(14, 12, 14, 12);
    v->setSpacing(8);

    auto *head = new QHBoxLayout;
    auto *title = new QLabel(tr("Groundwater display"), m_card);
    title->setObjectName(QStringLiteral("title"));
    head->addWidget(title);
    head->addStretch();
    auto *done = new QPushButton(tr("Done"), m_card);
    done->setObjectName(QStringLiteral("done"));
    done->setFixedHeight(24);
    done->setCursor(Qt::PointingHandCursor);
    connect(done, &QPushButton::clicked, this, &QWidget::close);
    head->addWidget(done);
    v->addLayout(head);

    const auto heading = [&](const QString &text) {
        auto *l = new QLabel(text.toUpper(), m_card);
        l->setObjectName(QStringLiteral("heading"));
        m_headings.append(l);
        v->addWidget(l);
    };
    const auto segmented = [&](const QStringList &labels, QButtonGroup *&group) {
        auto *frame = new QFrame(m_card);
        frame->setObjectName(QStringLiteral("segments"));
        auto *h = new QHBoxLayout(frame);
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(0);
        group = new QButtonGroup(frame);
        for (int i = 0; i < labels.size(); ++i) {
            auto *b = segment(labels[i], frame);
            b->setProperty("first", i == 0);
            h->addWidget(b, 1);
            group->addButton(b, i);
        }
        m_segments.append(frame);
        return frame;
    };
    const auto indented = [&](QLayout *layout) {
        auto *w = new QWidget(m_card);
        layout->setContentsMargins(20, 0, 0, 0);
        w->setLayout(layout);
        v->addWidget(w);
    };

    // Saturated level
    heading(tr("Saturated level"));
    m_showTable = new QCheckBox(tr("Show the water table"), m_card);
    v->addWidget(m_showTable);
    {
        auto *row = new QHBoxLayout;
        row->setSpacing(8);
        auto *line = new QLabel(tr("Line"), m_card);
        line->setObjectName(QStringLiteral("muted"));
        row->addWidget(line);
        m_tableColors = new QButtonGroup(this);
        for (int i = 0; i < kTableColors.size(); ++i) {
            auto *b = new QToolButton(m_card);
            b->setObjectName(QStringLiteral("swatch"));
            b->setCheckable(true);
            b->setAutoRaise(true);
            b->setIconSize(QSize(24, 24));
            b->setFixedSize(26, 26);
            b->setCursor(Qt::PointingHandCursor);
            b->setToolTip(tr("Water table color %1").arg(kTableColors[i].name()));
            m_tableColors->addButton(b, i);
            row->addWidget(b);
        }
        row->addStretch();
        row->addWidget(segmented({tr("Dashed"), tr("Solid")}, m_dash));
        indented(row);
    }

    // Degree of saturation
    heading(tr("Degree of saturation"));
    m_shade = new QCheckBox(tr("Shade the unsaturated zone"), m_card);
    v->addWidget(m_shade);
    {
        auto *grid = new QGridLayout;
        grid->setSpacing(6);
        m_maps = new QButtonGroup(this);
        for (int i = 0; i < kMaps.size(); ++i) {
            auto *b = new QToolButton(m_card);
            b->setObjectName(QStringLiteral("map"));
            b->setCheckable(true);
            b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
            b->setText(GroundwaterSectionStyle::nameOf(kMaps[i]));
            b->setIconSize(QSize(128, 10));
            b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            b->setCursor(Qt::PointingHandCursor);
            m_maps->addButton(b, i);
            grid->addWidget(b, i / 2, i % 2);
        }
        indented(grid);
    }
    {
        auto *row = new QHBoxLayout;
        row->setSpacing(6);
        const auto number = [&](const QString &label, QDoubleSpinBox *&box) {
            row->addWidget(new QLabel(label, m_card));
            box = new QDoubleSpinBox(m_card);
            box->setRange(0.0, 1.0);
            box->setSingleStep(0.05);
            box->setDecimals(2);
            box->setButtonSymbols(QAbstractSpinBox::NoButtons);
            box->setFixedSize(54, 22);
            row->addWidget(box);
        };
        number(tr("From"), m_from);
        number(tr("to"), m_to);
        row->addStretch();
        m_reverse = new QCheckBox(tr("Reverse"), m_card);
        row->addWidget(m_reverse);
        indented(row);
    }
    {
        auto *row = new QHBoxLayout;
        row->addWidget(segmented({tr("Smooth"), tr("5 classes"), tr("10 classes")}, m_classes));
        indented(row);
    }

    // Color bar
    heading(tr("Color bar"));
    {
        auto *row = new QHBoxLayout;
        row->setSpacing(8);
        m_showBar = new QCheckBox(tr("Show"), m_card);
        row->addWidget(m_showBar);
        row->addStretch();
        row->addWidget(segmented({tr("Beside the plot"), tr("Inside the plot")}, m_barPlace));
        v->addLayout(row);
    }
    if (alongPipes) {
        m_note = new QLabel(
            tr("Along a 1D path the values are read from the 2D aquifer cells under the pipes."),
            m_card);
        m_note->setObjectName(QStringLiteral("note"));
        m_note->setWordWrap(true);
        v->addWidget(m_note);
    }

    // Edits go to the shared style; the style's changed() brings every popup back in step.
    connect(m_showTable, &QCheckBox::toggled, this, [this](bool on) {
        if (m_style && !m_restyling)
            m_style->setShowTable(on);
    });
    connect(m_tableColors, &QButtonGroup::idClicked, this, [this](int id) {
        if (m_style)
            m_style->setTableColor(kTableColors.value(id));
    });
    connect(m_dash, &QButtonGroup::idClicked, this, [this](int id) {
        if (m_style)
            m_style->setTableDashed(id == 0);
    });
    connect(m_shade, &QCheckBox::toggled, this, [this](bool on) {
        if (m_style && !m_restyling)
            m_style->setShadeUnsaturated(on);
    });
    connect(m_maps, &QButtonGroup::idClicked, this, [this](int id) {
        if (m_style)
            m_style->setColorMap(kMaps.value(id));
    });
    connect(m_from, &QDoubleSpinBox::valueChanged, this, [this](double value) {
        if (m_style && !m_restyling)
            m_style->setRangeMin(value);
    });
    connect(m_to, &QDoubleSpinBox::valueChanged, this, [this](double value) {
        if (m_style && !m_restyling)
            m_style->setRangeMax(value);
    });
    connect(m_reverse, &QCheckBox::toggled, this, [this](bool on) {
        if (m_style && !m_restyling)
            m_style->setReversed(on);
    });
    connect(m_classes, &QButtonGroup::idClicked, this, [this](int id) {
        if (m_style)
            m_style->setClasses(id == 1 ? 5 : id == 2 ? 10 : 0);
    });
    connect(m_showBar, &QCheckBox::toggled, this, [this](bool on) {
        if (m_style && !m_restyling)
            m_style->setShowColorBar(on);
    });
    connect(m_barPlace, &QButtonGroup::idClicked, this, [this](int id) {
        if (m_style)
            m_style->setColorBarInside(id == 1);
    });
}

void GroundwaterDisplayPopup::syncFromStyle()
{
    if (!m_style)
        return;
    m_restyling = true;
    const auto check = [](QButtonGroup *group, int id) {
        if (auto *b = group->button(id))
            b->setChecked(true);
    };
    m_showTable->setChecked(m_style->showTable());
    const int color = kTableColors.indexOf(m_style->tableColor());
    for (auto *b : m_tableColors->buttons())
        b->setChecked(false);
    if (color >= 0)
        check(m_tableColors, color);
    check(m_dash, m_style->tableDashed() ? 0 : 1);
    m_shade->setChecked(m_style->shadeUnsaturated());
    check(m_maps, std::max(0, int(kMaps.indexOf(m_style->colorMap()))));
    m_from->setValue(m_style->rangeMin());
    m_to->setValue(m_style->rangeMax());
    m_reverse->setChecked(m_style->reversed());
    check(m_classes, m_style->classes() == 5 ? 1 : m_style->classes() == 10 ? 2 : 0);
    m_showBar->setChecked(m_style->showColorBar());
    check(m_barPlace, m_style->colorBarInside() ? 1 : 0);
    m_restyling = false;
}

void GroundwaterDisplayPopup::restyle()
{
    // The mock's light look, carried by the palette so the dark theme reads too.
    const QPalette pal = palette();
    const QColor base = pal.color(QPalette::Base), text = pal.color(QPalette::Text);
    const QColor accent = pal.color(QPalette::Highlight);
    const QColor border = mix(text, base, 0.62);   // #9aa0a6 on white
    const QColor control = mix(text, base, 0.70);  // #b9b9b4
    const QColor muted = mix(text, base, 0.30);    // #57606a
    const QColor raised = mix(text, base, 0.96);   // #f6f6f4
    const QColor onBg = mix(accent, base, 0.83);   // #d6e6f7
    const QColor onText = mix(accent, text, 0.40); // #0a4a8c
    const QColor ring = mix(text, base, 0.75);     // #c9c9c5
    m_card->setStyleSheet(QStringLiteral(
        "QFrame#card { background: %1; border: 1px solid %2; border-radius: 8px; }"
        "QLabel { color: %3; background: transparent; }"
        "QLabel#title { font-size: 13px; font-weight: 600; }"
        "QLabel#heading { font-size: 11px; font-weight: 600; color: %4; letter-spacing: 0.4px; }"
        "QLabel#muted { color: %4; }"
        "QLabel#note { font-size: 11px; color: %4; border-top: 1px solid %9; padding-top: 7px; }"
        "QPushButton#done { padding: 0 10px; border: 1px solid %5; border-radius: 5px;"
        "  background: %6; color: %3; }"
        "QFrame#segments { border: 1px solid %5; border-radius: 5px; background: %1; }"
        "QFrame#segments QPushButton { border: none; border-left: 1px solid %5; padding: 0 9px;"
        "  background: transparent; color: %3; font-weight: 400; }"
        "QFrame#segments QPushButton[first=\"true\"] { border-left: none; }"
        "QFrame#segments QPushButton:checked { background: %7; color: %8; font-weight: 600; }"
        "QToolButton#map { font-size: 11px; text-align: left; padding: 4px 5px; border: 2px solid %10;"
        "  border-radius: 5px; background: %1; color: %3; }"
        "QToolButton#map:checked { border-color: %11; }"
        "QToolButton#swatch { border: none; background: transparent; }"
        "QDoubleSpinBox { border: 1px solid %2; border-radius: 4px; padding: 0 4px; background: %1;"
        "  color: %3; }")
                              .arg(base.name(), border.name(), text.name(), muted.name(),
                                   control.name(), raised.name(), onBg.name(), onText.name(),
                                   mix(text, base, 0.85).name(), ring.name(), accent.name()));
    for (int i = 0; i < kTableColors.size(); ++i)
        if (auto *b = m_tableColors->button(i))
            b->setIcon(swatchIcon(kTableColors[i], text));
    for (int i = 0; i < kMaps.size(); ++i)
        if (auto *b = m_maps->button(i))
            b->setIcon(QIcon(rampPixmap(kMaps[i], QSize(128, 10), muted)));
}

void GroundwaterDisplayPopup::changeEvent(QEvent *event)
{
    QFrame::changeEvent(event);
    if (event->type() == QEvent::PaletteChange && !m_restyling && m_card)
        restyle();
}

void GroundwaterDisplayPopup::popUpAt(const QPoint &global)
{
    adjustSize();
    QPoint at = global - QPoint(14, 6); // the card's corner, not the shadow margin's
    if (const QScreen *screen = QGuiApplication::screenAt(global)) {
        const QRect area = screen->availableGeometry();
        at.setX(std::clamp(at.x(), area.left(), std::max(area.left(), area.right() - width())));
        at.setY(std::clamp(at.y(), area.top(), std::max(area.top(), area.bottom() - height())));
    }
    move(at);
    show();
    raise();
}

void GroundwaterDisplayPopup::popUpBelow(QWidget *anchor)
{
    if (!anchor)
        return;
    popUpAt(anchor->mapToGlobal(QPoint(0, anchor->height() + 4)));
}
