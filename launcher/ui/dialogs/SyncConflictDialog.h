// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QDialog>
#include <QHash>

#include "sync/core/SyncPlanner.h"

class QButtonGroup;

// PrismSync: asks which copy to keep when a file or world changed on two PCs.
class SyncConflictDialog : public QDialog {
    Q_OBJECT
   public:
    SyncConflictDialog(const QString& instanceName, const Sync::SyncPlan& plan, const QString& otherDevice, QWidget* parent = nullptr);
    QHash<QString, Sync::Choice> choices() const;

   private:
    struct Row {
        QString key;
        QButtonGroup* group;
    };
    QList<Row> m_rows;
};
