/**
 * @file      viewcontrolsoverlay.cpp
 * @brief     The 3D view's controls at the map's bottom right: compass and mode row (design spec 2).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/widgets/viewcontrolsoverlay.h"

#include "scene/scenenavigationcontroller.h"
#include "ui/theme/reducedmotion.h"
#include "ui/theme/thememanager.h"
#include "ui/widgets/overlaychrome.h"
#include "ui/widgets/terrainpopover.h"

#include <QApplication>
#include <QEasingCurve>
#include <QFontMetricsF>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSettings>
#include <QVariantAnimation>

#include <cmath>

namespace openswmmvis::ui
{

// ── ViewControlsState ───────────────────────────────────────────────────────

ViewControlsState *ViewControlsState::instance()
{
    static ViewControlsState *state = new ViewControlsState;
    return state;
}

ViewControlsState::ViewControlsState()
{
    reload();
}

void ViewControlsState::reload()
{
    QSettings settings;
    settings.beginGroup(QLatin1String(kSettingsGroup));
    const bool visible = settings.value(QStringLiteral("Visible"), true).toBool();
    const bool collapsed = settings.value(QStringLiteral("Collapsed"), false).toBool();
    settings.endGroup();
    if (visible != m_visible) {
        m_visible = visible;
        emit visibleChanged(visible);
    }
    if (collapsed != m_collapsed) {
        m_collapsed = collapsed;
        emit collapsedChanged(collapsed);
    }
}

void ViewControlsState::save() const
{
    QSettings settings;
    settings.beginGroup(QLatin1String(kSettingsGroup));
    settings.setValue(QStringLiteral("Visible"), m_visible);
    settings.setValue(QStringLiteral("Collapsed"), m_collapsed);
    settings.endGroup();
}

void ViewControlsState::setVisible(bool visible)
{
    if (visible == m_visible)
        return;
    m_visible = visible;
    save();
    emit visibleChanged(visible);
}

void ViewControlsState::setCollapsed(bool collapsed)
{
    if (collapsed == m_collapsed)
        return;
    m_collapsed = collapsed;
    save();
    emit collapsedChanged(collapsed);
}

namespace
{

using Mode = scene::SceneCameraModel::Mode;

QColor mix(const QColor &a, const QColor &b, double t)
{
    return QColor::fromRgbF(float(a.redF() + (b.redF() - a.redF()) * t),
                            float(a.greenF() + (b.greenF() - a.greenF()) * t),
                            float(a.blueF() + (b.blueF() - a.blueF()) * t),
                            float(a.alphaF() + (b.alphaF() - a.alphaF()) * t));
}

void paintFocusRing(QPainter &p, const QRectF &r, double radius, const OverlayColors &colors)
{
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(colors.focus, 2.0));
    p.drawRoundedRect(r.adjusted(1.0, 1.0, -1.0, -1.0), radius - 1.0, radius - 1.0);
}

/*!
 * \class OverlayButton
 * \brief A button of the view controls: keyboard focus only (a click leaves the map focused),
 *        repainted on hover.
 */
class OverlayButton : public QAbstractButton
{
public:
    explicit OverlayButton(QWidget *parent) : QAbstractButton(parent)
    {
        setFocusPolicy(Qt::TabFocus);
        setAttribute(Qt::WA_Hover);
    }

protected:
    void enterEvent(QEnterEvent *event) override
    {
        QAbstractButton::enterEvent(event);
        update();
    }
    void leaveEvent(QEvent *event) override
    {
        QAbstractButton::leaveEvent(event);
        update();
    }
    void keyPressEvent(QKeyEvent *event) override
    {
        // The overlay moves along its row; QAbstractButton would follow the window's tab chain.
        switch (event->key()) {
        case Qt::Key_Left:
        case Qt::Key_Right:
        case Qt::Key_Up:
        case Qt::Key_Down:
            event->ignore();
            return;
        default:
            QAbstractButton::keyPressEvent(event);
        }
    }
    [[nodiscard]] bool hovered() const { return isEnabled() && underMouse(); }
};

