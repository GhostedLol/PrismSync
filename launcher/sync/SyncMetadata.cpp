// SPDX-License-Identifier: GPL-3.0-only
#include "SyncMetadata.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>

#include "modplatform/EnsureMetadataTask.h"
#include "sync/core/ModResolver.h"
#include "sync/core/SyncEngine.h"
#include "tasks/SequentialTask.h"

namespace {
constexpr qint64 kRetryAfterMs = 7LL * 24 * 60 * 60 * 1000;

bool isResourceFile(QString name)
{
    if (name.endsWith(".disabled"))
        name.chop(9);
    return name.endsWith(".jar", Qt::CaseInsensitive) || name.endsWith(".zip", Qt::CaseInsensitive) ||
           name.endsWith(".litemod", Qt::CaseInsensitive);
}
}  // namespace

SyncMetadataTask::SyncMetadataTask(QString instanceRoot, QStringList folders)
    : m_root(QDir::cleanPath(std::move(instanceRoot))), m_folders(std::move(folders))
{
    setAbortable(true);
}

QStringList SyncMetadataTask::foldersFor(const QString& gameDir, bool mods, bool packs)
{
    QStringList out;
    if (mods)
        out << gameDir + "/mods";
    if (packs)
        out << gameDir + "/resourcepacks" << gameDir + "/shaderpacks";
    return out;
}

QString SyncMetadataTask::cachePath() const
{
    return Sync::SyncEngine::syncDir(m_root) + "/metadata-lookups.json";
}

bool SyncMetadataTask::abort()
{
    m_aborted = true;
    if (m_current)
        m_current->abort();
    emitAborted();
    return true;
}

void SyncMetadataTask::executeTask()
{
    setStatus(tr("Checking which mods can be downloaded instead of stored"));
    {
        QFile f(cachePath());
        if (f.open(QIODevice::ReadOnly))
            m_cache = QJsonDocument::fromJson(f.readAll()).object();
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (const auto& folder : m_folders) {
        const QString abs = m_root + "/" + folder;
        QDir dir(abs);
        if (!dir.exists())
            continue;
        const auto described = Sync::ModResolver::describedFiles(abs);
        QList<std::shared_ptr<Resource>> todo;
        for (const auto& fi : dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot)) {
            const QString name = fi.fileName();
            if (!isResourceFile(name))
                continue;
            QString enabledName = name;
            if (enabledName.endsWith(".disabled"))
                enabledName.chop(9);
            if (described.contains(enabledName))
                continue;
            const QString key = folder + "/" + name;
            const auto seen = m_cache.value(key).toObject();
            if (seen.value("size").toDouble() == fi.size() && seen.value("mtime").toDouble() == fi.lastModified().toMSecsSinceEpoch() &&
                now - (qint64)seen.value("checked").toDouble() < kRetryAfterMs)
                continue;  // looked up recently and not found
            auto res = std::make_shared<Resource>(fi);
            if (!res->valid() || res->type() == ResourceType::FOLDER)
                continue;
            todo << res;
        }
        if (todo.isEmpty())
            continue;
        m_pending.insert(folder, todo);
        m_steps << Step{ folder, ModPlatform::ResourceProvider::MODRINTH } << Step{ folder, ModPlatform::ResourceProvider::FLAME };
    }
    nextStep();
}

void SyncMetadataTask::nextStep()
{
    if (m_aborted)
        return;
    while (!m_steps.isEmpty() && m_pending.value(m_steps.first().folder).isEmpty())
        m_steps.removeFirst();
    if (m_steps.isEmpty()) {
        finish();
        return;
    }
    const Step step = m_steps.takeFirst();
    auto& pending = m_pending[step.folder];
    QList<Resource*> raw;
    for (const auto& r : pending)
        raw << r.get();
    const QDir indexDir(m_root + "/" + step.folder + "/.index");
    QDir().mkpath(indexDir.absolutePath());

    auto ensure = makeShared<EnsureMetadataTask>(raw, indexDir, step.provider);
    auto found = std::make_shared<QSet<Resource*>>();
    connect(ensure.get(), &EnsureMetadataTask::metadataReady, this, [found](Resource* r) { found->insert(r); });
    auto seq = makeShared<SequentialTask>(tr("Looking up mods"));
    if (ensure->getHashingTask())
        seq->addTask(ensure->getHashingTask());
    seq->addTask(ensure);
    connect(seq.get(), &Task::status, this, [this](const QString& s) { setStatus(s); });
    connect(seq.get(), &Task::failed, this, [this](const QString&) { m_lookupFailed = true; });
    connect(seq.get(), &Task::finished, this, [this, step, found] {
        if (m_aborted)
            return;
        auto& list = m_pending[step.folder];
        for (auto it = list.begin(); it != list.end();) {
            if (found->contains(it->get())) {
                m_identified++;
                it = list.erase(it);
            } else
                ++it;
        }
        m_current.reset();
        nextStep();
    });
    m_current = seq;
    seq->start();
}

void SyncMetadataTask::finish()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (auto it = m_pending.cbegin(); it != m_pending.cend(); ++it)
        for (const auto& r : it.value()) {
            m_unknown++;
            if (m_lookupFailed)
                continue;  // try again next sync
            const auto fi = r->fileinfo();
            m_cache.insert(it.key() + "/" + fi.fileName(),
                           QJsonObject{ { "size", (double)fi.size() },
                                        { "mtime", (double)fi.lastModified().toMSecsSinceEpoch() },
                                        { "checked", (double)now } });
        }
    // forget entries for files that are gone
    for (auto it = m_cache.begin(); it != m_cache.end();) {
        if (!QFileInfo::exists(m_root + "/" + it.key()))
            it = m_cache.erase(it);
        else
            ++it;
    }
    QDir().mkpath(Sync::SyncEngine::syncDir(m_root));
    QSaveFile f(cachePath());
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(m_cache).toJson(QJsonDocument::Compact));
        f.commit();
    }
    emitSucceeded();
}
