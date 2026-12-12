// SPDX-License-Identifier: GPL-3.0-only
#include "SyncSecrets.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include "BuildConfig.h"

#if defined(Q_OS_WIN)
#include <windows.h>
#include <wincred.h>
#elif defined(PRISMSYNC_HAVE_KEYCHAIN)
#include <QEventLoop>
#include <qt6keychain/keychain.h>
#endif

namespace SyncSecrets {

namespace {
[[maybe_unused]] QString serviceName() { return BuildConfig.LAUNCHER_NAME + " Sync"; }

#if !defined(Q_OS_WIN)
// Fallback store: data folder, readable by this user only.
QString fallbackPath() { return QDir::current().absoluteFilePath("sync-secrets.json"); }
QJsonObject readFallback()
{
    QFile f(fallbackPath());
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(f.readAll()).object();
}
bool writeFallback(const QJsonObject& o)
{
    QSaveFile f(fallbackPath());
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    f.write(QJsonDocument(o).toJson());
    return f.commit();
}
#endif

#if defined(PRISMSYNC_HAVE_KEYCHAIN) && !defined(Q_OS_WIN)
bool keychainWorks()
{
    static int state = -1;  // probe once per run
    if (state < 0) {
        QKeychain::ReadPasswordJob job(serviceName());
        job.setAutoDelete(false);
        job.setKey("__probe__");
        QEventLoop loop;
        QObject::connect(&job, &QKeychain::Job::finished, &loop, &QEventLoop::quit);
        job.start();
        loop.exec();
        state = (job.error() == QKeychain::NoError || job.error() == QKeychain::EntryNotFound) ? 1 : 0;
    }
    return state == 1;
}
#endif
}  // namespace

bool isEncrypted()
{
#if defined(Q_OS_WIN)
    return true;
#elif defined(PRISMSYNC_HAVE_KEYCHAIN)
    return keychainWorks();
#else
    return false;
#endif
}

QString storageDescription()
{
#if defined(Q_OS_WIN)
    return QCoreApplication::translate("SyncSecrets", "Windows Credential Manager");
#else
    if (isEncrypted())
        return QCoreApplication::translate("SyncSecrets", "your system keyring");
    return QCoreApplication::translate("SyncSecrets", "a private file in the data folder (no keyring found)");
#endif
}

bool store(const QString& account, const QString& secret, QString* error)
{
#if defined(Q_OS_WIN)
    const std::wstring target = (serviceName() + "/" + account).toStdWString();
    const QByteArray blob = secret.toUtf8();
    CREDENTIALW cred{};
    cred.Type = CRED_TYPE_GENERIC;
    cred.TargetName = const_cast<LPWSTR>(target.c_str());
    cred.CredentialBlobSize = static_cast<DWORD>(blob.size());
    cred.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<char*>(blob.constData()));
    cred.Persist = CRED_PERSIST_LOCAL_MACHINE;
    if (!CredWriteW(&cred, 0)) {
        if (error)
            *error = QCoreApplication::translate("SyncSecrets", "Windows refused to save the password (error %1)").arg(GetLastError());
        return false;
    }
    return true;
#else
#if defined(PRISMSYNC_HAVE_KEYCHAIN)
    if (keychainWorks()) {
        QKeychain::WritePasswordJob job(serviceName());
        job.setAutoDelete(false);
        job.setKey(account);
        job.setTextData(secret);
        QEventLoop loop;
        QObject::connect(&job, &QKeychain::Job::finished, &loop, &QEventLoop::quit);
        job.start();
        loop.exec();
        if (job.error() == QKeychain::NoError)
            return true;
        if (error)
            *error = job.errorString();
        return false;
    }
#endif
    auto o = readFallback();
    o[account] = secret;
    if (!writeFallback(o)) {
        if (error)
            *error = QCoreApplication::translate("SyncSecrets", "Couldn't write the password file");
        return false;
    }
    return true;
#endif
}

QString load(const QString& account, bool* found)
{
    if (found)
        *found = false;
#if defined(Q_OS_WIN)
    const std::wstring target = (serviceName() + "/" + account).toStdWString();
    PCREDENTIALW cred = nullptr;
    if (!CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &cred))
        return {};
    QString s = QString::fromUtf8(reinterpret_cast<const char*>(cred->CredentialBlob), cred->CredentialBlobSize);
    CredFree(cred);
    if (found)
        *found = true;
    return s;
#else
#if defined(PRISMSYNC_HAVE_KEYCHAIN)
    if (keychainWorks()) {
        QKeychain::ReadPasswordJob job(serviceName());
        job.setAutoDelete(false);
        job.setKey(account);
        QEventLoop loop;
        QObject::connect(&job, &QKeychain::Job::finished, &loop, &QEventLoop::quit);
        job.start();
        loop.exec();
        if (job.error() == QKeychain::NoError) {
            if (found)
                *found = true;
            return job.textData();
        }
        return {};
    }
#endif
    auto o = readFallback();
    if (!o.contains(account))
        return {};
    if (found)
        *found = true;
    return o.value(account).toString();
#endif
}

void remove(const QString& account)
{
#if defined(Q_OS_WIN)
    const std::wstring target = (serviceName() + "/" + account).toStdWString();
    CredDeleteW(target.c_str(), CRED_TYPE_GENERIC, 0);
#else
#if defined(PRISMSYNC_HAVE_KEYCHAIN)
    if (keychainWorks()) {
        QKeychain::DeletePasswordJob job(serviceName());
        job.setAutoDelete(false);
        job.setKey(account);
        QEventLoop loop;
        QObject::connect(&job, &QKeychain::Job::finished, &loop, &QEventLoop::quit);
        job.start();
        loop.exec();
    }
#endif
    auto o = readFallback();
    if (o.contains(account)) {
        o.remove(account);
        writeFallback(o);
    }
#endif
}

}  // namespace SyncSecrets
