/**
 * @file      profiledisplaypanel.cpp
 * @brief     The profile Display panel: one row per drawn element, opened in place.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#include "ui/widgets/profiledisplaypanel.h"

#include "plot/profileelementmodel.h"

#include <QCheckBox>
#include <QCollator>
#include <QColorDialog>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSignalBlocker>
#include <QSlider>
#include <QStyle>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>

using Role = ProfileElementModel::Role;
using Pattern = ProfileElementModel::Pattern;
using Kind = ProfileElementModel::Kind;

namespace
{
// The mock's palette.
const QStringList kPalette{"#1f6fb5", "#0b4f8a", "#0e7c66", "#d9580d",
                           "#b3125e", "#4a3b2a", "#333333"};
const QList<double> kWidths{1.0, 1.5, 2.5, 4.0};

QString lookKey(const QString &kind)
{
    return QStringLiteral("ProfileDisplay/Looks/") + kind;
}

/** @brief An eye drawn open, or closed with a slash, in the palette's text color. */
QIcon eyeIcon(bool open, const QColor &ink)
{
    QPixmap pixmap(32, 32);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    QColor color = ink;
    if (!open)
        color.setAlphaF(0.45);
    p.setPen(QPen(color, 2.4));
    QPainterPath almond;
    almond.moveTo(3, 16);
    almond.quadTo(16, 4, 29, 16);
    almond.quadTo(16, 28, 3, 16);
    p.drawPath(almond);
    if (open) {
        p.setBrush(color);
        p.drawEllipse(QPointF(16, 16), 4.5, 4.5);
    } else {
        p.drawLine(QPointF(6, 27), QPointF(26, 5));
    }
    return QIcon(pixmap);
}

/** @brief A row's swatch: a stroke for a line (its pattern and up to 4 px), else a filled box. */
QPixmap swatchPixmap(const QBrush &brush, Kind kind, double width, Pattern pattern, qreal dpr)
{
    const QSize size(22, 14);
    QPixmap pixmap(size * dpr);
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    if (brush.style() == Qt::NoBrush)
        return pixmap;
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    if (kind == Kind::Line) {
        QPen pen(brush.color(), std::clamp(width, 1.0, 4.0));
        pen.setStyle(ProfileElementModel::penStyleOf(pattern));
        pen.setCapStyle(Qt::FlatCap);
        p.setPen(pen);
        p.drawLine(QPointF(1, size.height() / 2.0), QPointF(size.width() - 1, size.height() / 2.0));
    } else {
        p.setPen(QPen(QColor(0, 0, 0, 60), 1));
        p.setBrush(brush);
        p.drawRoundedRect(QRectF(0.5, 0.5, size.width() - 1, size.height() - 1), 2, 2);
    }
    return pixmap;
}

QToolButton *choice(const QString &text, const QString &name, QWidget *parent)
{
    auto *button = new QToolButton(parent);
    button->setText(text);
    button->setObjectName(name);
    button->setCheckable(true);
    button->setAutoRaise(true);
    button->setToolButtonStyle(Qt::ToolButtonTextOnly);
    return button;
}

QLabel *caption(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setEnabled(false); // muted, as in the mock
    return label;
}

/** @brief The clickable top line of a row (clicks on the eye stay with the eye). */
class RowHeader : public QWidget
{
public:
    using QWidget::QWidget;
    std::function<void()> clicked;

protected:
    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && clicked) {
            clicked();
            event->accept();
            return;
        }
        QWidget::mousePressEvent(event);
    }
};

/** @brief A row name that elides to the panel's width instead of widening the rows list. */
class ElidedLabel : public QLabel
{
public:
    using QLabel::QLabel;
    [[nodiscard]] QSize minimumSizeHint() const override
    {
        return {fontMetrics().horizontalAdvance(QStringLiteral("\u2026")) * 4,
                QLabel::minimumSizeHint().height()};
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setPen(palette().color(isEnabled() ? QPalette::Active : QPalette::Disabled,
                                 QPalette::WindowText));
        p.drawText(contentsRect(), int(alignment()),
                   fontMetrics().elidedText(text(), Qt::ElideRight, contentsRect().width()));
    }
};
} // namespace

