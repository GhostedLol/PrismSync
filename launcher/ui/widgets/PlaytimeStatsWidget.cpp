// SPDX-License-Identifier: GPL-3.0-only
#include "PlaytimeStatsWidget.h"

#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "Application.h"
#include "BaseInstance.h"
#include "InstanceList.h"
#include "sync/SyncManager.h"

using namespace Sync;

namespace {

enum Col { Name, Detail, Time, Share, Sessions, Longest, Last, ColCount };

QString dur(qint64 secs)
{
    if (secs <= 0)
        return QObject::tr("0m");
    const qint64 h = secs / 3600, m = (secs % 3600) / 60;
    if (h > 0)
        return QObject::tr("%1h %2m").arg(h).arg(m);
    if (m > 0)
        return QObject::tr("%1m").arg(m);
    return QObject::tr("%1s").arg(secs);
}

QString when(qint64 ms)
{
    if (ms <= 0)
        return {};
    return QLocale().toString(QDateTime::fromMSecsSinceEpoch(ms), QLocale::ShortFormat);
}

// Sorts by the number kept in Qt::UserRole where a column has one.
class Item : public QTreeWidgetItem {
   public:
    using QTreeWidgetItem::QTreeWidgetItem;
    bool operator<(const QTreeWidgetItem& o) const override
    {
        const int c = treeWidget() ? treeWidget()->sortColumn() : 0;
        const QVariant a = data(c, Qt::UserRole), b = o.data(c, Qt::UserRole);
        if (a.isValid() && b.isValid())
            return a.toLongLong() < b.toLongLong();
        return text(c).localeAwareCompare(o.text(c)) < 0;
    }
    void setNum(int col, const QString& text, qint64 value)
    {
        setText(col, text);
        setData(col, Qt::UserRole, value);
    }
};

}  // namespace

PlaytimeStatsWidget::PlaytimeStatsWidget(BaseInstance* only, QWidget* parent) : QWidget(parent), m_only(only)
{
    auto* layout = new QVBoxLayout(this);

    auto* top = new QHBoxLayout;
    if (!m_only) {
        top->addWidget(new QLabel(tr("Instance:")));
        m_instance = new QComboBox;
        m_instance->setMinimumContentsLength(18);
        top->addWidget(m_instance);
        connect(m_instance, &QComboBox::currentIndexChanged, this, [this] { render(); });
    }
    top->addWidget(new QLabel(tr("Period:")));
    m_period = new QComboBox;
    m_period->addItem(tr("All time"), 0);
    m_period->addItem(tr("Today"), 1);
    m_period->addItem(tr("Last 7 days"), 7);
    m_period->addItem(tr("Last 30 days"), 30);
    m_period->addItem(tr("Last 365 days"), 365);
    connect(m_period, &QComboBox::currentIndexChanged, this, [this] { render(); });
    top->addWidget(m_period);
    top->addStretch();
    m_refresh = new QPushButton(tr("Refresh"));
    m_refresh->setToolTip(tr("Read the latest sessions again. Other PCs' sessions arrive when this instance syncs."));
    connect(m_refresh, &QPushButton::clicked, this, &PlaytimeStatsWidget::reload);
    top->addWidget(m_refresh);
    layout->addLayout(top);

    m_summary = new QLabel;
    m_summary->setTextFormat(Qt::RichText);
    m_summary->setWordWrap(true);
    layout->addWidget(m_summary);
    m_split = new QLabel;
    m_split->setWordWrap(true);
    layout->addWidget(m_split);

    m_tabs = new QTabWidget;
    m_servers = makeTree({ tr("Server") });
    m_worlds = makeTree({ tr("World"), tr("Instance") });
    if (!m_only)
        m_instances = makeTree({ tr("Instance") });
    m_devices = makeTree({ tr("PC") });
    m_days = makeTree({ tr("Day") });
    m_weeks = makeTree({ tr("Week") });
    m_hours = makeTree({ tr("Hour") });
    m_weekdays = makeTree({ tr("Weekday") });
    m_versions = makeTree({ tr("Version") });
    m_sessions = new QTreeWidget;
    m_sessions->setHeaderLabels({ tr("Started"), tr("Length"), tr("Where"), tr("Instance"), tr("PC"), tr("Version") });
    m_sessions->setSortingEnabled(true);
    m_sessions->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_sessions->header()->setStretchLastSection(false);
    if (m_only)
        m_sessions->setColumnHidden(3, true);

    m_tabs->addTab(m_servers, tr("Servers"));
    m_tabs->addTab(m_worlds, tr("Worlds"));
    if (m_instances)
        m_tabs->addTab(m_instances, tr("Instances"));
    m_tabs->addTab(m_devices, tr("PCs"));
    m_tabs->addTab(m_sessions, tr("Sessions"));
    m_tabs->addTab(m_days, tr("Days"));
    m_tabs->addTab(m_weeks, tr("Weeks"));
    m_tabs->addTab(m_hours, tr("Time of day"));
    m_tabs->addTab(m_weekdays, tr("Weekdays"));
    m_tabs->addTab(m_versions, tr("Versions"));
    layout->addWidget(m_tabs, 1);

    m_note = new QLabel;
    m_note->setWordWrap(true);
    m_note->setStyleSheet("color: palette(placeholder-text);");
    layout->addWidget(m_note);
}

