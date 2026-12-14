/**
 * @file      sectiondepthscrubber.cpp
 * @brief     Depth slider, spin box and engine readout for the section geometry editor (issue #15).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/sectionview/sectiondepthscrubber.h"

#include "sectiongeometry/sectiongeometryprovider.h"

#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QSignalBlocker>
#include <QSlider>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace openswmmvis::sectionview
{

namespace
{
constexpr int kSliderSteps = 1000;
}

SectionDepthScrubber::SectionDepthScrubber(QWidget *parent) : QWidget(parent)
{
    auto *depthLabel = new QLabel(tr("Depth"), this);
    m_slider = new QSlider(Qt::Horizontal, this);
    m_slider->setObjectName(QStringLiteral("sectionDepthSlider"));
    m_slider->setRange(0, kSliderSteps);
    m_slider->setAccessibleName(tr("Water depth"));
    m_spin = new QDoubleSpinBox(this);
    m_spin->setObjectName(QStringLiteral("sectionDepthSpin"));
    m_spin->setDecimals(4);
    m_spin->setAccessibleName(tr("Water depth value"));
    depthLabel->setBuddy(m_spin);
    m_readout = new QLabel(this);
    m_readout->setObjectName(QStringLiteral("sectionDepthReadout"));
    m_readout->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_readout->setWordWrap(true);

    auto *row = new QHBoxLayout;
    row->addWidget(depthLabel);
    row->addWidget(m_slider, 1);
    row->addWidget(m_spin);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addLayout(row);
    layout->addWidget(m_readout);

    connect(m_slider, &QSlider::valueChanged, this,
            [this](int v) { setDepth(m_fullDepth * v / kSliderSteps); });
    connect(m_spin, &QDoubleSpinBox::valueChanged, this, &SectionDepthScrubber::setDepth);

    refresh_();
}

SectionDepthScrubber::~SectionDepthScrubber() = default;

void SectionDepthScrubber::setProvider(sectiongeometry::SectionGeometryProvider *provider)
{
    if (m_provider)
        disconnect(m_provider, nullptr, this, nullptr);
    m_provider = provider;
    if (m_provider)
        connect(m_provider, &sectiongeometry::SectionGeometryProvider::sectionChanged, this,
                &SectionDepthScrubber::refresh_);
    refresh_();
}

sectiongeometry::SectionGeometryProvider *SectionDepthScrubber::provider() const noexcept
{
    return m_provider;
}

void SectionDepthScrubber::setUnitsSuffix(const QString &suffix)
{
    m_units = suffix;
    m_spin->setSuffix(m_units.isEmpty() ? QString() : QStringLiteral(" ") + m_units);
    updateReadout_();
}

QString SectionDepthScrubber::readoutText() const
{
    return m_readout->text();
}

void SectionDepthScrubber::setDepth(double depth)
{
    if (!std::isfinite(depth))
        return;
    depth = std::clamp(depth, 0.0, m_fullDepth);
    if (depth == m_depth)
        return;
    m_depth = depth;
    syncControls_();
    updateReadout_();
    emit depthChanged(m_depth);
}

void SectionDepthScrubber::syncControls_()
{
    const QSignalBlocker blockSlider(m_slider);
    const QSignalBlocker blockSpin(m_spin);
    m_spin->setRange(0.0, m_fullDepth);
    m_spin->setValue(m_depth);
    m_slider->setValue(m_fullDepth > 0.0 ? int(std::lround(kSliderSteps * m_depth / m_fullDepth))
                                         : 0);
}

void SectionDepthScrubber::refresh_()
{
    sectiongeometry::SectionFullProperties full;
    const bool have = m_provider && m_provider->fullProperties(&full) && full.depth > 0.0;
    setEnabled(have);
    if (!have) {
        updateReadout_();
        return;
    }
    m_fullDepth = full.depth;
    const double previous = m_depth;
    m_depth = std::clamp(m_seeded ? m_depth : 0.5 * m_fullDepth, 0.0, m_fullDepth);
    m_seeded = true;
    syncControls_();
    updateReadout_();
    if (m_depth != previous)
        emit depthChanged(m_depth);
}

void SectionDepthScrubber::updateReadout_()
{
    sectiongeometry::SectionDepthProperties at;
    if (!m_provider) {
        m_readout->setText(tr("No section."));
        return;
    }
    if (!m_provider->propertiesAtDepth(m_depth, &at)) {
        const QString why = m_provider->validation().message;
        m_readout->setText(why.isEmpty() ? tr("No section.") : why);
        return;
    }
    const QString len = m_units.isEmpty() ? QString() : QStringLiteral(" ") + m_units;
    const QString area = m_units.isEmpty() ? QString() : len + QStringLiteral("²");
    const auto num = [](double v) { return QString::number(v, 'g', 6); };
    m_readout->setText(tr("Area %1%2 · Top width %3%4 · Hydraulic radius %5%4")
                           .arg(num(at.area), area, num(at.width), len, num(at.hydraulicRadius)));
}

} // namespace openswmmvis::sectionview
