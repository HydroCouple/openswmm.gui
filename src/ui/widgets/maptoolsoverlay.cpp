/**
 * @file      maptoolsoverlay.cpp
 * @brief     The map tool wheel on a map canvas.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/widgets/maptoolsoverlay.h"

#include "ui/models/maptoolsmodel.h"
#include "ui/theme/iconfactory.h"
#include "ui/theme/reducedmotion.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"
#include "ui/toolbars/ribbonsplitbutton.h"

#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QEasingCurve>
#include <QEnterEvent>
#include <QFocusEvent>
#include <QFontMetricsF>
#include <QKeyEvent>
#include <QLabel>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QToolButton>
#include <QVariantAnimation>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace openswmmvis::ui
{

namespace
{

// Motion, from the approved mock: items fly out 460 ms each, 24 ms apart, with a spring
// (overshoot) ease; the plate springs out over 420 ms; folding takes 240 ms.
constexpr double kStaggerMs = 24.0;
constexpr double kFlyMs = 460.0;
constexpr double kPlateMs = 420.0;
constexpr double kFoldMs = 240.0;
constexpr double kCoreSpanDeg = 164.0; ///< The inner ring's arc.
constexpr double kOuterStepDeg = 26.0; ///< Between neighbors on the outer ring.
constexpr double kChipGapDeg = 24.0;   ///< From the outer ring's first item to its chip.
constexpr double kPlateMargin = 44.0;  ///< Plate edge beyond the outermost ring.
constexpr double kMinScale = 0.8;      ///< Smallest ring scale on a small map.

constexpr int kItemBox = 52;       ///< Item widget square: the 44 px circle and its hover growth.
constexpr int kItemHit = 25;       ///< Item press radius (also its mask).
constexpr int kHubBox = 64;        ///< Hub widget square.
constexpr int kHubHit = 30;        ///< Hub press radius (also its mask).
constexpr double kHubRing = 36.0;  ///< The dashed orbit around the closed hub.
constexpr double kHubReach = 44.0; ///< Hub, ring, focus ring and shadow: what must stay on the map.

double clamp01(double v)
{
    return std::clamp(v, 0.0, 1.0);
}

double ease(QEasingCurve::Type type, double t, double overshoot = 1.70158)
{
    QEasingCurve curve(type);
    curve.setOvershoot(overshoot);
    return curve.valueForProgress(clamp01(t));
}

QColor mix(const QColor &a, const QColor &b, qreal t)
{
    return QColor::fromRgbF(float(a.redF() * (1 - t) + b.redF() * t),
                            float(a.greenF() * (1 - t) + b.greenF() * t),
                            float(a.blueF() * (1 - t) + b.blueF() * t));
}

QColor withAlpha(QColor c, double alpha)
{
    c.setAlphaF(float(alpha));
    return c;
}

/*! \brief The wheel's colors, derived from the theme tokens. */
struct WheelColors {
    QColor raised, text, border, accent, onAccent, accentSoft, focus, plate, plateLine, shadow;
};

WheelColors wheelColors()
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    const bool dark = c.surfaceRaised.lightnessF() < 0.5f;
    WheelColors w;
    w.raised = c.surfaceRaised;
    w.text = c.text;
    w.border = c.border;
    w.accent = c.accent;
    w.onAccent = c.accentText;
    w.accentSoft = mix(c.surfaceRaised, c.accent, dark ? 0.24 : 0.16);
    w.focus = c.focusRing;
    w.plate = withAlpha(c.surfaceRaised, dark ? 0.84 : 0.82);
    w.plateLine = withAlpha(c.accent, dark ? 0.32 : 0.24);
    w.shadow = withAlpha(Qt::black, dark ? 0.45 : 0.18);
    return w;
}

QPointF polar(double radius, double degrees)
{
    const double th = degrees * std::numbers::pi / 180.0;
    return {radius * std::cos(th), -radius * std::sin(th)}; // y up, like the mock
}

/*! \brief Draw a soft round shadow under a disc of @p radius at @p center. */
void softShadow(QPainter &p, const QPointF &center, double radius, double spread,
                const QColor &color)
{
    QRadialGradient g(center, radius + spread);
    const double inner = radius / (radius + spread);
    g.setColorAt(0.0, color);
    g.setColorAt(inner * 0.85, color);
    g.setColorAt(1.0, withAlpha(color, 0.0));
    p.setPen(Qt::NoPen);
    p.setBrush(g);
    p.drawEllipse(center, radius + spread, radius + spread);
}

/*! \brief The modifier Qt::ControlModifier stands for on this platform, as users name it. */
QString controlKeyName()
{
#ifdef Q_OS_MACOS
    return QStringLiteral("⌘");
#else
    return QStringLiteral("Ctrl");
#endif
}

/*! \brief How to use a core map tool, as its item's detail text and accessible description say. */
QString gestureHint(const QString &objectName)
{
    if (objectName == QLatin1String("actionSelect"))
        return MapToolsOverlay::tr("Click an object, or drag a box around several. Shift adds to "
                                   "the selection, %1 removes from it.")
            .arg(controlKeyName());
    if (objectName == QLatin1String("actionSelectByPolygon"))
        return MapToolsOverlay::tr("Click the corners of a polygon; double-click or Enter selects "
                                   "what it encloses. Shift adds, %1 removes, Esc cancels.")
            .arg(controlKeyName());
    if (objectName == QLatin1String("actionPan"))
        return MapToolsOverlay::tr("Drag the map to move it.");
    if (objectName == QLatin1String("actionZoomIn"))
        return MapToolsOverlay::tr("Click to zoom in on a point, or drag a box to zoom to it.");
    if (objectName == QLatin1String("actionZoomOut"))
        return MapToolsOverlay::tr("Click to zoom out around a point.");
    if (objectName == QLatin1String("actionMeasure"))
        return MapToolsOverlay::tr("Click points to measure along them; double-click to finish. "
                                   "Backspace removes the last point, Esc starts over.");
    return {};
}

QString plainText(const QAction *action)
{
    return action ? action->text().remove(QLatin1Char('&')).remove(QStringLiteral("…")).trimmed()
                  : QString();
}