QTreeWidget* PlaytimeStatsWidget::makeTree(const QStringList& first)
{
    auto* t = new QTreeWidget;
    QStringList headers(ColCount);
    headers[Name] = first.value(0);
    headers[Detail] = first.value(1);
    headers[Time] = tr("Time");
    headers[Share] = tr("Share");
    headers[Sessions] = tr("Sessions");
    headers[Longest] = tr("Longest in one session");
    headers[Last] = tr("Last played");
    t->setHeaderLabels(headers);
    t->setRootIsDecorated(false);
    t->setSortingEnabled(true);
    t->setColumnHidden(Detail, first.size() < 2);
    t->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    t->header()->setSectionResizeMode(Name, QHeaderView::Stretch);
    t->header()->setStretchLastSection(false);
    return t;
}

void PlaytimeStatsWidget::showEvent(QShowEvent* e)
{
    QWidget::showEvent(e);
    reload();
}

void PlaytimeStatsWidget::selectInstance(const QString& uuid)
{
    if (!m_instance)
        return;
    reload();
    const int i = m_instance->findData(uuid);
    if (i >= 0)
        m_instance->setCurrentIndex(i);
}

void PlaytimeStatsWidget::reload()
{
    m_data = m_only ? collectPlaytime(m_only) : collectPlaytime(APPLICATION->instances());
    if (m_instance) {
        const QString keep = m_instance->currentData().toString();
        QSignalBlocker block(m_instance);
        m_instance->clear();
        m_instance->addItem(tr("All instances"), QString());
        auto* list = APPLICATION->instances();
        QList<QPair<QString, QString>> names;
        for (int i = 0; i < list->count(); i++)
            names << qMakePair(list->at(i)->name(), list->at(i)->uuid());
        std::sort(names.begin(), names.end(), [](const auto& a, const auto& b) { return a.first.localeAwareCompare(b.first) < 0; });
        for (const auto& n : names)
            m_instance->addItem(n.first, n.second);
        const int i = m_instance->findData(keep);
        m_instance->setCurrentIndex(i < 0 ? 0 : i);
    }
    render();
}

void PlaytimeStatsWidget::render()
{
    PlaytimeFilter f;
    if (m_only)
        f.instanceUuid = m_only->uuid();
    else if (m_instance)
        f.instanceUuid = m_instance->currentData().toString();
    const int days = m_period->currentData().toInt();
    if (days > 0)
        f.fromMs = QDateTime(QDate::currentDate().addDays(1 - days), QTime(0, 0)).toMSecsSinceEpoch();

    m_report = computePlaytime(m_data.sessions, m_data.undetailed, f);
    const auto& r = m_report;

    QStringList lines;
    lines << tr("<b>Total:</b> %1").arg(dur(r.totalSeconds));
    lines << tr("<b>Sessions:</b> %1").arg(r.sessionCount);
    if (r.sessionCount > 0) {
        lines << tr("<b>Average session:</b> %1").arg(dur(r.averageSession()));
        lines << tr("<b>Longest session:</b> %1 (%2, %3)")
                     .arg(dur(r.longestSession), r.longestSessionWhere.toHtmlEscaped(),
                          QLocale().toString(QDateTime::fromMSecsSinceEpoch(r.longestSessionAt).date(), QLocale::ShortFormat));
        lines << tr("<b>Last played:</b> %1").arg(when(r.lastPlayed));
        lines << tr("<b>Days played:</b> %1").arg(r.daysPlayed);
    }
    m_summary->setText(lines.join(QStringLiteral(" &nbsp;·&nbsp; ")));

    if (r.detailedSeconds > 0)
        m_split->setText(tr("Multiplayer %1, singleplayer %2, menus and loading %3.")
                             .arg(dur(r.multiplayerSeconds), dur(r.singleplayerSeconds), dur(r.menuSeconds)));
    else
        m_split->clear();

    QStringList notes;
    if (r.undetailedSeconds > 0)
        notes << tr("%1 of the total was played before details were recorded, or on a PC that hasn't sent its details yet. It "
                    "counts in the totals, instances and PCs, but not in servers, worlds or dates.")
                     .arg(dur(r.undetailedSeconds));
    if (r.sessionCount == 0)
        notes << tr("Details start with the next game you play: each session records its servers and worlds.");
    else
        notes << tr("Servers and worlds come from the game log. Time after leaving a server counts towards it until you join "
                    "something else or close the game, unless the game logs the disconnect.");
    m_note->setText(notes.join(QStringLiteral("\n")));

    const qint64 detailed = r.detailedSeconds;
    fillRows(m_servers, r.byServer, r.multiplayerSeconds, false, true);
    fillRows(m_worlds, r.byWorld, r.singleplayerSeconds, !m_only, true);
    if (m_instances)
        fillRows(m_instances, r.byInstance, r.totalSeconds, false, true);
    fillRows(m_devices, r.byDevice, r.totalSeconds, false, true);
    fillRows(m_days, r.byDay, detailed, false, false);
    fillRows(m_weeks, r.byWeek, detailed, false, false);
    fillRows(m_hours, r.byHour, detailed, false, false);
    fillRows(m_weekdays, r.byWeekday, detailed, false, false);
    fillRows(m_versions, r.byVersion, detailed, false, true);
    for (auto* t : { m_days, m_weeks, m_hours, m_weekdays })
        t->setColumnHidden(Last, true);
    m_days->sortByColumn(Name, Qt::DescendingOrder);
    m_weeks->sortByColumn(Name, Qt::DescendingOrder);
    m_hours->sortByColumn(Name, Qt::AscendingOrder);
    m_weekdays->sortByColumn(Name, Qt::AscendingOrder);
    fillSessions();
}

