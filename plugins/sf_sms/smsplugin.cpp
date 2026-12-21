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

#include "smsplugin.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDir>
#include <QBuffer>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QLoggingCategory>
#include <QSqlError>
#include <QSqlQuery>

#include <KPluginFactory>

#include <core/device.h>

K_PLUGIN_CLASS_WITH_JSON(SmsPlugin, "sailfishconnect_sms.json")

static Q_LOGGING_CATEGORY(logger, "SailfishConnect.Sms")

// A Telepathy message: a header followed by its parts
typedef QList<QVariantMap> TelepathyMessage;

namespace {

const QString packetTypeSmsRequest = QStringLiteral("kdeconnect.sms.request");
const QString packetTypeSmsRequestConversations = QStringLiteral("kdeconnect.sms.request_conversations");
const QString packetTypeSmsRequestConversation = QStringLiteral("kdeconnect.sms.request_conversation");
const QString packetTypeSmsRequestAttachment = QStringLiteral("kdeconnect.sms.request_attachment");
const QString packetTypeSmsMessages = QStringLiteral("kdeconnect.sms.messages");
const QString packetTypeSmsAttachmentFile = QStringLiteral("kdeconnect.sms.attachment_file");

// commhistory: events of type 2 are SMS, 6 are MMS; direction 1 is inbound
const int directionInbound = 1;

// Message types of the KDE Connect protocol (the ones of Android)
const int messageTypeInbox = 1;
const int messageTypeSent = 2;
const int eventTextMessage = 1;

const int maxMessagesPerPacket = 2000;
const int thumbnailSize = 320;

const QString defaultAccount = QStringLiteral("/org/freedesktop/Telepathy/Account/ring/tel/ril_0");

// Columns every query selecting messages has to return, for readMessages()
const QString messageColumns = QStringLiteral(
    "e.id, e.groupId, e.remoteUid, g.remoteUids, e.freeText, e.subject, "
    "e.startTime, e.direction, e.isRead, e.hasMessageParts");

const QString messageFilter = QStringLiteral(
    "e.type IN (2, 6) AND COALESCE(e.isDeleted, 0) = 0 AND COALESCE(e.isDraft, 0) = 0");

QString databasePath()
{
    return QDir::homePath() + QStringLiteral("/.local/share/commhistory/commhistory.db");
}

/// Name the other device stores an attachment under: unique, and free of
/// anything that could lead it out of its folder
QString attachmentName(qint64 partId, const QString &path)
{
    QString name = QFileInfo(path).fileName();
    for (QChar &c : name) {
        if (!c.isLetterOrNumber() && c != QLatin1Char('.') && c != QLatin1Char('-') && c != QLatin1Char('_')) {
            c = QLatin1Char('_');
        }
    }
    return QStringLiteral("mms-%1-%2").arg(partId).arg(name);
}

/// Small JPEG preview of a picture, base64 encoded, empty for anything else
QString thumbnail(const QString &path)
{
    QImageReader reader(path);
    // Received pictures are not always what their extension says
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(true);
    const QSize size = reader.size();
    if (!size.isValid()) {
        return QString();
    }
    // Scaling while decoding keeps a multi-megapixel photo from being loaded whole
    reader.setScaledSize(size.scaled(thumbnailSize, thumbnailSize, Qt::KeepAspectRatio).boundedTo(size));
    const QImage image = reader.read();
    if (image.isNull()) {
        return QString();
    }
    QByteArray data;
    QBuffer buffer(&data);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "JPEG", 75);
    return QString::fromLatin1(data.toBase64());
}

QString cleanNumber(const QString &number)
{
    QString result;
    for (const QChar &c : number) {
        if (c.isDigit() || c == QLatin1Char('+') || c == QLatin1Char('*') || c == QLatin1Char('#')) {
            result.append(c);
        }
    }
    // Short codes and alphanumeric senders have nothing to clean
    return result.isEmpty() ? number.trimmed() : result;
}

} // namespace

SmsPlugin::SmsPlugin(QObject *parent, const QVariantList &args)
    : KdeConnectPlugin(parent, args)
{
    qDBusRegisterMetaType<TelepathyMessage>();

    // The history is written in several steps, wait for it to settle
    m_changeTimer.setSingleShot(true);
    m_changeTimer.setInterval(700);
    connect(&m_changeTimer, &QTimer::timeout, this, &SmsPlugin::sendNewMessages);
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this] {
        m_changeTimer.start();
        watchHistory(); // A replaced file is no longer watched
    });
}