/*! \brief Per-frame look of one wheel item, set by the overlay. */
struct ItemLook {
    double scale = 1.0;
    double opacity = 1.0;
    double hover = 0.0;
    bool context = false; ///< On the outer (tab) ring.
    bool family = false;
};

/*! \brief Non-QObject handle the overlay reaches through to set an item's look. */
class LookHolder
{
public:
    virtual ~LookHolder() = default;
    ItemLook look;
};

LookHolder *lookOf(QToolButton *button)
{
    return dynamic_cast<LookHolder *>(button);
}

void paintItem(QToolButton *b, const ItemLook &look)
{
    const WheelColors c = wheelColors();
    QPainter p(b);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const bool enabled = b->isEnabled();
    const bool on = b->isCheckable() && b->isChecked();
    const double hover = enabled ? look.hover : 0.0;
    const double r = MapToolsOverlay::kItemDiameter / 2.0 * look.scale * (1.0 + 0.09 * hover);
    const QPointF center = QRectF(b->rect()).center();
    p.setOpacity(look.opacity * (enabled ? 1.0 : 0.45));

    QColor fill = c.raised;
    QColor edge = mix(c.border, c.accent, hover);
    QColor glyph = c.text;
    if (on) {
        fill = c.accent;
        edge = c.accent;
        glyph = c.onAccent;
    } else if (look.context) {
        fill = c.accentSoft;
        edge = withAlpha(c.accent, hover);
        glyph = c.accent;
    }
    p.setPen(edge.alphaF() > 0 ? QPen(edge, 1.0) : QPen(Qt::NoPen));
    p.setBrush(fill);
    p.drawEllipse(center, r - 0.5, r - 0.5);

    const int px = std::max(4, int(std::lround(MapToolsOverlay::kIconSize * look.scale)));
    const QPixmap glyphMap =
        IconFactory::tinted(b->icon(), QSize(px, px), b->devicePixelRatioF(), glyph);
    p.drawPixmap(QPointF(center.x() - px / 2.0, center.y() - px / 2.0), glyphMap);

    if (look.family) {
        // Corner mark: this item lists more tools.
        const double x = center.x() + r * 0.66;
        const double y = center.y() + r * 0.66;
        const double s = 6.0 * look.scale;
        QPainterPath mark;
        mark.moveTo(x, y - s);
        mark.lineTo(x, y);
        mark.lineTo(x - s, y);
        mark.closeSubpath();
        p.setPen(Qt::NoPen);
        p.setBrush(withAlpha(glyph, 0.7));
        p.drawPath(mark);
    }
}

/*! \brief A wheel item: a round button that grows while hovered. */
template <class Base> class WheelButton final : public Base, public LookHolder
{
public:
    template <class... Args>
    explicit WheelButton(Args &&...args) : Base(std::forward<Args>(args)...)
    {
        this->setAutoRaise(true);
        this->setToolButtonStyle(Qt::ToolButtonIconOnly);
        this->setFixedSize(kItemBox, kItemBox);
        this->setIconSize(QSize(MapToolsOverlay::kIconSize, MapToolsOverlay::kIconSize));
        this->setFocusPolicy(Qt::TabFocus);
        this->setMask(QRegion(
            QRect(kItemBox / 2 - kItemHit, kItemBox / 2 - kItemHit, 2 * kItemHit, 2 * kItemHit),
            QRegion::Ellipse));
        mHover = new QVariantAnimation(this);
        mHover->setDuration(150);
        mHover->setEasingCurve(QEasingCurve::OutCubic);
        QObject::connect(mHover, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
            look.hover = v.toDouble();
            this->update();
        });
    }

protected:
    void paintEvent(QPaintEvent *) override { paintItem(this, look); }

    bool hitButton(const QPoint &pos) const override
    {
        const QPointF d = QPointF(pos) - QRectF(this->rect()).center();
        return std::hypot(d.x(), d.y()) <= kItemHit;
    }

    void enterEvent(QEnterEvent *event) override
    {
        hoverTo(1.0);
        Base::enterEvent(event);
    }

    void leaveEvent(QEvent *event) override
    {
        hoverTo(0.0);
        Base::leaveEvent(event);
    }

private:
    void hoverTo(double target)
    {
        mHover->stop();
        if (motionReduced()) {
            look.hover = target;
            this->update();
            return;
        }
        mHover->setStartValue(look.hover);
        mHover->setEndValue(target);
        mHover->start();
    }

    QVariantAnimation *mHover = nullptr;
};

/*! \brief The hub: the current tool on the accent, turning into a close mark while open. */
class WheelHub final : public QToolButton
{
public:
    explicit WheelHub(QWidget *parent) : QToolButton(parent)
    {
        setObjectName(QStringLiteral("mapToolsHub"));
        setAutoRaise(true);
        setToolButtonStyle(Qt::ToolButtonIconOnly);
        setFixedSize(kHubBox, kHubBox);
        setFocusPolicy(Qt::TabFocus);
        setCursor(Qt::PointingHandCursor);
        setMask(
            QRegion(QRect(kHubBox / 2 - kHubHit, kHubBox / 2 - kHubHit, 2 * kHubHit, 2 * kHubHit),
                    QRegion::Ellipse));
    }

    double openness = 0.0; ///< 0 closed .. 1 open.
    QIcon toolIcon;

protected:
    void paintEvent(QPaintEvent *) override
    {
        const WheelColors c = wheelColors();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        const QPointF center = QRectF(rect()).center();
        const double r = MapToolsOverlay::kHubDiameter / 2.0;
        const double k = clamp01(openness);
        p.setPen(k > 0.0 ? QPen(withAlpha(c.border, k), 1.0) : QPen(Qt::NoPen));
        p.setBrush(mix(c.accent, c.raised, k));
        p.drawEllipse(center, r - 0.5, r - 0.5);
        if (isDown()) {
            p.setPen(Qt::NoPen);
            p.setBrush(withAlpha(Qt::black, 0.10));
            p.drawEllipse(center, r - 0.5, r - 0.5);
        }

        const int px = 26;
        const qreal dpr = devicePixelRatioF();
        p.translate(center);
        p.rotate(90.0 * k);
        if (k < 1.0) {
            p.setOpacity(1.0 - k);
            p.drawPixmap(QPointF(-px / 2.0, -px / 2.0),
                         IconFactory::tinted(toolIcon, QSize(px, px), dpr, c.onAccent));
        }
        if (k > 0.0) {
            p.setOpacity(k);
            p.drawPixmap(QPointF(-px / 2.0, -px / 2.0),
                         IconFactory::tinted(IconFactory::icon(QStringLiteral("WheelClose")),
                                             QSize(px, px), dpr, c.text));
        }
    }

