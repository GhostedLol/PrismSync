// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QHash>
#include <QSet>
#include <QString>

#include "Manifest.h"

namespace Sync {

// Finds Prism's packwiz metadata (<folder>/.index/*.pw.toml) for mods, resource
// packs and shaders, so the cloud stores a download link instead of the file.
class ModResolver {
   public:
    explicit ModResolver(QString instanceRoot);

    // For each mods/packs entry with valid metadata whose hash matches the file on
    // disk, sets entry.download. Files without metadata keep an empty download ref.
    void resolve(Manifest& m);

    // Verify `data` against a download reference's own hash.
    static bool verify(const DownloadRef& ref, const QByteArray& data);
    static QString hashFile(const QString& path, const QString& format);
    // File names that Prism metadata in <folderPath>/.index describes.
    static QSet<QString> describedFiles(const QString& folderPath);

   private:
    struct Meta {
        DownloadRef ref;
    };
    void loadFolder(const QString& relFolder);
    QString m_root;
    QHash<QString, Meta> m_byFile;  // "<relFolder>/<filename>" -> metadata
    QSet<QString> m_loaded;
};

}  // namespace Sync
