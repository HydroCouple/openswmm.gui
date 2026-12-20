/**
 * @file      onlineterrainrasterdialog.cpp
 * @brief     Save Online Terrain as Raster: the choices, what they take, and the download.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/dialogs/onlineterrainrasterdialog.h"

#include "core/swmmunits.h"
#include "ui/theme/themehelpers.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>

namespace openswmmvis::ui
{

namespace
{

enum Area { ModelArea, ViewArea };

QLabel *textLabel(const char *name, QWidget *parent)
{
    auto *label = new QLabel(parent);
    label->setObjectName(QLatin1String(name));
    label->setWordWrap(true);
    label->setTextFormat(Qt::PlainText);
    return label;
}

/*! \brief The first name in \p folder that is not in use. */
QString freePath(const QString &folder)
{
    const QDir dir(folder);
    QString path = dir.filePath(QStringLiteral("online_terrain.tif"));
    for (int i = 2; QFileInfo::exists(path); ++i)
        path = dir.filePath(QStringLiteral("online_terrain_%1.tif").arg(i));
    return path;
}

} // namespace

OnlineTerrainRasterDialog::OnlineTerrainRasterDialog(const Context &context, QWidget *parent)
    : QDialog(parent), m_context(context), m_srs(context.wkt, nullptr), m_frame(&m_srs)
{
    setObjectName(QStringLiteral("OnlineTerrainRasterDialog")); // DialogLayoutWatcher: its size
    setWindowTitle(tr("Save Online Terrain as Raster"));
    resize(560, 340);
    const QString unit = context.metric ? tr("m") : tr("ft");

    m_choices = new QWidget(this);
    auto *form = new QFormLayout(m_choices);
    form->setContentsMargins(0, 0, 0, 0);
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

    m_area = new QComboBox(m_choices);
    m_area->setObjectName(QStringLiteral("onlineRasterArea"));
    if (!context.model.isNull())
        m_area->addItem(tr("The model and a margin"), ModelArea);
    m_area->addItem(tr("What the 2D map shows"), ViewArea);
    form->addRow(tr("&Area:"), m_area);

    m_margin = new QDoubleSpinBox(m_choices);
    m_margin->setObjectName(QStringLiteral("onlineRasterMargin"));
    m_margin->setDecimals(0);
    m_margin->setRange(0.0, 100000.0);
    m_margin->setSingleStep(100.0);
    m_margin->setValue(context.metric ? 500.0 : 1500.0);
    m_margin->setSuffix(QLatin1Char(' ') + unit);
    form->addRow(tr("&Margin:"), m_margin);

    m_detail = new QComboBox(m_choices);
    m_detail->setObjectName(QStringLiteral("onlineRasterDetail"));
    for (int zoom : {12, 13, 14})
        m_detail->addItem(QString(), zoom);
    form->addRow(tr("&Detail:"), m_detail);

    m_add = new QDoubleSpinBox(m_choices);
    m_add->setObjectName(QStringLiteral("onlineRasterAdd"));
    m_add->setDecimals(3);
    m_add->setRange(-30000.0, 30000.0);
    m_add->setSuffix(QLatin1Char(' ') + unit);
    m_add->setToolTip(tr("Added to every height, to bring the online terrain to your model's "
                         "vertical datum."));
    form->addRow(tr("Add to &heights:"), m_add);

    auto *pathRow = new QHBoxLayout;
    m_pathEdit = new QLineEdit(QDir::toNativeSeparators(freePath(context.folder)), m_choices);
    m_pathEdit->setObjectName(QStringLiteral("onlineRasterPath"));
    auto *browse = new QPushButton(tr("Browse…"), m_choices);
    browse->setAutoDefault(false);
    pathRow->addWidget(m_pathEdit, 1);
    pathRow->addWidget(browse);
    form->addRow(tr("&File:"), pathRow);
    qobject_cast<QLabel *>(form->labelForField(pathRow))->setBuddy(m_pathEdit);

    m_size = textLabel("onlineRasterSize", this);
    auto *about = textLabel("onlineRasterAbout", this);
    about->setText(tr("For rough models only. Much of the world is a 30 m surface model, with "
                      "buildings and trees, and heights may be meters off your model's datum. "
                      "When you save, the area is sent to Mapterhorn."));
    m_status = textLabel("onlineRasterStatus", this);
    m_progress = new QProgressBar(this);
    m_progress->setRange(0, 100);
    m_progress->setAccessibleName(tr("Download progress"));
    m_progress->hide();

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_save = buttons->addButton(tr("Save"), QDialogButtonBox::ActionRole);
    m_save->setObjectName(QStringLiteral("onlineRasterSave"));
    m_save->setDefault(true);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_choices);
    layout->addWidget(m_size);
    layout->addWidget(about);
    layout->addStretch(1);
    layout->addWidget(m_status);
    layout->addWidget(m_progress);
    layout->addWidget(buttons);

    connect(m_area, &QComboBox::currentIndexChanged, this, &OnlineTerrainRasterDialog::refresh);
    connect(m_margin, &QDoubleSpinBox::valueChanged, this, &OnlineTerrainRasterDialog::refresh);
    connect(m_detail, &QComboBox::currentIndexChanged, this, &OnlineTerrainRasterDialog::refresh);
    connect(browse, &QPushButton::clicked, this, [this] {
        // An existing file is refused on Save, so it is not offered for replacement here.
        const QString path = QFileDialog::getSaveFileName(this, windowTitle(), m_pathEdit->text(),
                                                          tr("GeoTIFF (*.tif *.tiff)"), nullptr,
                                                          QFileDialog::DontConfirmOverwrite);
        if (!path.isEmpty())
            m_pathEdit->setText(QDir::toNativeSeparators(path));
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &OnlineTerrainRasterDialog::reject);
    connect(m_save, &QPushButton::clicked, this, &OnlineTerrainRasterDialog::save);
    connect(&m_raster, &scene::OnlineTerrainRaster::progressed, m_progress,
            &QProgressBar::setValue);
    connect(&m_raster, &scene::OnlineTerrainRaster::finished, this,
            [this](bool done, const QString &message) {
                setBusy(false);
                if (!done)
                    return showStatus(message, true);
                emit saved(m_path);
                accept();
            });
    refresh();
}

