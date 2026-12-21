/*
 * Copyright 2019 Richard Liebscher <richard.liebscher@gmail.com>.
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

#include "contactsmanager.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QProcess>
#include <QSet>

#include "vcardbuilder.h"

namespace SailfishConnect {

static Q_LOGGING_CATEGORY(logger, "kdeconnect.contactsmanager");

namespace {

// How long a reading of the contacts is reused: a synchronisation asks for
// them several times in a row.
const int cacheLifetimeMsec = 30 * 1000;
const int helperTimeoutMsec = 15 * 1000;

struct Contact {
    QString id;
    QDateTime modified;
    QString displayLabel;
    QString firstName;
    QString lastName;
    QStringList phoneNumbers;
};

/// Digits that identify a phone number whatever the way it is written:
/// "+33 6 12 34 56 78" and "0612345678" both end with "612345678".
QString significantDigits(const QString& phoneNumber)
{
    QString digits;
    for (const QChar& c : phoneNumber) {
        if (c.isDigit()) {
            digits.append(c);
        }
    }
    return digits.right(9);
}

/// Reads the contacts through the helper program, the only part of the
/// package allowed to open the contacts database.
class SailfishOsContactsManager : public ContactsManager {
public:
    QMap<QString, QDateTime> getLastModifiedTimes() override;
    QMap<QString, QString> exportVCards(const QStringList& requestedIds, const QString& deviceId) override;
    QString lookUpName(const QString& phoneNumber) override;

private:
    const QList<Contact>& contacts();

    QList<Contact> m_contacts;
    QElapsedTimer m_readTime;
};

const QList<Contact>& SailfishOsContactsManager::contacts()
{
    if (m_readTime.isValid() && m_readTime.elapsed() < cacheLifetimeMsec) {
        return m_contacts;
    }

    // Tests can point to a helper that is not installed and to another
    // database; the helper only accepts the latter when it runs without its
    // extra group.
    QString program = QString::fromLocal8Bit(qgetenv("SAILFISHCONNECT_CONTACTS_HELPER"));
    if (program.isEmpty()) {
        program = QStringLiteral(CONTACTS_HELPER_PATH);
    }
    QStringList arguments;
    const QString testDatabase = QString::fromLocal8Bit(qgetenv("SAILFISHCONNECT_CONTACTS_DB"));
    if (!testDatabase.isEmpty()) {
        arguments.append(testDatabase);
    }

    QProcess helper;
    helper.setProcessChannelMode(QProcess::ForwardedErrorChannel);
    helper.start(program, arguments, QIODevice::ReadOnly);
    if (!helper.waitForFinished(helperTimeoutMsec) || helper.exitStatus() != QProcess::NormalExit || helper.exitCode() != 0) {
        qCWarning(logger) << "Cannot read the contacts:" << helper.errorString();
        helper.kill();
        helper.waitForFinished(1000);
        // Keep what was read before, and try again next time
        return m_contacts;
    }

    QList<Contact> result;
    const QList<QByteArray> lines = helper.readAllStandardOutput().split('\n');
    for (const QByteArray& line : lines) {
        const QJsonObject object = QJsonDocument::fromJson(line).object();
        if (object.isEmpty()) {
            continue;
        }
        Contact contact;
        contact.id = QString::number(qint64(object.value(QStringLiteral("id")).toDouble()));
        contact.modified = QDateTime::fromString(object.value(QStringLiteral("modified")).toString(), Qt::ISODate);
        // simplified(): a line break would end the vCard property
        contact.displayLabel = object.value(QStringLiteral("label")).toString().simplified();
        contact.firstName = object.value(QStringLiteral("first")).toString().simplified();
        contact.lastName = object.value(QStringLiteral("last")).toString().simplified();
        const QJsonArray phones = object.value(QStringLiteral("phones")).toArray();
        for (const QJsonValue& phone : phones) {
            contact.phoneNumbers.append(phone.toString().simplified());
        }
        if (contact.displayLabel.isEmpty()) {
            contact.displayLabel = QString(contact.firstName + QLatin1Char(' ') + contact.lastName).trimmed();
        }
        // A contact without name nor number is of no use to the other device
        if (!contact.displayLabel.isEmpty() || !contact.phoneNumbers.isEmpty()) {
            result.append(contact);
        }
    }

    m_contacts = result;
    m_readTime.start();
    return m_contacts;
}

QMap<QString, QDateTime> SailfishOsContactsManager::getLastModifiedTimes()
{
    QMap<QString, QDateTime> result;
    for (const Contact& contact : contacts()) {
        result.insert(contact.id, contact.modified);
    }
    return result;
}

QMap<QString, QString> SailfishOsContactsManager::exportVCards(const QStringList& ids, const QString& deviceId)
{
    QMap<QString, QString> result;
    const QSet<QString> requestedIds = ids.toSet();

    for (const Contact& contact : contacts()) {
        if (!requestedIds.contains(contact.id))
            continue;

        VCardBuilder vcf;
        vcf.addRawProperty(QStringLiteral("FN"), contact.displayLabel);
        for (const QString& tel : contact.phoneNumbers) {
            vcf.addRawProperty(QStringLiteral("TEL;TYPE=home"), tel);
        }
        vcf.addRawProperty(
            QStringLiteral("N"),
            QStringLiteral("%1;%2;;;").arg(contact.lastName, contact.firstName));
        vcf.addRawProperty(
            QStringLiteral("X-KDECONNECT-ID-DEV-") + deviceId,
            contact.id);
        vcf.addRawProperty(
            QStringLiteral("X-KDECONNECT-TIMESTAMP"),
            QString::number(contact.modified.isValid() ? contact.modified.toMSecsSinceEpoch() : 0));

        result.insert(contact.id, vcf.result());
    }

    return result;
}

QString SailfishOsContactsManager::lookUpName(const QString& phoneNumber)
{
    const QString wanted = significantDigits(phoneNumber);
    if (wanted.isEmpty()) {
        return phoneNumber;
    }

    for (const Contact& contact : contacts()) {
        for (const QString& number : contact.phoneNumbers) {
            if (significantDigits(number) == wanted && !contact.displayLabel.isEmpty()) {
                return contact.displayLabel;
            }
        }
    }
    return phoneNumber;
}

} // namespace 

ContactsManager& ContactsManager::instance() {
    static SailfishOsContactsManager instance;
    return instance;
}

} // namespace SailfishConnect
