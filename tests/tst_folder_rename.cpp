#include <QtTest>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QTemporaryDir>

#include <memory>

#include "cache/MediaImageProvider.h"
#include "cache/ThumbnailProvider.h"
#include "core/AppController.h"
#include "db/DatabaseManager.h"
#include "scanner/FolderScanner.h"

class TstFolderRename : public QObject {
    Q_OBJECT

private:
    qint64 addFolder(const QString& path) {
        return m_db->upsertFolderCollection(path, QDir(path).dirName(), 1000);
    }

    qint64 addMedia(qint64 colId, const QString& folderPath, const QString& filename) {
        MediaRecord rec;
        rec.folderCollectionId = colId;
        rec.filename = filename;
        rec.fullPath = folderPath + "/" + filename;
        rec.fileSize = 1234;
        rec.fileMtime = 1000;
        rec.dateTaken = 1000;
        const qint64 id = m_db->upsertMediaItem(rec);
        m_db->setMediaStarred(id, true);
        m_db->setMediaEditStack(id, QStringLiteral("{\"edit\":\"%1\"}").arg(rec.fullPath));
        return id;
    }

    void markAllMissing(qint64 colId) {
        m_db->removeMissingMediaInFolder(colId, {});
    }

    // Own connection, so it sees only what was committed.
    QList<QStringList> query(const QString& sql) {
        QList<QStringList> rows;
        {
            QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", "tst_folder_rename_reader");
            db.setDatabaseName(m_dbPath);
            if (db.open()) {
                QSqlQuery q(db);
                if (q.exec(sql)) {
                    const int cols = q.record().count();
                    while (q.next()) {
                        QStringList row;
                        for (int i = 0; i < cols; ++i) row << (q.isNull(i) ? QStringLiteral("<null>") : q.value(i).toString());
                        rows << row;
                    }
                }
            }
        }
        QSqlDatabase::removeDatabase("tst_folder_rename_reader");
        return rows;
    }

    QString scalar(const QString& sql) {
        const QList<QStringList> rows = query(sql);
        return rows.isEmpty() ? QStringLiteral("<no row>") : rows.first().join('|');
    }

    QStringList dumpDb() {
        QStringList out;
        for (const QString& table : {QStringLiteral("collections"), QStringLiteral("media_items"),
                                     QStringLiteral("watched_folders"), QStringLiteral("collection_members")}) {
            const QList<QStringList> rows = query("SELECT * FROM " + table + " ORDER BY 1, 2");
            for (const QStringList& row : rows) out << table + ": " + row.join('|');
        }
        return out;
    }

    void makeDirWithFiles(const QString& relDir, const QStringList& files) {
        QVERIFY(QDir().mkpath(m_pics + "/" + relDir));
        for (const QString& f : files) {
            QFile file(m_pics + "/" + relDir + "/" + f);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("x");
        }
    }

    void createController() {
        m_scanner = std::make_unique<FolderScanner>(m_db.get());
        m_thumbs = std::make_unique<ThumbnailProvider>(m_tmp->path() + "/thumbs");
        m_mediaProvider = std::make_unique<MediaImageProvider>();
        m_controller = std::make_unique<AppController>(m_db.get(), m_scanner.get(), m_thumbs.get(), m_mediaProvider.get());
    }

    void buildOldFolderOnDisk() {
        makeDirWithFiles("Old", {"a.jpg"});
        makeDirWithFiles("Old/sub", {"b.jpg"});
        m_oldId = addFolder(m_pics + "/Old");
        m_oldSubId = addFolder(m_pics + "/Old/sub");
        m_aId = addMedia(m_oldId, m_pics + "/Old", "a.jpg");
        m_bId = addMedia(m_oldSubId, m_pics + "/Old/sub", "b.jpg");
    }