/*! \brief Perspective, Ortho or Plan: a raised pill when current (spec section 2). */
class SegmentButton final : public OverlayButton
{
public:
    SegmentButton(const QString &text, QWidget *parent) : OverlayButton(parent)
    {
        setText(text);
        setCheckable(true);
        setAccessibleName(text);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const OverlayColors colors = OverlayColors::current();
        QPainter p(this);
        p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
        const QRectF r = QRectF(rect());
        p.setPen(Qt::NoPen);
        if (isChecked()) {
            p.setBrush(colors.raised);
            p.drawRoundedRect(r, 6.0, 6.0);
        } else if (hovered()) {
            p.setBrush(colors.accentSoft);
            p.drawRoundedRect(r, 6.0, 6.0);
        }
        p.setFont(overlayFont(12.5, isChecked() ? QFont::DemiBold : QFont::Medium));
        p.setPen(isChecked() ? colors.text : colors.hint);
        p.drawText(r, Qt::AlignCenter, text());
        if (hasFocus())
            paintFocusRing(p, r, 6.0, colors);
    }
};

/*! \brief Lock, Terrain or Collapse: a glyph button of the row. */
class GlyphButton final : public OverlayButton
{
public:
    GlyphButton(const OverlayGlyph &glyph, double glyphSize, QWidget *parent)
        : OverlayButton(parent), m_glyph(glyph), m_glyphSize(glyphSize)
    {
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const OverlayColors colors = OverlayColors::current();
        QPainter p(this);
        p.setRenderHints(QPainter::Antialiasing);
        const QRectF r = QRectF(rect());
        if (isChecked() || hovered()) {
            p.setPen(Qt::NoPen);
            p.setBrush(colors.accentSoft);
            p.drawRoundedRect(r, 6.0, 6.0);
        }
        const QRectF box(r.center().x() - m_glyphSize / 2.0, r.center().y() - m_glyphSize / 2.0,
                         m_glyphSize, m_glyphSize);
        paintGlyph(p, box, m_glyph, isChecked() ? colors.accentInk : colors.hint, colors.accent);
        if (hasFocus())
            paintFocusRing(p, r, 6.0, colors);
    }

private:
    OverlayGlyph m_glyph;
    double m_glyphSize;
};

/*! \brief The collapsed row: one pill naming the mode (spec section 2, Collapsed). */
class PillButton final : public OverlayButton
{
public:
    explicit PillButton(QWidget *parent) : OverlayButton(parent) {}

    void setMode(const QString &name, bool locked)
    {
        m_locked = locked;
        setText(name);
        setAccessibleName(tr("View mode: %1. Expand view controls").arg(name));
        update();
    }
    [[nodiscard]] bool isLocked() const { return m_locked; }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const OverlayColors colors = OverlayColors::current();
        QPainter p(this);
        p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
        const QRectF r = QRectF(rect());
        p.setPen(QPen(colors.border, 1.0));
        p.setBrush(hovered() ? colors.accentSoft : colors.raised);
        p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 11.5, 11.5);
        double x = r.left() + 1.0 + 10.0;
        if (m_locked) {
            paintGlyph(p, QRectF(x, r.center().y() - 6.5, 13.0, 13.0), kGlyphLock, colors.accentInk,
                       colors.accent);
            x += 13.0 + 5.0;
        }
        const QFont font = overlayFont(11.5, QFont::Medium);
        p.setFont(font);
        p.setPen(colors.text);
        const double textWidth = QFontMetricsF(font).horizontalAdvance(text());
        p.drawText(QRectF(x, r.top(), textWidth + 1.0, r.height()),
                   Qt::AlignVCenter | Qt::AlignLeft, text());
        x += textWidth + 5.0;
        paintGlyph(p, QRectF(x, r.center().y() - 6.0, 12.0, 12.0), kGlyphChevronLeft, colors.text,
                   colors.accent);
        if (hasFocus())
            paintFocusRing(p, r, 12.0, colors);
    }

private:
    bool m_locked = false;
};

