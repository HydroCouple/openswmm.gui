/**
 * @file      meshprofiletrackswidget.h
 * @brief     Mesh Profile Tracks Widget interface and supporting types.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef MESH_PROFILE_TRACKS_WIDGET_H
#define MESH_PROFILE_TRACKS_WIDGET_H
#include "plot/profilesection.h"
#include "plot/profilesectionseries.h"
#include <QAbstractTableModel>
#include <QWidget>

// Long-form scientific samples: independent source intervals are never forced
// onto another mesh's stations. Qt's native table accessibility exposes values.
class MeshProfileSamplesModel : public QAbstractTableModel
{
    Q_OBJECT
public:
    /**
     * @brief Create an empty read-only long-form sample table.
     * @param[in] parent Optional QObject owner; all later section/definition data is copied.
     */
    explicit MeshProfileSamplesModel(QObject *parent = nullptr) : QAbstractTableModel(parent) {}
    /**
     * @brief Reset the table with terrain/current-WSE plus all additional sampled rows.
     * @param[in] section Section snapshot copied without validation; additional hidden series are included in the table too.
     * @param[in] definition Copied units/identity metadata for builtInSeries() and headers.
     * @note Emits standard model reset notifications. One table row is produced per series point; independent source station arrays are never resampled onto another mesh.
     */
    void setSection(const ProfileSection::Section &section,
                    const ProfileSection::Definition &definition);
    /**
     * @param[in] parent Invalid for root rows; any valid parent yields zero.
     * @return Total flattened point rows across built-in and additional series, or zero for child requests.
     */
    int rowCount(const QModelIndex &parent = {}) const override;
    /**
     * @param[in] parent Invalid for root columns; any valid parent yields zero.
     * @return Ten scientific metadata/value columns at root, zero for children.
     */
    int columnCount(const QModelIndex &parent = {}) const override;
    /**
     * @param[in] index Valid row/column in this model; foreign-model indices are not explicitly rejected.
     * @param[in] role Display/accessibility text returns formatted metadata, EditRole returns native doubles/times for supported columns, UserRole returns raw chainage for any column, and tooltip/accessible-description returns the series summary.
     * @return Owning QVariant, invalid for invalid/out-of-range rows/unsupported roles or columns. Values display only when status is Valid and value finite; otherwise em dash/invalid EditRole, while status retains its own label. Map Y is negative scene Y.
     */
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    /**
     * @param[in] section Zero-based row/column.
     * @param[in] orientation Vertical returns section+1; horizontal selects one of the ten labels, including declared horizontal units for distance.
     * @param[in] role Only DisplayRole/AccessibleTextRole are supported.
     * @return Label/row number or invalid QVariant for unsupported roles/out-of-range horizontal sections.
     */
    QVariant headerData(int section, Qt::Orientation orientation,
                        int role = Qt::DisplayRole) const override;

private:
    ProfileSection::Section m_section;
    ProfileSection::Definition m_definition;
    QVector<QPair<int, int>> m_rows;
};