    bool hitButton(const QPoint &pos) const override
    {
        const QPointF d = QPointF(pos) - QRectF(rect()).center();
        return std::hypot(d.x(), d.y()) <= kHubHit;
    }
};

bool isKeyboardReason(Qt::FocusReason reason)
{
    return reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason ||
           reason == Qt::ShortcutFocusReason;
}

const char kKeyboardFocusProperty[] = "mapToolsKeyboardFocus";

bool hasKeyboardFocus(const QWidget *w)
{
    return w && w->hasFocus() && w->property(kKeyboardFocusProperty).toBool();
}

} // namespace

MapToolsOverlay::MapToolsOverlay(QWidget *canvas, MapToolsModel *model)
    : QWidget(canvas), mCanvas(canvas), mModel(model)
{
    setObjectName(QStringLiteral("mapToolsOverlay"));
    setAccessibleName(tr("Map tools"));
    setProperty(kExcludeFromCaptureProperty, true);
    setFocusPolicy(Qt::NoFocus);

    mHub = new WheelHub(this);
    mHub->installEventFilter(this);
    connect(mHub, &QToolButton::clicked, this, [this]() {
        if (mOpen)
            closeWheel(false);
        else
            openWheel(hasKeyboardFocus(mHub));
    });

    mPill = new QLabel(this);
    mPill->setObjectName(QStringLiteral("mapToolsPill"));
    mPill->setAttribute(Qt::WA_TransparentForMouseEvents);
    mPill->setTextFormat(Qt::RichText);
    mPill->setWordWrap(false);
    mPill->hide();

    mAnimation = new QVariantAnimation(this);
    mAnimation->setStartValue(0.0);
    mAnimation->setEasingCurve(QEasingCurve::Linear);
    connect(mAnimation, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        mElapsed = v.toDouble();
        applyFrame();
    });
    connect(mAnimation, &QVariantAnimation::finished, this, [this]() {
        mElapsed = mDuration;
        applyFrame();
    });
    // The hub lies flat until pointed at: its shadow fades in on hover, press, drag or keyboard
    // focus, so an idle pointer never repaints anything soft under it.
    mHubLift = new QVariantAnimation(this);
    mHubLift->setDuration(150);
    mHubLift->setEasingCurve(QEasingCurve::OutCubic);
    connect(mHubLift, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        mHubLifted = v.toDouble();
        update(hubShadowRect());
    });

    rebuild();

    connect(mModel, &MapToolsModel::toolsChanged, this, &MapToolsOverlay::rebuild);
    connect(mModel, &MapToolsModel::currentToolChanged, this, &MapToolsOverlay::updateHub);
    connect(mModel, &MapToolsModel::positionChanged, this, &MapToolsOverlay::relayout);
    connect(mModel, &MapToolsModel::visibleChanged, this, [this](bool visible) {
        if (!visible && mOpen) {
            mOpen = false;
            mAnimation->stop();
            mElapsed = mDuration = 0.0;
            applyFrame();
        }
        setVisible(visible);
        if (visible) {
            raise();
            relayout();
        }
    });
    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this,
            &MapToolsOverlay::applyTheme);
    // Fold when focus leaves for something else. The map itself does not count: the hub and the
    // items take only keyboard focus, so a mouse press on one of them gives the map focus, and
    // folding then would move the item out from under the mouse before the release lands. A
    // family's menu is part of the wheel. The map's focus proxy (the 3D view) is the map.
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget *, QWidget *now) {
        if (mOpen && now && now != mCanvas.data() && !(mCanvas && now == mCanvas->focusProxy()) &&
            !isAncestorOf(now) && !qobject_cast<QMenu *>(now))
            closeWheel(false);
    });
    if (mCanvas) {
        mCanvas->installEventFilter(this);
        setGeometry(mCanvas->rect());
    }

    applyTheme();
    setVisible(mModel->isVisible());
    raise();
    relayout();
}

MapToolsOverlay *MapToolsOverlay::forCanvas(const QWidget *canvas)
{
    return canvas ? canvas->findChild<MapToolsOverlay *>(QString(), Qt::FindDirectChildrenOnly)
                  : nullptr;
}