/*! \brief The compass: north on screen; drag to orbit, click to face north (spec section 2). */
class CompassButton final : public OverlayButton
{
public:
    CompassButton(ViewControlsOverlay *overlay, scene::SceneCameraModel *camera,
                  scene::SceneNavigationController *navigation)
        : OverlayButton(overlay), m_overlay(overlay), m_camera(camera), m_navigation(navigation)
    {
        setAccessibleName(tr("Compass. Drag to orbit, click to face north"));
        setToolTip(tr("Drag to orbit, click to face north"));
        updateCursor();
    }

    void updateCursor()
    {
        const bool locked = m_camera && m_camera->isPlanLocked();
        setCursor(locked ? Qt::ArrowCursor
                         : (m_dragging ? Qt::ClosedHandCursor : Qt::OpenHandCursor));
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const OverlayColors colors = OverlayColors::current();
        QPainter p(this);
        p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
        const QRectF r = QRectF(rect());
        p.setPen(QPen(colors.border, 1.0));
        p.setBrush(hovered() ? mix(colors.raised, colors.accentSoft, 0.5) : colors.raised);
        p.drawEllipse(r.adjusted(0.5, 0.5, -0.5, -0.5));

        // The image's 64 box, drawn 62 px inside the 1 px border.
        p.translate(1.0, 1.0);
        p.scale(62.0 / 64.0, 62.0 / 64.0);
        QPen ring(colors.controlBorder, 1.0);
        ring.setDashPattern({2.0, 4.0});
        ring.setCapStyle(Qt::FlatCap);
        p.setPen(ring);
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(QPointF(32.0, 32.0), 25.0, 25.0);

        p.translate(32.0, 32.0);
        p.rotate(m_overlay->needleAngle());
        p.translate(-32.0, -32.0);
        p.setPen(Qt::NoPen);
        p.setBrush(colors.flag);
        p.drawPolygon(QPolygonF({QPointF(32, 17), QPointF(38, 30), QPointF(26, 30)}));
        p.setBrush(colors.controlBorder);
        p.drawPolygon(QPolygonF({QPointF(32, 51), QPointF(38, 34), QPointF(26, 34)}));
        p.setBrush(colors.text);
        p.drawEllipse(QPointF(32.0, 32.0), 3.5, 3.5);
        QFont n = overlayFont(9.0, QFont::Bold);
        p.setFont(n);
        p.setPen(colors.text);
        const QFontMetricsF metrics(n);
        const double w = metrics.horizontalAdvance(QStringLiteral("N"));
        p.drawText(QPointF(32.0 - w / 2.0, 14.5), QStringLiteral("N"));
        p.resetTransform();
        if (hasFocus())
            paintFocusRing(p, r, r.width() / 2.0, colors);
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() != Qt::LeftButton) {
            event->ignore();
            return;
        }
        m_press = event->position();
        m_last = event->position();
        m_dragging = false;
        QAbstractButton::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (!(event->buttons() & Qt::LeftButton) || !m_camera || m_camera->isPlanLocked())
            return;
        if (!m_dragging && (event->position() - m_press).manhattanLength() < 3.0)
            return;
        m_dragging = true;
        setDown(false);
        updateCursor();
        const QPointF d = event->position() - m_last;
        m_last = event->position();
        if (m_navigation)
            m_navigation->stopAnimation();
        // As the map's orbit drag: right turns the scene right, up tilts toward the horizon.
        const double k = scene::SceneNavigationController::kOrbitDegreesPerPixel;
        m_camera->orbitAbout(m_camera->target(), d.x() * k, -d.y() * k);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        const bool dragged = m_dragging;
        m_dragging = false;
        updateCursor();
        if (dragged) {
            setDown(false);
            event->accept();
            return;
        }
        QAbstractButton::mouseReleaseEvent(event);
    }

private:
    ViewControlsOverlay *m_overlay;
    QPointer<scene::SceneCameraModel> m_camera;
    QPointer<scene::SceneNavigationController> m_navigation;
    QPointF m_press;
    QPointF m_last;
    bool m_dragging = false;
};

} // namespace

// ── ViewControlsOverlay ─────────────────────────────────────────────────────

