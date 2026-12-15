// SPDX-License-Identifier: GPL-3.0-only
#include "SyncPage.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QEventLoop>
#include "BuildConfig.h"
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QThread>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "Application.h"
#include "InstanceList.h"
#include "settings/SettingsObject.h"
#include "sync/SyncManager.h"
#include "sync/SyncSecrets.h"
#include "sync/core/CloudCleanup.h"
#include "sync/core/Manifest.h"

using namespace Sync;

namespace {
QWidget* formPage(QFormLayout*& form)
{
    auto* w = new QWidget;
    form = new QFormLayout(w);
    form->setContentsMargins(0, 0, 0, 0);
    return w;
}
QLineEdit* passwordEdit()
{
    auto* e = new QLineEdit;
    e->setEchoMode(QLineEdit::Password);
    e->setPlaceholderText(QObject::tr("(saved, type to change)"));
    return e;
}
}  // namespace

QIcon SyncPage::icon() const
{
    return QIcon::fromTheme("refresh");
}

SyncPage::SyncPage(QWidget* parent) : QWidget(parent)
{
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    outer->addWidget(scroll);
    auto* content = new QWidget;
    scroll->setWidget(content);
    auto* lay = new QVBoxLayout(content);

    m_enabled = new QCheckBox(tr("Sync instances between my PCs"));
    lay->addWidget(m_enabled);

    // Storage
    auto* storage = new QGroupBox(tr("Cloud storage"));
    auto* sl = new QFormLayout(storage);
    m_provider = new QComboBox;
    m_provider->addItem(tr("Koofr"), "koofr");
    m_provider->addItem(tr("WebDAV (Nextcloud and others)"), "webdav");
    m_provider->addItem(tr("Folder (a synced or network folder)"), "folder");
    sl->addRow(tr("Service:"), m_provider);
    m_providerStack = new QStackedWidget;
    {
        QFormLayout* f;
        auto* p = formPage(f);
        m_koofrEmail = new QLineEdit;
        m_koofrPassword = passwordEdit();
        m_koofrUrl = new QLineEdit;
        f->addRow(tr("Email:"), m_koofrEmail);
        f->addRow(tr("App password:"), m_koofrPassword);
        auto* hint = new QLabel(tr("Make an app password in Koofr under Preferences > Password > App passwords. "
                                   "Your normal Koofr password isn't used."));
        hint->setWordWrap(true);
        f->addRow(hint);
        f->addRow(tr("Server:"), m_koofrUrl);
        m_providerStack->addWidget(p);
    }
    {
        QFormLayout* f;
        auto* p = formPage(f);
        m_davUrl = new QLineEdit;
        m_davUrl->setPlaceholderText("https://example.com/remote.php/dav/files/me/");
        m_davUser = new QLineEdit;
        m_davPassword = passwordEdit();
        f->addRow(tr("Address:"), m_davUrl);
        f->addRow(tr("User name:"), m_davUser);
        f->addRow(tr("Password:"), m_davPassword);
        m_providerStack->addWidget(p);
    }
    {
        QFormLayout* f;
        auto* p = formPage(f);
        auto* row = new QHBoxLayout;
        m_folderPath = new QLineEdit;
        auto* browse = new QPushButton(tr("Browse…"));
        row->addWidget(m_folderPath);
        row->addWidget(browse);
        f->addRow(tr("Folder:"), row);
        connect(browse, &QPushButton::clicked, this, [this] {
            const auto dir = QFileDialog::getExistingDirectory(this, tr("Sync folder"), m_folderPath->text());
            if (!dir.isEmpty())
                m_folderPath->setText(dir);
        });
        m_providerStack->addWidget(p);
    }
    sl->addRow(m_providerStack);
    m_rootFolder = new QLineEdit;
    sl->addRow(tr("Folder in the cloud:"), m_rootFolder);
    m_secretInfo = new QLabel;
    m_secretInfo->setWordWrap(true);
    sl->addRow(m_secretInfo);
    auto* testRow = new QHBoxLayout;
    auto* test = new QPushButton(tr("Test connection"));
    m_testResult = new QLabel;
    m_testResult->setWordWrap(true);
    testRow->addWidget(test);
    testRow->addWidget(m_testResult, 1);
    sl->addRow(testRow);
    lay->addWidget(storage);
    connect(m_provider, &QComboBox::currentIndexChanged, this, &SyncPage::updateProviderFields);
    connect(test, &QPushButton::clicked, this, &SyncPage::testConnection);

    // This PC
    auto* device = new QGroupBox(tr("This PC"));
    auto* dl = new QFormLayout(device);
    m_deviceName = new QLineEdit;
    dl->addRow(tr("Name shown on other PCs:"), m_deviceName);
    lay->addWidget(device);

    // When
    auto* when = new QGroupBox(tr("When to sync"));
    auto* wl = new QVBoxLayout(when);
    m_onStartup = new QCheckBox(tr("When %1 starts").arg(BuildConfig.LAUNCHER_DISPLAYNAME));
    m_beforeLaunch = new QCheckBox(tr("Before launching an instance"));
    m_afterExit = new QCheckBox(tr("After the game closes"));
    wl->addWidget(m_onStartup);
    wl->addWidget(m_beforeLaunch);
    wl->addWidget(m_afterExit);
    lay->addWidget(when);

    // Defaults
    auto* defs = new QGroupBox(tr("New instances"));
    auto* nl = new QVBoxLayout(defs);
    m_linkNew = new QCheckBox(tr("Sync new instances automatically"));
    nl->addWidget(m_linkNew);
    nl->addWidget(new QLabel(tr("What a new instance syncs (version, loader and settings always sync):")));
    auto* catRow = new QHBoxLayout;
    for (const auto& c : Category::all()) {
        if (c == Category::Core || c == Category::Custom)
            continue;
        auto* cb = new QCheckBox(Category::displayName(c));
        cb->setProperty("cat", c);
        m_defaultCats << cb;
        catRow->addWidget(cb);
    }
    catRow->addStretch();
    nl->addLayout(catRow);
    m_syncMemory = new QCheckBox(tr("Sync memory (RAM) settings too"));
    m_syncMemory->setToolTip(tr("Off by default because PCs often have different amounts of memory."));
    nl->addWidget(m_syncMemory);
    m_modLinks = new QCheckBox(tr("Store mods and packs from Modrinth or CurseForge as a download list, not as files"));
    m_modLinks->setToolTip(tr("Before syncing, mods without Prism metadata are looked up on Modrinth and CurseForge (like Check for "
                              "updates does). Found ones are downloaded from there on your other PCs. Anything else is still "
                              "uploaded as a file."));
    nl->addWidget(m_modLinks);
    auto* linkAll = new QPushButton(tr("Sync all existing instances"));
    nl->addWidget(linkAll, 0, Qt::AlignLeft);
    connect(linkAll, &QPushButton::clicked, this, [this] {
        if (!apply())
            return;
        auto* list = APPLICATION->instances();
        int n = 0;
        for (int i = 0; i < list->count(); i++)
            if (!APPLICATION->sync()->isLinked(list->at(i))) {
                APPLICATION->sync()->setLinked(list->at(i), true);
                n++;
            }
        QMessageBox::information(this, tr("Sync"), tr("%n instance(s) will now sync.", "", n));
    });
    lay->addWidget(defs);

    // Cloud instances
    auto* cloud = new QGroupBox(tr("Instances in the cloud"));
    auto* cl = new QVBoxLayout(cloud);
    m_cloudInfo = new QLabel;
    m_cloudInfo->setWordWrap(true);
    cl->addWidget(m_cloudInfo);
    m_cloudList = new QTreeWidget;
    m_cloudList->setHeaderLabels({ tr("Instance"), tr("On this PC"), tr("Last change"), tr("Size") });
    m_cloudList->setRootIsDecorated(false);
    m_cloudList->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_cloudList->setMinimumHeight(140);
    cl->addWidget(m_cloudList);
    auto* btns = new QHBoxLayout;
    auto* refresh = new QPushButton(tr("Refresh"));
    auto* download = new QPushButton(tr("Download to this PC"));
    auto* remove = new QPushButton(tr("Remove from cloud…"));
    auto* freeSpace = new QPushButton(tr("Free up cloud space…"));
    freeSpace->setToolTip(tr("Find stored files no instance needs any more (for example mods now synced as download links) "
                             "and delete them after you confirm."));
    btns->addWidget(refresh);
    btns->addWidget(freeSpace);
    btns->addStretch();
    btns->addWidget(download);
    btns->addWidget(remove);
    cl->addLayout(btns);
    lay->addWidget(cloud);
    lay->addStretch();

    connect(refresh, &QPushButton::clicked, this, [] { APPLICATION->sync()->refreshCloudList(); });
    connect(freeSpace, &QPushButton::clicked, this, &SyncPage::freeUpSpace);
    connect(APPLICATION->sync(), &SyncManager::cloudListChanged, this, &SyncPage::fillCloudList);
    connect(download, &QPushButton::clicked, this, [this] {
        auto* item = m_cloudList->currentItem();
        if (!item)
            return;
        APPLICATION->sync()->downloadCloudInstance(item->data(0, Qt::UserRole).toString(), this);
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        auto* item = m_cloudList->currentItem();
        if (!item)
            return;
        const auto answer = QMessageBox::warning(
            this, tr("Remove from cloud"),
            tr("Remove %1 from the cloud? Copies already on your PCs stay, but they stop syncing. This can't be undone.")
                .arg(item->text(0)),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (answer != QMessageBox::Yes)
            return;
        QString err;
        if (!APPLICATION->sync()->removeCloudInstance(item->data(0, Qt::UserRole).toString(), &err))
            QMessageBox::warning(this, tr("Remove from cloud"), tr("Couldn't remove it:\n%1").arg(err));
    });

    load();
}

void SyncPage::load()
{
    auto s = APPLICATION->settings();
    m_enabled->setChecked(s->get("SyncEnabled").toBool());
    m_provider->setCurrentIndex(qMax(0, m_provider->findData(s->get("SyncProvider").toString())));
    m_koofrEmail->setText(s->get("SyncKoofrEmail").toString());
    m_koofrUrl->setText(s->get("SyncKoofrUrl").toString());
    m_davUrl->setText(s->get("SyncWebDavUrl").toString());
    m_davUser->setText(s->get("SyncWebDavUser").toString());
    m_folderPath->setText(s->get("SyncFolderPath").toString());
    m_rootFolder->setText(s->get("SyncRootFolder").toString());
    m_deviceName->setText(s->get("SyncDeviceName").toString());
    m_onStartup->setChecked(s->get("SyncOnStartup").toBool());
    m_beforeLaunch->setChecked(s->get("SyncBeforeLaunch").toBool());
    m_afterExit->setChecked(s->get("SyncAfterExit").toBool());
    m_linkNew->setChecked(s->get("SyncLinkNewInstances").toBool());
    m_syncMemory->setChecked(s->get("SyncMemorySettings").toBool());
    m_modLinks->setChecked(s->get("SyncModLinks").toBool());
    const auto cats = s->get("SyncDefaultCategories").toString().split(',');
    for (auto* cb : m_defaultCats)
        cb->setChecked(cats.contains(cb->property("cat").toString()));
    m_secretInfo->setText(tr("Passwords are kept in %1.").arg(SyncSecrets::storageDescription()));
    updateProviderFields();
    fillCloudList();
}

void SyncPage::updateProviderFields()
{
    m_providerStack->setCurrentIndex(m_provider->currentIndex());
}

bool SyncPage::saveSecret()
{
    const QString p = m_provider->currentData().toString();
    if (p == "koofr" && !m_koofrPassword->text().isEmpty()) {
        if (!SyncSecrets::store(SyncManager::secretAccount(p, m_koofrEmail->text().trimmed()), m_koofrPassword->text()))
            return false;
        m_koofrPassword->clear();
    } else if (p == "webdav" && !m_davPassword->text().isEmpty()) {
        const QString acct = m_davUser->text().trimmed() + "@" + QUrl(m_davUrl->text().trimmed()).host();
        if (!SyncSecrets::store(SyncManager::secretAccount(p, acct), m_davPassword->text()))
            return false;
        m_davPassword->clear();
    }
    return true;
}

bool SyncPage::apply()
{
    auto s = APPLICATION->settings();
    if (!saveSecret()) {
        QMessageBox::warning(this, tr("Sync"), tr("The password couldn't be saved."));
        return false;
    }
    s->set("SyncProvider", m_provider->currentData().toString());
    s->set("SyncKoofrEmail", m_koofrEmail->text().trimmed());
    s->set("SyncKoofrUrl", m_koofrUrl->text().trimmed().isEmpty() ? "https://app.koofr.net" : m_koofrUrl->text().trimmed());
    s->set("SyncWebDavUrl", m_davUrl->text().trimmed());
    s->set("SyncWebDavUser", m_davUser->text().trimmed());
    s->set("SyncFolderPath", m_folderPath->text().trimmed());
    s->set("SyncRootFolder", m_rootFolder->text().trimmed().isEmpty() ? "PrismSync" : m_rootFolder->text().trimmed());
    if (!m_deviceName->text().trimmed().isEmpty())
        s->set("SyncDeviceName", m_deviceName->text().trimmed());
    s->set("SyncOnStartup", m_onStartup->isChecked());
    s->set("SyncBeforeLaunch", m_beforeLaunch->isChecked());
    s->set("SyncAfterExit", m_afterExit->isChecked());
    s->set("SyncLinkNewInstances", m_linkNew->isChecked());
    s->set("SyncMemorySettings", m_syncMemory->isChecked());
    s->set("SyncModLinks", m_modLinks->isChecked());
    QStringList cats;
    for (auto* cb : m_defaultCats)
        if (cb->isChecked())
            cats << cb->property("cat").toString();
    s->set("SyncDefaultCategories", cats.join(','));
    const bool wasEnabled = s->get("SyncEnabled").toBool();
    s->set("SyncEnabled", m_enabled->isChecked());
    APPLICATION->sync()->settingsChanged();
    if (!wasEnabled && APPLICATION->sync()->isEnabled())
        APPLICATION->sync()->syncAll();
    return true;
}

void SyncPage::openedImpl()
{
    if (APPLICATION->sync()->isEnabled())
        APPLICATION->sync()->refreshCloudList();
}

void SyncPage::testConnection()
{
    // Save first so the test uses exactly what's on screen.
    const bool enabled = m_enabled->isChecked();
    if (!apply())
        return;
    QString err;
    auto backend = APPLICATION->sync()->makeBackend(&err);
    if (!backend) {
        m_testResult->setText(err);
        return;
    }
    m_testResult->setText(tr("Testing…"));
    Sync::Result r;
    QuotaInfo q;
    bool haveQuota = false;
    QEventLoop loop;
    auto* t = QThread::create([&] {
        r = backend->connect();
        if (r.ok()) {
            q = backend->quota();
            haveQuota = q.total > 0;
        }
    });
    connect(t, &QThread::finished, &loop, &QEventLoop::quit);
    t->start();
    loop.exec();
    t->wait();
    delete t;
    if (!r.ok()) {
        m_testResult->setText(r.status == Status::AuthFailed
                                  ? tr("Sign-in failed. Check the email and app password. Koofr blocks sign-ins for about an hour after "
                                       "several failed tries.")
                                  : tr("Couldn't connect: %1").arg(r.error));
        return;
    }
    QLocale loc;
    m_testResult->setText(haveQuota && q.total > 0
                              ? tr("Connected. %1 of %2 used.").arg(loc.formattedDataSize(q.used), loc.formattedDataSize(q.total))
                              : tr("Connected."));
    if (!enabled)
        m_testResult->setText(m_testResult->text() + " " + tr("Tick the box at the top to start syncing."));
}

void SyncPage::fillCloudList()
{
    auto* mgr = APPLICATION->sync();
    m_cloudList->clear();
    if (!mgr->isEnabled()) {
        m_cloudInfo->setText(tr("Turn on sync to see instances saved in the cloud."));
        return;
    }
    QLocale loc;
    for (const auto& c : mgr->cloudInstances()) {
        auto* item = new QTreeWidgetItem(m_cloudList);
        item->setText(0, c.name);
        item->setText(1, c.presentHere ? tr("Yes") : tr("No"));
        item->setText(2, c.updatedAt ? tr("%1 on %2")
                                           .arg(loc.toString(QDateTime::fromMSecsSinceEpoch(c.updatedAt), QLocale::ShortFormat), c.updatedBy)
                                     : QString());
        item->setText(3, loc.formattedDataSize(c.size));
        item->setData(0, Qt::UserRole, c.uuid);
    }
    const int only = mgr->cloudOnlyCount();
    m_cloudInfo->setText(only ? tr("%n instance(s) are in the cloud but not on this PC. Pick one and press Download.", "", only)
                              : tr("Every instance in the cloud is on this PC."));
}

void SyncPage::freeUpSpace()
{
    if (!apply())
        return;
    QString err;
    auto backend = APPLICATION->sync()->makeBackend(&err);
    if (!backend) {
        QMessageBox::warning(this, tr("Free up cloud space"), err);
        return;
    }
    // Runs work on a thread while a "please wait" dialog stays responsive.
    auto runBusy = [this](const QString& text, const std::function<void()>& work) {
        QProgressDialog busy(text, QString(), 0, 0, this);
        busy.setWindowModality(Qt::WindowModal);
        busy.setMinimumDuration(0);
        busy.setCancelButton(nullptr);
        busy.show();
        QEventLoop loop;
        auto* t = QThread::create(work);
        connect(t, &QThread::finished, &loop, &QEventLoop::quit);
        t->start();
        loop.exec();
        t->wait();
        delete t;
    };

    Sync::Result r;
    Sync::CleanupScan scan;
    const QString me = APPLICATION->sync()->device().id;
    runBusy(tr("Checking what's stored in the cloud…"), [&] {
        r = backend->connect();
        if (r.ok())
            r = Sync::CloudCleanup::scan(*backend, me, scan);
    });
    if (!r.ok()) {
        QMessageBox::warning(this, tr("Free up cloud space"), tr("Couldn't check the cloud:\n%1").arg(r.error));
        return;
    }
    QLocale loc;
    if (scan.unused.isEmpty()) {
        QString text = tr("Nothing to clean up. Every stored file is still used.");
        if (scan.recentSkipped > 0)
            text += "\n\n" + tr("%n file(s) stopped being used in the last day. They are kept for now in case another PC is "
                                  "still syncing; check again tomorrow.", "", scan.recentSkipped);
        QMessageBox::information(this, tr("Free up cloud space"), text);
        return;
    }
    QString text = tr("%n stored file(s) (%1) aren't used by any instance any more, for example mods that now sync as "
                      "download links, or caches you stopped syncing.", "", scan.unused.size())
                       .arg(loc.formattedDataSize(scan.unusedBytes));
    text += "\n\n" + tr("Your instances, worlds and saved older versions keep everything they need (%1 stays).")
                         .arg(loc.formattedDataSize(scan.keptBytes));
    if (scan.recentSkipped > 0)
        text += "\n" + tr("%n newer unused file(s) are kept for a day in case another PC is mid-sync.", "", scan.recentSkipped);
    text += "\n\n" + tr("Delete the unused files from the cloud? This can't be undone.");
    if (QMessageBox::question(this, tr("Free up cloud space"), text, QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) !=
        QMessageBox::Yes)
        return;

    int removed = 0;
    qint64 bytes = 0;
    runBusy(tr("Deleting unused files…"), [&] { r = Sync::CloudCleanup::removeUnused(*backend, scan, &removed, &bytes); });
    if (!r.ok()) {
        QMessageBox::warning(this, tr("Free up cloud space"),
                             tr("Stopped: %1\n\n%n file(s) were deleted before that.", "", removed).arg(r.error));
        return;
    }
    QMessageBox::information(this, tr("Free up cloud space"),
                             tr("Deleted %n file(s) and freed %1.", "", removed).arg(loc.formattedDataSize(bytes)));
    APPLICATION->sync()->refreshCloudList();
}