void MapToolsOverlay::rebuild()
{
    const QWidget *focus = QApplication::focusWidget();
    int focusedIndex = -1;
    for (int i = 0; i < mItems.size(); ++i)
        if (mItems.at(i) == focus)
            focusedIndex = i;
    hidePill();
    // Later, not now: a tool's own click can change the tab and so land here.
    for (QToolButton *item : std::as_const(mItems)) {
        item->hide();
        item->deleteLater();
    }
    mItems.clear();

    const auto addEntries = [this](const QList<MapToolEntry> &entries, bool context) {
        for (const MapToolEntry &entry : entries) {
            if (entry.actions.isEmpty())
                continue;
            QToolButton *button = nullptr;
            if (!entry.family.isEmpty()) {
                auto *family =
                    new WheelButton<RibbonSplitButton>(entry.family, entry.actions, this);
                // A press lists the members; the face is the last-used one.
                family->setPopupMode(QToolButton::InstantPopup);
                family->look.family = true;
                const QString name =
                    entry.label.isEmpty() ? plainText(entry.actions.first()) : entry.label;
                family->setAccessibleName(name);
                QStringList members;
                for (const QAction *action : entry.actions)
                    members << plainText(action);
                family->setAccessibleDescription(tr("Lists %1").arg(members.join(tr(", "))));
                family->setProperty("wheelName", name);
                if (QMenu *menu = family->menu())
                    connect(menu, &QMenu::triggered, this,
                            [this, family](QAction *) { pick(family); });
                button = family;
            } else {
                auto *plain = new WheelButton<QToolButton>(this);
                plain->setDefaultAction(entry.actions.first());
                plain->setAccessibleDescription(gestureHint(entry.actions.first()->objectName()));
                connect(plain, &QToolButton::clicked, this, [this, plain]() { pick(plain); });
                button = plain;
            }
            lookOf(button)->look.context = context;
            button->installEventFilter(this);
            button->setVisible(mOpen);
            mItems.append(button);
        }
    };
    addEntries(mModel->coreTools(), false);
    mCoreCount = int(mItems.size());
    addEntries(mModel->contextTools(), true);
    const QString title = mModel->contextTitle();
    mChipText = mItems.size() > mCoreCount && !title.isEmpty() ? tr("%1 tools").arg(title).toUpper()
                                                               : QString();

    // The hub follows whichever tool is checked, wherever it was chosen.
    for (QAction *action : mModel->allActions())
        connect(action, &QAction::changed, this, &MapToolsOverlay::updateHub, Qt::UniqueConnection);

    mHub->raise();
    mPill->raise();
    if (mOpen) {
        // Open while the tab changed: the new ring lands in place at once.
        mAnimation->stop();
        mElapsed = mDuration = 0.0;
    }
    relayout();
    if (focusedIndex >= 0 && !mItems.isEmpty())
        mItems.at(std::min(focusedIndex, int(mItems.size()) - 1))->setFocus(Qt::OtherFocusReason);
}

void MapToolsOverlay::applyTheme()
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    mPill->setStyleSheet(QStringLiteral("QLabel#mapToolsPill { background: %1; color: %2;"
                                        " border-radius: 6px; padding: 5px 9px; font-size: 12px;"
                                        " font-weight: 500; }")
                             .arg(c.text.name(), c.surfaceRaised.name()));
    updateHub();
    for (QToolButton *item : std::as_const(mItems))
        item->update();
    update();
}

QPointF MapToolsOverlay::restCenter() const
{
    if (mDragging)
        return mDragCenter;
    const QPointF f = mModel->position();
    const double minX = kInset + kHubReach;
    const double minY = kInset + kHubReach;
    const double maxX = std::max(minX, width() - kInset - kHubReach);
    const double maxY = std::max(minY, height() - kInset - kHubReach);
    return {minX + f.x() * (maxX - minX), minY + f.y() * (maxY - minY)};
}

void MapToolsOverlay::computeLayout()
{
    const QPointF rest = restCenter();
    // Open toward the middle of the map, in one of eight tidy directions: away from the edges the
    // hub is near (within a fifth of the room), so on the right edge the rings open straight left
    // as in the mock, in a corner diagonally; in the middle, toward the left.
    const QPointF f = mModel->position();
    const int hx = f.x() <= 0.2 ? 1 : (f.x() >= 0.8 ? -1 : 0);
    const int hy = f.y() <= 0.2 ? -1 : (f.y() >= 0.8 ? 1 : 0); // y up
    mPhi =
        hx == 0 && hy == 0 ? 180.0 : std::atan2(double(hy), double(hx)) * 180.0 / std::numbers::pi;

    const int core = mCoreCount;
    const int outer = int(mItems.size()) - core;
    const double span = kOuterStepDeg * std::max(0, outer - 1);
    const QFontMetricsF chipMetrics(mPill->font());
    const QSizeF chipSize(chipMetrics.horizontalAdvance(mChipText) * 1.1 + 18.0, 20.0);

    QList<QPointF> rel;
    QPointF chipRel;
    const double room = std::min(width(), height()) - 2.0 * kInset;
    for (mScale = 1.0;; mScale -= 0.05) {
        rel.clear();
        for (int i = 0; i < core; ++i) {
            const double deg =
                core == 1 ? mPhi : mPhi - kCoreSpanDeg / 2.0 + kCoreSpanDeg * i / (core - 1);
            rel.append(polar(kInnerRadius * mScale, deg));
        }
        for (int j = 0; j < outer; ++j) {
            const double deg = outer == 1 ? mPhi : mPhi - span / 2.0 + span * j / (outer - 1);
            rel.append(polar(kOuterRadius * mScale, deg));
        }
        chipRel =
            polar(kOuterRadius * mScale, (outer == 1 ? mPhi : mPhi - span / 2.0) - kChipGapDeg);
        const double reach = (outer > 0 ? kOuterRadius : kInnerRadius) * mScale + kItemHit + 4.0;
        if (2.0 * reach <= room || mScale <= kMinScale + 1e-9)
            break;
    }

    // Slide the wheel inward until every item and the chip are on the map.
    QRectF box(-kHubReach, -kHubReach, 2 * kHubReach, 2 * kHubReach);
    for (const QPointF &r : std::as_const(rel))
        box |=
            QRectF(r.x() - kItemHit - 4, r.y() - kItemHit - 4, 2 * kItemHit + 8, 2 * kItemHit + 8);
    if (!mChipText.isEmpty())
        box |= QRectF(chipRel - QPointF(chipSize.width() / 2, chipSize.height() / 2), chipSize);
    box.translate(rest);
    const QRectF area = QRectF(rect()).adjusted(kInset, kInset, -kInset, -kInset);
    QPointF shift;
    if (box.left() < area.left())
        shift.rx() = area.left() - box.left();
    else if (box.right() > area.right())
        shift.rx() = std::max(area.left() - box.left(), area.right() - box.right());
    if (box.top() < area.top())
        shift.ry() = area.top() - box.top();
    else if (box.bottom() > area.bottom())
        shift.ry() = std::max(area.top() - box.top(), area.bottom() - box.bottom());
    mOpenCenter = rest + shift;
    mChipCenter = mOpenCenter + chipRel;

    mSlots.resize(mItems.size());
    for (int i = 0; i < mItems.size(); ++i)
        mSlots[i].target = mOpenCenter + rel.at(i);
}