    std::unique_ptr<QTemporaryDir> m_tmp;
    QString m_dbPath;
    QString m_pics; // two levels below the temp dir so "../x" stays inside it
    std::unique_ptr<DatabaseManager> m_db;
    std::unique_ptr<FolderScanner> m_scanner;
    std::unique_ptr<ThumbnailProvider> m_thumbs;
    std::unique_ptr<MediaImageProvider> m_mediaProvider;
    std::unique_ptr<AppController> m_controller;
    qint64 m_oldId = 0, m_oldSubId = 0, m_aId = 0, m_bId = 0;

private slots:
    void init() {
        m_tmp = std::make_unique<QTemporaryDir>();
        QVERIFY(m_tmp->isValid());
        m_pics = QDir::cleanPath(m_tmp->path()) + "/lib/pics";
        QVERIFY(QDir().mkpath(m_pics));
        m_dbPath = m_tmp->path() + "/data/library.sqlite";
        m_db = std::make_unique<DatabaseManager>();
        QVERIFY(m_db->initialize(m_dbPath));
    }

    void cleanup() {
        m_controller.reset();
        m_mediaProvider.reset();
        m_thumbs.reset();
        m_scanner.reset();
        m_db.reset();
        const QStringList names = QSqlDatabase::connectionNames();
        for (const QString& name : names) QSqlDatabase::removeDatabase(name);
        m_tmp.reset();
    }

    void db_renameMovesWholeTree() {
        const QString oldPath = m_pics + "/Old", newPath = m_pics + "/New";
        const qint64 oldId = addFolder(oldPath);
        const qint64 subId = addFolder(oldPath + "/sub");
        const qint64 aId = addMedia(oldId, oldPath, "a.jpg");
        const qint64 bId = addMedia(subId, oldPath + "/sub", "b.jpg");
        const qint64 siblingId = addFolder(m_pics + "/Older");
        const qint64 cId = addMedia(siblingId, m_pics + "/Older", "c.jpg");
        QVERIFY(m_db->upsertWatchedFolder(oldPath, 1) > 0);

        QVERIFY(m_db->renameCollection(oldId, "New", newPath));

        QCOMPARE(scalar(QString("SELECT name, source_path FROM collections WHERE id = %1").arg(oldId)), "New|" + newPath);
        QCOMPARE(scalar(QString("SELECT name, source_path FROM collections WHERE id = %1").arg(subId)), "sub|" + newPath + "/sub");
        QCOMPARE(m_db->getMediaById(aId).fullPath, newPath + "/a.jpg");
        QCOMPARE(m_db->getMediaById(bId).fullPath, newPath + "/sub/b.jpg");
        QVERIFY(m_db->getMediaById(bId).isStarred);
        QCOMPARE(m_db->getMediaById(cId).fullPath, m_pics + "/Older/c.jpg");
        QCOMPARE(scalar("SELECT path FROM watched_folders"), newPath);
    }

    void db_unknownCollectionFails() {
        addFolder(m_pics + "/Old");
        const QStringList before = dumpDb();
        QVERIFY(!m_db->renameCollection(4711, "New", m_pics + "/New"));
        QCOMPARE(dumpDb(), before);
    }

    void db_mediaPathConflictRollsBackEverything() {
        const QString oldPath = m_pics + "/Old", newPath = m_pics + "/New";
        const qint64 oldId = addFolder(oldPath);
        const qint64 subId = addFolder(oldPath + "/sub");
        addMedia(oldId, oldPath, "a.jpg");
        addMedia(subId, oldPath + "/sub", "img.jpg");
        QVERIFY(m_db->upsertWatchedFolder(oldPath, 1) > 0);

        const qint64 staleSubId = addFolder(newPath + "/sub");
        addMedia(staleSubId, newPath + "/sub", "img.jpg");
        markAllMissing(staleSubId);

        const QStringList before = dumpDb();
        QVERIFY(!m_db->renameCollection(oldId, "New", newPath));
        QCOMPARE(dumpDb(), before);
    }

    void db_watchedFolderConflictRollsBackEverything() {
        const QString oldPath = m_pics + "/Old", newPath = m_pics + "/New";
        const qint64 oldId = addFolder(oldPath);
        const qint64 subId = addFolder(oldPath + "/sub");
        addMedia(oldId, oldPath, "a.jpg");
        addMedia(subId, oldPath + "/sub", "b.jpg");
        QVERIFY(m_db->upsertWatchedFolder(oldPath, 1) > 0);
        QVERIFY(m_db->upsertWatchedFolder(newPath, 1) > 0);

        const QStringList before = dumpDb();
        QVERIFY(!m_db->renameCollection(oldId, "New", newPath));
        QCOMPARE(dumpDb(), before);
    }

