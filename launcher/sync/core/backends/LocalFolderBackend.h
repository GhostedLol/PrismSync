// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "CloudBackend.h"

namespace Sync {

// Stores everything in a folder on disk. Used by tests, and works with any
// folder that another tool already syncs (a mounted drive, Syncthing, ...).
class LocalFolderBackend : public CloudBackend {
   public:
    explicit LocalFolderBackend(QString rootPath);

    QString kind() const override { return "local"; }
    QString describe() const override;
    Result connect() override;
    Result list(const QString& dir, QList<RemoteEntry>& out) override;
    Result stat(const QString& path, RemoteEntry& out) override;
    Result get(const QString& path, QByteArray& out) override;
    Result put(const QString& path, const QByteArray& data, const QString* expectedEtag = nullptr, QString* newEtag = nullptr) override;
    Result remove(const QString& path) override;
    QuotaInfo quota() override;
    std::unique_ptr<CloudBackend> clone() const override;

   private:
    QString abs(const QString& rel) const;
    QString m_root;
};

}  // namespace Sync
