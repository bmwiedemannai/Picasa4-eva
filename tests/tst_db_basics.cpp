#include <QtTest>
#include <QDir>
#include <QFile>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>

#include <memory>

#include "db/DatabaseManager.h"

class TstDbBasics : public QObject {
    Q_OBJECT

private:
    std::unique_ptr<QTemporaryDir> m_dir;

    QString dbPath() const { return m_dir->filePath("library.db"); }

    static MediaRecord makeRecord(qint64 folderId, const QString& fullPath, const QString& fingerprint = {}) {
        MediaRecord r;
        r.folderCollectionId = folderId;
        r.fullPath = fullPath;
        r.filename = fullPath.section('/', -1);
        r.fileSize = 1000;
        r.fileMtime = 1700000000;
        r.width = 640;
        r.height = 480;
        r.dateTaken = 1600000000;
        r.fileFingerprint = fingerprint;
        return r;
    }

    QVariant rawQuery(const QString& sql) {
        QVariant result;
        const QString conn = QStringLiteral("tst_raw");
        {
            QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", conn);
            db.setDatabaseName(dbPath());
            if (db.open()) {
                QSqlQuery q(db);
                if (q.exec(sql) && q.next()) result = q.value(0);
            }
        }
        QSqlDatabase::removeDatabase(conn);
        return result;
    }

private slots:
    void init() {
        m_dir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_dir->isValid());
    }

    void cleanup() {
        // DatabaseManager keeps per-thread connections open; close them before the directory is removed.
        const QStringList names = QSqlDatabase::connectionNames();
        for (const QString& name : names) {
            QSqlDatabase::removeDatabase(name);
        }
        m_dir.reset();
    }

    void initializeCreatesSchemaAndVersion() {
        DatabaseManager db;
        QVERIFY(db.initialize(dbPath()));
        QVERIFY(!db.isSchemaIncompatible());
        QCOMPARE(db.databasePath(), dbPath());
        QVERIFY(QFileInfo::exists(dbPath()));

        QCOMPARE(rawQuery("SELECT value FROM schema_meta WHERE key = 'schema_version'").toInt(),
                 DatabaseManager::CURRENT_SCHEMA_VERSION);
        QCOMPARE(db.getTotalIndexedMediaCount(), 0);
        QVERIFY(db.getCollections(true).isEmpty());
        QVERIFY(db.getWatchedFolders().isEmpty());
    }

    void reopenKeepsData() {
        qint64 mediaId = 0;
        {
            DatabaseManager db;
            QVERIFY(db.initialize(dbPath()));
            const qint64 folderId = db.upsertFolderCollection("C:/photos", "photos", 0);
            QVERIFY(folderId > 0);
            mediaId = db.upsertMediaItem(makeRecord(folderId, "C:/photos/a.jpg"));
            QVERIFY(mediaId > 0);
        }
        DatabaseManager db;
        QVERIFY(db.initialize(dbPath()));
        QVERIFY(!db.isSchemaIncompatible());
        QCOMPARE(db.getTotalIndexedMediaCount(), 1);
        QCOMPARE(db.getMediaById(mediaId).fullPath, QString("C:/photos/a.jpg"));
    }

    void unversionedSchemaIsRejected() {
        {
            DatabaseManager db;
            QVERIFY(db.initialize(dbPath()));
        }
        rawQuery("DELETE FROM schema_meta");

        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Incompatible database schema version"));
        DatabaseManager db;
        QVERIFY(!db.initialize(dbPath()));
        QVERIFY(db.isSchemaIncompatible());
    }

    void newerSchemaVersionIsKept() {
        {
            DatabaseManager db;
            QVERIFY(db.initialize(dbPath()));
        }
        rawQuery("UPDATE schema_meta SET value = '99'");

        DatabaseManager db;
        QVERIFY(db.initialize(dbPath()));
        QCOMPARE(rawQuery("SELECT value FROM schema_meta").toInt(), 99);
    }

    void olderSchemaIsUpgraded() {
        const QString schemaSql = "SELECT group_concat(c, ' ') FROM (SELECT m.name || '.' || p.name || ':' || p.type || ':' "
                                  "|| COALESCE(p.dflt_value, '') AS c FROM sqlite_master m, pragma_table_info(m.name) p "
                                  "UNION ALL SELECT name FROM sqlite_master WHERE type = 'index' ORDER BY 1)";
        qint64 folderId = 0, geoId = 0, goneId = 0, plainId = 0, albumId = 0;
        {
            DatabaseManager db;
            QVERIFY(db.initialize(dbPath()));
            folderId = db.upsertFolderCollection("C:/trip", "trip", 0);
            MediaRecord geo = makeRecord(folderId, "C:/trip/geo.jpg");
            MediaRecord gone = makeRecord(folderId, "C:/trip/gone.jpg");
            geo.hasGps = gone.hasGps = true;
            geoId = db.upsertMediaItem(geo);
            goneId = db.upsertMediaItem(gone);
            plainId = db.upsertMediaItem(makeRecord(folderId, "C:/trip/plain.jpg"));
            albumId = db.createAlbum("Best of", "");
            QVERIFY(db.setMediaStarred(geoId, true) && db.addMediaToCollection(albumId, geoId));
            QCOMPARE(db.removeMissingMediaInFolder(folderId, {"geo.jpg", "plain.jpg"}), 1);
        }
        const QString currentSchema = rawQuery(schemaSql).toString();

        // Back to schema version 3 (949aa77) and its 40 columns: one added since then belongs in this list and
        // in the upgrade.
        for (const char* sql : {"DROP INDEX idx_media_gps_coords", "ALTER TABLE media_items DROP COLUMN gps_lat",
                                "ALTER TABLE media_items DROP COLUMN gps_lon",
                                "ALTER TABLE media_items DROP COLUMN missing_since",
                                "ALTER TABLE media_items DROP COLUMN metadata_json",
                                "UPDATE schema_meta SET value = '3'"}) {
            rawQuery(sql);
        }
        QCOMPARE(rawQuery("SELECT COUNT(*) FROM sqlite_master m, pragma_table_info(m.name) "
                          "WHERE m.name NOT LIKE 'sqlite_%'").toInt(), 40);

        // With the index name taken the last step fails: nothing of the upgrade may remain.
        rawQuery("CREATE TABLE idx_media_gps_coords (name_taken)");
        const QString version3Schema = rawQuery(schemaSql).toString();
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Schema init failed"));
        DatabaseManager db;
        QVERIFY(!db.initialize(dbPath()));
        QVERIFY(!db.isSchemaIncompatible());
        QCOMPARE(rawQuery(schemaSql).toString(), version3Schema);
        rawQuery("DROP TABLE idx_media_gps_coords");

        QVERIFY(db.initialize(dbPath()));
        QCOMPARE(rawQuery(schemaSql).toString(), currentSchema);
        QCOMPARE(rawQuery("SELECT value FROM schema_meta").toInt(), DatabaseManager::CURRENT_SCHEMA_VERSION);
        QVERIFY(db.getMediaById(geoId).isStarred);
        QCOMPARE(db.getMediaForCollection(albumId, "album").size(), 1);
        // Only the geotagged file that is still there is due for a re-read by the next scan, and only once.
        const qint64 mtime = db.getMediaById(plainId).fileMtime;
        QCOMPARE(db.getMediaById(goneId).fileMtime, mtime);
        QCOMPARE(db.getMediaById(geoId).fileMtime, -mtime);
        QVERIFY(db.initialize(dbPath()));
        QCOMPARE(db.getMediaById(geoId).fileMtime, -mtime);
        // Flagged missing before that scan, it has its mtime back for re-attachment.
        QCOMPARE(db.removeMissingMediaInFolder(folderId, {"plain.jpg"}), 1);
        QCOMPARE(db.getMediaById(geoId).fileMtime, mtime);
    }

    void mediaRoundTrip() {
        DatabaseManager db;
        QVERIFY(db.initialize(dbPath()));
        const qint64 folderId = db.upsertFolderCollection("C:/photos", "photos", 0);
        QVERIFY(folderId > 0);

        MediaRecord in = makeRecord(folderId, "C:/photos/beach.jpg", "fp-beach");
        in.hasGps = true;
        in.gpsLat = 48.5;
        in.gpsLon = -2.25;
        in.metadataJson = R"({"_v":1,"camera":"TestCam"})";
        const qint64 id = db.upsertMediaItem(in);
        QVERIFY(id > 0);

        const MediaRecord out = db.getMediaById(id);
        QCOMPARE(out.id, id);
        QCOMPARE(out.folderCollectionId, folderId);
        QCOMPARE(out.fullPath, in.fullPath);
        QCOMPARE(out.filename, QString("beach.jpg"));
        QCOMPARE(out.fileSize, in.fileSize);
        QCOMPARE(out.fileMtime, in.fileMtime);
        QCOMPARE(out.mediaType, 0);
        QCOMPARE(out.width, 640);
        QCOMPARE(out.height, 480);
        QCOMPARE(out.dateTaken, in.dateTaken);
        QVERIFY(out.hasGps);
        QCOMPARE(out.gpsLat, 48.5);
        QCOMPARE(out.gpsLon, -2.25);
        QCOMPARE(out.fileFingerprint, QString("fp-beach"));
        QCOMPARE(out.metadataJson, in.metadataJson);
        QVERIFY(!out.isStarred);
        QVERIFY(!out.isHidden);
        QCOMPARE(out.rotation, 0);

        QCOMPARE(db.getMediaByPath("C:/photos/beach.jpg").id, id);
        QCOMPARE(db.getMediaByPath("C:/photos/nope.jpg").id, 0);
        QVERIFY(db.hasFingerprint("fp-beach", in.fileSize));
        QVERIFY(!db.hasFingerprint("fp-beach", in.fileSize + 1));
        QVERIFY(!db.hasFingerprint("", in.fileSize));

        const QVector<MediaRecord> listed = db.getMediaForCollection(folderId, "folder");
        QCOMPARE(listed.size(), 1);
        QCOMPARE(listed.first().id, id);

        const QVector<CollectionRecord> cols = db.getCollections();
        QCOMPARE(cols.size(), 1);
        QCOMPARE(cols.first().type, QString("folder"));
        QCOMPARE(cols.first().sourcePath, QString("C:/photos"));
        QCOMPARE(cols.first().itemCount, 1);
        QCOMPARE(cols.first().gpsCount, 1);
    }

    void userEditsSurviveRescan() {
        DatabaseManager db;
        QVERIFY(db.initialize(dbPath()));
        const qint64 folderId = db.upsertFolderCollection("C:/photos", "photos", 0);
        MediaRecord rec = makeRecord(folderId, "C:/photos/a.jpg", "fp-a");
        const qint64 id = db.upsertMediaItem(rec);
        QVERIFY(id > 0);

        const QString editStack = R"({"brightness":0.2,"grayscale":true})";
        QVERIFY(db.setMediaStarred(id, true));
        QVERIFY(db.setMediaHidden(id, true));
        QVERIFY(db.setMediaRotation(id, 90));
        QVERIFY(db.setMediaEditStack(id, editStack));
        QVERIFY(db.setMediaMetadataJson(id, R"({"_v":1,"iso":"ISO 200"})"));

        MediaRecord out = db.getMediaById(id);
        QVERIFY(out.isStarred);
        QVERIFY(out.isHidden);
        QCOMPARE(out.rotation, 90);
        QCOMPARE(out.editStackJson, editStack);
        QCOMPARE(out.metadataJson, QString(R"({"_v":1,"iso":"ISO 200"})"));

        rec.fileSize = 2000;
        rec.fileMtime += 60;
        QCOMPARE(db.upsertMediaItem(rec), id);
        out = db.getMediaById(id);
        QCOMPARE(out.fileSize, 2000);
        QVERIFY(out.isStarred);
        QVERIFY(out.isHidden);
        QCOMPARE(out.rotation, 90);
        QCOMPARE(out.editStackJson, editStack);
        QCOMPARE(db.getTotalIndexedMediaCount(), 1);

        QVERIFY(db.getMediaForCollection(folderId, "folder").isEmpty());
        QCOMPARE(db.getMediaForCollection(folderId, "folder", {}, /*starredOnly*/ true, /*showHidden*/ true).size(), 1);

        QVERIFY(db.setMediaStarred(id, false));
        QVERIFY(db.getMediaForCollection(folderId, "folder", {}, true, true).isEmpty());
    }

    void relocateRewritesOnlyTheGivenRoot() {
        DatabaseManager db;
        QVERIFY(db.initialize(dbPath()));

        QVERIFY(db.upsertWatchedFolder("C:/photos", 2) > 0);
        QVERIFY(db.upsertWatchedFolder("C:/photos2", 2) > 0);
        const qint64 rootId = db.upsertFolderCollection("C:/photos", "photos", 0);
        const qint64 subId = db.upsertFolderCollection("C:/photos/2024/trip", "trip", 0);
        const qint64 otherId = db.upsertFolderCollection("C:/photos2", "photos2", 0);
        const qint64 otherSubId = db.upsertFolderCollection("C:/photos2/2024", "2024", 0);

        const qint64 rootMedia = db.upsertMediaItem(makeRecord(rootId, "C:/photos/a.jpg"));
        const qint64 subMedia = db.upsertMediaItem(makeRecord(subId, "C:/photos/2024/trip/b.jpg"));
        const qint64 otherMedia = db.upsertMediaItem(makeRecord(otherId, "C:/photos2/c.jpg"));
        const qint64 otherSubMedia = db.upsertMediaItem(makeRecord(otherSubId, "C:/photos2/2024/d.jpg"));
        QVERIFY(rootMedia > 0 && subMedia > 0 && otherMedia > 0 && otherSubMedia > 0);

        const QString editStack = R"({"contrast":1.5})";
        QVERIFY(db.setMediaStarred(subMedia, true));
        QVERIFY(db.setMediaRotation(subMedia, 270));
        QVERIFY(db.setMediaEditStack(subMedia, editStack));
        const qint64 albumId = db.createAlbum("Best of");
        QVERIFY(albumId > 0);
        QVERIFY(db.addMediaToCollection(albumId, subMedia));

        QCOMPARE(db.relocateWatchedFolder("C:/photos", "D:/pictures"), 2);

        QCOMPARE(db.getMediaById(rootMedia).fullPath, QString("D:/pictures/a.jpg"));
        const MediaRecord moved = db.getMediaById(subMedia);
        QCOMPARE(moved.fullPath, QString("D:/pictures/2024/trip/b.jpg"));
        QCOMPARE(moved.folderCollectionId, subId);
        QVERIFY(moved.isStarred);
        QCOMPARE(moved.rotation, 270);
        QCOMPARE(moved.editStackJson, editStack);
        const QVector<MediaRecord> albumItems = db.getMediaForCollection(albumId, "album");
        QCOMPARE(albumItems.size(), 1);
        QCOMPARE(albumItems.first().id, subMedia);

        QCOMPARE(db.getMediaById(otherMedia).fullPath, QString("C:/photos2/c.jpg"));
        QCOMPARE(db.getMediaById(otherSubMedia).fullPath, QString("C:/photos2/2024/d.jpg"));

        QHash<qint64, QString> sourcePaths;
        QHash<qint64, QString> names;
        const QVector<CollectionRecord> cols = db.getCollections(true);
        for (const CollectionRecord& c : cols) {
            sourcePaths.insert(c.id, c.sourcePath);
            names.insert(c.id, c.name);
        }
        QCOMPARE(sourcePaths.value(rootId), QString("D:/pictures"));
        QCOMPARE(names.value(rootId), QString("pictures"));
        QCOMPARE(sourcePaths.value(subId), QString("D:/pictures/2024/trip"));
        QCOMPARE(names.value(subId), QString("trip"));
        QCOMPARE(sourcePaths.value(otherId), QString("C:/photos2"));
        QCOMPARE(sourcePaths.value(otherSubId), QString("C:/photos2/2024"));

        QStringList watched;
        const QVector<WatchedFolderRecord> folders = db.getWatchedFolders();
        for (const WatchedFolderRecord& w : folders) watched << w.path;
        watched.sort();
        QCOMPARE(watched, QStringList({"C:/photos2", "D:/pictures"}));

        QCOMPARE(db.relocateWatchedFolder("D:/pictures", "D:/pictures/"), 0);
    }

    void missingFilesAreSoftDeleted() {
        DatabaseManager db;
        QVERIFY(db.initialize(dbPath()));
        const qint64 folderId = db.upsertFolderCollection("C:/photos", "photos", 0);
        const qint64 keepId = db.upsertMediaItem(makeRecord(folderId, "C:/photos/keep.jpg", "fp-keep"));
        const MediaRecord goneRec = makeRecord(folderId, "C:/photos/gone.jpg", "fp-gone");
        const qint64 goneId = db.upsertMediaItem(goneRec);
        QVERIFY(keepId > 0 && goneId > 0);
        QVERIFY(db.setMediaStarred(goneId, true));

        QCOMPARE(db.removeMissingMediaInFolder(folderId, QSet<QString>{"keep.jpg"}), 1);
        QCOMPARE(db.getTotalIndexedMediaCount(), 1);
        QCOMPARE(db.getAllActiveMediaPaths(), QStringList({"C:/photos/keep.jpg"}));
        const QVector<MediaRecord> listed = db.getMediaForCollection(folderId, "folder");
        QCOMPARE(listed.size(), 1);
        QCOMPARE(listed.first().id, keepId);
        QVERIFY(!db.hasFingerprint("fp-gone", goneRec.fileSize));
        QVERIFY(!db.getExistingMediaInfoInFolder(folderId).contains("gone.jpg"));
        QCOMPARE(db.getMediaById(goneId).id, goneId);
        QCOMPARE(db.removeMissingMediaInFolder(folderId, QSet<QString>{"keep.jpg"}), 0);

        QCOMPARE(db.upsertMediaItem(goneRec), goneId);
        QCOMPARE(db.getTotalIndexedMediaCount(), 2);
        QVERIFY(db.getMediaById(goneId).isStarred);
        QVERIFY(db.hasFingerprint("fp-gone", goneRec.fileSize));
    }

    void missingRowIsReattachedByFingerprint() {
        const QString root = m_dir->filePath("photos");
        QVERIFY(QDir().mkpath(root + "/old"));
        QVERIFY(QDir().mkpath(root + "/new"));
        QFile moved(root + "/new/renamed.jpg");
        QVERIFY(moved.open(QIODevice::WriteOnly));
        moved.close();

        DatabaseManager db;
        QVERIFY(db.initialize(dbPath()));
        QVERIFY(db.upsertWatchedFolder(root, 0) > 0);
        const qint64 oldFolder = db.upsertFolderCollection(root + "/old", "old", 0);
        const qint64 newFolder = db.upsertFolderCollection(root + "/new", "new", 0);
        const MediaRecord original = makeRecord(oldFolder, root + "/old/a.jpg", "fp-a");
        const qint64 id = db.upsertMediaItem(original);
        QVERIFY(id > 0);
        QVERIFY(db.setMediaStarred(id, true));
        QVERIFY(db.setMediaEditStack(id, R"({"warmth":0.1})"));
        const qint64 albumId = db.createAlbum("Keepers");
        QVERIFY(albumId > 0);
        QVERIFY(db.addMediaToCollection(albumId, id));

        QCOMPARE(db.removeMissingMediaInFolder(oldFolder, {}), 1);

        // Which row id survives is deliberately not checked.
        const MediaRecord movedRec = makeRecord(newFolder, root + "/new/renamed.jpg", "fp-a");
        const qint64 movedId = db.upsertMediaItem(movedRec);
        QVERIFY(movedId > 0);
        const MediaRecord out = db.getMediaById(movedId);
        QCOMPARE(out.fullPath, QString(root + "/new/renamed.jpg"));
        QCOMPARE(out.filename, QString("renamed.jpg"));
        QCOMPARE(out.folderCollectionId, newFolder);
        QVERIFY(out.isStarred);
        QCOMPARE(out.editStackJson, QString(R"({"warmth":0.1})"));
        QCOMPARE(db.getTotalIndexedMediaCount(), 1);
        QCOMPARE(db.getAllActiveMediaPaths(), QStringList({root + "/new/renamed.jpg"}));
        const QVector<MediaRecord> albumItems = db.getMediaForCollection(albumId, "album");
        QCOMPARE(albumItems.size(), 1);
        QCOMPARE(albumItems.first().fullPath, QString(root + "/new/renamed.jpg"));

        const qint64 otherId = db.upsertMediaItem(makeRecord(newFolder, root + "/new/other.jpg", "fp-other"));
        QVERIFY(otherId > 0);
        QVERIFY(otherId != movedId);
        QCOMPARE(db.getTotalIndexedMediaCount(), 2);
    }

    void albumMembership() {
        DatabaseManager db;
        QVERIFY(db.initialize(dbPath()));
        const qint64 folderId = db.upsertFolderCollection("C:/photos", "photos", 0);
        const qint64 a = db.upsertMediaItem(makeRecord(folderId, "C:/photos/a.jpg"));
        const qint64 b = db.upsertMediaItem(makeRecord(folderId, "C:/photos/b.jpg"));
        const qint64 albumId = db.createAlbum("Holiday", "2024");
        QVERIFY(a > 0 && b > 0 && albumId > 0);

        QVERIFY(db.addMediaToCollection(albumId, a));
        QVERIFY(db.addMediaToCollection(albumId, b));
        QVERIFY(db.addMediaToCollection(albumId, b)); // adding twice is harmless
        QCOMPARE(db.getMediaForCollection(albumId, "album").size(), 2);
        QCOMPARE(db.getCollectionDescriptions().value(albumId), QString("2024"));

        QVERIFY(db.removeMediaFromCollection(albumId, a));
        const QVector<MediaRecord> members = db.getMediaForCollection(albumId, "album");
        QCOMPARE(members.size(), 1);
        QCOMPARE(members.first().id, b);

        QVERIFY(!db.deleteAlbum(folderId));
        QVERIFY(db.deleteAlbum(albumId));
        QVERIFY(db.getMediaForCollection(albumId, "album").isEmpty());
        QCOMPARE(db.getTotalIndexedMediaCount(), 2);
        QCOMPARE(db.getMediaForCollection(folderId, "folder").size(), 2);
    }
};

QTEST_GUILESS_MAIN(TstDbBasics)
#include "tst_db_basics.moc"
