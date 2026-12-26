/**
 * @file      culvertcodeeditbutton.cpp
 * @brief     The conduit "Culvert Code" Property Browser cell: a "label — Edit…" button that opens
 *            the culvert code chooser.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/properties/culvertcodeeditbutton.h"

#include "layers/swmmmodellayer.h"
#include "ui/dialogs/culvertcodedialog.h"
#include "ui/properties/culvertcodes.h"

#include <openswmm/engine/openswmm_links.h>

#include <QHBoxLayout>
#include <QPushButton>

CulvertCodeEditButton::CulvertCodeEditButton(QWidget *parent)
    : QWidget(parent), m_btn(new QPushButton(this))
{
    auto *lay = new QHBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    lay->addWidget(m_btn);
    setFocusProxy(m_btn);

    connect(m_btn, &QPushButton::clicked, this, &CulvertCodeEditButton::onClicked);
    refreshLabel();
}

void CulvertCodeEditButton::setValue(const CulvertCodeRef &ref)
{
    m_ref = ref;
    m_owner = ref.layer;
    refreshLabel();
}

void CulvertCodeEditButton::refreshLabel()
{
    m_btn->setText(tr("%1 — Edit…").arg(culvertCodeLabel(m_ref.code)));
}

void CulvertCodeEditButton::onClicked()
{
    if (!m_ref.engine || m_ref.linkName.isEmpty())
        return;
    const int idx = swmm_link_index(m_ref.engine, m_ref.linkName.toUtf8().constData());
    if (idx < 0)
        return;

    int code = m_ref.code;
    {
        openswmmvis::ui::CulvertCodeDialog dialog(
            m_ref.code, openswmmvis::ui::culvertConduitOf(m_ref.engine, idx), this);
        if (dialog.exec() != QDialog::Accepted)
            return;
        code = dialog.selectedCode();
    }
    if (code == m_ref.code || (m_ref.layer && !m_owner))
        return;

    if (m_ref.layer)
        m_ref.layer->applyLinkCulvertCode(idx, code); // MVC refresh path
    else
        swmm_link_set_culvert_code(m_ref.engine, idx, code);
    m_ref.code = code;
    refreshLabel();
    emit valueChanged();
}