    void db_nestedWatchedRootFollowsRename() {
        const QString oldPath = m_pics + "/Old", newPath = m_pics + "/New";
        const qint64 oldId = addFolder(oldPath);
        addFolder(oldPath + "/inner");
        QVERIFY(m_db->upsertWatchedFolder(m_pics, 1) > 0);
        QVERIFY(m_db->upsertWatchedFolder(oldPath + "/inner", 2) > 0);
        QVERIFY(m_db->upsertWatchedFolder(m_pics + "/Older/inner", 1) > 0);

        QVERIFY(m_db->renameCollection(oldId, "New", newPath));

        QCOMPARE(query("SELECT path, scan_mode FROM watched_folders ORDER BY path"),
                 (QList<QStringList>{{m_pics, "1"}, {newPath + "/inner", "2"}, {m_pics + "/Older/inner", "1"}}));
    }

    void db_renameIntoItselfIsRefused() {
        const QString oldPath = m_pics + "/Old";
        const qint64 oldId = addFolder(oldPath);
        addMedia(oldId, oldPath, "a.jpg");
        const QStringList before = dumpDb();
        QVERIFY(!m_db->renameCollection(oldId, "inner", oldPath + "/inner"));
        QCOMPARE(dumpDb(), before);
    }

    void db_staleRowsAtTargetAreAbsorbed() {
        const QString oldPath = m_pics + "/Old", newPath = m_pics + "/New";
        const qint64 oldId = addFolder(oldPath);
        const qint64 subId = addFolder(oldPath + "/sub");
        const qint64 aId = addMedia(oldId, oldPath, "a.jpg");
        const qint64 bId = addMedia(subId, oldPath + "/sub", "b.jpg");

        const qint64 staleId = addFolder(newPath);
        const qint64 staleSubId = addFolder(newPath + "/sub");
        const qint64 staleOtherId = addFolder(newPath + "/other"); // "Old" has no subfolder "other"
        const qint64 goneId = addMedia(staleId, newPath, "gone.jpg");
        const qint64 gone2Id = addMedia(staleSubId, newPath + "/sub", "gone2.jpg");
        const qint64 gone3Id = addMedia(staleOtherId, newPath + "/other", "gone3.jpg");
        const qint64 albumId = m_db->createAlbum("Best of");
        QVERIFY(m_db->addMediaToCollection(albumId, goneId));
        markAllMissing(staleId);
        markAllMissing(staleSubId);
        markAllMissing(staleOtherId);

        QVERIFY(m_db->renameCollection(oldId, "New", newPath));

        QCOMPARE(query("SELECT id, name, source_path FROM collections WHERE type = 'folder' ORDER BY id"),
                 (QList<QStringList>{{QString::number(oldId), "New", newPath},
                                     {QString::number(subId), "sub", newPath + "/sub"},
                                     {QString::number(staleOtherId), "other", newPath + "/other"}}));
        QCOMPARE(m_db->getMediaById(aId).fullPath, newPath + "/a.jpg");
        QCOMPARE(m_db->getMediaById(bId).fullPath, newPath + "/sub/b.jpg");

        QCOMPARE(scalar(QString("SELECT folder_collection_id, full_path, is_missing, is_starred FROM media_items WHERE id = %1").arg(goneId)),
                 QString("%1|%2|1|1").arg(oldId).arg(newPath + "/gone.jpg"));
        QCOMPARE(scalar(QString("SELECT folder_collection_id, full_path, is_missing, is_starred FROM media_items WHERE id = %1").arg(gone2Id)),
                 QString("%1|%2|1|1").arg(subId).arg(newPath + "/sub/gone2.jpg"));
        QCOMPARE(scalar(QString("SELECT folder_collection_id, full_path, is_missing, is_starred FROM media_items WHERE id = %1").arg(gone3Id)),
                 QString("%1|%2|1|1").arg(staleOtherId).arg(newPath + "/other/gone3.jpg"));
        QCOMPARE(m_db->getMediaById(goneId).editStackJson, QStringLiteral("{\"edit\":\"%1\"}").arg(newPath + "/gone.jpg"));
        QCOMPARE(scalar(QString("SELECT COUNT(*) FROM collection_members WHERE collection_id = %1 AND media_id = %2").arg(albumId).arg(goneId)), "1");
        QCOMPARE(scalar("SELECT COUNT(*) FROM media_items"), "5");
    }