SmsPlugin::~SmsPlugin()
{
    const QString connectionName = m_database.connectionName();
    if (m_database.isOpen()) {
        m_database.close();
    }
    m_database = QSqlDatabase();
    if (!connectionName.isEmpty()) {
        QSqlDatabase::removeDatabase(connectionName);
    }
}

bool SmsPlugin::ensureDatabase()
{
    if (m_database.isOpen()) {
        return true;
    }

    const QString connectionName = QStringLiteral("sailfishconnect-sms-") + device()->id();
    m_database = QSqlDatabase::contains(connectionName)
        ? QSqlDatabase::database(connectionName, false)
        : QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
    m_database.setDatabaseName(databasePath());
    // Only ever read: the history belongs to the Messages application
    m_database.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=3000"));

    if (!m_database.open()) {
        qCWarning(logger) << "Cannot open the message history:" << m_database.lastError().text();
        return false;
    }
    return true;
}

void SmsPlugin::watchHistory()
{
    // The database is in WAL mode: new messages land in the -wal file first
    const QStringList files{databasePath(), databasePath() + QStringLiteral("-wal")};
    for (const QString &file : files) {
        if (QFile::exists(file) && !m_watcher.files().contains(file)) {
            m_watcher.addPath(file);
        }
    }
}

QVariantList SmsPlugin::readMessages(QSqlQuery &query)
{
    QVariantList messages;
    while (query.next()) {
        const qint64 id = query.value(0).toLongLong();

        // An event has no remote address in a group conversation
        QString addressList = query.value(2).toString();
        if (addressList.isEmpty()) {
            addressList = query.value(3).toString();
        }
        QVariantList addresses;
        for (const QString &address : addressList.split(QLatin1Char('\n'), QString::SkipEmptyParts)) {
            addresses.append(QVariantMap{{QStringLiteral("address"), address}});
        }

        // MMS: the text, with the subject when there is one; the files come as attachments
        QString body = query.value(4).toString();
        const QString subject = query.value(5).toString();
        if (!subject.isEmpty()) {
            body = body.isEmpty() ? subject : subject + QLatin1Char('\n') + body;
        }

        QVariantMap message;
        message.insert(QStringLiteral("_id"), id);
        message.insert(QStringLiteral("thread_id"), query.value(1).toLongLong());
        message.insert(QStringLiteral("addresses"), addresses);
        message.insert(QStringLiteral("body"), body);
        // The protocol wants milliseconds, the history has seconds
        message.insert(QStringLiteral("date"), query.value(6).toLongLong() * 1000);
        message.insert(QStringLiteral("type"), query.value(7).toInt() == directionInbound ? messageTypeInbox : messageTypeSent);
        message.insert(QStringLiteral("read"), query.value(8).toInt() != 0 ? 1 : 0);
        message.insert(QStringLiteral("event"), eventTextMessage);
        if (query.value(9).toInt() != 0) {
            const QVariantList attachments = readAttachments(id);
            if (!attachments.isEmpty()) {
                message.insert(QStringLiteral("attachments"), attachments);
            }
        }
        messages.append(message);

        m_lastEventId = qMax(m_lastEventId, id);
    }
    return messages;
}

/// Files of an MMS, without its text (already in the message) nor its layout
QVariantList SmsPlugin::readAttachments(qint64 eventId)
{
    QVariantList attachments;
    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("SELECT id, contentType, path FROM MessageParts WHERE eventId = :event ORDER BY id"));
    query.bindValue(QStringLiteral(":event"), eventId);
    if (!query.exec()) {
        qCWarning(logger) << "Cannot read the attachments:" << query.lastError().text();
        return attachments;
    }
    while (query.next()) {
        const QString mimeType = query.value(1).toString().section(QLatin1Char(';'), 0, 0).trimmed().toLower();
        const QString path = query.value(2).toString();
        if (mimeType == QLatin1String("text/plain") || mimeType.startsWith(QLatin1String("application/smil")) || !QFile::exists(path)) {
            continue;
        }
        const qint64 partId = query.value(0).toLongLong();
        QVariantMap attachment;
        attachment.insert(QStringLiteral("part_id"), partId);
        attachment.insert(QStringLiteral("mime_type"), mimeType);
        attachment.insert(QStringLiteral("unique_identifier"), attachmentName(partId, path));
        attachment.insert(QStringLiteral("encoded_thumbnail"), mimeType.startsWith(QLatin1String("image/")) ? thumbnail(path) : QString());
        attachments.append(attachment);
    }
    return attachments;
}