/** @brief One row: eye, swatch, name and note; opened, only its own settings. */
class ProfileDisplayRow : public QWidget
{
public:
    ProfileDisplayRow(ProfileElementModel *model, const QString &id, QWidget *parent)
        : QWidget(parent), m_model(model), m_id(id)
    {
        setObjectName(QStringLiteral("row:") + id);
        const auto value = [&](int role) { return m_model->value(m_id, role); };
        m_kind = Kind(value(Role::KindRole).toInt());
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(2);

        m_header = new RowHeader(this);
        m_header->setObjectName(QStringLiteral("header"));
        m_header->setCursor(Qt::PointingHandCursor);
        m_header->setAutoFillBackground(true);
        auto *top = new QHBoxLayout(m_header);
        top->setContentsMargins(4, 2, 4, 2);
        top->setSpacing(6);
        if (value(Role::HasVisibilityRole).toBool()) {
            m_eye = new QToolButton(m_header);
            m_eye->setObjectName(QStringLiteral("eye"));
            m_eye->setCheckable(true);
            m_eye->setAutoRaise(true);
            m_eye->setIconSize(QSize(16, 16));
            m_eye->setToolTip(tr("Show or hide %1").arg(value(Qt::DisplayRole).toString()));
            m_eye->setAccessibleName(tr("Show %1").arg(value(Qt::DisplayRole).toString()));
            connect(m_eye, &QToolButton::clicked, this,
                    [this](bool on) { write(on, Role::VisibleRole); });
            top->addWidget(m_eye);
        } else {
            top->addSpacing(24); // keep the names aligned
        }
        m_swatch = new QLabel(m_header);
        m_swatch->setObjectName(QStringLiteral("swatch"));
        m_swatch->setFixedSize(22, 14);
        top->addWidget(m_swatch);
        m_name = new ElidedLabel(value(Qt::DisplayRole).toString(), m_header);
        m_name->setObjectName(QStringLiteral("name"));
        m_name->setToolTip(value(Qt::DisplayRole).toString());
        m_name->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        top->addWidget(m_name, 1);
        m_note = new QLabel(m_header);
        m_note->setObjectName(QStringLiteral("note"));
        m_note->setEnabled(false); // muted
        top->addWidget(m_note);
        layout->addWidget(m_header);
        buildEditor(layout);
        refresh();
    }

    [[nodiscard]] QString id() const { return m_id; }
    [[nodiscard]] QString name() const { return m_name->text(); }
    /** @brief The width this row needs open: its editor's narrowest, or its header's. */
    [[nodiscard]] int openMinimumWidth() const
    {
        const int editor = m_editor ? m_editor->minimumSizeHint().width() : 0;
        return std::max(editor, m_header->minimumSizeHint().width());
    }
    void setHeaderClicked(std::function<void()> f) { m_header->clicked = std::move(f); }

    void setOpen(bool open)
    {
        m_open = open;
        if (m_editor)
            m_editor->setVisible(open);
        QPalette pal = palette();
        if (open)
            pal.setColor(QPalette::Window, pal.color(QPalette::AlternateBase).darker(104));
        m_header->setPalette(pal);
        m_header->setBackgroundRole(QPalette::Window);
        m_header->setAutoFillBackground(open);
    }

