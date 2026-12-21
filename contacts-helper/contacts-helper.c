/*
 * Copyright 2026 Boris Solodki <solboki@solodki.fr>.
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

/*
 * Prints the contacts of the phone on standard output, one JSON object per
 * line: {"id":12,"modified":"...","label":"...","first":"...","last":"...",
 * "phones":["..."]}
 *
 * Installed setgid "privileged" to read the contacts database, so it takes
 * nothing from its caller: the database is the one of the calling user, found
 * through the password database, opened read-only, and the queries are fixed.
 * Only when it runs without that extra group (tests) may the database be
 * given as argument.
 */

#include <pwd.h>
#include <sqlite3.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

#define DATABASE "/.local/share/system/privileged/Contacts/qtcontacts-sqlite/contacts.db"

/* Contacts of the aggregate collection: one per person, whatever the number
 * of address books the person is in. Deleted ones only keep a change flag. */
#define CONTACTS_QUERY \
    "SELECT c.contactId, c.modified, d.displayLabel, n.firstName, n.lastName " \
    "FROM Contacts c " \
    "LEFT JOIN DisplayLabels d ON d.contactId = c.contactId " \
    "LEFT JOIN Names n ON n.contactId = c.contactId " \
    "WHERE c.collectionId = 1 AND c.changeFlags < 4 AND c.isDeactivated = 0 " \
    "ORDER BY c.contactId"

#define PHONES_QUERY \
    "SELECT DISTINCT phoneNumber FROM PhoneNumbers WHERE contactId = ? AND phoneNumber <> ''"

static void print_string(const unsigned char *text)
{
    putchar('"');
    for (; text && *text; ++text) {
        if (*text == '"' || *text == '\\') {
            putchar('\\');
            putchar(*text);
        } else if (*text < 0x20) {
            printf("\\u%04x", *text);
        } else {
            putchar(*text); /* UTF-8 goes through unchanged */
        }
    }
    putchar('"');
}

int main(int argc, char **argv)
{
    char path[4096];
    sqlite3 *db = NULL;
    sqlite3_stmt *contacts = NULL;
    sqlite3_stmt *phones = NULL;
    int status = 1;

    if (argc > 1 && getegid() == getgid() && geteuid() == getuid()) {
        snprintf(path, sizeof(path), "%s", argv[1]);
    } else {
        const struct passwd *user = getpwuid(getuid());
        if (!user || !user->pw_dir
            || snprintf(path, sizeof(path), "%s%s", user->pw_dir, DATABASE) >= (int)sizeof(path)) {
            fprintf(stderr, "cannot find the home directory\n");
            return 1;
        }
    }

    if (sqlite3_open_v2(path, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) {
        fprintf(stderr, "cannot open the contacts database: %s\n", db ? sqlite3_errmsg(db) : "out of memory");
        goto end;
    }
    sqlite3_busy_timeout(db, 3000);

    if (sqlite3_prepare_v2(db, CONTACTS_QUERY, -1, &contacts, NULL) != SQLITE_OK
        || sqlite3_prepare_v2(db, PHONES_QUERY, -1, &phones, NULL) != SQLITE_OK) {
        fprintf(stderr, "cannot read the contacts: %s\n", sqlite3_errmsg(db));
        goto end;
    }

    while (sqlite3_step(contacts) == SQLITE_ROW) {
        int first = 1;

        printf("{\"id\":%lld,\"modified\":", (long long)sqlite3_column_int64(contacts, 0));
        print_string(sqlite3_column_text(contacts, 1));
        printf(",\"label\":");
        print_string(sqlite3_column_text(contacts, 2));
        printf(",\"first\":");
        print_string(sqlite3_column_text(contacts, 3));
        printf(",\"last\":");
        print_string(sqlite3_column_text(contacts, 4));
        printf(",\"phones\":[");

        sqlite3_reset(phones);
        sqlite3_bind_int64(phones, 1, sqlite3_column_int64(contacts, 0));
        while (sqlite3_step(phones) == SQLITE_ROW) {
            if (!first) {
                putchar(',');
            }
            first = 0;
            print_string(sqlite3_column_text(phones, 0));
        }
        printf("]}\n");
    }
    status = ferror(stdout) ? 1 : 0;

end:
    sqlite3_finalize(contacts);
    sqlite3_finalize(phones);
    sqlite3_close(db);
    return status;
}
