// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QWidget>
#include "ui/pages/BasePage.h"

class MinecraftInstance;
class QCheckBox;
class QLabel;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QRadioButton;
class QTreeWidget;
class QGroupBox;

// Edit Instance > Sync: whether this instance syncs, what parts, and playtime per PC.
class InstanceSyncPage : public QWidget, public BasePage {
    Q_OBJECT
   public:
    explicit InstanceSyncPage(MinecraftInstance* inst, QWidget* parent = nullptr);
    QString displayName() const override { return tr("Sync"); }
    QIcon icon() const override;
    QString id() const override { return "sync"; }
    QString helpPage() const override { return "Sync"; }
    bool apply() override;
    void openedImpl() override;

   private:
    void load();
    void refreshState();
    void updateEnabled();

    MinecraftInstance* m_inst;
    QLabel* m_state;
    QCheckBox* m_linked;
    QGroupBox* m_what;
    QList<QCheckBox*> m_cats;
    QList<QCheckBox*> m_caches;
    QCheckBox* m_saves;
    QRadioButton* m_allWorlds;
    QRadioButton* m_someWorlds;
    QListWidget* m_worlds;
    QPlainTextEdit* m_custom;
    QTreeWidget* m_playtime;
    QLabel* m_playtimeTotal;
    QPushButton* m_syncNow;
    QPushButton* m_resolve;
};