class MeshProfileTracksWidget : public QWidget
{
    Q_OBJECT
public:
    /**
     * @brief Create an empty focusable scalar-track pane with an accessible shared station cursor.
     * @param[in] parent Optional QWidget owner; no layers/sources are owned or fetched. Initial horizontal range is [0,1], cursor -1 and minimum height 150 pixels.
     */
    explicit MeshProfileTracksWidget(QWidget *parent = nullptr);
    /**
     * @param[in] section Complete sampled snapshot copied without validation. Only visible Scalar-role series draw tracks, including error rows.
     * @note Uses first/last primary sample chainages for the horizontal range when present, widening a degenerate range by one. Empty samples preserve prior bounds. Refreshes accessibility/minimum height and repaints without emitting cursorChainageChanged(); current cursor is retained.
     */
    void setSection(const ProfileSection::Section &section);
    /**
     * @param[in] range Horizontal left/right values in section chainage units; Y extents are ignored.
     * @note Rejects nonfinite endpoints or nonpositive width; otherwise replaces X range and repaints without signaling or data-extent clamping.
     */
    void setViewRange(const QRectF &range); // horizontal range shared with elevation plot
    /**
     * @brief Align the tracks' left gutter with the elevation plot's (MeshProfilePlotWidget::leftMargin()).
     * @param[in] px Logical pixels; nonpositive is ignored. Repaints.
     */
    void setLeftMargin(int px);
    /**
     * @brief Align the tracks' right gutter with the elevation plot's (it widens for a color bar).
     * @param[in] px Logical pixels; nonpositive is ignored. Repaints.
     */
    void setRightMargin(int px);
    /**
     * @param[in] chainage Finite coordinate in section horizontal units, not snapped/clamped to a station or visible range. Nonfinite is ignored.
     * @note Stores/repaints and sends an accessibility value change even for equality; does not emit cursorChainageChanged(), allowing the host to synchronize without an echo. Negative values suppress station text but may still be stored.
     */
    void setCursorChainage(double chainage);
    /**
     * @brief Count visible scalar result definitions rather than successful sample arrays.
     * @return Number of visible Scalar-role series; error/empty rows still count and reserve track space.
     */
    int trackCount() const;
    /*! \brief The tracks' natural height: their minimum, so a scroll area or splitter fits them. */
    QSize sizeHint() const override;
    /** @brief The id of the series whose track (header and box) is under \p pos; empty if none. */
    [[nodiscard]] QString seriesAt(const QPointF &pos) const;
signals:
    /**
     * @brief Notify local mouse/keyboard movement of the shared cursor.
     * @param[in] chainage New stored coordinate; mouse positions clamp to visible X range while keyboard uses source stations, potentially outside it. Programmatic setters do not emit.
     */
    void cursorChainageChanged(double chainage);
    /*! \brief A track's Remove button was clicked: drop the series \p seriesId. */
    void removeRequested(const QString &seriesId);
    /** @brief A left click (no drag) on a track: the Display panel opens its row. */
    void trackClicked(const QString &seriesId);
    /**
     * @brief The user zoomed (wheel) or panned (middle-button drag) the chainage range.
     * @param[in] xMinimum,xMaximum The new range, minimum below maximum.
     * @note The dialog applies it to the elevation plot, whose range comes back through
     * setViewRange(); the tracks already show it.
     */
    void viewRangeRequested(double xMinimum, double xMaximum);

protected:
    /**
     * @brief Paint one independently scaled track per visible scalar series and its shared station cursor.
     * @note Qt's borrowed paint-event pointer is unused. Draws only finite Valid points, breaking at missing/status gaps and breakBefore. Custom ranges override finite data extrema; constant ranges expand. Unavailable/error rows show status text instead of curves. No fetching/resampling occurs.
     */
    void paintEvent(QPaintEvent *) override;
    /**
     * @brief Move the shared cursor to a left-click's horizontal fraction and announce it.
     * @param[in,out] event Borrowed Qt mouse event. Left-button X is clamped to the plot width independent of Y/track availability, then accepted; other buttons delegate to QWidget.
     */
    void mousePressEvent(QMouseEvent *event) override;
    /*! \brief A pointing hand over a Remove button. */
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    /*! \brief Zoom the chainage range about the pointer, as the elevation plot does. */
    void wheelEvent(QWheelEvent *event) override;
    /*! \brief Ends a middle-button pan. */
    void mouseReleaseEvent(QMouseEvent *event) override;
    /**
     * @brief Navigate sorted unique station chainages with Left/Right/Home/End.
     * @param[in,out] event Borrowed Qt key event. Navigation uses points from all additional series, including hidden/non-scalar/error rows; no built-in stations are added automatically. Empty/other-key cases delegate to QWidget.
     * @note Handled keys update accessibility and emit cursorChainageChanged() even at a retained endpoint, then accept. Input station chainages are expected finite.
     */
    void keyPressEvent(QKeyEvent *event) override;

private:
    ProfileSection::Section m_section;
    double m_xMin = 0, m_xMax = 1, m_cursor = -1;
    bool m_panActive = false; ///< middle-button drag in progress
    double m_lastPanX = 0;    ///< pointer x at the last pan step
    int m_marginLeft = 64; ///< follows the elevation plot's left gutter (setLeftMargin)
    int m_marginRight = 16; ///< follows the elevation plot's right gutter (setRightMargin)
    int m_hoverRemove = -1; ///< the track whose Remove button is under the pointer
    QString m_pressSeries;  ///< seriesAt() at the last left press, for trackClicked()
    QPointF m_pressSeriesPos;
    /*! \brief The visible scalar series, top to bottom. */
    [[nodiscard]] QVector<const ProfileSection::SampledSeries *> tracks() const;
    /*! \brief Track \p i's value box (the mock's 52 px box under its header). */
    /*! \brief One track's height: the pane shared by the tracks, at least 72 px each. */
    [[nodiscard]] double trackHeight() const;
    [[nodiscard]] QRectF trackBox(int i) const;
    /*! \brief Track \p i's Remove button: in the right gutter when it fits, else its header. */
    [[nodiscard]] QRectF removeButton(int i) const;
    /*! \brief The track under \p pos whose Remove button it is on, or -1. */
    [[nodiscard]] int removeAt(const QPointF &pos) const;
    /**
     * @brief Replace the accessible description with cursor/navigation text and visible scalar-series provenance.
     * @note Does not emit the cursor signal or sample any source. Called after section/cursor changes.
     */
    void refreshAccessibleDescription();
};
#endif
