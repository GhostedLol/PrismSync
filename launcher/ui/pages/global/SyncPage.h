// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QWidget>
#include "ui/pages/BasePage.h"

class QCheckBox;
class QComboBox;
class QLineEdit;
class QLabel;
class QStackedWidget;
class QTreeWidget;
class QPushButton;
class QSpinBox;

// Settings > Sync: storage, this PC, when to sync, defaults, and instances in the cloud.
class SyncPage : public QWidget, public BasePage {
    Q_OBJECT
   public:
    explicit SyncPage(QWidget* parent = nullptr);
    QString displayName() const override { return tr("Sync"); }
    QIcon icon() const override;
    QString id() const override { return "sync-settings"; }
    QString helpPage() const override { return "Sync"; }
    bool apply() override;
    void retranslate() override {}
    void openedImpl() override;

   private:
    void load();
    bool saveSecret();
    void testConnection();
    void fillCloudList();
    void updateProviderFields();
    void freeUpSpace();

    QCheckBox* m_enabled;
    QComboBox* m_provider;
    QStackedWidget* m_providerStack;
    QLineEdit* m_koofrEmail;
    QLineEdit* m_koofrPassword;
    QLineEdit* m_koofrUrl;
    QLineEdit* m_davUrl;
    QLineEdit* m_davUser;
    QLineEdit* m_davPassword;
    QLineEdit* m_folderPath;
    QLineEdit* m_rootFolder;
    QLabel* m_secretInfo;
    QLabel* m_testResult;
    QLineEdit* m_deviceName;
    QCheckBox* m_onStartup;
    QCheckBox* m_beforeLaunch;
    QCheckBox* m_afterExit;
    QCheckBox* m_linkNew;
    QCheckBox* m_syncMemory;
    QCheckBox* m_modLinks;
    QList<QCheckBox*> m_defaultCats;
    QTreeWidget* m_cloudList;
    QLabel* m_cloudInfo;
};