void MapToolsOverlay::relayout()
{
    if (mCanvas && geometry() != mCanvas->rect())
        setGeometry(mCanvas->rect());
    computeLayout();
    applyFrame();
}

double MapToolsOverlay::openProgress() const
{
    if (mDuration <= 0.0)
        return mOpen ? 1.0 : 0.0;
    if (mOpen)
        return ease(QEasingCurve::OutCubic, mElapsed / 300.0);
    return 1.0 - ease(QEasingCurve::OutCubic, mElapsed / kFoldMs);
}

bool MapToolsOverlay::isAnimating() const
{
    return mAnimation->state() == QAbstractAnimation::Running;
}

void MapToolsOverlay::applyFrame()
{
    const QPointF rest = restCenter();
    const double k = openProgress();
    const QPointF hubCenter = rest + (mOpenCenter - rest) * k;
    auto *hub = static_cast<WheelHub *>(mHub);
    hub->openness = k;
    mHub->move((hubCenter - QPointF(kHubBox / 2.0, kHubBox / 2.0)).toPoint());
    mHub->update();

    const bool shown = mOpen || isAnimating();
    const double t = mDuration <= 0.0 ? (mOpen ? 1e9 : 0.0) : mElapsed;
    for (int i = 0; i < mItems.size() && i < mSlots.size(); ++i) {
        Slot &slot = mSlots[i];
        double e = 0.0;
        if (mDuration <= 0.0) {
            e = mOpen ? 1.0 : 0.0;
            slot.scale = 1.0;
            slot.opacity = mOpen ? 1.0 : 0.0;
        } else if (mOpen) {
            const double local = t - kStaggerMs * i;
            e = ease(QEasingCurve::OutBack, local / kFlyMs, 1.56);
            slot.scale = 0.25 + 0.75 * ease(QEasingCurve::OutBack, local / 300.0, 1.56);
            slot.opacity = clamp01(local / 200.0);
        } else {
            const double p = clamp01(t / kFoldMs);
            e = 1.0 - ease(QEasingCurve::InBack, p, 1.2);
            slot.scale = 0.25 + 0.75 * (1.0 - p);
            slot.opacity = 1.0 - p;
        }
        slot.now = hubCenter + (slot.target - hubCenter) * e;
        QToolButton *item = mItems.at(i);
        if (LookHolder *holder = lookOf(item)) {
            holder->look.scale = std::max(0.05, slot.scale);
            holder->look.opacity = clamp01(slot.opacity);
        }
        item->move((slot.now - QPointF(kItemBox / 2.0, kItemBox / 2.0)).toPoint());
        item->setVisible(shown);
        item->update();
    }
    if (!shown && mPillAnchor != mHub)
        hidePill();
    updateMask();
    update();
}

void MapToolsOverlay::syncHubLift()
{
    setHubLifted(mDragging || mHub->isDown() || mHubHovered || hasKeyboardFocus(mHub));
}

void MapToolsOverlay::setHubLifted(bool lifted)
{
    if (lifted == mHubLiftWanted)
        return;
    mHubLiftWanted = lifted;
    mHubLift->stop();
    const double target = lifted ? 1.0 : 0.0;
    if (motionReduced()) {
        mHubLifted = target;
        update(hubShadowRect());
        return;
    }
    mHubLift->setStartValue(mHubLifted);
    mHubLift->setEndValue(target);
    mHubLift->start();
}

QRect MapToolsOverlay::hubShadowRect() const
{
    // The shadow reaches 10 px past the disc and sits 8 px lower than it.
    return mHub->geometry().adjusted(-10, -2, 10, 18);
}

void MapToolsOverlay::updateMask()
{
    if (mOpen || isAnimating()) {
        clearMask(); // a press anywhere else on the map folds the wheel
        return;
    }
    const QPoint c = mHub->geometry().center();
    const int r = int(kHubReach) + 4; // the hub's shadow reaches a little further
    QRegion region(QRect(c.x() - r, c.y() - r, 2 * r, 2 * r), QRegion::Ellipse);
    if (mPill->isVisible())
        region |= mPill->geometry();
    setMask(region);
}

QAction *MapToolsOverlay::currentTool() const
{
    // The map's own tool, as the main window mirrors it; the first checked action is only the
    // fallback, since a latch (Edit Network) is checked beside a tool.
    if (QAction *tool = mModel->currentTool())
        return tool;
    const QList<QAction *> all = mModel->allActions();
    for (QAction *action : all)
        if (action->isCheckable() && action->isChecked())
            return action;
    return all.isEmpty() ? nullptr : all.first();
}

void MapToolsOverlay::updateHub()
{
    auto *hub = static_cast<WheelHub *>(mHub);
    QAction *tool = currentTool();
    hub->toolIcon = tool ? tool->icon() : QIcon();
    const QString name = plainText(tool);
    if (mOpen) {
        mHub->setAccessibleName(tr("Close map tools"));
        mHub->setToolTip(QString());
    } else {
        mHub->setAccessibleName(name.isEmpty() ? tr("Map tools") : tr("Map tools: %1").arg(name));
    }
    mHub->setAccessibleDescription(
        tr("Opens the tool wheel. Drag to move it; its context menu places it without dragging."));
    if (mPillAnchor == mHub)
        showPill(mHub, false);
    mHub->update();
}

void MapToolsOverlay::openWheel(bool focusItem)
{
    if (!mModel->isVisible())
        mModel->setVisible(true);
    activateOwnWindow();
    hidePill();
    if (!mOpen) {
        mOpen = true;
        computeLayout();
        mDuration =
            motionReduced() ? 0.0 : kFlyMs + kStaggerMs * std::max(0, int(mItems.size()) - 1);
        mElapsed = 0.0;
        mAnimation->stop();
        if (mDuration > 0.0) {
            mAnimation->setDuration(int(std::ceil(mDuration)));
            mAnimation->setEndValue(mDuration);
            mAnimation->start();
        }
        applyFrame();
        updateHub();
        raise();
    }
    if (focusItem) {
        // The current tool's item, else the first one that can be used.
        QToolButton *target = nullptr;
        QAction *tool = currentTool();
        for (QToolButton *item : std::as_const(mItems)) {
            if (!item->isEnabled())
                continue;
            if (item->defaultAction() == tool) {
                target = item;
                break;
            }
            if (!target)
                target = item;
        }
        if (target)
            target->setFocus(Qt::TabFocusReason);
    } else if (!mHub->hasFocus()) {
        mHub->setFocus(Qt::MouseFocusReason); // Esc folds the wheel from here
    }
}

