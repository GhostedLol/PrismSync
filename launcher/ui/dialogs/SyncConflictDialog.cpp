// SPDX-License-Identifier: GPL-3.0-only
#include "SyncConflictDialog.h"

#include <QButtonGroup>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QVBoxLayout>

using namespace Sync;

SyncConflictDialog::SyncConflictDialog(const QString& instanceName, const SyncPlan& plan, const QString& otherDevice, QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Sync: choose what to keep"));
    const QString other = otherDevice.isEmpty() ? tr("the other PC") : otherDevice;
    auto* layout = new QVBoxLayout(this);
    auto* intro = new QLabel(tr("<b>%1</b> changed on this PC and on %2 since they last synced. "
                                "Choose which copy to keep. Anything replaced goes to the instance's .sync/trash folder.")
                                 .arg(instanceName.toHtmlEscaped(), other.toHtmlEscaped()),
                             this);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto* all = new QHBoxLayout();
    all->addWidget(new QLabel(tr("For everything:"), this));
    auto* allLocal = new QPushButton(tr("Keep this PC's"), this);
    auto* allCloud = new QPushButton(tr("Keep %1's").arg(other), this);
    auto* allBoth = new QPushButton(tr("Keep both"), this);
    all->addWidget(allLocal);
    all->addWidget(allCloud);
    all->addWidget(allBoth);
    all->addStretch();
    layout->addLayout(all);

    auto* area = new QScrollArea(this);
    area->setWidgetResizable(true);
    auto* inner = new QWidget(area);
    auto* grid = new QGridLayout(inner);
    grid->addWidget(new QLabel(tr("<b>Item</b>"), inner), 0, 0);
    grid->addWidget(new QLabel(tr("<b>This PC</b>"), inner), 0, 1);
    grid->addWidget(new QLabel(tr("<b>%1</b>").arg(other.toHtmlEscaped()), inner), 0, 2);
    grid->addWidget(new QLabel(tr("<b>Both</b>"), inner), 0, 3);
    int row = 1;
    for (const auto& c : plan.conflicts) {
        QString label = c.isWorld ? tr("World: %1").arg(c.label) : c.label;
        auto* name = new QLabel(label, inner);
        name->setToolTip(c.isWorld ? tr("%n changed file(s) in this world", "", c.paths.size()) : c.label);
        grid->addWidget(name, row, 0);
        auto* g = new QButtonGroup(this);
        auto* local = new QRadioButton(inner);
        auto* cloud = new QRadioButton(inner);
        auto* both = new QRadioButton(inner);
        both->setToolTip(c.isWorld ? tr("Keeps this PC's world and adds the other as \"%1\"")
                                         .arg(SyncPlanner::keepBothWorld(c.label, otherDevice))
                                   : tr("Keeps this PC's file and saves the other copy as %1 (not synced)")
                                         .arg(SyncPlanner::keepBothName(c.label)));
        g->addButton(local, int(Choice::KeepLocal));
        g->addButton(cloud, int(Choice::KeepRemote));
        g->addButton(both, int(Choice::KeepBoth));
        // Worlds default to keeping both, so no progress is ever lost by clicking OK.
        (c.isWorld ? both : local)->setChecked(true);
        grid->addWidget(local, row, 1, Qt::AlignCenter);
        grid->addWidget(cloud, row, 2, Qt::AlignCenter);
        grid->addWidget(both, row, 3, Qt::AlignCenter);
        m_rows << Row{ c.key, g };
        row++;
    }
    grid->setRowStretch(row, 1);
    area->setWidget(inner);
    layout->addWidget(area, 1);

    auto setAll = [this](Choice ch) {
        for (const auto& r : m_rows)
            if (auto* b = r.group->button(int(ch)))
                b->setChecked(true);
    };
    connect(allLocal, &QPushButton::clicked, this, [setAll] { setAll(Choice::KeepLocal); });
    connect(allCloud, &QPushButton::clicked, this, [setAll] { setAll(Choice::KeepRemote); });
    connect(allBoth, &QPushButton::clicked, this, [setAll] { setAll(Choice::KeepBoth); });

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Sync with these choices"));
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    resize(620, 420);
}

QHash<QString, Choice> SyncConflictDialog::choices() const
{
    QHash<QString, Choice> out;
    for (const auto& r : m_rows)
        out.insert(r.key, Choice(r.group->checkedId()));
    return out;
}
