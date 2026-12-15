// SPDX-License-Identifier: GPL-3.0-only
// PrismSync: playtime broken down by instance, server, world, PC, day and more.
#pragma once
#include <QDialog>
#include <QWidget>

#include "sync/PlaytimeData.h"

class QComboBox;
class QLabel;
class QTabWidget;
class QTreeWidget;
class QPushButton;
class BaseInstance;

class PlaytimeStatsWidget : public QWidget {
    Q_OBJECT
   public:
    // With an instance, the page shows only that instance and hides the instance picker.
    explicit PlaytimeStatsWidget(BaseInstance* only = nullptr, QWidget* parent = nullptr);
    void selectInstance(const QString& uuid);

   public slots:
    void reload();

   protected:
    void showEvent(QShowEvent* e) override;

   private:
    void render();
    void fillRows(QTreeWidget* tree, const QList<Sync::StatRow>& rows, qint64 total, bool showDetail, bool showLongest);
    void fillSessions();
    QTreeWidget* makeTree(const QStringList& headers);

    BaseInstance* m_only;
    PlaytimeData m_data;
    QComboBox* m_instance = nullptr;
    QComboBox* m_period;
    QPushButton* m_refresh;
    QLabel* m_summary;
    QLabel* m_split;
    QLabel* m_note;
    QTabWidget* m_tabs;
    QTreeWidget* m_servers;
    QTreeWidget* m_worlds;
    QTreeWidget* m_instances = nullptr;
    QTreeWidget* m_devices;
    QTreeWidget* m_days;
    QTreeWidget* m_weeks;
    QTreeWidget* m_hours;
    QTreeWidget* m_weekdays;
    QTreeWidget* m_versions;
    QTreeWidget* m_sessions;
    Sync::PlaytimeReport m_report;
};

class PlaytimeStatsDialog : public QDialog {
    Q_OBJECT
   public:
    explicit PlaytimeStatsDialog(QWidget* parent = nullptr, const QString& instanceUuid = {});
};
