// SPDX-License-Identifier: GPL-3.0-only
#include "InstanceSyncPage.h"

#include <QCheckBox>
#include <QDateTime>
#include <QDir>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "Application.h"
#include "minecraft/MinecraftInstance.h"
#include "minecraft/WorldList.h"
#include "settings/SettingsObject.h"
#include "sync/SyncManager.h"
#include "sync/core/Manifest.h"

using namespace Sync;

namespace {
QString duration(qint64 secs)
{
    const qint64 h = secs / 3600, m = (secs % 3600) / 60;
    if (h > 0)
        return QObject::tr("%1h %2m").arg(h).arg(m);
    return QObject::tr("%1m").arg(m);
}

QString stateText(const InstanceSyncInfo& i)
{
    switch (i.state) {
        case SyncState::Off:
            return QObject::tr("Not syncing");
        case SyncState::Unknown:
            return QObject::tr("Not checked yet");
        case SyncState::Synced:
            return i.lastSync ? QObject::tr("Synced at %1").arg(QLocale().toString(QDateTime::fromMSecsSinceEpoch(i.lastSync).time(),
                                                                                     QLocale::ShortFormat))
                              : QObject::tr("Synced");
        case SyncState::LocalChanges:
            return QObject::tr("Changed on this PC, not synced yet");
        case SyncState::Busy:
            return QObject::tr("Syncing…");
        case SyncState::NeedsChoice:
            return QObject::tr("Changed on two PCs: pick which to keep");
        case SyncState::Error:
            return QObject::tr("Sync failed");
        case SyncState::PlayingElsewhere:
            return QObject::tr("Open on another PC");
    }
    return {};
}
}  // namespace

QIcon InstanceSyncPage::icon() const
{
    return QIcon::fromTheme("refresh");
}