void MapToolsOverlay::closeWheel(bool focusHub)
{
    if (mOpen) {
        mOpen = false;
        hidePill();
        mDuration = motionReduced() ? 0.0 : kFoldMs;
        mElapsed = 0.0;
        mAnimation->stop();
        if (mDuration > 0.0) {
            mAnimation->setDuration(int(mDuration));
            mAnimation->setEndValue(mDuration);
            mAnimation->start();
        }
        applyFrame();
        updateHub();
    }
    if (focusHub)
        mHub->setFocus(Qt::TabFocusReason);
}

void MapToolsOverlay::pick(QToolButton *item)
{
    const bool keyboard = hasKeyboardFocus(item);
    closeWheel(keyboard);
    if (!keyboard && mCanvas)
        mCanvas->setFocus(Qt::OtherFocusReason); // the picked tool works on the map
}

void MapToolsOverlay::showPill(QWidget *anchor, bool detailed)
{
    QString html;
    if (anchor == mHub) {
        if (mOpen)
            return hidePill();
        html = tr("%1 · Map tools").arg(plainText(currentTool()).toHtmlEscaped());
    } else if (auto *item = qobject_cast<QToolButton *>(anchor)) {
        const QString wheelName = item->property("wheelName").toString();
        QAction *action = item->defaultAction();
        if (detailed && wheelName.isEmpty() && action) {
            QStringList lines = toolTipFor(action).split(QLatin1Char('\n'));
            const QString title = lines.takeFirst().toHtmlEscaped();
            for (QString &line : lines)
                line = line.toHtmlEscaped();
            html = QStringLiteral("<b>%1</b>").arg(title);
            if (!lines.isEmpty())
                html += QStringLiteral("<br>") + lines.join(QStringLiteral("<br>"));
            mPill->setWordWrap(true);
            mPill->setFixedWidth(280);
        } else if (!wheelName.isEmpty()) {
            html = QStringLiteral("%1 — %2").arg(wheelName.toHtmlEscaped(),
                                                 plainText(action).toHtmlEscaped());
        } else {
            html = plainText(action).toHtmlEscaped();
        }
    }
    if (html.isEmpty())
        return hidePill();
    if (!detailed || anchor == mHub) {
        mPill->setWordWrap(false);
        mPill->setMinimumWidth(0);
        mPill->setMaximumWidth(QWIDGETSIZE_MAX);
    }
    mPill->setText(html);
    mPill->adjustSize();
    mPillAnchor = anchor;

    // Beside the anchor, on its outward side, kept on the map.
    const QRect a = anchor->geometry();
    const QPointF hubCenter = mHub->geometry().center();
    const bool left =
        anchor == mHub ? hubCenter.x() > width() / 2.0 : a.center().x() <= hubCenter.x() + 1;
    const int gap = anchor == mHub ? 6 : 2;
    int x = left ? a.left() - gap - mPill->width() : a.right() + gap;
    int y = a.center().y() - mPill->height() / 2;
    x = std::clamp(x, kInset, std::max(kInset, width() - kInset - mPill->width()));
    y = std::clamp(y, kInset, std::max(kInset, height() - kInset - mPill->height()));
    mPill->move(x, y);
    mPill->show();
    mPill->raise();
    updateMask();
}

void MapToolsOverlay::hidePill()
{
    mPillAnchor = nullptr;
    if (!mPill->isVisible())
        return;
    mPill->hide();
    updateMask();
}

void MapToolsOverlay::dragTo(const QPoint &globalPos)
{
    if (!mCanvas)
        return;
    const QPointF wanted = QPointF(mapFromGlobal(globalPos)) - mGrabOffset;
    const double minX = kInset + kHubReach, minY = kInset + kHubReach;
    mDragCenter = QPointF(std::clamp(wanted.x(), minX, std::max(minX, width() - minX)),
                          std::clamp(wanted.y(), minY, std::max(minY, height() - minY)));
    mOpenCenter = mDragCenter;
    applyFrame();
}

void MapToolsOverlay::finishDrag()
{
    const QPointF c = mDragCenter;
    mDragging = false;
    syncHubLift();
    const double minX = kInset + kHubReach, minY = kInset + kHubReach;
    const double spanX = width() - 2 * minX, spanY = height() - 2 * minY;
    mModel->setPosition(QPointF(spanX > 0 ? (c.x() - minX) / spanX : 0.5,
                                spanY > 0 ? (c.y() - minY) / spanY : 0.5));
    relayout(); // also when the position did not change
}

void MapToolsOverlay::activateOwnWindow()
{
    // Tool actions act on the active project window; a press on another window's wheel must make
    // that window active first.
    for (QWidget *w = parentWidget(); w; w = w->parentWidget()) {
        if (auto *sub = qobject_cast<QMdiSubWindow *>(w)) {
            if (QMdiArea *area = sub->mdiArea(); area && area->activeSubWindow() != sub)
                area->setActiveSubWindow(sub);
            return;
        }
    }
}

void MapToolsOverlay::focusTools()
{
    mModel->setVisible(true);
    activateOwnWindow();
    mHub->setFocus(Qt::ShortcutFocusReason);
}

