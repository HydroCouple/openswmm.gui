/**
 * @file      culvertcodedialog.cpp
 * @brief     The culvert code chooser (see the header).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/culvertcodedialog.h"

#include "ui/properties/culvertcodes.h"
#include "ui/properties/xsectshapegeom.h"
#include "ui/sectionview/culverticonrenderer.h"

#include <openswmm/engine/openswmm_links.h>

#include <QAbstractListModel>
#include <QDialogButtonBox>
#include <QHash>
#include <QLabel>
#include <QListView>
#include <QPainter>
#include <QPushButton>
#include <QScrollBar>
#include <QSplitter>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include <algorithm>
#include <vector>

namespace openswmmvis::ui
{

namespace
{

const QSize kIconSize(112, 84);
constexpr int kPad = 8;         ///< inside a tile or heading, each side
constexpr int kTileWidth = 156; ///< a tile: the drawing and up to four lines of its label
constexpr int kSpacing = 6;     ///< between tiles

/*! Engine shapes an HDS-5 chart can be for (culvertCodeSuitsShape()). */
constexpr int kChartShapes[] = {SWMM_XSECT_CIRCULAR,      SWMM_XSECT_FILLED_CIRCULAR,
                                SWMM_XSECT_FORCE_MAIN,    SWMM_XSECT_RECT_CLOSED,
                                SWMM_XSECT_HORIZ_ELLIPSE, SWMM_XSECT_VERT_ELLIPSE,
                                SWMM_XSECT_ARCH};

bool anyCodeSuits(int shape)
{
    return std::any_of(
        culvertCodes().begin(), culvertCodes().end(),
        [shape](const CulvertCodeInfo &c) { return culvertCodeSuitsShape(c.code, shape); });
}

const CulvertCodeInfo *codeInfo(int code)
{
    for (const CulvertCodeInfo &c : culvertCodes())
        if (c.code == code)
            return &c;
    return nullptr;
}

/*! The palette: "(none)", then each family's heading followed by its codes. */
class CulvertCodeModel : public QAbstractListModel
{
public:
    CulvertCodeModel(int xsectShape, QObject *parent) : QAbstractListModel(parent)
    {
        // A barrel no chart is for (or an unknown one) marks nothing.
        const bool marking = xsectShape >= 0 && anyCodeSuits(xsectShape);
        m_rows.push_back({0, culvertCodeLabel(0), false, true});
        QString family;
        for (const CulvertCodeInfo &c : culvertCodes()) {
            const QString group = QString::fromUtf8(c.group);
            if (group != family)
                m_rows.push_back({-1, group, true, true});
            family = group;
            m_rows.push_back({c.code,
                              QStringLiteral("%1) %2").arg(c.code).arg(QString::fromUtf8(c.label)),
                              false, !marking || culvertCodeSuitsShape(c.code, xsectShape)});
        }
    }

    int rowCount(const QModelIndex &parent = {}) const override
    {
        return parent.isValid() ? 0 : int(m_rows.size());
    }

    QVariant data(const QModelIndex &index, int role) const override
    {
        if (!index.isValid() || index.row() >= rowCount())
            return {};
        const Row &row = m_rows[size_t(index.row())];
        switch (role) {
        case Qt::DisplayRole:
            return row.text;
        case Qt::ToolTipRole:
            return row.heading ? QVariant() : QVariant(culvertCodeLabel(row.code));
        case CulvertCodeDialog::CodeRole:
            return row.code;
        case CulvertCodeDialog::HeadingRole:
            return row.heading;
        case CulvertCodeDialog::SuitedRole:
            return row.suited;
        default:
            return {};
        }
    }

    Qt::ItemFlags flags(const QModelIndex &index) const override
    {
        if (!index.isValid() || index.row() >= rowCount() || m_rows[size_t(index.row())].heading)
            return Qt::NoItemFlags;
        return Qt::ItemIsEnabled | Qt::ItemIsSelectable;
    }

    /*! @return The row of @p code's tile, or -1. */
    int rowOf(int code) const
    {
        for (size_t r = 0; r < m_rows.size(); ++r)
            if (!m_rows[r].heading && m_rows[r].code == code)
                return int(r);
        return -1;
    }

private:
    struct Row {
        int code;
        QString text;
        bool heading;
        bool suited;
    };
    std::vector<Row> m_rows;
};

/*! Draws a tile (the code's drawing over its wrapped label, dimmed when unsuited) or a family
 *  heading, which takes a whole row of the icon view so its codes start on the next. */