InstanceSyncPage::InstanceSyncPage(MinecraftInstance* inst, QWidget* parent) : QWidget(parent), m_inst(inst)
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

    auto* top = new QHBoxLayout;
    m_linked = new QCheckBox(tr("Sync this instance between my PCs"));
    top->addWidget(m_linked);
    top->addStretch();
    m_syncNow = new QPushButton(tr("Sync now"));
    m_resolve = new QPushButton(tr("Resolve conflict…"));
    top->addWidget(m_resolve);
    top->addWidget(m_syncNow);
    lay->addLayout(top);
    m_state = new QLabel;
    m_state->setWordWrap(true);
    m_state->setTextInteractionFlags(Qt::TextSelectableByMouse);
    lay->addWidget(m_state);

    m_what = new QGroupBox(tr("What to sync"));
    auto* wl = new QVBoxLayout(m_what);
    auto* core = new QCheckBox(Category::displayName(Category::Core));
    core->setChecked(true);
    core->setEnabled(false);
    core->setToolTip(tr("Minecraft version, mod loader and instance settings always sync. The game itself is downloaded on each PC."));
    wl->addWidget(core);
    auto* grid = new QGridLayout;
    int n = 0;
    for (const auto& c : Category::all()) {
        if (c == Category::Core || c == Category::Custom || c == Category::Saves)
            continue;
        auto* cb = new QCheckBox(Category::displayName(c));
        cb->setProperty("cat", c);
        m_cats << cb;
        grid->addWidget(cb, n / 3, n % 3);
        n++;
    }
    wl->addLayout(grid);
    m_saves = new QCheckBox(Category::displayName(Category::Saves));
    m_saves->setToolTip(tr("Worlds can be large. Free Koofr accounts have 10 GB."));
    wl->addWidget(m_saves);
    auto* worldBox = new QWidget;
    auto* wbl = new QVBoxLayout(worldBox);
    wbl->setContentsMargins(20, 0, 0, 0);
    m_allWorlds = new QRadioButton(tr("All worlds"));
    m_someWorlds = new QRadioButton(tr("Only these worlds:"));
    m_worlds = new QListWidget;
    m_worlds->setMaximumHeight(130);
    wbl->addWidget(m_allWorlds);
    wbl->addWidget(m_someWorlds);
    wbl->addWidget(m_worlds);
    wl->addWidget(worldBox);
    wl->addWidget(new QLabel(tr("Other files or folders to sync (one per line, inside the game folder):")));
    m_custom = new QPlainTextEdit;
    m_custom->setPlaceholderText("journeymap/data\nschematics");
    m_custom->setMaximumHeight(80);
    wl->addWidget(m_custom);
    auto* cacheLabel = new QLabel(tr("Mod caches. They can be several GB and the mods rebuild them, so they're skipped unless you tick them:"));
    cacheLabel->setWordWrap(true);
    wl->addWidget(cacheLabel);
    auto* cacheRow = new QHBoxLayout;
    for (const auto& c : Cache::all()) {
        auto* cb = new QCheckBox(Cache::displayName(c));
        cb->setProperty("cache", c);
        cb->setToolTip(Cache::description(c));
        m_caches << cb;
        cacheRow->addWidget(cb);
    }
    cacheRow->addStretch();
    wl->addLayout(cacheRow);
    lay->addWidget(m_what);

    auto* pt = new QGroupBox(tr("Playtime on each PC"));
    auto* pl = new QVBoxLayout(pt);
    m_playtime = new QTreeWidget;
    m_playtime->setHeaderLabels({ tr("PC"), tr("Time played") });
    m_playtime->setRootIsDecorated(false);
    m_playtime->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_playtime->setMaximumHeight(150);
    pl->addWidget(m_playtime);
    m_playtimeTotal = new QLabel;
    pl->addWidget(m_playtimeTotal);
    lay->addWidget(pt);
    lay->addStretch();

    connect(m_linked, &QCheckBox::toggled, this, &InstanceSyncPage::updateEnabled);
    connect(m_saves, &QCheckBox::toggled, this, &InstanceSyncPage::updateEnabled);
    connect(m_someWorlds, &QRadioButton::toggled, this, &InstanceSyncPage::updateEnabled);
    connect(m_syncNow, &QPushButton::clicked, this, [this] {
        if (apply())
            APPLICATION->sync()->syncInstance(m_inst);
    });
    connect(m_resolve, &QPushButton::clicked, this, [this] { APPLICATION->sync()->resolveInteractively(m_inst, this); });
    connect(APPLICATION->sync(), &SyncManager::stateChanged, this, [this](const QString& id) {
        if (id == m_inst->id())
            refreshState();
    });
    load();
}

void InstanceSyncPage::load()
{
    auto* mgr = APPLICATION->sync();
    m_linked->setChecked(mgr->isLinked(m_inst));
    const auto sel = mgr->selection(m_inst);
    for (auto* cb : m_cats)
        cb->setChecked(sel.categories.contains(cb->property("cat").toString()));
    m_saves->setChecked(sel.categories.contains(Category::Saves));
    m_allWorlds->setChecked(sel.worlds.isEmpty());
    m_someWorlds->setChecked(!sel.worlds.isEmpty());
    m_worlds->clear();
    QSet<QString> listed;
    auto* wl = m_inst->worldList();
    wl->update();
    for (const auto& w : wl->allWorlds()) {
        auto* item = new QListWidgetItem(w.name() == w.folderName() ? w.name() : tr("%1 (%2)").arg(w.name(), w.folderName()));
        item->setData(Qt::UserRole, w.folderName());
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(sel.worlds.contains(w.folderName()) ? Qt::Checked : Qt::Unchecked);
        m_worlds->addItem(item);
        listed.insert(w.folderName());
    }
    for (const auto& w : sel.worlds)  // selected on another PC, not here yet
        if (!listed.contains(w)) {
            auto* item = new QListWidgetItem(tr("%1 (not on this PC yet)").arg(w));
            item->setData(Qt::UserRole, w);
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(Qt::Checked);
            m_worlds->addItem(item);
        }
    m_custom->setPlainText(sel.customPaths.join('\n'));
    for (auto* cb : m_caches)
        cb->setChecked(sel.includeCaches.contains(cb->property("cache").toString()));
    refreshState();
    updateEnabled();
}