bool MapToolsOverlay::handleKey(QToolButton *button, const QKeyEvent *event)
{
    if (event->modifiers() & ~Qt::KeypadModifier)
        return false;
    const int key = event->key();
    if (button == mHub) {
        switch (key) {
        case Qt::Key_Escape:
            if (mOpen)
                closeWheel(true);
            else if (mCanvas)
                mCanvas->setFocus(Qt::ShortcutFocusReason);
            return true;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            if (mOpen)
                closeWheel(true);
            else
                openWheel(true);
            return true;
        case Qt::Key_Down:
        case Qt::Key_Right:
        case Qt::Key_Up:
        case Qt::Key_Left:
            if (!mOpen)
                return false;
            openWheel(true);
            return true;
        default:
            return false;
        }
    }
    const int at = int(mItems.indexOf(button));
    if (at < 0)
        return false;
    const auto focusAt = [this](int from, int step) {
        const int n = int(mItems.size());
        for (int k = 1; k <= n; ++k) {
            QToolButton *candidate = mItems.at(((from + step * k) % n + n) % n);
            if (candidate->isEnabled()) {
                candidate->setFocus(Qt::TabFocusReason);
                return;
            }
        }
    };
    switch (key) {
    case Qt::Key_Escape:
        closeWheel(true);
        return true;
    case Qt::Key_Down:
    case Qt::Key_Right:
        focusAt(at, 1);
        return true;
    case Qt::Key_Up:
    case Qt::Key_Left:
        focusAt(at, -1);
        return true;
    case Qt::Key_Home:
        focusAt(-1, 1);
        return true;
    case Qt::Key_End:
        focusAt(int(mItems.size()), -1);
        return true;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (button->popupMode() == QToolButton::InstantPopup && button->menu())
            button->showMenu();
        else
            button->click();
        return true;
    default:
        return false;
    }
}

bool MapToolsOverlay::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == mCanvas) {
        if (event->type() == QEvent::Resize)
            relayout();
        return false;
    }
    auto *button = qobject_cast<QToolButton *>(watched);
    if (!button)
        return false;
    switch (event->type()) {
    case QEvent::FocusIn:
        button->setProperty(kKeyboardFocusProperty,
                            isKeyboardReason(static_cast<QFocusEvent *>(event)->reason()));
        if (button != mHub && hasKeyboardFocus(button))
            showPill(button, false);
        if (button == mHub)
            syncHubLift();
        update();
        return false;
    case QEvent::FocusOut:
        button->setProperty(kKeyboardFocusProperty, false);
        if (mPillAnchor == button && !button->underMouse())
            hidePill();
        if (button == mHub)
            syncHubLift();
        update();
        return false;
    case QEvent::Enter:
        if (!mDragging)
            showPill(button, false);
        if (button == mHub) {
            mHubHovered = true;
            syncHubLift();
        }
        return false;
    case QEvent::Leave:
        if (mPillAnchor == button)
            hidePill();
        if (button == mHub) {
            mHubHovered = false;
            syncHubLift();
        }
        return false;
    case QEvent::ToolTip:
        // Lingering expands the name into the full description, in the same pill.
        showPill(button, button != mHub);
        return true;
    case QEvent::KeyPress:
        return handleKey(button, static_cast<QKeyEvent *>(event));
    case QEvent::ContextMenu:
        if (button == mHub) {
            QMenu menu(this);
            populateMenu(&menu, mModel, true);
            menu.exec(static_cast<QContextMenuEvent *>(event)->globalPos());
            return true;
        }
        return false;
    default:
        break;
    }
    if (button != mHub)
        return false;

    // The hub: a click toggles the wheel, a drag moves it.
    switch (event->type()) {
    case QEvent::MouseButtonPress: {
        auto *me = static_cast<QMouseEvent *>(event);
        if (me->button() == Qt::LeftButton) {
            activateOwnWindow();
            mPressGlobal = me->globalPosition().toPoint();
        }
        return false;
    }
    case QEvent::MouseMove: {
        auto *me = static_cast<QMouseEvent *>(event);
        if (!(me->buttons() & Qt::LeftButton) || mOpen)
            return false;
        const QPoint global = me->globalPosition().toPoint();
        if (!mDragging &&
            (global - mPressGlobal).manhattanLength() >= QApplication::startDragDistance()) {
            mDragCenter = restCenter(); // before mDragging: restCenter() follows the drag then
            mDragging = true;
            mGrabOffset = QPointF(mapFromGlobal(mPressGlobal)) - mDragCenter;
            mHub->setDown(false);
            mHub->setCursor(Qt::ClosedHandCursor);
            hidePill();
            syncHubLift();
        }
        if (mDragging) {
            dragTo(global);
            return true;
        }
        return false;
    }
    case QEvent::MouseButtonRelease:
        if (mDragging && static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton) {
            mHub->setCursor(Qt::PointingHandCursor);
            finishDrag();
            return true; // a drag is not a click
        }
        return false;
    default:
        return false;
    }
}

void MapToolsOverlay::mousePressEvent(QMouseEvent *event)
{
    // Open: a press off the tools folds the wheel. Closed: the mask only covers the hub's ring.
    if (mOpen) {
        closeWheel(false);
        event->accept();
        return;
    }
    event->ignore();
}