ViewControlsOverlay::ViewControlsOverlay(QWidget *map, scene::SceneCameraModel *camera,
                                         scene::SceneNavigationController *navigation)
    : QWidget(map), m_map(map), m_camera(camera), m_navigation(navigation)
{
    setObjectName(QStringLiteral("viewControlsOverlay"));
    setAccessibleName(tr("View controls"));
    setProperty("excludeFromMapCapture", true);
    setFocusPolicy(Qt::NoFocus);
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_NoSystemBackground);

    auto *compass = new CompassButton(this, camera, navigation);
    compass->setObjectName(QStringLiteral("viewControlsCompass"));
    m_compass = compass;
    connect(m_compass, &QAbstractButton::clicked, this, [this] {
        if (m_navigation && m_camera && !m_camera->isPlanLocked())
            m_navigation->faceNorth();
    });

    const auto segment = [this](const QString &text, const char *name, Mode mode) {
        auto *button = new SegmentButton(text, this);
        button->setObjectName(QLatin1String(name));
        connect(button, &QAbstractButton::clicked, this, [this, mode] {
            if (m_navigation)
                m_navigation->changeMode(mode);
            syncState();
        });
        return button;
    };
    m_perspective = segment(tr("Perspective"), "viewControlsPerspective", Mode::Perspective);
    m_ortho = segment(tr("Ortho"), "viewControlsOrtho", Mode::Ortho);
    m_plan = segment(tr("Plan"), "viewControlsPlan", Mode::Plan);

    m_lock = new GlyphButton(kGlyphLock, 15.0, this);
    m_lock->setObjectName(QStringLiteral("viewControlsLock"));
    m_lock->setCheckable(true);
    m_lock->setAccessibleName(tr("Lock plan view"));
    m_lock->setToolTip(tr("Lock plan view"));
    connect(m_lock, &QAbstractButton::clicked, this, [this] {
        if (!m_camera || !m_navigation)
            return;
        if (m_camera->isPlanLocked())
            m_camera->setPlanLocked(false);
        else
            m_navigation->changeMode(Mode::Plan, true);
        syncState();
    });

    // P3: checked while its popover is open; disabled (R8) until setTerrainModel() binds the
    // document's terrain display.
    m_terrain = new GlyphButton(kGlyphTerrain, 16.0, this);
    m_terrain->setObjectName(QStringLiteral("viewControlsTerrain"));
    m_terrain->setAccessibleName(tr("Terrain display"));
    m_terrain->setToolTip(tr("Terrain display"));
    m_terrain->setCheckable(true);
    m_terrain->setEnabled(false);
    connect(m_terrain, &QAbstractButton::toggled, this, [this](bool open) {
        if (!m_popover)
            return;
        if (open)
            m_popover->openAbove(rowRect());
        else
            m_popover->dismiss();
    });

    m_collapse = new GlyphButton(kGlyphChevronRight, 12.0, this);
    m_collapse->setObjectName(QStringLiteral("viewControlsCollapse"));
    m_collapse->setAccessibleName(tr("Collapse view controls"));
    m_collapse->setToolTip(tr("Collapse view controls"));
    connect(m_collapse, &QAbstractButton::clicked, this,
            [] { ViewControlsState::instance()->setCollapsed(true); });

    m_pill = new PillButton(this);
    m_pill->setObjectName(QStringLiteral("viewControlsExpand"));
    connect(m_pill, &QAbstractButton::clicked, this,
            [] { ViewControlsState::instance()->setCollapsed(false); });

    for (QAbstractButton *button : {m_perspective, m_ortho, m_plan, m_lock, m_collapse, m_pill})
        button->setCursor(Qt::PointingHandCursor);

    m_animation = new QVariantAnimation(this);
    m_animation->setDuration(kAnimationMs);
    m_animation->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_animation, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_expanded = v.toDouble();
        relayout();
    });
    connect(m_animation, &QVariantAnimation::finished, this, [this] {
        m_expanded = m_collapsed ? 0.0 : 1.0;
        relayout();
    });

    ViewControlsState *state = ViewControlsState::instance();
    connect(state, &ViewControlsState::visibleChanged, this, [this](bool visible) {
        setVisible(visible);
        if (visible)
            raise();
    });
    connect(state, &ViewControlsState::collapsedChanged, this,
            [this](bool collapsed) { applyCollapsed(collapsed, true); });
    if (m_camera) {
        connect(m_camera, &scene::SceneCameraModel::changed, this, [this] {
            // Only a turn moves the needle: a zoom or a pan leaves the compass as painted.
            const double angle = needleAngle();
            if (std::abs(angle - m_needleShown) < 0.05)
                return;
            m_needleShown = angle;
            m_compass->update();
        });
        connect(m_camera, &scene::SceneCameraModel::modeChanged, this,
                &ViewControlsOverlay::syncState);
        connect(m_camera, &scene::SceneCameraModel::planLockedChanged, this,
                &ViewControlsOverlay::syncState);
    }
    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] {
        relayout();
        update();
        for (QWidget *child : findChildren<QWidget *>(Qt::FindDirectChildrenOnly))
            child->update();
    });
    if (map) {
        map->installEventFilter(this);
        setGeometry(map->rect());
    }

    m_collapsed = state->isCollapsed();
    m_expanded = m_collapsed ? 0.0 : 1.0;
    syncState();
    setVisible(state->isVisible());
    raise();
}