    /** @brief Show the model's current values. */
    void refresh()
    {
        if (!m_model)
            return;
        const QSignalBlocker block(this);
        m_refreshing = true;
        const auto value = [&](int role) { return m_model->value(m_id, role); };
        const bool shown = value(Role::VisibleRole).toBool();
        if (m_eye) {
            m_eye->setChecked(shown);
            m_eye->setIcon(eyeIcon(shown, palette().color(QPalette::WindowText)));
        }
        m_name->setEnabled(shown);
        const double width = value(Role::WidthRole).toDouble();
        const auto pattern = Pattern(value(Role::PatternRole).toInt());
        m_swatch->setPixmap(swatchPixmap(value(Role::SwatchRole).value<QBrush>(), m_kind, width,
                                         pattern, devicePixelRatioF()));
        m_note->setText(value(Role::WidthRole).isValid()
                            ? tr("%1 px").arg(QLocale().toString(width))
                            : QString());
        const QColor color = value(Role::ColorRole).value<QColor>();
        for (auto *b : std::as_const(m_colorButtons))
            b->setChecked(color.isValid() &&
                          b->objectName().mid(6).compare(color.name(), Qt::CaseInsensitive) == 0);
        for (auto *b : std::as_const(m_widthButtons))
            b->setChecked(std::abs(b->property("px").toDouble() - width) < 1e-9);
        for (auto *b : std::as_const(m_patternButtons))
            b->setChecked(b->property("pattern").toInt() == int(pattern));
        if (m_opacity)
            m_opacity->setValue(qRound(value(Role::OpacityRole).toDouble() * 100.0));
        if (m_exact) {
            const int rule = value(Role::TimeRuleRole).toInt();
            m_exact->setChecked(rule == int(ProfileElementModel::TimeRule::Exact));
            m_hold->setChecked(rule == int(ProfileElementModel::TimeRule::Hold));
            const bool automatic = value(Role::AutoRangeRole).toBool();
            m_autoRange->setChecked(automatic);
            m_min->setValue(value(Role::RangeMinRole).toDouble());
            m_max->setValue(value(Role::RangeMaxRole).toDouble());
            m_min->setEnabled(!automatic);
            m_max->setEnabled(!automatic);
        }
        m_refreshing = false;
    }

private:
    void write(const QVariant &v, int role)
    {
        if (m_refreshing || !m_model)
            return;
        m_model->setValue(m_id, v, role);
        refresh(); // a refused edit shows the model's value again
    }