    // Only discriminating where path prefixes match case-insensitively (Windows).
    void db_caseOnlyRenameKeepsSubfolders() {
        const QString oldPath = m_pics + "/trip", newPath = m_pics + "/Trip";
        const qint64 oldId = addFolder(oldPath);
        const qint64 subId = addFolder(oldPath + "/sub");
        QVERIFY(m_db->updateCollectionDescription(subId, "Day two"));
        const qint64 aId = addMedia(oldId, oldPath, "a.jpg");
        const qint64 bId = addMedia(subId, oldPath + "/sub", "b.jpg");

        QVERIFY(m_db->renameCollection(oldId, "Trip", newPath));

        QCOMPARE(query("SELECT id, name, source_path, description FROM collections ORDER BY id"),
                 (QList<QStringList>{{QString::number(oldId), "Trip", newPath, ""},
                                     {QString::number(subId), "sub", newPath + "/sub", "Day two"}}));
        QCOMPARE(query("SELECT id, folder_collection_id, full_path, is_starred FROM media_items ORDER BY id"),
                 (QList<QStringList>{{QString::number(aId), QString::number(oldId), newPath + "/a.jpg", "1"},
                                     {QString::number(bId), QString::number(subId), newPath + "/sub/b.jpg", "1"}}));
    }

    void db_staleRowWithUserMetadataBlocksRename_data() {
        QTest::addColumn<QString>("kind");
        QTest::newRow("description") << "description";
        QTest::newRow("custom date") << "customDate";
        QTest::newRow("hidden") << "hidden";
    }
    void db_staleRowWithUserMetadataBlocksRename() {
        QFETCH(QString, kind);
        const QString oldPath = m_pics + "/Old", newPath = m_pics + "/New";
        const qint64 oldId = addFolder(oldPath);
        addMedia(oldId, oldPath, "a.jpg");
        const qint64 staleId = addFolder(newPath);
        if (kind == "description") QVERIFY(m_db->updateCollectionDescription(staleId, "Summer in Lisbon"));
        if (kind == "customDate") QVERIFY(m_db->setCollectionCustomDate(staleId, true, 1234567));
        if (kind == "hidden") QVERIFY(m_db->setCollectionHidden(staleId, true));

        const QStringList before = dumpDb();
        QVERIFY(!m_db->renameCollection(oldId, "New", newPath));
        QCOMPARE(dumpDb(), before);
    }

    void db_albumRenameIsNameOnly() {
        const qint64 albumId = m_db->createAlbum("Trip");
        const qint64 folderId = addFolder(m_pics + "/Old");
        QVERIFY(m_db->renameCollection(albumId, "50/50 ../Mum & Dad"));
        QCOMPARE(scalar(QString("SELECT type, name, source_path FROM collections WHERE id = %1").arg(albumId)),
                 QStringLiteral("album|50/50 ../Mum & Dad|<null>"));
        QCOMPARE(scalar(QString("SELECT name, source_path FROM collections WHERE id = %1").arg(folderId)), "Old|" + m_pics + "/Old");
    }

    void controller_renamesFolderOnDiskAndInLibrary() {
        buildOldFolderOnDisk();
        if (QTest::currentTestFailed()) return;
        createController();

        m_controller->renameCollection(m_oldId, "folder", m_pics + "/Old", "  New ");

        QVERIFY(!QFileInfo::exists(m_pics + "/Old"));
        QVERIFY(QFileInfo::exists(m_pics + "/New/a.jpg"));
        QVERIFY(QFileInfo::exists(m_pics + "/New/sub/b.jpg"));
        QCOMPARE(scalar(QString("SELECT name, source_path FROM collections WHERE id = %1").arg(m_oldId)), "New|" + m_pics + "/New");
        QCOMPARE(m_db->getMediaById(m_aId).fullPath, m_pics + "/New/a.jpg");
        QCOMPARE(m_db->getMediaById(m_bId).fullPath, m_pics + "/New/sub/b.jpg");
        QVERIFY2(m_controller->statusText().contains("New"), qPrintable(m_controller->statusText()));
    }