QAbstractButton *ViewControlsOverlay::modeButton(Mode mode) const
{
    switch (mode) {
    case Mode::Perspective:
        return m_perspective;
    case Mode::Ortho:
        return m_ortho;
    case Mode::Plan:
        return m_plan;
    }
    return nullptr;
}

double ViewControlsOverlay::needleAngle() const
{
    // North on screen; plan view is grid north, so the needle points up.
    if (!m_camera || m_camera->mode() == Mode::Plan)
        return 0.0;
    const double angle = std::fmod(360.0 - m_camera->heading(), 360.0);
    return angle < 0.0 ? angle + 360.0 : angle;
}

int ViewControlsOverlay::segmentWidth(const QString &text, bool current) const
{
    const QFontMetricsF metrics(overlayFont(12.5, current ? QFont::DemiBold : QFont::Medium));
    return int(std::ceil(metrics.horizontalAdvance(text))) + 2 * kSegmentPadding;
}

QSize ViewControlsOverlay::rowSize() const
{
    const Mode mode = m_camera ? m_camera->mode() : Mode::Plan;
    int width = segmentWidth(m_perspective->text(), mode == Mode::Perspective) +
                segmentWidth(m_ortho->text(), mode == Mode::Ortho) +
                segmentWidth(m_plan->text(), mode == Mode::Plan) + kLockWidth +
                (1 + 2 * kSeparatorMargin) + kLockWidth + kCollapseWidth + 6 * kItemGap;
    width += 2 * kRowPadding + 2;
    return {width, kItemHeight + 2 * kRowPadding + 2};
}

QSize ViewControlsOverlay::pillSize() const
{
    const QFontMetricsF metrics(overlayFont(11.5, QFont::Medium));
    const bool locked = m_camera && m_camera->isPlanLocked();
    const double width = 1.0 + 10.0 + (locked ? 13.0 + 5.0 : 0.0) +
                         metrics.horizontalAdvance(m_pill->text()) + 5.0 + 12.0 + 6.0 + 1.0;
    return {int(std::ceil(width)), kPillHeight};
}

QRect ViewControlsOverlay::rowRect() const
{
    const QSize target = m_collapsed ? pillSize() : rowSize();
    QSize size = target;
    if (m_animation->state() == QAbstractAnimation::Running) {
        // Between the card the animation started from and the one it goes to.
        const double t = m_collapsed ? 1.0 - m_expanded : m_expanded;
        size = QSize(
            int(std::lround(m_fromSize.width() + (target.width() - m_fromSize.width()) * t)),
            int(std::lround(m_fromSize.height() + (target.height() - m_fromSize.height()) * t)));
    }
    return {width() - kInset - size.width(), height() - kInset - size.height(), size.width(),
            size.height()};
}

