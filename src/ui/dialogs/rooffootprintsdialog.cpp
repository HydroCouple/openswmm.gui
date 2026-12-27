/**
 * @file      rooffootprintsdialog.cpp
 * @brief     Create one roof subcatchment per building polygon.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/dialogs/rooffootprintsdialog.h"

#include "core/swmmidentifier.h"
#include "core/swmmunits.h"
#include "feature/footprints.h"
#include "layers/gisvectorlayer.h"
#include "layers/roofdelivery.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "map/mapundostack.h"
#include "map/objectdefaultsapplier.h"
#include "map/spatialreferencesystem.h"

#include <openswmm/engine/openswmm_gages.h>
#include <openswmm/engine/openswmm_subcatchments.h>

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSet>
#include <QVBoxLayout>

#include <ogrsf_frmts.h>

#include <cmath>

namespace swmmunits = openswmmvis::core::units;

namespace openswmmvis::ui
{
namespace
{
struct Roof {
    QString name;
    QVector<QPointF> outline;
    double area = 0;  ///< Model area units.
    double width = 0; ///< Model length units.
};

struct RoofSettings {
    QString gage;
    double slope = 0, roughness = 0, storage = 0;
};

/// Add every roof, or remove them all, in one bulk edit.
class AddRoofsCommand : public QUndoCommand
{
public:
    AddRoofsCommand(SWMMModelLayer *model, QVector<Roof> roofs, RoofSettings settings)
        : QUndoCommand(QObject::tr("Create %n roof subcatchment(s)", nullptr, int(roofs.size()))),
          m_model(model), m_roofs(std::move(roofs)), m_settings(std::move(settings))
    {
    }

    void redo() override
    {
        if (!m_model || !m_model->engine())
            return;
        {
            SWMMModelLayer::BulkEdit bulk(m_model);
            ObjectDefaultsApplier::BatchScope defaults;
            SWMM_Engine engine = m_model->engine();
            const int gage = swmm_gage_index(engine, m_settings.gage.toUtf8().constData());
            const DataObjectRef outlet = roof::cellsOutlet(engine, m_model);
            m_added.clear();
            for (const Roof &roof : std::as_const(m_roofs)) {
                int i = -1;
                if (!m_model->applySubcatchAdd(roof.name, roof.outline, &i))
                    continue;
                m_added.append(roof.name);
                ObjectDefaultsApplier::applySubcatchDefaults(engine, i, /*skipArea*/ true);
                swmm_subcatch_set_area(engine, i, roof.area);
                swmm_subcatch_set_width(engine, i, roof.width);
                swmm_subcatch_set_slope(engine, i, m_settings.slope);
                swmm_subcatch_set_imperv_pct(engine, i, 100);
                swmm_subcatch_set_n_imperv(engine, i, m_settings.roughness);
                swmm_subcatch_set_ds_imperv(engine, i, m_settings.storage);
                swmm_subcatch_set_gage(engine, i, gage);
                roof::writeOutlet(engine, i, outlet);
            }
        }
        m_model->markEdited();
    }

    void undo() override
    {
        if (!m_model || !m_model->engine())
            return;
        {
            SWMMModelLayer::BulkEdit bulk(m_model);
            for (qsizetype i = m_added.size() - 1; i >= 0; --i)
                m_model->rollbackTailSubcatchAdd(m_added[i]);
        }
        m_model->markEdited();
    }

    [[nodiscard]] QStringList added() const { return m_added; }

private:
    QPointer<SWMMModelLayer> m_model;
    QVector<Roof> m_roofs;
    RoofSettings m_settings;
    QStringList m_added;
};

QDoubleSpinBox *spin(double value, double maximum, int decimals, QWidget *parent)
{
    auto *box = new QDoubleSpinBox(parent);
    box->setRange(0, maximum);
    box->setDecimals(decimals);
    box->setValue(value);
    return box;
}
} // namespace