    void buildEditor(QVBoxLayout *layout)
    {
        const auto value = [&](int role) { return m_model->value(m_id, role); };
        const bool hasColor = value(Role::ColorRole).isValid();
        const bool hasWidth = value(Role::WidthRole).isValid();
        const QVariantList patterns = value(Role::PatternsRole).toList();
        const bool hasOpacity = value(Role::HasOpacityRole).toBool();
        const bool hasTime = value(Role::HasTimeAndRangeRole).toBool();
        const QString more = value(Role::MoreLabelRole).toString();
        const bool removable = value(Role::RemovableRole).toBool();
        if (!hasColor && !hasWidth && patterns.isEmpty() && !hasOpacity && !hasTime &&
            more.isEmpty() && !removable)
            return; // shows and hides only
        m_editor = new QWidget(this);
        m_editor->setObjectName(QStringLiteral("editor"));
        auto *grid = new QVBoxLayout(m_editor);
        grid->setContentsMargins(28, 0, 4, 8);
        grid->setSpacing(2);
        // Each setting's caption above its controls: the panel is narrow.
        const auto line = [&](const QString &label) {
            grid->addWidget(caption(label, m_editor));
            auto *h = new QHBoxLayout;
            h->setSpacing(2);
            grid->addLayout(h);
            return h;
        };
        if (hasColor) {
            auto *h = line(tr("Color"));
            for (const QString &hex : kPalette) {
                auto *b = new QToolButton(m_editor);
                b->setObjectName(QStringLiteral("color:") + hex);
                b->setCheckable(true);
                b->setAutoRaise(true);
                b->setToolTip(hex);
                b->setAccessibleName(tr("Color %1").arg(hex));
                b->setFixedSize(22, 22);
                b->setIconSize(QSize(14, 14));
                QPixmap chip(14, 14);
                chip.fill(QColor(hex));
                b->setIcon(QIcon(chip));
                connect(b, &QToolButton::clicked, this, [this, hex] { write(QColor(hex), Role::ColorRole); });
                m_colorButtons << b;
                h->addWidget(b);
            }
            auto *custom = new QToolButton(m_editor);
            custom->setObjectName(QStringLiteral("customColor"));
            custom->setText(QStringLiteral("…"));
            custom->setToolTip(tr("Custom color…"));
            custom->setAccessibleName(tr("Custom color"));
            custom->setFixedSize(26, 22);
            custom->setAutoRaise(true);
            connect(custom, &QToolButton::clicked, this, [this] {
                const QColor now = m_model->value(m_id, Role::ColorRole).value<QColor>();
                const QColor picked = QColorDialog::getColor(now, this, tr("Custom color"));
                if (picked.isValid())
                    write(picked, Role::ColorRole);
            });
            h->addWidget(custom);
            h->addStretch(1);
        }
        if (hasWidth) {
            auto *h = line(tr("Width"));
            for (double px : kWidths) {
                auto *b = choice(tr("%1 px").arg(QLocale().toString(px)),
                                 QStringLiteral("width:") + QString::number(px), m_editor);
                b->setProperty("px", px);
                connect(b, &QToolButton::clicked, this, [this, px] { write(px, Role::WidthRole); });
                m_widthButtons << b;
                h->addWidget(b);
            }
            h->addStretch(1);
        }
        if (!patterns.isEmpty()) {
            auto *h = line(tr("Pattern"));
            for (const QVariant &p : patterns) {
                const auto pattern = Pattern(p.toInt());
                const QString name = ProfileElementModel::patternName(pattern);
                const QString text = pattern == Pattern::Solid    ? tr("Solid")
                                     : pattern == Pattern::Dashed ? tr("Dashed")
                                                                  : tr("Dotted");
                auto *b = choice(text, QStringLiteral("pattern:") + name, m_editor);
                b->setProperty("pattern", int(pattern));
                connect(b, &QToolButton::clicked, this,
                        [this, pattern] { write(int(pattern), Role::PatternRole); });
                m_patternButtons << b;
                h->addWidget(b);
            }
            h->addStretch(1);
        }
        if (hasOpacity) {
            auto *h = line(tr("Opacity"));
            m_opacity = new QSlider(Qt::Horizontal, m_editor);
            m_opacity->setObjectName(QStringLiteral("opacity"));
            m_opacity->setRange(0, 100);
            m_opacity->setAccessibleName(tr("Opacity"));
            auto *percent = new QLabel(m_editor);
            percent->setMinimumWidth(34);
            connect(m_opacity, &QSlider::valueChanged, this, [this, percent](int v) {
                percent->setText(tr("%1%").arg(v));
                write(v / 100.0, Role::OpacityRole);
            });
            h->addWidget(m_opacity, 1);
            h->addWidget(percent);
        }
        if (hasTime) {
            auto *time = line(tr("Time"));
            m_exact = choice(tr("Exact"), QStringLiteral("time:exact"), m_editor);
            m_exact->setToolTip(tr("Only values reported at the current time"));
            m_hold = choice(tr("Hold"), QStringLiteral("time:hold"), m_editor);
            m_hold->setToolTip(tr("The last value reported at or before the current time"));
            connect(m_exact, &QToolButton::clicked, this, [this] {
                write(int(ProfileElementModel::TimeRule::Exact), Role::TimeRuleRole);
            });
            connect(m_hold, &QToolButton::clicked, this, [this] {
                write(int(ProfileElementModel::TimeRule::Hold), Role::TimeRuleRole);
            });
            time->addWidget(m_exact);
            time->addWidget(m_hold);
            time->addStretch(1);
            auto *range = line(tr("Range"));
            m_autoRange = new QCheckBox(tr("Automatic"), m_editor);
            m_autoRange->setObjectName(QStringLiteral("autoRange"));
            connect(m_autoRange, &QCheckBox::toggled, this,
                    [this](bool on) { write(on, Role::AutoRangeRole); });
            range->addWidget(m_autoRange);
            range->addStretch(1);
            auto *bounds = new QHBoxLayout;
            bounds->setSpacing(4);
            grid->addLayout(bounds);
            const auto spin = [&](const QString &name, const QString &accessible) {
                auto *s = new QDoubleSpinBox(m_editor);
                s->setObjectName(name);
                s->setAccessibleName(accessible);
                s->setRange(-1e12, 1e12);
                s->setDecimals(4);
                // The range's widest number would set the box's width and push the panel wide.
                s->setMinimumWidth(64);
                s->setKeyboardTracking(false);
                bounds->addWidget(s, 1);
                return s;
            };
            m_min = spin(QStringLiteral("rangeMin"), tr("Range minimum"));
            bounds->addWidget(new QLabel(tr("to"), m_editor));
            m_max = spin(QStringLiteral("rangeMax"), tr("Range maximum"));
            connect(m_min, &QDoubleSpinBox::valueChanged, this,
                    [this](double v) { write(v, Role::RangeMinRole); });
            connect(m_max, &QDoubleSpinBox::valueChanged, this,
                    [this](double v) { write(v, Role::RangeMaxRole); });
        }
        if (!more.isEmpty() || removable) {
            auto *h = new QHBoxLayout;
            if (!more.isEmpty()) {
                auto *b = new QPushButton(more, m_editor);
                b->setObjectName(QStringLiteral("more"));
                connect(b, &QPushButton::clicked, this, [this, b] {
                    if (moreRequested)
                        moreRequested(b);
                });
                h->addWidget(b);
            }
            h->addStretch(1);
            if (removable) {
                auto *b = new QPushButton(tr("Remove"), m_editor);
                b->setObjectName(QStringLiteral("remove"));
                connect(b, &QPushButton::clicked, this, [this] {
                    if (removeRequested)
                        removeRequested();
                });
                h->addWidget(b);
            }
            grid->addLayout(h);
        }
        m_editor->setVisible(false);
        layout->addWidget(m_editor);
    }

public:
    std::function<void(QWidget *anchor)> moreRequested;
    std::function<void()> removeRequested;

private:
    QPointer<ProfileElementModel> m_model;
    QString m_id;
    Kind m_kind = Kind::Toggle;
    bool m_open = false;
    bool m_refreshing = false;
    RowHeader *m_header = nullptr;
    QToolButton *m_eye = nullptr;
    QLabel *m_swatch = nullptr;
    QLabel *m_name = nullptr;
    QLabel *m_note = nullptr;
    QWidget *m_editor = nullptr;
    QVector<QToolButton *> m_colorButtons, m_widthButtons, m_patternButtons;
    QSlider *m_opacity = nullptr;
    QToolButton *m_exact = nullptr;
    QToolButton *m_hold = nullptr;
    QCheckBox *m_autoRange = nullptr;
    QDoubleSpinBox *m_min = nullptr;
    QDoubleSpinBox *m_max = nullptr;
};