/// Sends the file of an attachment the other device has seen in a message
void SmsPlugin::sendAttachment(const NetworkPacket &np)
{
    if (!ensureDatabase()) {
        return;
    }

    // The file is looked up from the identifier of the part: the other device never names a path
    QSqlQuery query(m_database);
    query.prepare(QStringLiteral(
        "SELECT p.id, p.path FROM MessageParts p JOIN Events e ON e.id = p.eventId WHERE p.id = :part AND e.type = 6"));
    query.bindValue(QStringLiteral(":part"), np.get<qint64>(QStringLiteral("part_id"), -1));
    if (!query.exec() || !query.next()) {
        qCWarning(logger) << "Unknown attachment requested";
        return;
    }
    const qint64 partId = query.value(0).toLongLong();
    const QString path = query.value(1).toString();

    const QFileInfo info(path);
    if (!info.isFile() || !info.isReadable()) {
        qCWarning(logger) << "The file of the attachment is gone";
        return;
    }

    NetworkPacket packet(packetTypeSmsAttachmentFile);
    packet.set(QStringLiteral("filename"), attachmentName(partId, path));
    // Left closed: the upload opens it
    packet.setPayload(QSharedPointer<QFile>(new QFile(path)), info.size());
    sendPacket(packet);
}

void SmsPlugin::sendMessages(const QVariantList &messages)
{
    NetworkPacket packet(packetTypeSmsMessages);
    packet.set(QStringLiteral("version"), 2);
    packet.set(QStringLiteral("messages"), messages);
    sendPacket(packet);
}

qint64 SmsPlugin::lastEventId()
{
    QSqlQuery query(m_database);
    if (query.exec(QStringLiteral("SELECT MAX(id) FROM Events")) && query.next()) {
        return query.value(0).toLongLong();
    }
    return 0;
}

/// Latest message of every conversation
void SmsPlugin::sendConversations()
{
    if (!ensureDatabase()) {
        return;
    }
    const qint64 newestEvent = lastEventId();

    QSqlQuery query(m_database);
    query.setForwardOnly(true);
    const QString sql = QStringLiteral(
        "SELECT %1 FROM Events e JOIN Groups g ON g.id = e.groupId "
        "WHERE %2 AND e.id = (SELECT e2.id FROM Events e2 "
        "  WHERE e2.groupId = e.groupId AND e2.type IN (2, 6) "
        "  AND COALESCE(e2.isDeleted, 0) = 0 AND COALESCE(e2.isDraft, 0) = 0 "
        "  ORDER BY e2.startTime DESC, e2.id DESC LIMIT 1) "
        "ORDER BY e.startTime DESC").arg(messageColumns, messageFilter);
    if (!query.exec(sql)) {
        qCWarning(logger) << "Cannot list the conversations:" << query.lastError().text();
        return;
    }

    sendMessages(readMessages(query));

    // From now on the other device is told about new messages
    m_lastEventId = qMax(m_lastEventId, newestEvent);
    watchHistory();
}

/// Messages of one conversation, newest first, optionally only those before a date
void SmsPlugin::sendConversation(const NetworkPacket &np)
{
    if (!ensureDatabase()) {
        return;
    }

    const qint64 threadId = np.get<qint64>(QStringLiteral("threadID"), -1);
    const qint64 before = np.get<qint64>(QStringLiteral("rangeStartTimestamp"), -1);
    qint64 limit = np.get<qint64>(QStringLiteral("numberToRequest"), -1);
    if (limit <= 0 || limit > maxMessagesPerPacket) {
        limit = maxMessagesPerPacket;
    }

    QSqlQuery query(m_database);
    query.setForwardOnly(true);
    query.prepare(QStringLiteral(
        "SELECT %1 FROM Events e JOIN Groups g ON g.id = e.groupId "
        "WHERE %2 AND e.groupId = :thread AND (:all = 1 OR e.startTime * 1000 < :before) "
        "ORDER BY e.startTime DESC, e.id DESC LIMIT :limit").arg(messageColumns, messageFilter));
    query.bindValue(QStringLiteral(":thread"), threadId);
    query.bindValue(QStringLiteral(":all"), before <= 0 ? 1 : 0);
    query.bindValue(QStringLiteral(":before"), before);
    query.bindValue(QStringLiteral(":limit"), limit);
    if (!query.exec()) {
        qCWarning(logger) << "Cannot read the conversation:" << query.lastError().text();
        return;
    }

    const qint64 known = m_lastEventId;
    sendMessages(readMessages(query));
    if (known == -1) {
        // Reading an old conversation doesn't start the notifications of new messages
        m_lastEventId = -1;
    }
}

