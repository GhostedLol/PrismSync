// SPDX-License-Identifier: GPL-3.0-only
#include "InstancePlaytimePage.h"

#include <QIcon>
#include <QVBoxLayout>

#include "ui/widgets/PlaytimeStatsWidget.h"

InstancePlaytimePage::InstancePlaytimePage(BaseInstance* inst, QWidget* parent) : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    m_stats = new PlaytimeStatsWidget(inst, this);
    layout->addWidget(m_stats);
}

QIcon InstancePlaytimePage::icon() const
{
    return QIcon::fromTheme("status-running");
}

void InstancePlaytimePage::openedImpl()
{
    m_stats->reload();
}