void PlaytimeStatsWidget::fillRows(QTreeWidget* tree, const QList<StatRow>& rows, qint64 total, bool showDetail, bool showLongest)
{
    tree->setSortingEnabled(false);
    tree->clear();
    for (const auto& row : rows) {
        auto* it = new Item(tree);
        it->setText(Name, row.label);
        it->setToolTip(Name, row.label);
        if (row.sortKey != 0 || tree == m_hours || tree == m_weekdays)
            it->setData(Name, Qt::UserRole, row.sortKey);
        it->setText(Detail, row.detail);
        it->setNum(Time, dur(row.seconds), row.seconds);
        const int share = total > 0 ? int(qRound(100.0 * row.seconds / total)) : 0;
        it->setNum(Share, QStringLiteral("%1%").arg(share), row.seconds);
        it->setNum(Sessions, row.sessions > 0 ? QString::number(row.sessions) : QString(), row.sessions);
        it->setNum(Longest, row.longest > 0 ? dur(row.longest) : QString(), row.longest);
        it->setNum(Last, when(row.lastPlayed), row.lastPlayed);
        it->setTextAlignment(Time, Qt::AlignRight | Qt::AlignVCenter);
        it->setTextAlignment(Share, Qt::AlignRight | Qt::AlignVCenter);
        it->setTextAlignment(Sessions, Qt::AlignRight | Qt::AlignVCenter);
    }
    tree->setColumnHidden(Detail, !showDetail);
    tree->setColumnHidden(Longest, !showLongest);
    tree->setSortingEnabled(true);
    if (tree != m_days && tree != m_weeks && tree != m_hours && tree != m_weekdays)
        tree->sortByColumn(Time, Qt::DescendingOrder);
}

void PlaytimeStatsWidget::fillSessions()
{
    m_sessions->setSortingEnabled(false);
    m_sessions->clear();
    for (const auto& s : m_report.sessions) {
        auto* it = new Item(m_sessions);
        it->setNum(0, when(s.start), s.start);
        it->setNum(1, dur(s.seconds), s.seconds);
        it->setText(2, sessionWhere(s));
        it->setText(3, s.instanceName);
        it->setText(4, s.deviceName.isEmpty() ? s.deviceId : s.deviceName);
        it->setText(5, s.gameVersion);
        qint64 placed = 0;
        for (const auto& seg : s.segments) {
            auto* c = new Item(it);
            const qint64 secs = qMin(seg.ms() / 1000, qMax<qint64>(0, s.seconds - placed));
            placed += secs;
            c->setNum(0, QLocale().toString(QDateTime::fromMSecsSinceEpoch(seg.start).time(), QLocale::ShortFormat), seg.start);
            c->setNum(1, dur(secs), secs);
            const QString target = seg.target.isEmpty() ? unknownWorldLabel() : seg.target;
            c->setText(2, seg.kind == PlaySegment::Kind::Multiplayer ? tr("Server: %1").arg(target) : tr("World: %1").arg(target));
        }
        if (!s.segments.isEmpty() && s.seconds > placed) {
            auto* c = new Item(it);
            c->setNum(1, dur(s.seconds - placed), s.seconds - placed);
            c->setText(2, tr("Menus and loading"));
        }
    }
    m_sessions->setRootIsDecorated(true);
    m_sessions->setSortingEnabled(true);
    m_sessions->sortByColumn(0, Qt::DescendingOrder);
}

PlaytimeStatsDialog::PlaytimeStatsDialog(QWidget* parent, const QString& instanceUuid) : QDialog(parent)
{
    setWindowTitle(tr("Playtime stats"));
    setAttribute(Qt::WA_DeleteOnClose);
    auto* layout = new QVBoxLayout(this);
    auto* w = new PlaytimeStatsWidget(nullptr, this);
    layout->addWidget(w);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    resize(900, 620);
    if (!instanceUuid.isEmpty())
        w->selectInstance(instanceUuid);
}
