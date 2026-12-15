// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QWidget>
#include "ui/pages/BasePage.h"

class BaseInstance;
class PlaytimeStatsWidget;

// Edit Instance > Playtime: where this instance's play time went.
class InstancePlaytimePage : public QWidget, public BasePage {
    Q_OBJECT
   public:
    explicit InstancePlaytimePage(BaseInstance* inst, QWidget* parent = nullptr);
    QString displayName() const override { return tr("Playtime"); }
    QIcon icon() const override;
    QString id() const override { return "playtime"; }
    QString helpPage() const override { return "Playtime"; }
    void openedImpl() override;

   private:
    PlaytimeStatsWidget* m_stats;
};