class CulvertTileDelegate : public QStyledItemDelegate
{
public:
    explicit CulvertTileDelegate(QListView *view) : QStyledItemDelegate(view), m_view(view) {}

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        if (index.data(CulvertCodeDialog::HeadingRole).toBool()) {
            const int width =
                std::max(kTileWidth, m_view->viewport()->width() - 2 * m_view->spacing() - 2);
            const QFontMetrics fm(headingFont(option.font));
            const int text = fm.boundingRect(QRect(0, 0, width - 2 * kPad, 10000), Qt::TextWordWrap,
                                             index.data().toString())
                                 .height();
            return {width, text + 2 * kPad + 4};
        }
        return {kTileWidth, kPad + kIconSize.height() + 6 + labelHeight(option.font) + kPad};
    }

    void paint(QPainter *p, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        const QPalette &pal = option.palette;
        const QString text = index.data().toString();
        p->save();
        if (index.data(CulvertCodeDialog::HeadingRole).toBool()) {
            p->setFont(headingFont(option.font));
            // A heading has no item flags, so the view hands it the Disabled group; it is a
            // label, not disabled text: the theme's secondary text (AA on surfaces).
            p->setPen(pal.color(QPalette::Active, QPalette::PlaceholderText));
            p->drawText(option.rect.adjusted(kPad, kPad, -kPad, -kPad - 4),
                        Qt::AlignLeft | Qt::AlignBottom | Qt::TextWordWrap, text);
            p->setPen(pal.color(QPalette::Mid));
            p->drawLine(option.rect.left() + kPad, option.rect.bottom() - 1,
                        option.rect.right() - kPad, option.rect.bottom() - 1);
            p->restore();
            return;
        }
        p->setRenderHint(QPainter::Antialiasing, true);
        const QRectF frame = QRectF(option.rect).adjusted(1.5, 1.5, -1.5, -1.5);
        if (option.state & QStyle::State_Selected) {
            QColor fill = pal.color(QPalette::Highlight);
            fill.setAlpha(110);
            p->setBrush(fill);
            p->setPen(QPen(pal.color(QPalette::Accent), 2));
            p->drawRoundedRect(frame, 6, 6);
        } else if (option.state & QStyle::State_MouseOver) {
            QColor fill = pal.color(QPalette::Highlight);
            fill.setAlpha(50);
            p->setBrush(fill);
            p->setPen(Qt::NoPen);
            p->drawRoundedRect(frame, 6, 6);
        }
        // Codes whose chart is for another barrel stay selectable, drawn faint.
        if (!index.data(CulvertCodeDialog::SuitedRole).toBool())
            p->setOpacity(0.38);
        const QRect icon(option.rect.left() + (option.rect.width() - kIconSize.width()) / 2,
                         option.rect.top() + kPad, kIconSize.width(), kIconSize.height());
        sectionview::culvertCodeIcon(index.data(CulvertCodeDialog::CodeRole).toInt(), kIconSize,
                                     pal)
            .paint(p, icon);
        p->setFont(option.font);
        p->setPen(pal.color(QPalette::Text));
        p->drawText(QRect(option.rect.left() + kPad, icon.bottom() + 7,
                          option.rect.width() - 2 * kPad, option.rect.bottom() - icon.bottom() - 7),
                    Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap, text);
        p->restore();
    }

private:
    static QFont headingFont(QFont font)
    {
        font.setBold(true);
        return font;
    }

    /*! The tallest wrapped tile label in @p font, so every tile in the palette is one height. */
    int labelHeight(const QFont &font) const
    {
        const QString key = font.key();
        if (const auto it = m_labelHeights.constFind(key); it != m_labelHeights.cend())
            return *it;
        const QFontMetrics fm(font);
        int height = fm.height();
        const QAbstractItemModel *model = m_view->model();
        for (int row = 0; model && row < model->rowCount(); ++row) {
            const QModelIndex index = model->index(row, 0);
            if (!index.data(CulvertCodeDialog::HeadingRole).toBool())
                height = std::max(height, fm.boundingRect(QRect(0, 0, kTileWidth - 2 * kPad, 10000),
                                                          Qt::TextWordWrap, index.data().toString())
                                              .height());
        }
        m_labelHeights.insert(key, height);
        return height;
    }

    QListView *m_view;
    mutable QHash<QString, int> m_labelHeights;
};

QString barrelName(const CulvertInletInfo &inlet)
{
    QString barrel;
    switch (inlet.barrel) {
    case CulvertBarrel::Circular:
        barrel = CulvertCodeDialog::tr("Circular");
        break;
    case CulvertBarrel::Box:
        barrel = CulvertCodeDialog::tr("Box");
        break;
    case CulvertBarrel::HorizontalEllipse:
        barrel = CulvertCodeDialog::tr("Horizontal ellipse");
        break;
    case CulvertBarrel::VerticalEllipse:
        barrel = CulvertCodeDialog::tr("Vertical ellipse");
        break;
    case CulvertBarrel::PipeArch:
        barrel = CulvertCodeDialog::tr("Pipe arch");
        break;
    case CulvertBarrel::Arch:
        barrel = CulvertCodeDialog::tr("Arch");
        break;
    }
    return inlet.material == CulvertMaterial::CorrugatedMetal
               ? CulvertCodeDialog::tr("%1, corrugated metal").arg(barrel)
               : CulvertCodeDialog::tr("%1, concrete").arg(barrel);
}

} // namespace