void MapToolsOverlay::paintEvent(QPaintEvent *)
{
    const WheelColors c = wheelColors();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QPointF hub = QRectF(mHub->geometry()).center();
    const bool shown = mOpen || isAnimating();

    if (shown) {
        // The plate springs out from the hub; the rings are dashed orbits on it.
        double scale = 1.0;
        double alpha = 1.0;
        if (mDuration > 0.0 && mOpen) {
            scale = 0.12 + 0.88 * ease(QEasingCurve::OutBack, mElapsed / kPlateMs, 1.3);
            alpha = clamp01(mElapsed / 220.0);
        } else if (mDuration > 0.0) {
            const double f = clamp01(mElapsed / kFoldMs);
            scale = 1.0 - 0.88 * f;
            alpha = 1.0 - f;
        } else if (!mOpen) {
            alpha = 0.0;
        }
        const bool outer = mItems.size() > mCoreCount;
        const double plateR =
            ((outer ? kOuterRadius : kInnerRadius) * mScale + kPlateMargin) * scale;
        p.save();
        p.setOpacity(alpha);
        softShadow(p, hub + QPointF(0, 12), plateR, 24.0,
                   withAlpha(c.shadow, c.shadow.alphaF() * 0.9));
        p.setPen(QPen(c.plateLine, 1.0));
        p.setBrush(c.plate);
        p.drawEllipse(hub, plateR, plateR);
        QPen orbit(c.plateLine, 1.0, Qt::DashLine);
        p.setPen(orbit);
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(hub, kInnerRadius * mScale * scale, kInnerRadius * mScale * scale);
        if (outer)
            p.drawEllipse(hub, kOuterRadius * mScale * scale, kOuterRadius * mScale * scale);
        p.restore();

        // The "<Tab> tools" chip.
        if (!mChipText.isEmpty()) {
            const double chipAlpha = mDuration <= 0.0 ? (mOpen ? 1.0 : 0.0)
                                     : mOpen          ? clamp01((mElapsed - 150.0) / 300.0)
                                                      : 1.0 - clamp01(mElapsed / kFoldMs);
            if (chipAlpha > 0.0) {
                QFont f = mPill->font();
                f.setPixelSize(10);
                f.setWeight(QFont::DemiBold);
                f.setLetterSpacing(QFont::PercentageSpacing, 110);
                const QFontMetricsF fm(f);
                const QSizeF size(fm.horizontalAdvance(mChipText) + 16.0, fm.height() + 6.0);
                const QRectF chip(mChipCenter - QPointF(size.width() / 2, size.height() / 2), size);
                p.save();
                p.setOpacity(chipAlpha);
                p.setPen(QPen(c.plateLine, 1.0));
                p.setBrush(c.raised);
                p.drawRoundedRect(chip, chip.height() / 2, chip.height() / 2);
                p.setFont(f);
                p.setPen(c.accent);
                p.drawText(chip, Qt::AlignCenter, mChipText);
                p.restore();
            }
        }

        // Under each item: its shadow, the current tool's halo, the keyboard focus ring.
        for (int i = 0; i < mItems.size() && i < mSlots.size(); ++i) {
            const Slot &slot = mSlots.at(i);
            if (slot.opacity <= 0.0)
                continue;
            QToolButton *item = mItems.at(i);
            const QPointF at = QRectF(item->geometry()).center();
            const double r = kItemDiameter / 2.0 * std::max(0.05, slot.scale);
            p.save();
            p.setOpacity(clamp01(slot.opacity));
            softShadow(p, at + QPointF(0, 3), r, 6.0, withAlpha(c.shadow, c.shadow.alphaF() * 0.8));
            const bool on = item->isCheckable() && item->isChecked();
            if (on) {
                p.setPen(Qt::NoPen);
                p.setBrush(c.accentSoft);
                p.drawEllipse(at, r + 6.0, r + 6.0);
            }
            if (hasKeyboardFocus(item)) {
                p.setPen(QPen(c.focus, 2.5));
                p.setBrush(Qt::NoBrush);
                const double ring = r + (on ? 9.0 : 5.0);
                p.drawEllipse(at, ring, ring);
            }
            p.restore();
        }
    }

    // The hub's shadow only while it is lifted (pointed at, pressed, dragged or keyboard-focused),
    // then its dashed orbit and its focus ring.
    if (mHubLifted > 0.0)
        softShadow(p, hub + QPointF(0, 8), kHubDiameter / 2.0, 10.0,
                   withAlpha(c.shadow, c.shadow.alphaF() * mHubLifted));
    p.setPen(QPen(c.plateLine, 1.5, Qt::DashLine));
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(hub, kHubRing, kHubRing);
    if (hasKeyboardFocus(mHub)) {
        p.setPen(QPen(c.focus, 3.0));
        p.drawEllipse(hub, kHubRing + 3.0, kHubRing + 3.0);
    }
}

void MapToolsOverlay::populateMenu(QMenu *menu, MapToolsModel *model, bool withVisibility)
{
    struct Preset {
        const char *label;
        double x;
        double y;
    };
    static constexpr Preset kPresets[] = {
        {QT_TRANSLATE_NOOP("openswmmvis::ui::MapToolsOverlay", "Top Left"), 0.0, 0.0},
        {QT_TRANSLATE_NOOP("openswmmvis::ui::MapToolsOverlay", "Top Center"), 0.5, 0.0},
        {QT_TRANSLATE_NOOP("openswmmvis::ui::MapToolsOverlay", "Top Right"), 1.0, 0.0},
        {QT_TRANSLATE_NOOP("openswmmvis::ui::MapToolsOverlay", "Middle Left"), 0.0, 0.5},
        {QT_TRANSLATE_NOOP("openswmmvis::ui::MapToolsOverlay", "Middle Right"), 1.0, 0.5},
        {QT_TRANSLATE_NOOP("openswmmvis::ui::MapToolsOverlay", "Bottom Left"), 0.0, 1.0},
        {QT_TRANSLATE_NOOP("openswmmvis::ui::MapToolsOverlay", "Bottom Center"), 0.5, 1.0},
        {QT_TRANSLATE_NOOP("openswmmvis::ui::MapToolsOverlay", "Bottom Right"), 1.0, 1.0},
    };
    const QPointF current = model->position();
    for (const Preset &preset : kPresets) {
        QAction *action = menu->addAction(tr(preset.label));
        action->setCheckable(true);
        action->setChecked(std::abs(current.x() - preset.x) < 1e-9 &&
                           std::abs(current.y() - preset.y) < 1e-9);
        connect(action, &QAction::triggered, model,
                [model, preset]() { model->setPosition(QPointF(preset.x, preset.y)); });
    }
    if (!withVisibility)
        return;
    menu->addSeparator();
    QAction *hide = menu->addAction(tr("Hide Map Tools"));
    connect(hide, &QAction::triggered, model, [model]() { model->setVisible(false); });
}

QString MapToolsOverlay::toolTipFor(const QAction *action)
{
    if (!action)
        return {};
    // The action's tooltip is its name, plus why it is disabled (ActionRegistry) on later lines.
    QStringList lines = action->toolTip().split(QLatin1Char('\n'));
    QString title = lines.takeFirst();
    const QKeySequence key = action->shortcut();
    if (!key.isEmpty())
        title += QStringLiteral("  (%1)").arg(key.toString(QKeySequence::NativeText));
    QStringList out{title};
    const QString hint = gestureHint(action->objectName());
    if (!hint.isEmpty())
        out << hint;
    out << lines;
    return out.join(QLatin1Char('\n'));
}

} // namespace openswmmvis::ui
