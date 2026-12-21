/*
 * Copyright 2026 Boris Solodki <solboki@solodki.fr>.
 * Based on the SMS plugin proposed by Manuel FLURY in
 * R1tschY/harbour-sailfishconnect#76.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#pragma once

#include <core/kdeconnectplugin.h>

#include <QFileSystemWatcher>
#include <QSqlDatabase>
#include <QTimer>
#include <QVariantList>

class QSqlQuery;

/// Lets the other device read the SMS of this phone and send some through it.
///
/// Messages are read from the commhistory database, the one the Messages
/// application uses. They are sent through Telepathy, as the Messages
/// application does, so they end up in that same history.
class SmsPlugin : public KdeConnectPlugin
{
    Q_OBJECT

public:
    SmsPlugin(QObject *parent, const QVariantList &args);
    ~SmsPlugin() override;

    void receivePacket(const NetworkPacket &np) override;

private:
    bool ensureDatabase();

    void sendConversations();
    void sendConversation(const NetworkPacket &np);
    void sendNewMessages();
    void sendMessages(const QVariantList &messages);
    QVariantList readMessages(QSqlQuery &query);
    QVariantList readAttachments(qint64 eventId);
    void sendAttachment(const NetworkPacket &np);
    qint64 lastEventId();

    void sendSms(const NetworkPacket &np);
    void sendTextMessage(const QString &account, const QString &number, const QString &body);
    QString sendingAccount();

    void watchHistory();

    QSqlDatabase m_database;
    QFileSystemWatcher m_watcher;
    QTimer m_changeTimer;
    // Newest message the other device knows about, -1 until it asked for messages
    qint64 m_lastEventId = -1;
};