/*! The large drawing of the chosen code, with the conduit's own barrel and size when its shape
 *  suits the code. */
class CulvertCodePreview : public QWidget
{
public:
    CulvertCodePreview(const CulvertConduit &conduit, QWidget *parent)
        : QWidget(parent), m_conduit(conduit)
    {
        setObjectName(QStringLiteral("culvertCodePreview"));
        setMinimumSize(300, 360);
        setAccessibleName(CulvertCodeDialog::tr("Culvert inlet preview"));
    }

    void setCode(int code)
    {
        m_code = code;
        update();
    }

    QSize sizeHint() const override { return {460, 560}; }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.fillRect(rect(), palette().color(QPalette::Base));
        const CulvertInletInfo *inlet = culvertInlet(m_code);
        const bool own = m_conduit.xsectShape >= 0 &&
                         (!inlet || culvertCodeSuitsShape(m_code, m_conduit.xsectShape));
        sectionview::CulvertPreviewLabels labels;
        if (own) {
            labels.rise = m_conduit.rise;
            labels.span = m_conduit.span;
        }
        sectionview::paintCulvertPreview(p, QRectF(rect()).adjusted(12, 12, -12, -12), inlet,
                                         palette(), labels, own ? m_conduit.outline : QPolygonF());
    }

private:
    CulvertConduit m_conduit;
    int m_code = 0;
};

CulvertCodeDialog::CulvertCodeDialog(int code, const CulvertConduit &conduit, QWidget *parent)
    : QDialog(parent), m_conduit(conduit), m_code(code)
{
    setObjectName(QStringLiteral("CulvertCodeDialog"));
    setWindowTitle(tr("Culvert Code"));

    auto *model = new CulvertCodeModel(conduit.xsectShape, this);
    m_model = model;

    m_splitter = new QSplitter(Qt::Horizontal, this);
    m_splitter->setObjectName(QStringLiteral("culvertCodeSplitter"));
    m_splitter->setChildrenCollapsible(false);

    // Tiles under their family headings.
    m_palette = new QListView(m_splitter);
    m_palette->setObjectName(QStringLiteral("culvertCodePalette"));
    m_palette->setAccessibleName(tr("Culvert codes"));
    m_palette->setViewMode(QListView::IconMode);
    m_palette->setFlow(QListView::LeftToRight);
    m_palette->setWrapping(true);
    m_palette->setResizeMode(QListView::Adjust);
    m_palette->setMovement(QListView::Static);
    m_palette->setSelectionMode(QAbstractItemView::SingleSelection);
    m_palette->setUniformItemSizes(false);
    m_palette->setSpacing(kSpacing);
    m_palette->setIconSize(kIconSize);
    m_palette->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_palette->setMouseTracking(true);
    m_palette->setModel(model);
    m_palette->setItemDelegate(new CulvertTileDelegate(m_palette));
    const int chrome = m_palette->style()->pixelMetric(QStyle::PM_ScrollBarExtent) +
                       2 * m_palette->frameWidth() + 4;
    const auto paletteWidth = [chrome](int tiles) {
        return tiles * (kTileWidth + kSpacing) + kSpacing + chrome;
    };
    // Small enough minimums for an 800-pixel-wide screen: one column of tiles.
    m_palette->setMinimumWidth(paletteWidth(1));

    // The chosen code described.
    auto *detailsPane = new QWidget(m_splitter);
    auto *detailsLayout = new QVBoxLayout(detailsPane);
    detailsLayout->setContentsMargins(8, 4, 8, 4);
    m_details = new QLabel(detailsPane);
    m_details->setObjectName(QStringLiteral("culvertCodeDetails"));
    m_details->setTextFormat(Qt::RichText);
    m_details->setWordWrap(true);
    m_details->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    m_details->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_details->setMinimumWidth(160);
    detailsLayout->addWidget(m_details);
    detailsLayout->addStretch(1);

    m_preview = new CulvertCodePreview(conduit, m_splitter);

    m_splitter->addWidget(m_palette);
    m_splitter->addWidget(detailsPane);
    m_splitter->addWidget(m_preview);
    m_splitter->setStretchFactor(0, 1);
    m_splitter->setStretchFactor(1, 0);
    m_splitter->setStretchFactor(2, 1);
    // The palette opens three tiles wide.
    const QList<int> paneWidths{paletteWidth(3), 250, 470};
    m_splitter->setSizes(paneWidths);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_ok = buttons->button(QDialogButtonBox::Ok);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_splitter, 1);
    layout->addWidget(buttons);

    connect(m_palette->selectionModel(), &QItemSelectionModel::currentChanged, this,
            [this](const QModelIndex &current) {
                if (current.isValid() && !current.data(HeadingRole).toBool())
                    showCode(current.data(CodeRole).toInt());
            });
    // A double-click chooses (Enter reaches the default OK button).
    connect(m_palette, &QListView::doubleClicked, this, [this](const QModelIndex &index) {
        if (!(index.flags() & Qt::ItemIsSelectable))
            return;
        m_palette->setCurrentIndex(index);
        accept();
    });
    // The palette lays its tiles out again a moment after every resize (a size restored on show,
    // the user's resizing) and keeps its scroll offset, which can leave the chosen tile out of
    // view. Its scroll range changes with each new layout: bring the tile back once it is done.
    connect(
        m_palette->verticalScrollBar(), &QScrollBar::rangeChanged, m_palette,
        [list = m_palette] {
            if (list->currentIndex().isValid())
                list->scrollTo(list->currentIndex());
        },
        Qt::QueuedConnection);

    // No code (conduits whose codes differ): an explicitly empty current index, or the palette
    // would make its first tile current when it takes focus.
    const int row = model->rowOf(code);
    m_palette->setCurrentIndex(row >= 0 ? model->index(row, 0) : QModelIndex());
    showCode(code);

    int width = 2 * m_splitter->handleWidth();
    for (const int pane : paneWidths)
        width += pane;
    const QMargins margins = layout->contentsMargins();
    resize(width + margins.left() + margins.right(), 760);
}