ProfileDisplayPanel::ProfileDisplayPanel(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("profileDisplayPanel"));
    setAccessibleName(tr("Display"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->setSpacing(6);

    auto *titleRow = new QHBoxLayout;
    auto *title = new QLabel(tr("Display"), this);
    QFont bold = title->font();
    bold.setBold(true);
    title->setFont(bold);
    titleRow->addWidget(title, 1);
    auto *resetButton = new QToolButton(this);
    resetButton->setObjectName(QStringLiteral("resetLook"));
    resetButton->setText(tr("Reset"));
    resetButton->setAutoRaise(true);
    resetButton->setToolTip(tr("Back to the Standard look and what a new profile shows"));
    connect(resetButton, &QToolButton::clicked, this, &ProfileDisplayPanel::reset);
    titleRow->addWidget(resetButton);
    layout->addLayout(titleRow);

    auto *findRow = new QHBoxLayout;
    m_find = new QLineEdit(this);
    m_find->setObjectName(QStringLiteral("findRows"));
    m_find->setPlaceholderText(tr("Find"));
    m_find->setClearButtonEnabled(true);
    m_find->setAccessibleName(tr("Find a row"));
    connect(m_find, &QLineEdit::textChanged, this, &ProfileDisplayPanel::applyFilter);
    findRow->addWidget(m_find, 1);
    m_lookButton = new QToolButton(this);
    m_lookButton->setObjectName(QStringLiteral("lookButton"));
    m_lookButton->setText(tr("Look"));
    m_lookButton->setPopupMode(QToolButton::InstantPopup);
    m_lookButton->setToolTip(tr("Restyle every row at once, or save the current style as a look"));
    m_lookButton->setMenu(new QMenu(m_lookButton));
    findRow->addWidget(m_lookButton);
    layout->addLayout(findRow);

    auto *hint = new QLabel(tr("Click a line or fill in the plot to open its row."), this);
    hint->setWordWrap(true);
    hint->setEnabled(false);
    layout->addWidget(hint);

    auto *scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("displayRowsScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_rowsHost = new QWidget(scroll);
    m_rowsLayout = new QVBoxLayout(m_rowsHost);
    m_rowsLayout->setContentsMargins(0, 0, 0, 0);
    m_rowsLayout->setSpacing(1);
    m_rowsLayout->addStretch(1);
    scroll->setWidget(m_rowsHost);
    layout->addWidget(scroll, 1);

    m_footerLayout = new QVBoxLayout;
    m_footerLayout->setSpacing(4);
    layout->addLayout(m_footerLayout);
    setMinimumWidth(240);
}

void ProfileDisplayPanel::setModel(ProfileElementModel *model)
{
    for (const auto &c : std::as_const(m_modelConnections))
        disconnect(c);
    m_modelConnections.clear();
    m_model = model;
    if (model) {
        m_modelConnections << connect(model, &QAbstractItemModel::modelReset, this,
                                      &ProfileDisplayPanel::rebuildRows)
                           << connect(model, &QAbstractItemModel::rowsInserted, this,
                                      &ProfileDisplayPanel::rebuildRows)
                           << connect(model, &QAbstractItemModel::rowsRemoved, this,
                                      &ProfileDisplayPanel::rebuildRows)
                           << connect(model, &QAbstractItemModel::dataChanged, this,
                                      &ProfileDisplayPanel::refreshRows);
    }
    rebuildRows();
}

ProfileElementModel *ProfileDisplayPanel::model() const
{
    return m_model;
}

void ProfileDisplayPanel::rebuildRows()
{
    // Later, not now: a row's own button (Remove) may have led to this rebuild.
    const auto retire = [](QWidget *old) {
        old->hide();
        old->setParent(nullptr);
        old->deleteLater();
    };
    for (auto *row : std::as_const(m_rows))
        retire(row);
    for (auto *label : std::as_const(m_groupLabels))
        retire(label);
    m_rows.clear();
    m_groupLabels.clear();
    if (!m_model)
        return;
    int at = 0; // before the trailing stretch
    for (const QString &id : m_model->ids()) {
        const QString group = m_model->value(id, Role::GroupRole).toString();
        if (!group.isEmpty()) {
            auto *label = new QLabel(group, m_rowsHost);
            label->setObjectName(QStringLiteral("group:") + group);
            QFont f = label->font();
            f.setBold(true);
            f.setPointSizeF(f.pointSizeF() * 0.9);
            label->setFont(f);
            label->setContentsMargins(4, at == 0 ? 0 : 8, 0, 2);
            label->setProperty("firstRow", int(m_rows.size()));
            m_rowsLayout->insertWidget(at++, label);
            m_groupLabels << label;
        }
        auto *row = new ProfileDisplayRow(m_model, id, m_rowsHost);
        row->setHeaderClicked([this, id] { selectElement(m_selected == id ? QString() : id); });
        row->moreRequested = [this, id](QWidget *anchor) { emit moreRequested(id, anchor); };
        row->removeRequested = [this, id] { emit removeRequested(id); };
        m_rowsLayout->insertWidget(at++, row);
        m_rows << row;
    }
    // The list is as wide as its widest open row, so an opened row never runs past the edge.
    if (auto *scroll = findChild<QScrollArea *>(QStringLiteral("displayRowsScroll"))) {
        int widest = 0;
        for (const auto *row : std::as_const(m_rows))
            widest = std::max(widest, row->openMinimumWidth());
        const int bar = std::max(scroll->verticalScrollBar()->sizeHint().width(),
                                 style()->pixelMetric(QStyle::PM_ScrollBarExtent));
        scroll->setMinimumWidth(widest + bar + 2 * scroll->frameWidth());
    }
    // Keep the open row open across a rebuild (a series added or removed).
    const QString selected = m_selected;
    m_selected.clear();
    if (m_model->rowOf(selected) >= 0)
        selectElement(selected);
    applyFilter();
}

void ProfileDisplayPanel::refreshRows()
{
    for (auto *row : std::as_const(m_rows))
        row->refresh();
}

void ProfileDisplayPanel::applyFilter()
{
    const QString needle = m_find ? m_find->text().trimmed() : QString();
    for (auto *row : std::as_const(m_rows))
        row->setVisible(needle.isEmpty() || row->name().contains(needle, Qt::CaseInsensitive));
    for (int g = 0; g < m_groupLabels.size(); ++g) {
        const int first = m_groupLabels[g]->property("firstRow").toInt();
        const int end = g + 1 < m_groupLabels.size()
                            ? m_groupLabels[g + 1]->property("firstRow").toInt()
                            : int(m_rows.size());
        bool any = false;
        for (int r = first; r < end && !any; ++r)
            any = !m_rows[r]->isHidden();
        m_groupLabels[g]->setVisible(any);
    }
}

void ProfileDisplayPanel::selectElement(const QString &id)
{
    m_selected.clear();
    ProfileDisplayRow *open = nullptr;
    for (auto *row : std::as_const(m_rows)) {
        const bool match = !id.isEmpty() && row->id() == id;
        row->setOpen(match);
        if (match)
            open = row;
    }
    if (!open)
        return;
    m_selected = id;
    if (open->isHidden() && m_find && !m_find->text().isEmpty())
        m_find->clear(); // a row picked on the plot is shown even if the find hid it
    if (auto *scroll = findChild<QScrollArea *>(QStringLiteral("displayRowsScroll"))) {
        scroll->ensureWidgetVisible(open, 0, 24);
        scroll->horizontalScrollBar()->setValue(0); // the rows list never scrolls sideways
    }
}

QString ProfileDisplayPanel::selectedElement() const
{
    return m_selected;
}

void ProfileDisplayPanel::addFooterWidget(QWidget *widget)
{
    widget->setParent(this);
    m_footerLayout->addWidget(widget);
}

void ProfileDisplayPanel::setLooks(const QString &kind, const QVector<Look> &builtIn,
                                   const QJsonObject &resetStyle)
{
    m_kind = kind;
    m_builtIn = builtIn;
    m_resetStyle = resetStyle;
    rebuildLookMenu();
}

void ProfileDisplayPanel::rebuildLookMenu()
{
    QMenu *menu = m_lookButton->menu();
    menu->clear();
    const auto add = [this, menu](const QString &name) {
        QAction *action = menu->addAction(name);
        action->setObjectName(QStringLiteral("look:") + name);
        connect(action, &QAction::triggered, this, [this, name] { applyLook(name); });
    };
    for (const Look &look : std::as_const(m_builtIn))
        add(look.name);
    const QStringList saved = savedLookNames(m_kind);
    if (!saved.isEmpty())
        menu->addSeparator();
    for (const QString &name : saved)
        add(name);
    menu->addSeparator();
    QAction *save = menu->addAction(tr("Save look…"));
    save->setObjectName(QStringLiteral("saveLook"));
    connect(save, &QAction::triggered, this, [this] {
        bool ok = false;
        const QString name = QInputDialog::getText(this, tr("Save look"),
                                                   tr("Name of the look (for your profiles):"),
                                                   QLineEdit::Normal, QString(), &ok);
        if (ok && !saveCurrentLook(name))
            return;
    });
}

bool ProfileDisplayPanel::applyLook(const QString &name)
{
    if (!m_model)
        return false;
    for (const Look &look : std::as_const(m_builtIn))
        if (look.name == name)
            return m_model->applyStyle(look.style);
    const QJsonObject saved = savedLooks(m_kind);
    if (!saved.contains(name))
        return false;
    return m_model->applyStyle(saved.value(name).toObject());
}

bool ProfileDisplayPanel::saveCurrentLook(const QString &name)
{
    const QString trimmed = name.trimmed();
    if (!m_model || m_kind.isEmpty() || trimmed.isEmpty())
        return false;
    for (const Look &look : std::as_const(m_builtIn))
        if (look.name.compare(trimmed, Qt::CaseInsensitive) == 0)
            return false; // built-in looks keep their names
    QJsonObject looks = savedLooks(m_kind);
    looks.insert(trimmed, m_model->styleOf(false));
    QSettings().setValue(lookKey(m_kind),
                         QString::fromUtf8(QJsonDocument(looks).toJson(QJsonDocument::Compact)));
    rebuildLookMenu();
    return true;
}

void ProfileDisplayPanel::reset()
{
    if (m_model && !m_resetStyle.isEmpty())
        m_model->applyStyle(m_resetStyle);
}

QJsonObject ProfileDisplayPanel::savedLooks(const QString &kind)
{
    if (kind.isEmpty())
        return {};
    return QJsonDocument::fromJson(QSettings().value(lookKey(kind)).toString().toUtf8()).object();
}

QStringList ProfileDisplayPanel::savedLookNames(const QString &kind)
{
    QStringList names = savedLooks(kind).keys();
    QCollator collator;
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    std::sort(names.begin(), names.end(), collator);
    return names;
}