QRect ViewControlsOverlay::compassRect() const
{
    const QRect row = rowRect();
    return {width() - kInset - kCompassSize, row.top() - kColumnGap - kCompassSize, kCompassSize,
            kCompassSize};
}

QList<QAbstractButton *> ViewControlsOverlay::rowItems() const
{
    if (m_collapsed)
        return {m_compass, m_pill};
    QList<QAbstractButton *> items{m_compass, m_perspective, m_ortho, m_plan, m_lock};
    if (m_terrain->isEnabled())
        items.append(m_terrain);
    items.append(m_collapse);
    return items;
}

void ViewControlsOverlay::syncState()
{
    if (!m_camera)
        return;
    const Mode mode = m_camera->mode();
    m_perspective->setChecked(mode == Mode::Perspective);
    m_ortho->setChecked(mode == Mode::Ortho);
    m_plan->setChecked(mode == Mode::Plan);
    m_lock->setChecked(m_camera->isPlanLocked());
    const QString name = mode == Mode::Perspective ? tr("Perspective")
                         : mode == Mode::Ortho     ? tr("Ortho")
                                                   : tr("Plan");
    static_cast<PillButton *>(m_pill)->setMode(name, m_camera->isPlanLocked());
    static_cast<CompassButton *>(m_compass)->updateCursor();
    relayout();
}

void ViewControlsOverlay::applyCollapsed(bool collapsed, bool animate)
{
    if (collapsed == m_collapsed)
        return;
    const bool hadFocus = hasFocusInside();
    m_fromSize = rowRect().size();
    m_collapsed = collapsed;
    m_animation->stop();
    if (animate && !motionReduced() && isVisible()) {
        m_animation->setStartValue(m_expanded);
        m_animation->setEndValue(collapsed ? 0.0 : 1.0);
        m_animation->start();
    } else {
        m_expanded = collapsed ? 0.0 : 1.0;
    }
    relayout();
    if (hadFocus)
        (collapsed ? m_pill : static_cast<QAbstractButton *>(m_collapse))
            ->setFocus(Qt::TabFocusReason);
}

void ViewControlsOverlay::relayout()
{
    if (m_map && geometry() != m_map->rect())
        setGeometry(m_map->rect());
    const QRect row = rowRect();
    m_compass->setGeometry(compassRect());
    const bool animating = m_animation->state() == QAbstractAnimation::Running;

    const bool showRow = !m_collapsed && !animating;
    for (QAbstractButton *b : {m_perspective, m_ortho, m_plan, m_lock, m_terrain, m_collapse})
        b->setVisible(showRow);
    m_pill->setVisible(m_collapsed && !animating);
    if (m_collapsed) {
        m_pill->setGeometry(row);
    } else {
        const Mode mode = m_camera ? m_camera->mode() : Mode::Plan;
        int x = row.left() + 1 + kRowPadding;
        const int y = row.top() + 1 + kRowPadding;
        const auto place = [&](QAbstractButton *b, int w) {
            b->setGeometry(x, y, w, kItemHeight);
            x += w + kItemGap;
        };
        place(m_perspective, segmentWidth(m_perspective->text(), mode == Mode::Perspective));
        place(m_ortho, segmentWidth(m_ortho->text(), mode == Mode::Ortho));
        place(m_plan, segmentWidth(m_plan->text(), mode == Mode::Plan));
        place(m_lock, kLockWidth);
        x += 1 + 2 * kSeparatorMargin + kItemGap; // the separator
        place(m_terrain, kLockWidth);
        place(m_collapse, kCollapseWidth);
    }
    // The popover follows its row, and closes with it.
    if (m_popover && m_popover->isVisible()) {
        if (showRow)
            m_popover->openAbove(row);
        else
            m_popover->dismiss();
    }

    // Input only over the cards and their shadows; elsewhere the map below takes it.
    const int reach = kOverlayShadowMargin;
    QRegion mask(compassRect().adjusted(-reach, -reach, reach, reach), QRegion::Ellipse);
    mask |= row.adjusted(-reach, -reach / 2, reach, reach);
    setMask(mask);
    update();
}