void CulvertCodeDialog::showCode(int code)
{
    m_code = code;
    m_details->setText(details(code));
    m_preview->setCode(code);
    m_ok->setEnabled(code >= 0);
}

QString CulvertCodeDialog::details(int code) const
{
    const auto section = [](const QString &title, const QString &body) {
        return QStringLiteral("<p><b>%1</b><br>%2</p>").arg(title.toHtmlEscaped(), body);
    };
    QString html;
    const CulvertInletInfo *inlet = culvertInlet(code);
    const CulvertCodeInfo *info = codeInfo(code);
    if (code < 0) {
        html = section(tr("Mixed"), tr("The selected conduits have different culvert codes. "
                                       "Choose one for all of them.")
                                        .toHtmlEscaped());
    } else if (code == 0) {
        html = section(
            culvertCodeLabel(0),
            tr("No culvert: the conduit's flow is not limited by inlet control.").toHtmlEscaped());
    } else if (!inlet || !info) {
        html = section(tr("Code %1").arg(code), tr("Not an HDS-5 inlet code.").toHtmlEscaped());
    } else {
        html += section(tr("Code %1").arg(code), QString::fromUtf8(info->group).toHtmlEscaped());
        html += section(tr("Inlet"), QString::fromUtf8(info->label).toHtmlEscaped());
        const QString chart =
            tr("Chart %1, scale %2")
                .arg(QString::fromLatin1(inlet->chart), QString::fromLatin1(inlet->scale));
        const QString source =
            inlet->discontinued
                ? tr("A discontinued chart: published in HDS-5 2nd edition (2005), listed in "
                     "Table A.2 of the 3rd edition.")
                : tr("FHWA HDS-5, 3rd edition (2012), Table A.1.");
        html += section(tr("HDS-5"),
                        chart.toHtmlEscaped() + QStringLiteral("<br>") + source.toHtmlEscaped());
        QStringList shapes;
        for (const int shape : kChartShapes)
            if (culvertCodeSuitsShape(code, shape))
                shapes << xsectShapeName(shape);
        html += section(
            tr("Barrel"),
            barrelName(*inlet).toHtmlEscaped() + QStringLiteral("<br>") +
                tr("For %1 conduits").arg(shapes.join(QStringLiteral(", "))).toHtmlEscaped());
    }
    // How the code fits this conduit, when it is known and does not.
    if (m_conduit.xsectShape >= 0) {
        const QString shape = xsectShapeName(m_conduit.xsectShape);
        QString note;
        if (!anyCodeSuits(m_conduit.xsectShape))
            note = tr("This conduit is %1: no HDS-5 chart is for its barrel, so no code is "
                      "marked.")
                       .arg(shape);
        else if (inlet && !culvertCodeSuitsShape(code, m_conduit.xsectShape))
            note = tr("This conduit is %1: chart %2 is for another barrel.")
                       .arg(shape, QString::fromLatin1(inlet->chart));
        if (!note.isEmpty())
            html += QStringLiteral("<p><i>%1</i></p>").arg(note.toHtmlEscaped());
    }
    return html;
}

} // namespace openswmmvis::ui