    void controller_rejectsNamesThatAreNotASingleFolderName_data() {
        QTest::addColumn<QString>("newName");
        QTest::newRow("parent traversal") << "../escaped";
        QTest::newRow("into sibling") << "Sibling/inner";
        QTest::newRow("backslash") << "Sibling\\inner";
        QTest::newRow("dot-dot") << "..";
        QTest::newRow("dot") << ".";
#ifdef Q_OS_WIN
        QTest::newRow("reserved character") << "What?";
        QTest::newRow("trailing dot") << "New.";
#endif
    }
    void controller_rejectsNamesThatAreNotASingleFolderName() {
        QFETCH(QString, newName);
        buildOldFolderOnDisk();
        makeDirWithFiles("Sibling", {});
        if (QTest::currentTestFailed()) return;
        createController();
        const QStringList before = dumpDb();
        const QStringList picsBefore = QDir(m_pics).entryList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name);

        m_controller->renameCollection(m_oldId, "folder", m_pics + "/Old", newName);

        QVERIFY(QFileInfo::exists(m_pics + "/Old/a.jpg"));
        QVERIFY(QFileInfo::exists(m_pics + "/Old/sub/b.jpg"));
        QCOMPARE(QDir(m_pics).entryList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name), picsBefore);
        QVERIFY(QDir(m_pics + "/Sibling").isEmpty());
        QCOMPARE(QDir(m_pics + "/..").entryList(QDir::AllEntries | QDir::NoDotAndDotDot), QStringList{"pics"});
        QCOMPARE(dumpDb(), before);
        QVERIFY2(!m_controller->statusText().startsWith("Renamed"), qPrintable(m_controller->statusText()));
    }

    void controller_databaseFailureRollsBackDiskRename() {
        makeDirWithFiles("Old", {"a.jpg"});
        makeDirWithFiles("Old/sub", {"img.jpg"});
        m_oldId = addFolder(m_pics + "/Old");
        m_oldSubId = addFolder(m_pics + "/Old/sub");
        addMedia(m_oldId, m_pics + "/Old", "a.jpg");
        addMedia(m_oldSubId, m_pics + "/Old/sub", "img.jpg");
        const qint64 staleSubId = addFolder(m_pics + "/New/sub");
        addMedia(staleSubId, m_pics + "/New/sub", "img.jpg");
        markAllMissing(staleSubId);
        if (QTest::currentTestFailed()) return;
        createController();
        const QStringList before = dumpDb();

        m_controller->renameCollection(m_oldId, "folder", m_pics + "/Old", "New");

        QVERIFY(!QFileInfo::exists(m_pics + "/New"));
        QVERIFY(QFileInfo::exists(m_pics + "/Old/a.jpg"));
        QVERIFY(QFileInfo::exists(m_pics + "/Old/sub/img.jpg"));
        QCOMPARE(dumpDb(), before);
        QVERIFY2(m_controller->statusText().contains("not renamed"), qPrintable(m_controller->statusText()));
    }

#ifndef Q_OS_WIN
    void controller_acceptsNamesOnlyWindowsReserves() {
        buildOldFolderOnDisk();
        if (QTest::currentTestFailed()) return;
        createController();
        const QString newName = QStringLiteral("2021: Rome? <day *1*> \"a|b\" etc.");

        m_controller->renameCollection(m_oldId, "folder", m_pics + "/Old", newName);

        QVERIFY(!QFileInfo::exists(m_pics + "/Old"));
        QVERIFY(QFileInfo::exists(m_pics + "/" + newName + "/sub/b.jpg"));
        QCOMPARE(scalar(QString("SELECT name, source_path FROM collections WHERE id = %1").arg(m_oldId)),
                 newName + "|" + m_pics + "/" + newName);
        QCOMPARE(m_db->getMediaById(m_bId).fullPath, m_pics + "/" + newName + "/sub/b.jpg");
    }
#endif

    void controller_albumNamesAreNotRestricted() {
        const qint64 albumId = m_db->createAlbum("Trip");
        createController();

        m_controller->renameCollection(albumId, "album", QString(), "Mum & Dad 50/50: \"best\"");

        QCOMPARE(scalar(QString("SELECT name FROM collections WHERE id = %1").arg(albumId)),
                 QStringLiteral("Mum & Dad 50/50: \"best\""));
    }
};

QTEST_GUILESS_MAIN(TstFolderRename)
#include "tst_folder_rename.moc"