void ViewControlsOverlay::paintEvent(QPaintEvent *)
{
    const OverlayColors colors = OverlayColors::current();
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing);
    const QRect compass = compassRect();
    paintOverlayShadow(p, QRectF(compass), kCompassSize / 2.0, colors.shadow);

    const QRectF row = QRectF(rowRect());
    const bool animating = m_animation->state() == QAbstractAnimation::Running;
    if (m_collapsed && !animating) {
        paintOverlayShadow(p, row, kPillHeight / 2.0, colors.shadow);
        return; // the pill paints itself
    }
    // The row's card; while animating, the card turns into the pill or back.
    const double t = animating ? m_expanded : 1.0;
    const double radius = 12.0 + (8.0 - 12.0) * t;
    paintOverlayShadow(p, row, radius, colors.shadow);
    p.setPen(QPen(colors.border, 1.0));
    p.setBrush(mix(colors.raised, colors.sunken, t));
    p.drawRoundedRect(row.adjusted(0.5, 0.5, -0.5, -0.5), radius - 0.5, radius - 0.5);
    if (animating)
        return;
    // The current segment's small shadow (0 1px 2px) and the separator.
    for (QAbstractButton *segment : {m_perspective, m_ortho, m_plan})
        if (segment->isChecked())
            paintOverlayShadow(p, QRectF(segment->geometry()), 6.0, colors.shadow, 1.0, 2.0);
    const QRect lock = m_lock->geometry();
    const double sx = lock.right() + 1 + kItemGap + kSeparatorMargin;
    p.setPen(Qt::NoPen);
    p.setBrush(colors.border);
    p.drawRect(QRectF(sx, row.center().y() - 9.0, 1.0, 18.0));
}

bool ViewControlsOverlay::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_map && event->type() == QEvent::Resize)
        relayout();
    return QWidget::eventFilter(watched, event);
}

void ViewControlsOverlay::mousePressEvent(QMouseEvent *event)
{
    // A press on a shadow belongs to the map.
    event->ignore();
}

void ViewControlsOverlay::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::FontChange || event->type() == QEvent::ApplicationFontChange)
        relayout();
}

void ViewControlsOverlay::keyPressEvent(QKeyEvent *event)
{
    const QList<QAbstractButton *> items = rowItems();
    QWidget *focus = QApplication::focusWidget();
    const int at = items.indexOf(qobject_cast<QAbstractButton *>(focus));
    switch (event->key()) {
    case Qt::Key_Left:
    case Qt::Key_Right:
        if (at >= 0) {
            const int next = at + (event->key() == Qt::Key_Right ? 1 : -1);
            if (next >= 0 && next < items.size())
                items.at(next)->setFocus(Qt::TabFocusReason);
            event->accept();
            return;
        }
        break;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (at >= 0) {
            items.at(at)->click();
            event->accept();
            return;
        }
        break;
    case Qt::Key_Escape:
        emit escaped();
        event->accept();
        return;
    default:
        break;
    }
    QWidget::keyPressEvent(event);
}

void ViewControlsOverlay::setTerrainModel(scene::TerrainDisplayModel *model)
{
    if (model == m_terrainModel && (m_popover != nullptr) == (model != nullptr))
        return;
    if (m_popover) {
        m_popover->dismiss();
        delete m_popover;
        m_popover = nullptr;
    }
    m_terrainModel = model;
    if (model && m_map) {
        m_popover = new TerrainPopover(m_map, model);
        m_popover->setPassThrough(m_terrain);
        connect(m_popover, &TerrainPopover::closed, this, [this] { m_terrain->setChecked(false); });
    }
    m_terrain->setChecked(false);
    m_terrain->setEnabled(m_popover != nullptr);
    relayout();
}

void ViewControlsOverlay::focusControls()
{
    if (isVisible())
        m_compass->setFocus(Qt::TabFocusReason);
}

bool ViewControlsOverlay::hasFocusInside() const
{
    QWidget *focus = QApplication::focusWidget();
    return focus && isAncestorOf(focus);
}

} // namespace openswmmvis::ui