void OnlineTerrainRasterDialog::reject()
{
    m_raster.cancel();
    QDialog::reject();
}

MapExtent OnlineTerrainRasterDialog::area() const
{
    if (m_area->currentData().toInt() == ViewArea)
        return m_context.view;
    const auto grown = [this](double by) {
        const MapExtent &e = m_context.model;
        return MapExtent(e.xMin() - by, e.yMin() - by, e.xMax() + by, e.yMax() + by);
    };
    // Map units in a meter on the ground at the model, which may be a single point.
    const scene::OnlineRasterPlan here =
        scene::planOnlineRaster(grown(1.0 / m_frame.metersPerUnit()), m_frame, 0);
    if (!(here.cellMeters > 0.0))
        return m_context.model;
    const double meters =
        std::max(1.0, m_margin->value() * (m_context.metric ? 1.0 : core::units::kFtToM));
    return grown(meters * here.cell / here.cellMeters);
}

void OnlineTerrainRasterDialog::refresh()
{
    m_margin->setEnabled(m_area->currentData().toInt() == ModelArea);
    const MapExtent where = area();
    for (int i = 0; i < m_detail->count(); ++i) {
        const int zoom = m_detail->itemData(i).toInt();
        const scene::OnlineRasterPlan plan = scene::planOnlineRaster(where, m_frame, zoom);
        const QString cells = QString::number(plan.cellMeters, 'f', plan.cellMeters < 10.0 ? 1 : 0);
        m_detail->setItemText(i, i == 0 ? tr("%1 m cells, worldwide").arg(cells)
                                        : tr("%1 m cells, where available").arg(cells));
        if (i == m_detail->currentIndex())
            m_plan = plan;
    }
    m_size->setText(m_plan.problem.isEmpty() ? tr("%L1 × %L2 cells, %n tile(s) to download.",
                                                  nullptr, int(m_plan.tiles.size()))
                                                   .arg(m_plan.columns)
                                                   .arg(m_plan.rows)
                                             : m_plan.problem);
    m_size->setStyleSheet(m_plan.problem.isEmpty() ? QString() : theme::errorTextStyle());
    m_save->setEnabled(m_plan.problem.isEmpty());
    showStatus({}, false);
}

void OnlineTerrainRasterDialog::save()
{
    QString name = QDir::fromNativeSeparators(m_pathEdit->text().trimmed());
    if (name.isEmpty())
        return showStatus(tr("Choose a file."), true);
    if (QFileInfo(name).suffix().isEmpty())
        name += QStringLiteral(".tif");
    m_path = QDir::cleanPath(QDir(m_context.folder).absoluteFilePath(name));
    setBusy(true);
    showStatus(tr("Downloading from Mapterhorn…"), false);
    m_raster.start(m_plan, m_context.wkt,
                   m_add->value() * (m_context.metric ? 1.0 : core::units::kFtToM), m_path);
}

void OnlineTerrainRasterDialog::setBusy(bool busy)
{
    m_choices->setEnabled(!busy);
    m_save->setEnabled(!busy);
    m_progress->setValue(0);
    m_progress->setVisible(busy);
}

void OnlineTerrainRasterDialog::showStatus(const QString &text, bool isError)
{
    m_status->setText(text);
    m_status->setStyleSheet(isError ? theme::errorTextStyle() : QString());
}

} // namespace openswmmvis::ui