/// Messages received or sent since the other device last got some
void SmsPlugin::sendNewMessages()
{
    if (m_lastEventId < 0 || !ensureDatabase()) {
        return;
    }

    QSqlQuery query(m_database);
    query.setForwardOnly(true);
    query.prepare(QStringLiteral(
        "SELECT %1 FROM Events e JOIN Groups g ON g.id = e.groupId "
        "WHERE %2 AND e.id > :last ORDER BY e.id LIMIT :limit").arg(messageColumns, messageFilter));
    query.bindValue(QStringLiteral(":last"), m_lastEventId);
    query.bindValue(QStringLiteral(":limit"), maxMessagesPerPacket);
    if (!query.exec()) {
        qCWarning(logger) << "Cannot read the new messages:" << query.lastError().text();
        return;
    }

    const QVariantList messages = readMessages(query);
    if (!messages.isEmpty()) {
        sendMessages(messages);
    }
}

void SmsPlugin::sendSms(const NetworkPacket &np)
{
    // Version 2 of the packet has a list of addresses, version 1 a single number
    QStringList numbers;
    const QVariantList addresses = np.get<QVariantList>(QStringLiteral("addresses"));
    for (const QVariant &address : addresses) {
        numbers.append(address.toMap().value(QStringLiteral("address")).toString());
    }
    if (numbers.isEmpty()) {
        numbers.append(np.get<QString>(QStringLiteral("phoneNumber")));
    }
    const QString body = np.get<QString>(QStringLiteral("messageBody"));

    const QString account = sendingAccount();
    for (const QString &number : numbers) {
        const QString target = cleanNumber(number);
        if (target.isEmpty() || body.isEmpty()) {
            qCWarning(logger) << "Ignoring a request to send a message without number or text";
            continue;
        }
        sendTextMessage(account, target, body);
    }
}

/// Telepathy account (SIM) of the last message, the one the user is most likely using
QString SmsPlugin::sendingAccount()
{
    if (ensureDatabase()) {
        QSqlQuery query(m_database);
        if (query.exec(QStringLiteral(
                "SELECT localUid FROM Events WHERE type = 2 AND localUid LIKE '/org/freedesktop/Telepathy/Account/ring/tel/%' "
                "ORDER BY id DESC LIMIT 1"))
            && query.next()) {
            return query.value(0).toString();
        }
    }
    return defaultAccount;
}

void SmsPlugin::sendTextMessage(const QString &account, const QString &number, const QString &body)
{
    const TelepathyMessage message{
        QVariantMap{{QStringLiteral("message-type"), QVariant::fromValue<uint>(0)}}, // Normal message
        QVariantMap{{QStringLiteral("content-type"), QStringLiteral("text/plain")}, {QStringLiteral("content"), body}},
    };

    QDBusMessage call = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.Telepathy.ChannelDispatcher"),
        QStringLiteral("/org/freedesktop/Telepathy/ChannelDispatcher"),
        QStringLiteral("org.freedesktop.Telepathy.ChannelDispatcher.Interface.Messages.DRAFT"),
        QStringLiteral("SendMessage"));
    call << QVariant::fromValue(QDBusObjectPath(account)) << number << QVariant::fromValue(message) << QVariant::fromValue<uint>(0);

    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(call, 60000), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *watcher) {
        watcher->deleteLater();
        const QDBusPendingReply<QString> reply = *watcher;
        if (reply.isError()) {
            qCWarning(logger) << "The message could not be sent:" << reply.error().message();
        }
        // Sent or failed, the history has changed: tell the other device
        m_changeTimer.start();
    });
}

void SmsPlugin::receivePacket(const NetworkPacket &np)
{
    if (np.type() == packetTypeSmsRequest) {
        sendSms(np);
    } else if (np.type() == packetTypeSmsRequestConversations) {
        sendConversations();
    } else if (np.type() == packetTypeSmsRequestConversation) {
        sendConversation(np);
    } else if (np.type() == packetTypeSmsRequestAttachment) {
        sendAttachment(np);
    }
}

#include "smsplugin.moc"
