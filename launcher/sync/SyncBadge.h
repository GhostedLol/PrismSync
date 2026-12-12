// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QColor>
#include <QPainter>
#include <QPainterPath>
#include <QRectF>
#include "SyncManager.h"

// A small round sync-status badge, drawn with the painter so it fits any icon theme.
namespace SyncBadge {

inline QString tooltip(SyncState s)
{
    switch (s) {
        case SyncState::Synced:
            return QObject::tr("Synced");
        case SyncState::Busy:
            return QObject::tr("Syncing");
        case SyncState::NeedsChoice:
            return QObject::tr("Changed on two PCs");
        case SyncState::Error:
            return QObject::tr("Sync failed");
        case SyncState::PlayingElsewhere:
            return QObject::tr("Open on another PC");
        case SyncState::LocalChanges:
            return QObject::tr("Not synced yet");
        case SyncState::Unknown:
            return QObject::tr("Waiting to sync");
        case SyncState::Off:
            break;
    }
    return {};
}

inline void paint(QPainter* p, const QRectF& r, SyncState s)
{
    if (s == SyncState::Off)
        return;
    QColor fill;
    switch (s) {
        case SyncState::Synced:
            fill = QColor(46, 160, 67);
            break;
        case SyncState::Busy:
            fill = QColor(47, 129, 247);
            break;
        case SyncState::NeedsChoice:
        case SyncState::LocalChanges:
            fill = QColor(210, 140, 20);
            break;
        case SyncState::Error:
            fill = QColor(207, 34, 46);
            break;
        case SyncState::PlayingElsewhere:
            fill = QColor(130, 80, 223);
            break;
        default:
            fill = QColor(128, 128, 128);
    }
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    p->setPen(QPen(QColor(255, 255, 255, 220), 1.5));
    p->setBrush(fill);
    const QRectF c = r.adjusted(1, 1, -1, -1);
    p->drawEllipse(c);
    QPen glyph(Qt::white, qMax<qreal>(1.6, c.width() / 8.0), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p->setPen(glyph);
    p->setBrush(Qt::NoBrush);
    const QPointF m = c.center();
    const qreal u = c.width() / 2.0;
    switch (s) {
        case SyncState::Synced: {  // check mark
            QPainterPath path;
            path.moveTo(m.x() - u * 0.45, m.y() + u * 0.02);
            path.lineTo(m.x() - u * 0.12, m.y() + u * 0.35);
            path.lineTo(m.x() + u * 0.48, m.y() - u * 0.32);
            p->drawPath(path);
            break;
        }
        case SyncState::Busy:
        case SyncState::Unknown:
        case SyncState::LocalChanges: {  // circular arrow
            const QRectF arc(m.x() - u * 0.48, m.y() - u * 0.48, u * 0.96, u * 0.96);
            p->drawArc(arc, 60 * 16, 270 * 16);
            const QPointF tip(m.x() + u * 0.24, m.y() - u * 0.42);
            p->drawLine(tip, tip + QPointF(-u * 0.05, -u * 0.30));
            p->drawLine(tip, tip + QPointF(u * 0.28, u * 0.06));
            break;
        }
        case SyncState::NeedsChoice:
        case SyncState::Error: {  // exclamation mark
            p->drawLine(QPointF(m.x(), m.y() - u * 0.5), QPointF(m.x(), m.y() + u * 0.12));
            p->drawPoint(QPointF(m.x(), m.y() + u * 0.45));
            break;
        }
        case SyncState::PlayingElsewhere: {  // play triangle
            QPainterPath path;
            path.moveTo(m.x() - u * 0.25, m.y() - u * 0.42);
            path.lineTo(m.x() + u * 0.45, m.y());
            path.lineTo(m.x() - u * 0.25, m.y() + u * 0.42);
            path.closeSubpath();
            p->setBrush(Qt::white);
            p->drawPath(path);
            break;
        }
        default:
            break;
    }
    p->restore();
}

}  // namespace SyncBadge
