# Builds a contacts database with the tables the helper reads and two made-up people.
import sqlite3, sys
db = sqlite3.connect(sys.argv[1])
db.executescript("""
CREATE TABLE Contacts (contactId INTEGER PRIMARY KEY, collectionId INTEGER, modified DATETIME, isDeactivated BOOL DEFAULT 0, changeFlags INTEGER DEFAULT 0);
CREATE TABLE DisplayLabels (detailId INTEGER PRIMARY KEY, contactId INTEGER, displayLabel TEXT);
CREATE TABLE Names (detailId INTEGER PRIMARY KEY, contactId INTEGER, firstName TEXT, lastName TEXT);
CREATE TABLE PhoneNumbers (detailId INTEGER PRIMARY KEY, contactId INTEGER, phoneNumber TEXT);
INSERT INTO Contacts VALUES (10, 1, '2026-01-02T03:04:05.678Z', 0, 0), (11, 2, '2026-01-02T03:04:05.678Z', 0, 0),
                            (12, 1, NULL, 0, 0), (13, 1, '2026-01-02T03:04:05.678Z', 0, 4);
INSERT INTO DisplayLabels VALUES (1, 10, 'Ada "Test" Lovelace'), (2, 11, 'Duplicate of Ada'), (3, 12, 'Émile Zola'), (4, 13, 'Deleted Person');
INSERT INTO Names VALUES (1, 10, 'Ada', 'Lovelace'), (2, 12, 'Émile', 'Zola');
INSERT INTO PhoneNumbers VALUES (1, 10, '+33 6 00 00 00 01'), (2, 10, '0600000001'), (3, 10, '+33 6 00 00 00 01'), (4, 12, '0100000002');
""")
db.commit()
