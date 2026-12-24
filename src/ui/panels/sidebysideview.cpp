/**
 * @file      sidebysideview.cpp
 * @brief     The working copy beside a revision, on two maps (G15), or swiped (screen 15b).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/panels/sidebysideview.h"

#include "history/changesetmodel.h"
#include "history/scenarioservice.h"
#include "layers/annotationlayer.h"
#include "layers/modellabelslayer.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "map/mapoverlay.h"
#include "map/scalebarsettings.h"
#include "map/scenariochangesoverlay.h"
#include "map/spatialreferencesystem.h"
#include "map/tools/maptoolpan.h"
#include "selection/selectionmanager.h"
#include "ui/panels/changestyle.h"
#include "ui/theme/themehelpers.h"
#include "ui/theme/thememanager.h"

#include <QAbstractSlider>
#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QtMath>

#include <optional>

namespace openswmmvis::ui
{

using history::Change;
using history::ChangeKind;
using history::ChangeSetModel;

/// The other map's cursor, drawn as a ring with a cross.
class SideBySideView::CursorMirror final : public MapOverlay
{
public:
    std::optional<QPointF> at; ///< In scene coordinates; none while the cursor is elsewhere.

    void paintOverlay(QPainter &p, const SceneToPixel &toPixel) const override
    {
        if (!at)
            return;
        const QPointF c = toPixel(*at);
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(ThemeManager::instance()->colors().accent, 1.5));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(c, 9.0, 9.0);
        for (const QPointF d : {QPointF(1, 0), QPointF(-1, 0), QPointF(0, 1), QPointF(0, -1)})
            p.drawLine(c + d * 4.0, c + d * 14.0);
        p.restore();
    }
};

namespace
{

/// How close the swipe divider comes to either edge of the map, in pixels (C4-7).
constexpr int kSwipeEdge = 40;

} // namespace

/// Swipe's divider (screen 15b, C4-7): a line down the map with a round handle at 80 % of its
/// height. It is a slider, so the keyboard and screen readers use it as one: its value is the
/// divider's position in percent; Left and Right move it 5 %, Home and End go to the limits.
class SideBySideView::SwipeDivider final : public QAbstractSlider
{
public:
    static constexpr int kHandle = 28;         ///< The handle's diameter.
    static constexpr int kWidth = kHandle + 8; ///< The handle with its focus ring.

    SwipeDivider(SideBySideView *view, QWidget *map) : QAbstractSlider(map), mView(view)
    {
        setObjectName(QStringLiteral("swipeDivider"));
        setAccessibleName(SideBySideView::tr("Swipe position"));
        setToolTip(SideBySideView::tr("Drag to show more of either side"));
        setOrientation(Qt::Horizontal);
        setRange(0, 100);
        setSingleStep(5);
        setPageStep(10);
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::SplitHCursor);
        hide();
    }

    int handleY() const { return qRound(0.8 * height()); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const ThemeColors &c = ThemeManager::instance()->colors();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const double x = width() / 2.0, r = kHandle / 2.0;
        p.fillRect(QRectF(x - 1.0, 0.0, 2.0, height()), c.accent);
        const QPointF centre(x, handleY());
        if (hasFocus()) {
            p.setPen(QPen(c.accent, 2.0));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(centre, r + 3.0, r + 3.0);
        }
        p.setPen(Qt::NoPen);
        p.setBrush(c.accent);
        p.drawEllipse(centre, r, r);
        QFont glyph = font();
        glyph.setBold(true);
        p.setFont(glyph);
        p.setPen(c.accentText);
        p.drawText(QRectF(centre - QPointF(r, r), QSizeF(kHandle, kHandle)), Qt::AlignCenter,
                   QString(QChar(0x21D4)));
    }

    void resizeEvent(QResizeEvent *event) override
    {
        QAbstractSlider::resizeEvent(event);
        // Only the line and the handle take the mouse: the map beside them pans as before.
        QRegion area(width() / 2 - 4, 0, 8, height());
        area += QRegion(0, handleY() - kWidth / 2, kWidth, kWidth);
        setMask(area);
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() != Qt::LeftButton) {
            event->ignore();
            return;
        }
        // Where on the line it was taken, so the divider does not jump to the pointer.
        mGrab = event->position().x() - width() / 2.0;
        mDragging = true;
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (mDragging && parentWidget()->width() > 0)
            mView->setSwipePosition((mapToParent(event->position()).x() - mGrab) /
                                    parentWidget()->width());
    }

    void mouseReleaseEvent(QMouseEvent *) override { mDragging = false; }

    /// The wheel zooms the map under the divider, as it does beside it.
    void wheelEvent(QWheelEvent *event) override { event->ignore(); }

private:
    SideBySideView *mView;
    double mGrab = 0.0;
    bool mDragging = false;
};

namespace
{

QString kindOf(SWMMObjectRef::ObjectType type)
{
    switch (type) {
    case SWMMObjectRef::Node:
        return QStringLiteral("node");
    case SWMMObjectRef::Link:
        return QStringLiteral("link");
    case SWMMObjectRef::Subcatchment:
        return QStringLiteral("subcatchment");
    default:
        return {};
    }
}

SWMMObjectRef::ObjectType typeOf(const QString &kind)
{
    if (kind == QLatin1String("node"))
        return SWMMObjectRef::Node;
    if (kind == QLatin1String("link"))
        return SWMMObjectRef::Link;
    if (kind == QLatin1String("subcatchment"))
        return SWMMObjectRef::Subcatchment;
    return SWMMObjectRef::Unknown;
}

/// The change that names an object's state: added, removed or moved win over modified.
ChangeKind objectKind(const QVector<Change> &changes)
{
    ChangeKind kind = ChangeKind::Modified;
    for (const Change &c : changes)
        if (history::changeKindOf(c) != ChangeKind::Modified)
            kind = history::changeKindOf(c);
    return kind;
}

QLabel *badge(const QString &text, const char *name, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setObjectName(QLatin1String(name));
    label->setFont(scaledFont(label->font(), 11.0 / 13.0, QFont::DemiBold));
    return label;
}

} // namespace

SideBySideView::SideBySideView(MapCanvas *left, SelectionManager *selection,
                               history::ScenarioService *service, QObject *parent)
    : QObject(parent), mLeft(left), mSelection(selection), mService(service),
      mLeftMirror(std::make_unique<CursorMirror>()), mRightMirror(std::make_unique<CursorMirror>())
{
    // Left: a header over the window's own map.
    mLeftHeader = new QWidget(left);
    mLeftHeader->setObjectName(QStringLiteral("sideBySideLeftHeader"));
    mLeftHeader->setAttribute(Qt::WA_StyledBackground);
    auto *leftRow = new QHBoxLayout(mLeftHeader);
    leftRow->setContentsMargins(12, 5, 12, 5);
    leftRow->setSpacing(8);
    mLeftTitle = new QLabel(mLeftHeader);
    mLeftTitle->setObjectName(QStringLiteral("sideBySideLeftTitle"));
    mLeftDetail = new QLabel(mLeftHeader);
    mLeftDetail->setObjectName(QStringLiteral("sideBySideLeftDetail"));
    mLeftDetail->setFont(scaledFont(mLeftDetail->font(), 12.0 / 13.0));
    mLeftBadge = badge(tr("Editable"), "sideBySideLeftBadge", mLeftHeader);
    leftRow->addWidget(mLeftTitle);
    leftRow->addWidget(mLeftDetail, 1);
    leftRow->addWidget(mLeftBadge);

    // Right: the revision's own map, read-only, with its header over it.
    mPane = new QWidget(left);
    mPane->setObjectName(QStringLiteral("sideBySideRight"));
    mRight = new MapCanvas(mPane);
    mRight->setObjectName(QStringLiteral("sideBySideRightMap"));
    mRight->setAccessibleName(tr("Revision map, read-only"));
    mRight->setActiveTool(new OpenSWMMVisMapToolPan(mRight, mRight));
    mRight->installEventFilter(this);
    mRightHeader = new QWidget(mPane);
    mRightHeader->setObjectName(QStringLiteral("sideBySideRightHeader"));
    mRightHeader->setAttribute(Qt::WA_StyledBackground);
    auto *rightRow = new QHBoxLayout(mRightHeader);
    rightRow->setContentsMargins(12, 5, 12, 5);
    rightRow->setSpacing(8);
    mRightTitle = new QLabel(mRightHeader);
    mRightTitle->setObjectName(QStringLiteral("sideBySideRightTitle"));
    mRightDetail = new QLabel(mRightHeader);
    mRightDetail->setObjectName(QStringLiteral("sideBySideRightDetail"));
    mRightDetail->setFont(scaledFont(mRightDetail->font(), 12.0 / 13.0));
    mRightBadge = badge(tr("Read-only"), "sideBySideRightBadge", mRightHeader);
    rightRow->addWidget(mRightTitle);
    rightRow->addWidget(mRightDetail, 1);
    rightRow->addWidget(mRightBadge);

    // The strip: the selected object on both sides.
    mStrip = new QFrame(left);
    mStrip->setObjectName(QStringLiteral("sideBySideStrip"));
    auto *strip = new QHBoxLayout(mStrip);
    strip->setContentsMargins(12, 6, 12, 6);
    strip->setSpacing(12);
    mStripKind = badge(QString(), "sideBySideStripKind", mStrip);
    mStripObject = new QLabel(mStrip);
    mStripObject->setObjectName(QStringLiteral("sideBySideStripObject"));
    mStripValues = new QLabel(mStrip);
    mStripValues->setObjectName(QStringLiteral("sideBySideStripValues"));
    mStripHint = new QLabel(mStrip);
    mStripHint->setObjectName(QStringLiteral("sideBySideStripHint"));
    theme::applyHintRole(mStripHint);
    strip->addWidget(mStripKind);
    strip->addWidget(mStripObject);
    strip->addWidget(mStripValues, 1);
    strip->addWidget(mStripHint);

    // Swipe: a badge in each top corner and the divider, over both maps.
    mLeftCorner = new QLabel(left);
    mLeftCorner->setObjectName(QStringLiteral("swipeLeftBadge"));
    mRightCorner = new QLabel(left);
    mRightCorner->setObjectName(QStringLiteral("swipeRightBadge"));
    for (QLabel *corner : {mLeftCorner.data(), mRightCorner.data()}) {
        corner->setFont(scaledFont(corner->font(), 12.0 / 13.0));
        corner->hide();
    }
    mDivider = new SwipeDivider(this, left);
    connect(mDivider, &QAbstractSlider::valueChanged, this,
            [this](int percent) { setSwipePosition(percent / 100.0); });

    left->addOverlay(mLeftMirror.get());
    mRight->addOverlay(mRightMirror.get());
    left->installEventFilter(this);

    connect(left, &MapCanvas::extentChanged, this, &SideBySideView::linkLeftToRight);
    // A resize keeps the left map's view without extentChanged; a Resize reaches place() before
    // the map has fitted its view to the new size, so the right map follows here again.
    connect(left, &MapCanvas::scaleChanged, this, &SideBySideView::linkLeftToRight);
    connect(mRight, &MapCanvas::extentChanged, this, &SideBySideView::linkRightToLeft);
    // Swiped, the maps are one picture: a mirrored cursor beside the divider would show half a ring.
    connect(left, &MapCanvas::cursorPositionChanged, this, [this](double x, double y) {
        if (!mLinked || mSwipe)
            return;
        mRightMirror->at = QPointF(x, -y);
        mLeftMirror->at.reset();
        mRight->invalidate(IMapSurface::Overlay, QStringLiteral("side-by-side-cursor"));
    });
    connect(mRight, &MapCanvas::cursorPositionChanged, this, [this](double x, double y) {
        if (!mLinked || mSwipe || !mLeft)
            return;
        mLeftMirror->at = QPointF(x, -y);
        mRightMirror->at.reset();
        mLeft->invalidate(IMapSurface::Overlay, QStringLiteral("side-by-side-cursor"));
    });
    connect(left, &MapCanvas::canvasSRSChanged, this, [this](SpatialReferenceSystem *srs) {
        if (srs)
            mRight->setCanvasSRS(new SpatialReferenceSystem(*srs), true);
        linkLeftToRight();
    });
    if (ScaleBarSettings *bar = left->scaleBarSettings())
        connect(bar, &ScaleBarSettings::changed, this, &SideBySideView::matchScaleBar);
    connect(left, &MapCanvas::showScaleBarChanged, this, &SideBySideView::matchScaleBar);
    if (selection)
        connect(selection, &SelectionManager::selectionChanged, this, [this] {
            mirrorSelection();
            updateStrip();
        });
    if (service) {
        connect(service, &history::ScenarioService::stateChanged, this,
                &SideBySideView::updateHeaders);
        connect(service, &history::ScenarioService::compareChanged, this,
                &SideBySideView::refreshChanges);
        ChangeSetModel *changes = service->changes();
        connect(changes, &ChangeSetModel::filtersChanged, this, &SideBySideView::refreshChanges);
        connect(changes, &ChangeSetModel::selectedObjectChanged, this,
                &SideBySideView::refreshChanges);
    }
    connect(ThemeManager::instance(), &ThemeManager::themeChanged, this,
            &SideBySideView::applyTheme);

    mRightOverlay =
        std::make_unique<ScenarioChangesOverlay>(service ? service->changes() : nullptr);
    mRightOverlay->setSide(ScenarioChangesOverlay::Side::Base);
    mRight->addOverlay(mRightOverlay.get());
    matchScaleBar();
    applyTheme();
    updateHeaders();
    updateStrip();
}

SideBySideView::~SideBySideView()
{
    if (mLeft) {
        mLeft->removeOverlay(mLeftMirror.get());
        mLeft->removeEventFilter(this);
        mLeft->setDecorationMargins({});
        mLeft->invalidate(IMapSurface::Overlay, QStringLiteral("side-by-side-cursor"));
    }
    // The map before its layer: a canvas does not own its layers. Each is gone already when
    // the left map was destroyed first.
    delete mLeftHeader.data();
    delete mStrip.data();
    delete mLeftCorner.data();
    delete mRightCorner.data();
    delete mDivider.data();
    delete mPane.data();
    delete mRightModel;
}

bool SideBySideView::showRevision(const QString &revisionId, const QString &inpPath,
                                  const SpatialReferenceSystem *modelSrs,
                                  std::function<QPointF(const QPointF &)> modelToScene,
                                  QString *error)
{
    auto *model = new SWMMModelLayer(inpPath, nullptr);
    QList<QString> warnings, errors;
    if (!model->loadModel(warnings, errors)) {
        if (error)
            *error = errors.isEmpty() ? tr("The revision's model did not load.") : errors.first();
        delete model;
        return false;
    }
    if (mRightModel) {
        // Its labels layer is the map's child.
        if (OpenSWMMVisAnnotationLayer *labels = layers::findModelLabelsLayer(mRight->layers()))
            delete mRight->takeLayer(int(mRight->layers().indexOf(labels)), false);
        const int index = int(mRight->layers().indexOf(mRightModel));
        if (index >= 0)
            mRight->takeLayer(index, false);
        delete mRightModel;
    }
    mRevision = revisionId;
    mRightModel = model;
    mRightModel->setName(tr("Revision"));
    if (modelSrs)
        mRightModel->setSRS(new SpatialReferenceSystem(*modelSrs), true);
    if (mLeft && mLeft->canvasSRS())
        mRight->setCanvasSRS(new SpatialReferenceSystem(*mLeft->canvasSRS()), true);
    mRight->addLayer(mRightModel, false);
    // The model's map labels ([LABELS]), as the window's map shows its own.
    QStringList labelWarnings;
    if (OpenSWMMVisAnnotationLayer *labels =
            layers::createModelLabelsLayer(*mRightModel, &labelWarnings)) {
        labels->setParent(mRight);
        if (modelSrs)
            labels->setSRS(new SpatialReferenceSystem(*modelSrs), true);
        mRight->addLayer(labels, false);
    }
    mRightOverlay->setModelToScene(std::move(modelToScene));
    mirrorSelection();
    updateHeaders();
    updateStrip();
    // The right map shows what the left one did, and the left one shows the same beside it.
    if (mLeft && mLeft->extent().isValid()) {
        const QScopedValueRollback<bool> guard(mSyncing, true);
        mRight->setExtent(mLeft->extent(), false);
    }
    linkRightToLeft();
    return true;
}

void SideBySideView::setLinked(bool linked)
{
    mLinked = linked;
    mLeftMirror->at.reset();
    mRightMirror->at.reset();
    if (linked) {
        linkLeftToRight();
        mirrorSelection();
    }
    if (mLeft)
        mLeft->invalidate(IMapSurface::Overlay, QStringLiteral("side-by-side-cursor"));
    mRight->invalidate(IMapSurface::Overlay, QStringLiteral("side-by-side-cursor"));
    updateStrip();
}

void SideBySideView::setSwipe(bool swipe)
{
    if (mSwipe == swipe)
        return;
    mSwipe = swipe;
    mLeftMirror->at.reset();
    mRightMirror->at.reset();
    place(mTop);
}

void SideBySideView::setSwipePosition(double share)
{
    const int w = mLeft ? mLeft->width() : 0;
    const double edge = w > 2 * kSwipeEdge ? double(kSwipeEdge) / w : 0.5;
    mSwipeAt = qBound(edge, share, 1.0 - edge);
    if (mSwipe)
        place(mTop);
}

QAbstractSlider *SideBySideView::swipeDivider() const
{
    return mDivider;
}

void SideBySideView::place(int top)
{
    if (!mLeft)
        return;
    mTop = top;
    const int w = mLeft->width(), h = mLeft->height();
    if (mSwipe && w > 0) {
        // One picture: the right map from the divider to the edge, the badges in the corners
        // over both maps, and no headers or strip.
        const int d =
            qBound(qMin(kSwipeEdge, w / 2), qRound(mSwipeAt * w), qMax(w - kSwipeEdge, w / 2));
        mPane->setGeometry(d, 0, w - d, h);
        mRight->setGeometry(0, 0, w - d, h);
        for (QWidget *widget : {mLeftHeader.data(), mRightHeader, mStrip.data()})
            widget->hide();
        const QSize left = mLeftCorner->sizeHint(), right = mRightCorner->sizeHint();
        mLeftCorner->setGeometry(QRect(QPoint(10, top + 10), left));
        mRightCorner->setGeometry(QRect(QPoint(w - 10 - right.width(), top + 10), right));
        // Both maps lay their decorations out over the whole picture, the right one from the
        // left map's edge: the scale bar is drawn in one place whichever map shows there.
        const int below = top + 10 + qMax(left.height(), right.height());
        mLeft->setDecorationMargins(QMargins(0, below, 0, 0));
        mRight->setDecorationMargins(QMargins(-d, below, 0, 0));
        mDivider->setGeometry(d - SwipeDivider::kWidth / 2, top, SwipeDivider::kWidth, h - top);
        {
            const QSignalBlocker block(mDivider);
            mDivider->setRange(qCeil(100.0 * kSwipeEdge / w), qFloor(100.0 * (w - kSwipeEdge) / w));
            mDivider->setValue(qRound(100.0 * d / w));
        }
        // Over the map's other children; the window keeps the compare bar over them. The
        // change legend raises itself as the margins change: it lies over both maps.
        for (QWidget *widget :
             {mPane.data(), static_cast<QWidget *>(mLeftCorner.data()),
              static_cast<QWidget *>(mRightCorner.data()), static_cast<QWidget *>(mDivider.data())})
            widget->show();
        mLeftCorner->raise();
        mRightCorner->raise();
        mDivider->raise();
        linkLeftToRight();
        return;
    }
    for (QWidget *widget :
         {static_cast<QWidget *>(mLeftCorner.data()), static_cast<QWidget *>(mRightCorner.data()),
          static_cast<QWidget *>(mDivider.data())})
        widget->hide();
    mRightHeader->show();
    const int split = w / 2;
    // The right map covers the same height as the left one, so both have one scale; the
    // headers and the strip lie over both.
    mPane->setGeometry(split, 0, w - split, h);
    mRight->setGeometry(1, 0, mPane->width() - 1, h);
    const int header = mLeftHeader->sizeHint().height();
    mLeftHeader->setGeometry(0, top, split, header);
    mRightHeader->setGeometry(1, top, mPane->width() - 1, header);
    const int strip = mStrip->sizeHint().height();
    mStrip->setGeometry(0, h - strip, w, strip);
    // Each map's scale bar and legends stay in its own half, between the headers and the strip.
    mLeft->setDecorationMargins(QMargins(0, top + header, w - split, strip));
    mRight->setDecorationMargins(QMargins(0, top + header, 0, strip));
    // Shown in the order they were made, over the map's other children; the window keeps the
    // compare bar over them.
    for (QWidget *widget : {mPane, mLeftHeader, mStrip})
        widget->show();
    linkLeftToRight();
}

MapExtent SideBySideView::leftVisibleExtent() const
{
    if (!mLeft || mLeft->width() <= 0)
        return {};
    const MapExtent e = mLeft->extent();
    const double share = double(mPane->x()) / double(mLeft->width());
    return MapExtent(e.xMin(), e.yMin(), e.xMin() + e.width() * share, e.yMax());
}

void SideBySideView::linkLeftToRight()
{
    if (!mLinked || mSyncing || !mLeft || !mRightModel)
        return;
    const MapExtent visible = leftVisibleExtent();
    if (!visible.isValid())
        return;
    const QScopedValueRollback<bool> guard(mSyncing, true);
    // Beside it, the right map shows what the left one does; swiped, the part of the left
    // map's extent that lies under it.
    const MapExtent e = mLeft->extent();
    mRight->setExtent(mSwipe ? MapExtent(visible.xMax(), e.yMin(), e.xMax(), e.yMax()) : visible,
                      false);
}

void SideBySideView::linkRightToLeft()
{
    if (!mLinked || mSyncing || !mLeft || mPane->x() <= 0)
        return;
    const MapExtent r = mRight->extent();
    if (!r.isValid())
        return;
    const QScopedValueRollback<bool> guard(mSyncing, true);
    if (mSwipe && mRight->width() > 0) {
        // The left map's extent whose part under the pane is the right map's.
        const double grow = double(mLeft->width()) / double(mRight->width());
        mLeft->setExtent(MapExtent(r.xMax() - r.width() * grow, r.yMin(), r.xMax(), r.yMax()),
                         false);
        return;
    }
    // The left map's extent whose part beside the pane is the right map's.
    const double grow = double(mLeft->width()) / double(mPane->x());
    mLeft->setExtent(MapExtent(r.xMin(), r.yMin(), r.xMin() + r.width() * grow, r.yMax()), false);
}

void SideBySideView::refreshChanges()
{
    mRightOverlay->rebuild();
    mirrorSelection();
    mRight->invalidate(IMapSurface::Overlay, QStringLiteral("scenario-changes"));
    updateStrip();
}

void SideBySideView::mirrorSelection()
{
    if (!mRightModel || !mLinked)
        return;
    QVector<SWMMModelLayer::SelectedElement> selected;
    if (mSelection)
        for (const SWMMObjectRef &ref : mSelection->selection()) {
            const quint8 kinds = SWMMModelLayer::kindMaskForObjectType(int(ref.objectType));
            if (!kindOf(ref.objectType).isEmpty())
                selected.append({ref.name, kinds});
        }
    // A removed object is only on this map: the Changes view selects it here.
    if (selected.isEmpty() && mService) {
        const ChangeSetModel *changes = mService->changes();
        const SWMMObjectRef::ObjectType type = typeOf(changes->selectedKind());
        if (type != SWMMObjectRef::Unknown && !changes->selectedId().isEmpty())
            selected.append(
                {changes->selectedId(), SWMMModelLayer::kindMaskForObjectType(int(type))});
    }
    if (selected != mRightModel->selectedElements())
        mRightModel->setSelectedElements(selected);
}

void SideBySideView::pickOnRight(const QPoint &pixel)
{
    if (!mRightModel)
        return;
    double x = 0.0, y = 0.0;
    mRight->toMapCoords(pixel.x(), pixel.y(), x, y);
    const double tolerance = 6.0 * mRight->extent().width() / qMax(1, mRight->width());
    const QVariantMap hit = mRightModel->identifyAt(x, y, mRight->canvasSRS(), tolerance);
    const QString name = hit.value(QStringLiteral("elementName")).toString();
    const QString type = hit.value(QStringLiteral("elementType")).toString();
    const SWMMObjectRef::ObjectType objectType =
        type == QLatin1String("Node")           ? SWMMObjectRef::Node
        : type == QLatin1String("Link")         ? SWMMObjectRef::Link
        : type == QLatin1String("Subcatchment") ? SWMMObjectRef::Subcatchment
                                                : SWMMObjectRef::Unknown;
    if (name.isEmpty() || objectType == SWMMObjectRef::Unknown) {
        if (mLinked && mSelection)
            mSelection->clear();
        mRightModel->clearSelection();
        updateStrip();
        return;
    }
    mRightModel->setSelectedElements(
        {{name, SWMMModelLayer::kindMaskForObjectType(int(objectType))}});
    if (mLinked && mSelection && mService) {
        // An object the working copy no longer has is selected in the changes only.
        ChangeSetModel *changes = mService->changes();
        const QString kind = kindOf(objectType);
        const QVector<Change> objectChanges = changes->changesOf(kind, name);
        if (!objectChanges.isEmpty() && objectKind(objectChanges) == ChangeKind::Removed) {
            mSelection->clear();
            changes->setSelectedObject(kind, name);
        } else {
            mSelection->select(SWMMObjectRef(objectType, name));
        }
    }
    updateStrip();
}

bool SideBySideView::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == mRight) {
        if (event->type() == QEvent::MouseButtonPress) {
            const auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->button() == Qt::LeftButton)
                mPressAt = mouse->position().toPoint();
        } else if (event->type() == QEvent::MouseButtonRelease) {
            const auto *mouse = static_cast<QMouseEvent *>(event);
            const QPoint at = mouse->position().toPoint();
            if (mouse->button() == Qt::LeftButton && (at - mPressAt).manhattanLength() < 4)
                pickOnRight(at);
        } else if (event->type() == QEvent::Leave && mLeft) {
            mLeftMirror->at.reset();
            mLeft->invalidate(IMapSurface::Overlay, QStringLiteral("side-by-side-cursor"));
        }
    } else if (watched == mLeft && event->type() == QEvent::Leave) {
        mRightMirror->at.reset();
        mRight->invalidate(IMapSurface::Overlay, QStringLiteral("side-by-side-cursor"));
    } else if (watched == mLeft && event->type() == QEvent::Resize) {
        place(mTop);
    }
    return QObject::eventFilter(watched, event);
}

void SideBySideView::updateHeaders()
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    const auto title = [](const QColor &dot, const QString &text) {
        return QStringLiteral("<span style=\"color:%1\">&#9679;</span>&nbsp;<b>%2</b>")
            .arg(dot.name(), text.toHtmlEscaped());
    };
    mLeftTitle->setText(title(c.accent, tr("Working copy")));
    mLeftTitle->setAccessibleName(tr("Working copy"));
    // Swipe's badges (C4-8): "Working copy  Alt A · editable", "R5 · Alt A  read-only".
    const auto corner = [&c](const QString &name, const QString &detail) {
        return QStringLiteral("<b>%1</b>&nbsp;&nbsp;<span style=\"color:%2\">%3</span>")
            .arg(name.toHtmlEscaped(), c.hintText.name(), detail.toHtmlEscaped());
    };
    if (!mService) {
        mLeftDetail->clear();
        mRightTitle->clear();
        mRightDetail->clear();
        mLeftCorner->setText(corner(tr("Working copy"), tr("editable")));
        mRightCorner->clear();
        return;
    }
    const history::State &state = mService->state();
    const QString base = state.revisionLabel(state.status.baseRevisionId);
    const QString scenario =
        state.status.scenario.isEmpty() ? tr("No scenario") : state.status.scenario;
    mLeftCorner->setText(corner(tr("Working copy"), state.status.scenario.isEmpty()
                                                        ? tr("editable")
                                                        : tr("%1 · editable").arg(scenario)));
    const int count = state.changedObjects();
    mLeftDetail->setText(
        !state.status.dirty ? tr("%1 · no uncommitted changes on %2").arg(scenario, base)
        : count == 1
            ? tr("%1 · 1 uncommitted change on %2").arg(scenario, base)
            : tr("%1 · %2 uncommitted changes on %3").arg(scenario, QString::number(count), base));

    const history::Revision *r = state.revision(mRevision);
    QString name = state.revisionLabel(mRevision);
    if (r && !r->scenarios.isEmpty())
        name = tr("%1 · %2").arg(name, r->scenarios.join(QStringLiteral(", ")));
    mRightTitle->setText(title(c.hintText, name));
    mRightTitle->setAccessibleName(name);
    mRightCorner->setText(corner(name, tr("read-only")));
    QStringList detail;
    if (r) {
        const QString message = r->message.section(QLatin1Char('\n'), 0, 0).trimmed();
        if (!message.isEmpty())
            detail << message;
        if (!r->author.isEmpty())
            detail << r->author;
        if (r->createdAt.isValid())
            detail << QLocale().toString(r->createdAt.toLocalTime().date(),
                                         QStringLiteral("MMM d"));
    }
    mRightDetail->setText(detail.join(QStringLiteral(" · ")));
}

void SideBySideView::updateStrip()
{
    if (!mStrip)
        return;
    ChangeSetModel *changes = mService ? mService->changes() : nullptr;
    // The object: the one the Changes view selects, else the one the map selects.
    QString kind = changes ? changes->selectedKind() : QString();
    QString id = changes ? changes->selectedId() : QString();
    if (id.isEmpty() && mSelection && mSelection->selection().size() == 1) {
        const SWMMObjectRef ref = *mSelection->selection().begin();
        kind = kindOf(ref.objectType);
        id = kind.isEmpty() ? QString() : ref.name;
    }
    if (id.isEmpty() && mRightModel && mRightModel->selectedElements().size() == 1) {
        const auto &e = mRightModel->selectedElements().first();
        kind = e.kinds == SWMMModelLayer::kKindNode    ? QStringLiteral("node")
               : e.kinds == SWMMModelLayer::kKindLink  ? QStringLiteral("link")
               : e.kinds == SWMMModelLayer::kKindCatch ? QStringLiteral("subcatchment")
                                                       : QString();
        id = kind.isEmpty() ? QString() : e.name;
    }

    mStripHint->setText(!mLinked       ? tr("Pan, zoom and selection are not linked.")
                        : id.isEmpty() ? tr("The cursor is mirrored on the other map.")
                                       : tr("Selected on both maps. The cursor is mirrored on "
                                            "the other map."));
    if (id.isEmpty()) {
        mStripKind->hide();
        mStripObject->clear();
        mStripValues->setText(tr("Select an object on either map to see its values on both "
                                 "sides."));
        return;
    }
    const QVector<Change> objectChanges =
        changes ? changes->changesOf(kind, id) : QVector<Change>();
    const auto &describe = changes ? changes->describer() : history::ObjectDescriber();
    QString type = describe.typeName ? describe.typeName(kind, id) : QString();
    if (type.isEmpty())
        type = kind.left(1).toUpper() + kind.mid(1);
    mStripObject->setText(
        QStringLiteral("<b>%1</b>&nbsp;&nbsp;%2").arg(id.toHtmlEscaped(), type.toHtmlEscaped()));
    if (objectChanges.isEmpty()) {
        mStripKind->hide();
        mStripValues->setText(tr("The same on both sides."));
        return;
    }
    const ChangeKind shown = objectKind(objectChanges);
    const ChangeKindColors kc = changeKindColors(shown);
    mStripKind->setText(history::changeKindName(shown));
    mStripKind->setStyleSheet(
        QStringLiteral("QLabel#sideBySideStripKind { background: %1; color: %2; border-radius: "
                       "4px; padding: 1px 8px; }")
            .arg(kc.chip.name(), kc.chipText.name()));
    mStripKind->show();
    const QString working = tr("Working copy");
    const QString revision = mService->state().revisionLabel(mRevision);
    QStringList values;
    for (const Change &c : objectChanges) {
        if (values.size() == 3) {
            values << tr("and %1 more").arg(objectChanges.size() - 3);
            break;
        }
        const QString units = changes->unitsOf(c);
        const auto value = [&units](const QString &text) {
            return (units.isEmpty() || text.isEmpty() || text == QStringLiteral("—")
                        ? text
                        : text + QLatin1Char(' ') + units)
                .toHtmlEscaped();
        };
        values << tr("%1&nbsp;&nbsp;%2 <b>%3</b>&nbsp;&nbsp;%4 <b>%5</b>")
                      .arg(changes->fieldLabel(c).toHtmlEscaped(), working.toHtmlEscaped(),
                           value(changes->targetText(c)), revision.toHtmlEscaped(),
                           value(changes->baseText(c)));
    }
    mStripValues->setText(values.join(QStringLiteral(";&nbsp;&nbsp; ")));
}

void SideBySideView::applyTheme()
{
    const ThemeColors &c = ThemeManager::instance()->colors();
    const QString header = QStringLiteral("QWidget#%1 { background: %2; border-bottom: 1px solid "
                                          "%3; }");
    mLeftHeader->setStyleSheet(
        header.arg(mLeftHeader->objectName(), c.surfaceWindow.name(), c.border.name()));
    mRightHeader->setStyleSheet(
        header.arg(mRightHeader->objectName(), c.surfaceWindow.name(), c.border.name()));
    // The divider: the pane's left pixel, beside its map.
    mPane->setAttribute(Qt::WA_StyledBackground);
    mPane->setStyleSheet(
        QStringLiteral("QWidget#sideBySideRight { background: %1; }").arg(c.border.name()));
    mStrip->setStyleSheet(QStringLiteral("QFrame#sideBySideStrip { background: %1; border-top: "
                                         "1px solid %2; }")
                              .arg(c.surfaceWindow.name(), c.border.name()));
    const QString pill = QStringLiteral("QLabel#%1 { background: %2; color: %3; border-radius: "
                                        "4px; padding: 1px 8px; }");
    mLeftBadge->setStyleSheet(
        pill.arg(mLeftBadge->objectName(), c.accentSoft.name(), c.accentInk.name()));
    mRightBadge->setStyleSheet(
        pill.arg(mRightBadge->objectName(), c.surfaceSunken.name(), c.hintText.name()));
    for (QLabel *corner : {mLeftCorner.data(), mRightCorner.data()})
        corner->setStyleSheet(
            QStringLiteral("QLabel#%1 { background: %2; color: %3; border: 1px "
                           "solid %4; border-radius: 4px; padding: 2px 6px; }")
                .arg(corner->objectName(), c.surfaceRaised.name(), c.text.name(), c.border.name()));
    mDivider->update();
    for (QLabel *detail : {mLeftDetail, mRightDetail})
        theme::applyHintRole(detail);
    updateHeaders();
    updateStrip();
}

void SideBySideView::matchScaleBar()
{
    ScaleBarSettings *from = mLeft ? mLeft->scaleBarSettings() : nullptr;
    ScaleBarSettings *to = mRight->scaleBarSettings();
    if (!from || !to)
        return;
    to->setUnits(from->units());
    to->setPosition(from->position());
    to->setMaxBarLength(from->maxBarLength());
    to->setLabelDecimals(from->labelDecimals());
    to->setCompactNotation(from->compactNotation());
    to->setPen(from->pen());
    to->setFont(from->font());
    mRight->setShowScaleBar(mLeft->showScaleBar());
}

} // namespace openswmmvis::ui