RoofFootprintsDialog::RoofFootprintsDialog(SWMMModelLayer *model, MapCanvas *canvas,
                                           QWidget *parent)
    : QDialog(parent), m_model(model), m_canvas(canvas)
{
    setWindowTitle(tr("Create Roof Subcatchments from Buildings"));
    setObjectName(QStringLiteral("RoofFootprintsDialog"));
    const bool si = m_model && openswmmvis::roof::isMetric(m_model->engine());

    auto *lay = new QVBoxLayout(this);
    auto *intro = new QLabel(tr("Makes one subcatchment per building polygon. Each is fully "
                                "impervious and delivers its runoff to the 2D mesh cells around "
                                "the building. Leave the same buildings out of the mesh: in the "
                                "mesh dialog, use this layer as Building (hole)."),
                             this);
    intro->setWordWrap(true);
    lay->addWidget(intro);

    auto *form = new QFormLayout;
    m_layer = new QComboBox(this);
    m_layer->setObjectName(QStringLiteral("roofLayer"));
    if (m_canvas)
        for (auto *layer : m_canvas->layers())
            if (auto *vector = qobject_cast<GISVectorLayer *>(layer)) {
                const auto type = vector->ogrLayer()
                                      ? wkbFlatten(vector->ogrLayer()->GetGeomType())
                                      : wkbUnknown;
                if (type == wkbPolygon || type == wkbMultiPolygon || type == wkbUnknown)
                    m_layer->addItem(vector->name(), QVariant::fromValue(vector));
            }
    form->addRow(tr("&Building layer:"), m_layer);
    m_nameField = new QComboBox(this);
    m_nameField->setObjectName(QStringLiteral("roofNameField"));
    form->addRow(tr("&Name from:"), m_nameField);
    m_prefix = new QLineEdit(QStringLiteral("Roof"), this);
    m_prefix->setObjectName(QStringLiteral("roofPrefix"));
    m_prefix->setToolTip(tr("Used where the building has no usable name."));
    form->addRow(tr("Name &prefix:"), m_prefix);
    m_gage = new QComboBox(this);
    m_gage->setObjectName(QStringLiteral("roofGage"));
    if (m_model && m_model->engine())
        for (int i = 0, n = swmm_gage_count(m_model->engine()); i < n; ++i)
            m_gage->addItem(QString::fromUtf8(swmm_gage_id(m_model->engine(), i)));
    form->addRow(tr("Rain &gage:"), m_gage);
    m_slope = spin(1, 1000, 3, this);
    m_slope->setSuffix(tr(" %"));
    form->addRow(tr("&Slope:"), m_slope);
    m_roughness = spin(0.012, 10, 4, this);
    form->addRow(tr("Manning's &n:"), m_roughness);
    m_storage = spin(si ? 1.0 : 0.05, 1000, 3, this);
    m_storage->setSuffix(si ? tr(" mm") : tr(" in"));
    form->addRow(tr("&Depression storage:"), m_storage);
    lay->addLayout(form);
    auto *width = new QLabel(tr("Area comes from each polygon, without its courtyards. Width is "
                                "the square root of the area; change it afterwards if a roof "
                                "drains along its long side."),
                             this);
    width->setWordWrap(true);
    lay->addWidget(width);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_create = buttons->addButton(tr("&Create"), QDialogButtonBox::AcceptRole);
    lay->addWidget(buttons);
    connect(m_layer, &QComboBox::currentIndexChanged, this, [this] { refreshFields(); });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_create, &QPushButton::clicked, this, [this] {
        QString error;
        const QStringList names = create(&error);
        if (names.isEmpty()) {
            QMessageBox::warning(this, windowTitle(), error);
            return;
        }
        QMessageBox::information(
            this, windowTitle(),
            tr("Created %n roof subcatchment(s).", nullptr, int(names.size())) +
                (m_note.isEmpty() ? QString() : QStringLiteral("\n\n") + m_note));
        accept();
    });
    refreshFields();
}

GISVectorLayer *RoofFootprintsDialog::source() const
{
    return m_layer->currentData().value<GISVectorLayer *>();
}

void RoofFootprintsDialog::refreshFields()
{
    m_nameField->clear();
    m_nameField->addItem(tr("(prefix and number)"), QString());
    if (auto *layer = source())
        for (const QString &field : layer->fieldNames())
            m_nameField->addItem(field, field);
    QString missing;
    if (!source())
        missing = tr("Add a polygon layer of the buildings first.");
    else if (m_gage->count() == 0)
        missing = tr("The model has no rain gage. Add one first.");
    m_create->setEnabled(missing.isEmpty());
    m_create->setToolTip(missing);
}

