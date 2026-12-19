/**
 * @file      sectionstatusstrip.cpp
 * @brief     The section geometry editor's status strip (issue #15).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/sectionview/sectionstatusstrip.h"

#include "sectiongeometry/sectiongeometryprovider.h"
#include "ui/theme/themehelpers.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QVBoxLayout>

#include <algorithm>

namespace openswmmvis::sectionview
{

namespace
{
constexpr int kPiecesExhausted = 5; ///< swmm_xsect_validate_boundary's over-budget code.
}

SectionStatusStrip::SectionStatusStrip(QWidget *parent) : QWidget(parent)
{
    m_pieces = new QProgressBar(this);
    m_pieces->setObjectName(QStringLiteral("sectionPiecesMeter"));
    m_pieces->setAccessibleName(tr("Pieces used by the compiled section"));
    m_pieces->setToolTip(tr("The engine compiles the section into pieces; it has a fixed budget."));
    m_pieces->setTextVisible(false);
    m_pieces->setFixedSize(96, 8);
    m_piecesText = new QLabel(this);
    m_piecesText->setObjectName(QStringLiteral("sectionPiecesText"));
    m_piecesText->setAccessibleName(tr("Pieces used"));

    m_full = new QLabel(this);
    m_full->setObjectName(QStringLiteral("sectionFullValues"));
    m_full->setAccessibleName(tr("Full section values"));
    m_full->setTextInteractionFlags(Qt::TextSelectableByMouse);

    m_message = new QLabel(this);
    m_message->setObjectName(QStringLiteral("sectionValidationMessage"));
    m_message->setAccessibleName(tr("Section problem"));
    m_message->setWordWrap(true);
    m_message->setTextInteractionFlags(Qt::TextSelectableByMouse);

    auto *row = new QHBoxLayout;
    row->addWidget(m_pieces);
    row->addWidget(m_piecesText);
    row->addSpacing(12);
    row->addWidget(m_full, 1);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addLayout(row);
    layout->addWidget(m_message);

    refresh_();
}

SectionStatusStrip::~SectionStatusStrip() = default;

void SectionStatusStrip::setProvider(sectiongeometry::SectionSource *provider)
{
    if (m_provider)
        disconnect(m_provider, nullptr, this, nullptr);
    m_provider = provider;
    if (m_provider)
        connect(m_provider, &sectiongeometry::SectionSource::sectionChanged, this,
                &SectionStatusStrip::refresh_);
    refresh_();
}

sectiongeometry::SectionSource *SectionStatusStrip::provider() const noexcept
{
    return m_provider;
}

void SectionStatusStrip::setUnitsSuffix(const QString &suffix)
{
    m_units = suffix;
    refresh_();
}

void SectionStatusStrip::refresh_()
{
    if (!m_provider) {
        m_pieces->show();
        m_piecesText->show();
        m_pieces->setRange(0, 1);
        m_pieces->setValue(0);
        m_pieces->setFormat(tr("No section"));
        m_piecesText->clear();
        m_full->setText(tr("No section."));
        m_message->clear();
        m_message->hide();
        return;
    }
    const sectiongeometry::SectionValidation &v = m_provider->validation();
    // A section without a piece budget (a parametric shape) shows no meter.
    m_pieces->setVisible(v.piecesMax > 0);
    m_piecesText->setVisible(v.piecesMax > 0);
    m_pieces->setRange(0, std::max(1, v.piecesMax));
    if (v.code == kPiecesExhausted) {
        m_pieces->setValue(m_pieces->maximum());
        m_pieces->setFormat(tr("More than %m pieces"));
    } else {
        m_pieces->setValue(std::clamp(v.piecesUsed, 0, m_pieces->maximum()));
        m_pieces->setFormat(tr("%v of %m pieces"));
    }
    m_piecesText->setText(m_pieces->text());

    sectiongeometry::SectionFullProperties full;
    if (m_provider->fullProperties(&full)) {
        const QString len = m_units.isEmpty() ? QString() : QStringLiteral(" ") + m_units;
        const QString area = m_units.isEmpty() ? QString() : len + QStringLiteral("²");
        const auto num = [](double x) { return QString::number(x, 'g', 6); };
        m_full->setText(tr("Full depth %1%2 · Full area %3%4 · Max width %5%2")
                            .arg(num(full.depth), len, num(full.area), area, num(full.maxWidth)));
    } else {
        m_full->setText(tr("No section."));
    }

    if (v.ok()) {
        m_message->clear();
        m_message->hide();
    } else {
        m_message->setText(v.message);
        m_message->setStyleSheet(ui::theme::errorTextStyle());
        m_message->show();
    }
}

} // namespace openswmmvis::sectionview
