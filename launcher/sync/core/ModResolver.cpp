// SPDX-License-Identifier: GPL-3.0-only
#include "ModResolver.h"

#include <MurmurHash2.h>
#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <toml++/toml.h>

namespace Sync {

namespace {
class DeviceReader : public Murmur2::Reader {
   public:
    explicit DeviceReader(QIODevice* d) : m_d(d) {}
    int read(char* s, int n) override { return (int)m_d->read(s, n); }
    bool eof() override { return m_d->atEnd(); }
    void goToBeginning() override { m_d->seek(0); }

   private:
    QIODevice* m_d;
};

QString hashDevice(QIODevice* dev, const QString& format)
{
    if (format == "murmur2") {
        DeviceReader r(dev);
        auto filter = [](char c) { return c == 9 || c == 10 || c == 13 || c == 32; };
        return QString::number(Murmur2::hash(&r, 4 * MiB, filter));
    }
    QCryptographicHash::Algorithm alg;
    if (format == "sha1")
        alg = QCryptographicHash::Sha1;
    else if (format == "sha256")
        alg = QCryptographicHash::Sha256;
    else if (format == "sha512")
        alg = QCryptographicHash::Sha512;
    else if (format == "md5")
        alg = QCryptographicHash::Md5;
    else
        return {};
    QCryptographicHash h(alg);
    h.addData(dev);
    return QString::fromLatin1(h.result().toHex());
}
}  // namespace

ModResolver::ModResolver(QString instanceRoot) : m_root(std::move(instanceRoot)) {}

QString ModResolver::hashFile(const QString& path, const QString& format)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return hashDevice(&f, format);
}

bool ModResolver::verify(const DownloadRef& ref, const QByteArray& data)
{
    QByteArray copy = data;
    QBuffer b(&copy);
    b.open(QIODevice::ReadOnly);
    auto h = hashDevice(&b, ref.hashFormat);
    return !h.isEmpty() && h.compare(ref.hash, Qt::CaseInsensitive) == 0;
}

void ModResolver::loadFolder(const QString& relFolder)
{
    if (m_loaded.contains(relFolder))
        return;
    m_loaded.insert(relFolder);
    QDir idx(m_root + "/" + relFolder + "/.index");
    if (!idx.exists())
        return;
    for (const auto& name : idx.entryList({ "*.pw.toml" }, QDir::Files)) {
        try {
            auto table = toml::parse_file(idx.absoluteFilePath(name).toStdString());
            auto fname = QString::fromStdString(table["filename"].value_or(std::string()));
            if (fname.isEmpty())
                continue;
            Meta m;
            m.ref.url = QString::fromStdString(table["download"]["url"].value_or(std::string()));
            m.ref.hashFormat = QString::fromStdString(table["download"]["hash-format"].value_or(std::string()));
            m.ref.hash = QString::fromStdString(table["download"]["hash"].value_or(std::string()));
            if (auto mr = table["update"]["modrinth"]; mr) {
                m.ref.provider = "modrinth";
                m.ref.projectId = QString::fromStdString(mr["mod-id"].value_or(std::string()));
                m.ref.fileId = QString::fromStdString(mr["version"].value_or(std::string()));
            } else if (auto cf = table["update"]["curseforge"]; cf) {
                m.ref.provider = "curseforge";
                m.ref.projectId = QString::number(cf["project-id"].value_or(int64_t(0)));
                m.ref.fileId = QString::number(cf["file-id"].value_or(int64_t(0)));
            }
            m_byFile.insert(relFolder + "/" + fname, m);
        } catch (const std::exception&) {
            continue;  // unreadable metadata: the file is just stored as a blob
        }
    }
}

QSet<QString> ModResolver::describedFiles(const QString& folderPath)
{
    QSet<QString> out;
    QDir idx(folderPath + "/.index");
    if (!idx.exists())
        return out;
    for (const auto& name : idx.entryList({ "*.pw.toml" }, QDir::Files)) {
        try {
            auto table = toml::parse_file(idx.absoluteFilePath(name).toStdString());
            auto fname = QString::fromStdString(table["filename"].value_or(std::string()));
            if (!fname.isEmpty())
                out.insert(fname);
        } catch (const std::exception&) {
            continue;
        }
    }
    return out;
}

void ModResolver::resolve(Manifest& m)
{
    for (auto it = m.files.begin(); it != m.files.end(); ++it) {
        FileEntry& e = it.value();
        if (e.category != Category::Mods && e.category != Category::Packs)
            continue;
        if (e.path.contains("/.index/"))
            continue;
        const int slash = e.path.lastIndexOf('/');
        if (slash < 0)
            continue;
        const QString folder = e.path.left(slash);
        // only direct children of mods/, resourcepacks/, shaderpacks/
        if (folder.count('/') != 1)
            continue;
        loadFolder(folder);
        // Prism's metadata names the enabled file; a disabled mod is "<file>.disabled".
        QString key = e.path;
        if (key.endsWith(".disabled"))
            key.chop(9);
        auto meta = m_byFile.constFind(key);
        if (meta == m_byFile.cend() || meta->ref.url.isEmpty() || meta->ref.hash.isEmpty())
            continue;
        const auto local = hashFile(m_root + "/" + e.path, meta->ref.hashFormat);
        if (local.isEmpty() || local.compare(meta->ref.hash, Qt::CaseInsensitive) != 0)
            continue;  // file was changed by hand; store the real file
        e.download = meta->ref;
    }
}

}  // namespace Sync