QStringList RoofFootprintsDialog::create(QString *error)
{
    m_note.clear();
    const auto fail = [error](const QString &text) {
        if (error)
            *error = text;
        return QStringList();
    };
    auto *layer = source();
    if (!layer || !m_model || !m_model->engine() || !m_canvas)
        return fail(tr("Choose a building layer."));
    if (m_gage->currentText().isEmpty())
        return fail(tr("The model has no rain gage. Add one first."));
    const auto *srs = m_model->srs();
    if (srs && srs->isGeographic())
        return fail(m_model->crsAssigned()
                        ? tr("The model is in degrees, so roof areas cannot be measured. Set a "
                             "projected coordinate system first.")
                        : tr("The model has no coordinate system. Set a projected one first."));
    // A model in local coordinates has no place on the Earth, so a layer in a real-world
    // system cannot be laid over it. Say what to do, as for a model with no system at all.
    if (srs && srs->isLocal() && layer->srs() && !layer->srs()->isLocal())
        return fail(tr("The model has no coordinate system. Set a projected one first."));

    QVector<feature::Footprint> footprints;
    QString problem;
    if (!feature::readFootprints({layer->filePath(), layer->ogrLayerName(),
                                  layer->srs() ? layer->srs()->toWkt() : QString(),
                                  m_nameField->currentData().toString()},
                                 srs ? srs->toWkt() : QString(), &footprints, &problem))
        return fail(problem);

    SWMM_Engine engine = m_model->engine();
    QSet<QString> taken;
    for (int i = 0, n = swmm_subcatch_count(engine); i < n; ++i)
        taken.insert(QString::fromUtf8(swmm_subcatch_id(engine, i)).toUpper());
    const QString prefix = isValidSwmmIdentifier(m_prefix->text().trimmed())
                               ? m_prefix->text().trimmed()
                               : QStringLiteral("Roof");
    // The layer was read into the model's coordinate system, whose unit need not be the model's.
    const bool si = openswmmvis::roof::isMetric(engine);
    const double toMeters = srs ? srs->linearUnitsToMetres() : si ? 1.0 : swmmunits::kFtToM;
    const double toLength = si ? toMeters : toMeters * swmmunits::kMToFt;
    const double perArea = si ? swmmunits::kM2PerHectare : swmmunits::kFt2PerAcre;
    QVector<Roof> roofs;
    int number = 0, skipped = 0;
    for (const auto &footprint : std::as_const(footprints)) {
        if (!(footprint.area > 0) || footprint.outline.size() < 4) {
            ++skipped;
            continue;
        }
        const bool named = isValidSwmmIdentifier(footprint.name);
        QString name = footprint.name;
        if (!named)
            do
                name = QStringLiteral("%1%2").arg(prefix).arg(++number);
            while (taken.contains(name.toUpper()));
        else
            for (int k = 2; taken.contains(name.toUpper()); ++k)
                name = QStringLiteral("%1_%2").arg(footprint.name).arg(k);
        taken.insert(name.toUpper());
        const double area = footprint.area * toLength * toLength;
        roofs.append({name, footprint.outline, area / perArea, std::sqrt(area)});
    }
    if (roofs.isEmpty())
        return fail(tr("The layer has no polygons."));
    auto *command = new AddRoofsCommand(m_model, roofs,
                                        {m_gage->currentText(), m_slope->value(),
                                         m_roughness->value(), m_storage->value()});
    QStringList names;
    if (QUndoStack *stack = m_canvas->undoStack()) {
        stack->push(command);
        names = command->added();
    } else {
        command->redo();
        names = command->added();
        delete command;
    }
    if (skipped > 0)
        m_note = tr("Left out %n empty polygon(s).", nullptr, skipped);
    if (names.isEmpty())
        return fail(tr("The engine refused the new subcatchments."));
    return names;
}

} // namespace openswmmvis::ui