void InstanceSyncPage::refreshState()
{
    auto* mgr = APPLICATION->sync();
    const auto info = mgr->info(m_inst->id());
    QString text;
    if (!mgr->isEnabled())
        text = tr("Sync is off for this PC. Turn it on in Settings > Sync.");
    else {
        text = stateText(info);
        if (!info.message.isEmpty())
            text += "\n" + info.message;
    }
    m_state->setText(text);
    m_resolve->setVisible(info.state == SyncState::NeedsChoice);
    m_syncNow->setEnabled(mgr->isEnabled() && info.state != SyncState::Busy);

    m_playtime->clear();
    const auto me = mgr->device();
    qint64 total = 0;
    bool sawMe = false;
    for (const auto& e : info.playtime) {
        auto* item = new QTreeWidgetItem(m_playtime);
        const bool isMe = e.deviceId == me.id;
        sawMe |= isMe;
        item->setText(0, isMe ? tr("%1 (this PC)").arg(me.name) : e.deviceName);
        item->setText(1, duration(e.seconds));
        total += e.seconds;
    }
    const qint64 mine = m_inst->settings()->get("totalTimePlayed").toLongLong();
    if (!sawMe) {
        auto* item = new QTreeWidgetItem(m_playtime);
        item->setText(0, tr("%1 (this PC)").arg(me.name));
        item->setText(1, duration(mine));
        total += mine;
    }
    if (info.playtime.isEmpty())
        total = m_inst->totalTimePlayed();
    m_playtimeTotal->setText(tr("Total across all PCs: %1").arg(duration(total)));
}

void InstanceSyncPage::updateEnabled()
{
    const bool on = m_linked->isChecked();
    m_what->setEnabled(on);
    m_allWorlds->setEnabled(m_saves->isChecked());
    m_someWorlds->setEnabled(m_saves->isChecked());
    m_worlds->setEnabled(m_saves->isChecked() && m_someWorlds->isChecked());
}

bool InstanceSyncPage::apply()
{
    auto* mgr = APPLICATION->sync();
    SyncSelection sel;
    for (auto* cb : m_cats)
        if (cb->isChecked())
            sel.categories << cb->property("cat").toString();
    if (m_saves->isChecked()) {
        sel.categories << Category::Saves;
        if (m_someWorlds->isChecked())
            for (int i = 0; i < m_worlds->count(); i++)
                if (m_worlds->item(i)->checkState() == Qt::Checked)
                    sel.worlds << m_worlds->item(i)->data(Qt::UserRole).toString();
    }
    for (const auto& line : m_custom->toPlainText().split('\n', Qt::SkipEmptyParts)) {
        const QString p = QDir::cleanPath(line.trimmed());
        if (!p.isEmpty() && !p.startsWith("..") && !QDir::isAbsolutePath(p))
            sel.customPaths << p;
    }
    if (!sel.customPaths.isEmpty())
        sel.categories << Category::Custom;
    for (auto* cb : m_caches)
        if (cb->isChecked())
            sel.includeCaches << cb->property("cache").toString();
    const auto old = mgr->selection(m_inst);
    const bool changed = QSet<QString>(old.categories.begin(), old.categories.end()) != QSet<QString>(sel.categories.begin(), sel.categories.end()) ||
                         old.worlds != sel.worlds || old.customPaths != sel.customPaths || old.includeCaches != sel.includeCaches;
    if (changed)
        mgr->setSelection(m_inst, sel);
    if (m_linked->isChecked() != mgr->isLinked(m_inst))
        mgr->setLinked(m_inst, m_linked->isChecked());
    else if (changed && m_linked->isChecked())
        mgr->syncInstance(m_inst);
    return true;
}

void InstanceSyncPage::openedImpl()
{
    load();
}
