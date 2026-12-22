#include <QtTest>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QTemporaryDir>

#include <memory>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

#include "db/DatabaseManager.h"
#include "scanner/FolderScanner.h"

class TestReattachExternalRename : public QObject {
    Q_OBJECT

private:
    struct Row {
        qint64 id = 0;
        bool missing = false;
        bool starred = false;
        bool hidden = false;
        int rotation = 0;
        QString editStack;
        qint64 folderCollectionId = 0;
    };

    std::unique_ptr<QTemporaryDir> m_tmp;
    std::unique_ptr<DatabaseManager> m_db;
    std::unique_ptr<FolderScanner> m_scanner;
    QString m_root;
    int m_verifySeq = 0;
    QString m_verifyConn;

    QString p(const QString& relative) const { return QDir::cleanPath(m_root + '/' + relative); }

    // The scanner goes by file extension and fingerprints raw bytes, so any content will do
    static bool writeMedia(const QString& path, const QByteArray& tag) {
        if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
        QByteArray data;
        for (int i = 0; i < 300; ++i) data += tag + '#' + QByteArray::number(i) + '\n';
        QFile f(path);
        return f.open(QIODevice::WriteOnly) && f.write(data) == data.size();
    }

    static bool setMtime(const QString& path, const QDateTime& mtime) {
        QFile f(path);
        return f.open(QIODevice::ReadWrite) && f.setFileTime(mtime, QFileDevice::FileModificationTime);
    }

    // Like a file manager: the copy keeps the modification time (QFile::copy does not)
    static bool copyFile(const QString& from, const QString& to) {
        return QFile::copy(from, to) && setMtime(to, QFileInfo(from).lastModified());
    }

    // Same size, same first and last 64 KB, different middle: the fingerprints collide
    static bool writeCollidingMedia(const QString& path, const QByteArray& tag, const QDateTime& mtime) {
        if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
        const QByteArray data = QByteArray(65536, 'A') + tag.leftJustified(4096, '.', true) + QByteArray(65536, 'Z');
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size()) return false;
        f.close();
        return setMtime(path, mtime);
    }

    bool scan(const QString& root, bool deepScan = false) {
        bool started = false;
        int finished = 0;
        const auto c1 = connect(m_scanner.get(), &FolderScanner::scanStarted, this, [&](const QString&) { started = true; });
        const auto c2 = connect(m_scanner.get(), &FolderScanner::scanFinished, this, [&](int, bool) { ++finished; });
        // scanFolderAsync() ignores a root whose previous scan is still being dequeued; retry until accepted
        QElapsedTimer timer;
        timer.start();
        while (!started && timer.elapsed() < 30000) {
            m_scanner->scanFolderAsync(root, false, deepScan);
            if (!started) QTest::qWait(5);
        }
        const bool ok = started && QTest::qWaitFor([&] { return finished > 0; }, 30000);
        disconnect(c1);
        disconnect(c2);
        return ok;
    }

    void restartScanner() { m_scanner = std::make_unique<FolderScanner>(m_db.get()); }

    QVariant sqlValue(const QString& sql, const QVariantList& binds = {}) {
        QSqlQuery q(QSqlDatabase::database(m_verifyConn));
        q.prepare(sql);
        for (const QVariant& b : binds) q.addBindValue(b);
        if (!q.exec()) {
            qWarning() << "verify query failed:" << q.lastError().text() << sql;
            return {};
        }
        return q.next() ? q.value(0) : QVariant();
    }

    int rowCount(const QString& where = QStringLiteral("1 = 1"), const QVariantList& binds = {}) {
        return sqlValue(QStringLiteral("SELECT COUNT(*) FROM media_items WHERE ") + where, binds).toInt();
    }

    Row rowAt(const QString& fullPath) {
        Row r;
        QSqlQuery q(QSqlDatabase::database(m_verifyConn));
        q.prepare("SELECT id, is_missing, is_starred, is_hidden, rotation, edit_stack_json, folder_collection_id "
                  "FROM media_items WHERE full_path = ?");
        q.addBindValue(QDir::cleanPath(fullPath));
        if (q.exec() && q.next()) {
            r.id = q.value(0).toLongLong();
            r.missing = q.value(1).toInt() != 0;
            r.starred = q.value(2).toInt() != 0;
            r.hidden = q.value(3).toInt() != 0;
            r.rotation = q.value(4).toInt();
            r.editStack = q.value(5).toString();
            r.folderCollectionId = q.value(6).toLongLong();
        }
        return r;
    }

    bool inAlbum(qint64 albumId, qint64 mediaId) {
        return sqlValue("SELECT COUNT(*) FROM collection_members WHERE collection_id = ? AND media_id = ?",
                        {albumId, mediaId}).toInt() == 1;
    }

    QStringList albumPaths(qint64 albumId) {
        QStringList out;
        const auto media = m_db->getMediaForCollection(albumId, "album", {}, false, true);
        for (const MediaRecord& m : media) out << m.fullPath;
        out.sort();
        return out;
    }

    CollectionRecord folderCollection(const QString& folderPath) {
        const auto cols = m_db->getCollections(true);
        for (const CollectionRecord& c : cols) {
            if (c.type == "folder" && c.sourcePath == QDir::cleanPath(folderPath)) return c;
        }
        return {};
    }

    qint64 decorate(const QString& fullPath, qint64 albumId, const QString& editStack = QStringLiteral("{\"crop\":[1,2,3,4]}")) {
        const MediaRecord rec = m_db->getMediaByPath(fullPath);
        if (rec.id <= 0) return 0;
        if (!m_db->setMediaStarred(rec.id, true) || !m_db->setMediaRotation(rec.id, 90) ||
            !m_db->setMediaEditStack(rec.id, editStack) || !m_db->addMediaToCollection(albumId, rec.id)) {
            return 0;
        }
        return rec.id;
    }

    bool hasAllDecorations(const Row& r, qint64 albumId, const QString& editStack = QStringLiteral("{\"crop\":[1,2,3,4]}")) {
        return r.id > 0 && !r.missing && r.starred && r.rotation == 90 && r.editStack == editStack && inAlbum(albumId, r.id);
    }

private slots:
    void init() {
        m_tmp = std::make_unique<QTemporaryDir>();
        QVERIFY(m_tmp->isValid());
        m_root = QDir::cleanPath(m_tmp->path() + "/library");
        QVERIFY(QDir().mkpath(m_root));

        const QString dbPath = m_tmp->path() + "/db/library.db";
        m_db = std::make_unique<DatabaseManager>();
        QVERIFY(m_db->initialize(dbPath));
        QVERIFY(m_db->upsertWatchedFolder(m_root, 1) > 0);
        restartScanner();

        m_verifyConn = QStringLiteral("verify_%1").arg(++m_verifySeq);
        QSqlDatabase vdb = QSqlDatabase::addDatabase("QSQLITE", m_verifyConn);
        vdb.setDatabaseName(dbPath);
        QVERIFY(vdb.open());
    }

    void cleanup() {
        m_scanner.reset();
        m_db.reset();
        {
            QSqlDatabase vdb = QSqlDatabase::database(m_verifyConn, false);
            vdb.close();
        }
        QSqlDatabase::removeDatabase(m_verifyConn);
        m_tmp.reset();
    }

    void folderRenameKeepsMetadata() {
        QVERIFY(writeMedia(p("Trip/a.jpg"), "trip-a"));
        QVERIFY(writeMedia(p("Trip/b.jpg"), "trip-b"));
        QVERIFY(writeMedia(p("Trip/day2/c.jpg"), "trip-c"));
        QVERIFY(writeMedia(p("Other/o.jpg"), "other-o"));
        QVERIFY(scan(m_root));
        QCOMPARE(rowCount(), 4);

        const qint64 album = m_db->createAlbum("Best of");
        QVERIFY(album > 0);
        const qint64 idA = decorate(p("Trip/a.jpg"), album);
        const qint64 idC = decorate(p("Trip/day2/c.jpg"), album, "{\"bw\":true}");
        QVERIFY(idA > 0 && idC > 0);
        const qint64 idB = m_db->getMediaByPath(p("Trip/b.jpg")).id;
        QVERIFY(idB > 0 && m_db->setMediaHidden(idB, true));

        const qint64 tripCol = folderCollection(p("Trip")).id;
        QVERIFY(tripCol > 0);
        QVERIFY(m_db->updateCollectionDescription(tripCol, "Italy 2019"));
        QVERIFY(m_db->setCollectionCustomDate(tripCol, true, 1561939200));
        QVERIFY(m_db->updateCollectionSort(tripCol, 3, true));
        QVERIFY(m_db->setCollectionHidden(tripCol, true));

        QVERIFY(QDir().rename(p("Trip"), p("Trip2")));
        QVERIFY(scan(m_root));

        QCOMPARE(rowCount(), 4);
        QCOMPARE(rowCount("is_missing = 1"), 0);
        QCOMPARE(rowCount("full_path LIKE ?", {p("Trip") + "/%"}), 0);

        const Row a = rowAt(p("Trip2/a.jpg"));
        QCOMPARE(a.id, idA);
        QVERIFY(hasAllDecorations(a, album));
        const Row c = rowAt(p("Trip2/day2/c.jpg"));
        QCOMPARE(c.id, idC);
        QVERIFY(hasAllDecorations(c, album, "{\"bw\":true}"));
        const Row b = rowAt(p("Trip2/b.jpg"));
        QCOMPARE(b.id, idB);
        QVERIFY(b.hidden && !b.missing && !b.starred);
        QCOMPARE(albumPaths(album), QStringList({p("Trip2/a.jpg"), p("Trip2/day2/c.jpg")}));

        const CollectionRecord trip2 = folderCollection(p("Trip2"));
        QVERIFY(trip2.id > 0);
        QCOMPARE(a.folderCollectionId, trip2.id);
        QCOMPARE(trip2.itemCount, 2);

        // Folder settings deliberately stay on the old folder's row
        QVERIFY(trip2.id != tripCol);
        QCOMPARE(trip2.description, QString());
        QVERIFY(!trip2.hasCustomDate && !trip2.isHidden && !trip2.sortDesc);
        QCOMPARE(trip2.sortMode, 0);
        QCOMPARE(sqlValue("SELECT description || '|' || custom_date || '|' || sort_mode || '|' || sort_desc || '|' || is_hidden "
                          "FROM collections WHERE id = ?", {tripCol}).toString(),
                 QString("Italy 2019|1561939200|3|1|1"));

        QVERIFY(scan(m_root));
        QCOMPARE(rowCount(), 4);
        QCOMPARE(rowCount("is_missing = 1"), 0);
        QCOMPARE(rowAt(p("Trip2/a.jpg")).id, idA);
    }

    void inPlaceFileRenameKeepsMetadata() {
        QVERIFY(writeMedia(p("Trip/a.jpg"), "trip-a"));
        QVERIFY(writeMedia(p("Trip/b.jpg"), "trip-b"));
        QVERIFY(scan(m_root));

        const qint64 album = m_db->createAlbum("Best of");
        const qint64 idA = decorate(p("Trip/a.jpg"), album);
        QVERIFY(idA > 0);
        QVERIFY(m_db->updateCollectionDescription(folderCollection(p("Trip")).id, "Italy 2019"));

        QVERIFY(QFile::rename(p("Trip/a.jpg"), p("Trip/sunset at the beach.jpg")));
        QVERIFY(scan(m_root));

        QCOMPARE(rowCount(), 2);
        QCOMPARE(rowCount("is_missing = 1"), 0);
        QCOMPARE(rowAt(p("Trip/a.jpg")).id, qint64(0));
        const Row renamed = rowAt(p("Trip/sunset at the beach.jpg"));
        QCOMPARE(renamed.id, idA);
        QVERIFY(hasAllDecorations(renamed, album));
        QCOMPARE(albumPaths(album), QStringList({p("Trip/sunset at the beach.jpg")}));
        QCOMPARE(folderCollection(p("Trip")).description, QString("Italy 2019"));
    }

    void allMediaMovedOutOfExistingFolder() {
        QVERIFY(writeMedia(p("Inbox/a.jpg"), "inbox-a"));
        QVERIFY(writeMedia(p("Inbox/b.jpg"), "inbox-b"));
        QVERIFY(writeMedia(p("Sorted/s.jpg"), "sorted-s"));
        QVERIFY(scan(m_root));

        const qint64 album = m_db->createAlbum("Best of");
        const qint64 idA = decorate(p("Inbox/a.jpg"), album);
        QVERIFY(idA > 0);
        const qint64 idB = m_db->getMediaByPath(p("Inbox/b.jpg")).id;
        const qint64 inboxCol = folderCollection(p("Inbox")).id;
        QVERIFY(idB > 0 && inboxCol > 0);
        QVERIFY(m_db->setMediaStarred(idB, true));

        QVERIFY(QFile::rename(p("Inbox/a.jpg"), p("Sorted/a.jpg")));
        QVERIFY(QFile::remove(p("Inbox/b.jpg")));
        QVERIFY(QDir(p("Inbox")).exists());
        QVERIFY(scan(m_root));

        QCOMPARE(m_db->getMediaForCollection(inboxCol, "folder", {}, false, true).size(), 0);
        QCOMPARE(folderCollection(p("Inbox")).itemCount, 0);

        QCOMPARE(rowAt(p("Inbox/a.jpg")).id, qint64(0));
        const Row moved = rowAt(p("Sorted/a.jpg"));
        QCOMPARE(moved.id, idA);
        QVERIFY(hasAllDecorations(moved, album));
        QCOMPARE(albumPaths(album), QStringList({p("Sorted/a.jpg")}));

        const Row deleted = rowAt(p("Inbox/b.jpg"));
        QCOMPARE(deleted.id, idB);
        QVERIFY(deleted.missing && deleted.starred);
        QCOMPARE(rowCount(), 3);
        QCOMPARE(rowCount("is_missing = 1"), 1);
    }

    void moveAcrossSeparateScansInEitherOrder() {
        QVERIFY(writeMedia(p("From/a.jpg"), "from-a"));
        QVERIFY(writeMedia(p("From/b.jpg"), "from-b"));
        QVERIFY(writeMedia(p("From/keep.jpg"), "from-keep"));
        QVERIFY(writeMedia(p("To/t.jpg"), "to-t"));
        QVERIFY(scan(m_root));

        const qint64 album = m_db->createAlbum("Best of");
        const qint64 idA = decorate(p("From/a.jpg"), album);
        const qint64 idB = decorate(p("From/b.jpg"), album, "{\"bw\":true}");
        QVERIFY(idA > 0 && idB > 0);

        QVERIFY(QFile::rename(p("From/a.jpg"), p("To/a.jpg")));
        QVERIFY(scan(p("To")));
        QCOMPARE(rowAt(p("To/a.jpg")).id, idA);
        QVERIFY(scan(p("From")));
        QCOMPARE(rowCount(), 4);
        QCOMPARE(rowCount("is_missing = 1"), 0);
        QVERIFY(hasAllDecorations(rowAt(p("To/a.jpg")), album));

        QVERIFY(QFile::rename(p("From/b.jpg"), p("To/b renamed.jpg")));
        QVERIFY(scan(p("From")));
        QVERIFY(rowAt(p("From/b.jpg")).missing);
        QVERIFY(scan(p("To")));
        QCOMPARE(rowCount(), 4);
        QCOMPARE(rowCount("is_missing = 1"), 0);
        const Row b = rowAt(p("To/b renamed.jpg"));
        QCOMPARE(b.id, idB);
        QVERIFY(hasAllDecorations(b, album, "{\"bw\":true}"));
        QCOMPARE(albumPaths(album), QStringList({p("To/a.jpg"), p("To/b renamed.jpg")}));
    }

    void identicalFilesKeepTheirOwnMetadataOnFolderRename() {
        QVERIFY(writeMedia(p("Trip/a.jpg"), "same-bytes"));
        QVERIFY(writeMedia(p("Trip/a (copy).jpg"), "same-bytes"));
        QVERIFY(writeMedia(p("Trip/z.jpg"), "same-bytes"));
        QVERIFY(scan(m_root));
        QCOMPARE(rowCount(), 3);

        const qint64 idA = m_db->getMediaByPath(p("Trip/a.jpg")).id;
        const qint64 idCopy = m_db->getMediaByPath(p("Trip/a (copy).jpg")).id;
        const qint64 idZ = m_db->getMediaByPath(p("Trip/z.jpg")).id;
        QVERIFY(idA > 0 && idCopy > 0 && idZ > 0);
        QVERIFY(m_db->setMediaStarred(idA, true));
        QVERIFY(m_db->setMediaRotation(idCopy, 180));
        QVERIFY(m_db->setMediaEditStack(idZ, "{\"sepia\":true}"));

        QVERIFY(QDir().rename(p("Trip"), p("Trip2")));
        QVERIFY(scan(m_root));

        QCOMPARE(rowCount(), 3);
        QCOMPARE(rowCount("is_missing = 1"), 0);
        const Row a = rowAt(p("Trip2/a.jpg"));
        const Row copy = rowAt(p("Trip2/a (copy).jpg"));
        const Row z = rowAt(p("Trip2/z.jpg"));
        QCOMPARE(a.id, idA);
        QVERIFY(a.starred && a.rotation == 0);
        QCOMPARE(copy.id, idCopy);
        QVERIFY(!copy.starred && copy.rotation == 180);
        QCOMPARE(z.id, idZ);
        QCOMPARE(z.editStack, QString("{\"sepia\":true}"));
    }

    void genuineCopyDoesNotStealMetadata() {
        QVERIFY(writeMedia(p("Trip/a.jpg"), "trip-a"));
        QVERIFY(scan(m_root));
        const qint64 album = m_db->createAlbum("Best of");
        const qint64 idA = decorate(p("Trip/a.jpg"), album);
        QVERIFY(idA > 0);

        QVERIFY(QDir().mkpath(p("Backup")));
        QVERIFY(copyFile(p("Trip/a.jpg"), p("Backup/a.jpg")));
        QVERIFY(copyFile(p("Trip/a.jpg"), p("Trip/a - Copy.jpg")));
        QVERIFY(scan(m_root));
        QVERIFY(scan(m_root, true));

        QCOMPARE(rowCount(), 3);
        QCOMPARE(rowCount("is_missing = 1"), 0);
        const Row original = rowAt(p("Trip/a.jpg"));
        QCOMPARE(original.id, idA);
        QVERIFY(hasAllDecorations(original, album));
        for (const QString& copyPath : {p("Backup/a.jpg"), p("Trip/a - Copy.jpg")}) {
            const Row copy = rowAt(copyPath);
            QVERIFY(copy.id > 0 && copy.id != idA);
            QVERIFY(!copy.missing && !copy.starred && copy.rotation == 0);
            QVERIFY(!inAlbum(album, copy.id));
        }
        QCOMPARE(albumPaths(album), QStringList({p("Trip/a.jpg")}));
    }

    void copyThenDeleteOriginalMovesMetadataToUntouchedCopy() {
        QVERIFY(writeMedia(p("Trip/a.jpg"), "trip-a"));
        QVERIFY(writeMedia(p("Trip/b.jpg"), "trip-b"));
        QVERIFY(scan(m_root));
        const qint64 album = m_db->createAlbum("Best of");
        const qint64 idA = decorate(p("Trip/a.jpg"), album);
        const qint64 idB = decorate(p("Trip/b.jpg"), album, "{\"bw\":true}");
        QVERIFY(idA > 0 && idB > 0);

        QVERIFY(QDir().mkpath(p("New")));
        QVERIFY(copyFile(p("Trip/a.jpg"), p("New/a.jpg")));
        QVERIFY(copyFile(p("Trip/b.jpg"), p("New/b.jpg")));
        QVERIFY(scan(m_root));
        QCOMPARE(rowCount(), 4);
        const qint64 idCopyB = rowAt(p("New/b.jpg")).id;
        QVERIFY(idCopyB > 0 && idCopyB != idB);
        QVERIFY(m_db->setMediaRotation(idCopyB, 270));

        QVERIFY(QFile::remove(p("Trip/a.jpg")));
        QVERIFY(QFile::remove(p("Trip/b.jpg")));
        QVERIFY(scan(m_root));

        const Row a = rowAt(p("New/a.jpg"));
        QCOMPARE(a.id, idA);
        QVERIFY(hasAllDecorations(a, album));
        QCOMPARE(rowAt(p("Trip/a.jpg")).id, qint64(0));

        const Row copyB = rowAt(p("New/b.jpg"));
        QCOMPARE(copyB.id, idCopyB);
        QVERIFY(!copyB.starred && copyB.rotation == 270);
        const Row oldB = rowAt(p("Trip/b.jpg"));
        QCOMPARE(oldB.id, idB);
        QVERIFY(oldB.missing && oldB.starred && inAlbum(album, idB));

        QCOMPARE(rowCount(), 3);
        QCOMPARE(albumPaths(album), QStringList({p("New/a.jpg")}));
    }

    void copyWithDifferentMtimeIsNotMergedAfterwards() {
        QVERIFY(writeMedia(p("Trip/a.jpg"), "trip-a"));
        QVERIFY(setMtime(p("Trip/a.jpg"), QDateTime::fromSecsSinceEpoch(1600000000)));
        QVERIFY(scan(m_root));
        const qint64 album = m_db->createAlbum("Best of");
        const qint64 idA = decorate(p("Trip/a.jpg"), album);
        QVERIFY(idA > 0);
        QVERIFY(QDir().mkpath(p("New")));
        QVERIFY(QFile::copy(p("Trip/a.jpg"), p("New/a.jpg")));
        QVERIFY(setMtime(p("New/a.jpg"), QDateTime::fromSecsSinceEpoch(1700000000)));
        QVERIFY(scan(m_root));
        const qint64 idCopy = rowAt(p("New/a.jpg")).id;
        QVERIFY(idCopy > 0 && idCopy != idA);

        QVERIFY(QFile::remove(p("Trip/a.jpg")));
        QVERIFY(scan(m_root));
        QVERIFY(scan(m_root, true));

        QCOMPARE(rowCount(), 2);
        const Row copy = rowAt(p("New/a.jpg"));
        QCOMPARE(copy.id, idCopy);
        QVERIFY(!copy.missing && !copy.starred && !inAlbum(album, idCopy));
        const Row old = rowAt(p("Trip/a.jpg"));
        QCOMPARE(old.id, idA);
        QVERIFY(old.missing && old.starred && old.rotation == 90 && inAlbum(album, idA));
    }

    void doesNotReattachToDuplicateWhoseFileIsGone() {
        QVERIFY(writeMedia(p("Trip/a.jpg"), "trip-a"));
        QVERIFY(scan(m_root));
        const qint64 album = m_db->createAlbum("Best of");
        const qint64 idA = decorate(p("Trip/a.jpg"), album);
        QVERIFY(idA > 0);
        QVERIFY(QDir().mkpath(p("Copy")));
        QVERIFY(copyFile(p("Trip/a.jpg"), p("Copy/a.jpg")));
        QVERIFY(scan(m_root));
        const qint64 idCopy = rowAt(p("Copy/a.jpg")).id;
        QVERIFY(idCopy > 0 && idCopy != idA);

        QVERIFY(QFile::remove(p("Trip/a.jpg")));
        QVERIFY(QFile::remove(p("Copy/a.jpg")));
        QVERIFY(scan(p("Trip")));

        const Row a = rowAt(p("Trip/a.jpg"));
        QCOMPARE(a.id, idA);
        QVERIFY(a.missing && a.starred && a.rotation == 90 && inAlbum(album, idA));
        QCOMPARE(rowAt(p("Copy/a.jpg")).id, idCopy);
        QCOMPARE(rowCount(), 2);
    }

    void healsLibraryDamagedByEarlierScans() {
        QVERIFY(writeMedia(p("Trip2/a.jpg"), "trip-a"));
        QVERIFY(writeMedia(p("Trip2/b.jpg"), "trip-b"));
        QVERIFY(scan(m_root));
        const MediaRecord freshA = m_db->getMediaByPath(p("Trip2/a.jpg"));
        const MediaRecord freshB = m_db->getMediaByPath(p("Trip2/b.jpg"));
        QVERIFY(freshA.id > 0 && freshB.id > 0 && !freshA.fileFingerprint.isEmpty());

        // Rows as earlier versions left them: same fingerprint + size, old path, flagged missing
        const qint64 oldCol = m_db->upsertFolderCollection(p("Trip"), "Trip", 0);
        QVERIFY(oldCol > 0);
        for (const MediaRecord& fresh : {freshA, freshB}) {
            MediaRecord old = fresh;
            old.id = 0;
            old.folderCollectionId = oldCol;
            old.fullPath = p("Trip/" + fresh.filename);
            QVERIFY(m_db->upsertMediaItem(old) > 0);
        }
        const qint64 album = m_db->createAlbum("Best of");
        const qint64 idOldA = decorate(p("Trip/a.jpg"), album);
        const qint64 idOldB = m_db->getMediaByPath(p("Trip/b.jpg")).id;
        QVERIFY(idOldA > 0 && idOldB > 0);
        QVERIFY(idOldA != freshA.id && idOldB != freshB.id);
        QCOMPARE(m_db->removeMissingMediaInFolder(oldCol, {}), 2);
        QCOMPARE(rowCount(), 4);
        QCOMPARE(rowCount("is_missing = 1"), 2);
        QCOMPARE(albumPaths(album), QStringList());

        restartScanner();
        QVERIFY(scan(m_root));

        const Row a = rowAt(p("Trip2/a.jpg"));
        QCOMPARE(a.id, idOldA);
        QVERIFY(hasAllDecorations(a, album));
        QCOMPARE(rowAt(p("Trip/a.jpg")).id, qint64(0));
        QCOMPARE(rowCount("id = ?", {freshA.id}), 0);
        QCOMPARE(albumPaths(album), QStringList({p("Trip2/a.jpg")}));

        QCOMPARE(rowAt(p("Trip2/b.jpg")).id, freshB.id);
        QVERIFY(rowAt(p("Trip/b.jpg")).missing);
        QCOMPARE(rowCount(), 3);
    }

    void missingRootIsNotPurged() {
        const QString usb = QDir::cleanPath(m_tmp->path() + "/usb");
        const QString unplugged = QDir::cleanPath(m_tmp->path() + "/usb-unplugged");
        QVERIFY(m_db->upsertWatchedFolder(usb, 1) > 0);
        QVERIFY(writeMedia(usb + "/x.jpg", "usb-x"));
        QVERIFY(writeMedia(usb + "/sub/y.jpg", "usb-y"));
        QVERIFY(writeMedia(p("Local/l.jpg"), "local-l"));
        QVERIFY(scan(m_root));
        QVERIFY(scan(usb));
        QCOMPARE(rowCount(), 3);

        const qint64 album = m_db->createAlbum("Best of");
        const qint64 idX = decorate(usb + "/x.jpg", album);
        const qint64 idY = decorate(usb + "/sub/y.jpg", album, "{\"bw\":true}");
        QVERIFY(idX > 0 && idY > 0);

        QVERIFY(QDir().rename(usb, unplugged));
        QVERIFY(copyFile(unplugged + "/x.jpg", p("Local/x.jpg")));
        QVERIFY(copyFile(unplugged + "/sub/y.jpg", p("Local/y.jpg")));
        QVERIFY(scan(m_root));
        QVERIFY(scan(usb));
        QVERIFY(scan(m_root, true));
        restartScanner();
        QVERIFY(scan(m_root));
        QVERIFY(scan(usb));

        QCOMPARE(rowCount(), 5);
        for (const QString& name : {QStringLiteral("x.jpg"), QStringLiteral("y.jpg")}) {
            const Row copy = rowAt(p("Local/" + name));
            QVERIFY(copy.id > 0 && copy.id != idX && copy.id != idY);
            QVERIFY(!copy.starred && copy.rotation == 0 && !inAlbum(album, copy.id));
        }
        const Row offX = rowAt(usb + "/x.jpg");
        const Row offY = rowAt(usb + "/sub/y.jpg");
        QCOMPARE(offX.id, idX);
        QCOMPARE(offY.id, idY);
        QVERIFY(offX.starred && offX.rotation == 90 && inAlbum(album, idX));
        QVERIFY(offY.starred && offY.rotation == 90 && inAlbum(album, idY));

        QVERIFY(QDir().rename(unplugged, usb));
        QVERIFY(scan(usb));
        QCOMPARE(rowCount(), 5);
        QCOMPARE(rowCount("is_missing = 1"), 0);
        const Row x = rowAt(usb + "/x.jpg");
        const Row y = rowAt(usb + "/sub/y.jpg");
        QCOMPARE(x.id, idX);
        QCOMPARE(y.id, idY);
        QVERIFY(hasAllDecorations(x, album));
        QVERIFY(hasAllDecorations(y, album, "{\"bw\":true}"));
        QCOMPARE(albumPaths(album), QStringList({usb + "/sub/y.jpg", usb + "/x.jpg"}));
    }

    void folderSettingsDoNotLeakIntoExistingFolder() {
        QVERIFY(writeMedia(p("Private/p.jpg"), "private-p"));
        QVERIFY(writeMedia(p("Private/q.jpg"), "private-q"));
        QVERIFY(writeMedia(p("Misc/m.jpg"), "misc-m"));
        QVERIFY(scan(m_root));
        const qint64 album = m_db->createAlbum("Best of");
        const qint64 idP = decorate(p("Private/p.jpg"), album);
        QVERIFY(idP > 0);
        const qint64 privateCol = folderCollection(p("Private")).id;
        QVERIFY(m_db->updateCollectionDescription(privateCol, "do not show"));
        QVERIFY(m_db->setCollectionHidden(privateCol, true));

        QVERIFY(QFile::rename(p("Private/p.jpg"), p("Misc/p.jpg")));
        QVERIFY(QDir(p("Private")).removeRecursively());
        QVERIFY(scan(m_root));

        const Row moved = rowAt(p("Misc/p.jpg"));
        QCOMPARE(moved.id, idP);
        QVERIFY(hasAllDecorations(moved, album));
        const CollectionRecord misc = folderCollection(p("Misc"));
        QCOMPARE(misc.itemCount, 2);
        QVERIFY(!misc.isHidden);
        QCOMPARE(misc.description, QString());
        QVERIFY(rowAt(p("Private/q.jpg")).missing);
    }

    void identicalFilesRenamedTogetherAreAllReattached() {
        QVERIFY(writeMedia(p("Trip/a.jpg"), "same-bytes"));
        QVERIFY(writeMedia(p("Trip/b.jpg"), "same-bytes"));
        QVERIFY(writeMedia(p("Trip/c.jpg"), "same-bytes"));
        QVERIFY(scan(m_root));
        const qint64 idA = m_db->getMediaByPath(p("Trip/a.jpg")).id;
        const qint64 idB = m_db->getMediaByPath(p("Trip/b.jpg")).id;
        const qint64 idC = m_db->getMediaByPath(p("Trip/c.jpg")).id;
        QVERIFY(idA > 0 && idB > 0 && idC > 0);
        QVERIFY(m_db->setMediaStarred(idA, true));
        QVERIFY(m_db->setMediaRotation(idB, 180));

        QVERIFY(QDir().rename(p("Trip"), p("Trip2")));
        QVERIFY(QFile::rename(p("Trip2/a.jpg"), p("Trip2/x.jpg")));
        QVERIFY(QFile::rename(p("Trip2/b.jpg"), p("Trip2/y.jpg")));
        QVERIFY(QFile::rename(p("Trip2/c.jpg"), p("Trip2/z.jpg")));
        QVERIFY(scan(m_root));

        QCOMPARE(rowCount(), 3);
        QCOMPARE(rowCount("is_missing = 1"), 0);
        QCOMPARE(rowCount("substr(full_path, 1, length(?)) = ?", {p("Trip2/"), p("Trip2/")}), 3);
        QCOMPARE(rowCount("id = ? AND is_starred = 1 AND rotation = 0", {idA}), 1);
        QCOMPARE(rowCount("id = ? AND is_starred = 0 AND rotation = 180", {idB}), 1);
        QCOMPARE(rowCount("id = ? AND is_starred = 0 AND rotation = 0", {idC}), 1);
    }

    void collidingFingerprintsOfDifferentImagesAreNotMixedUp() {
        const QDateTime t0 = QDateTime::fromSecsSinceEpoch(1600000000);
        QVERIFY(writeCollidingMedia(p("Scans/p1.bmp"), "page one", t0));
        QVERIFY(writeCollidingMedia(p("Scans/p2.bmp"), "page two", t0.addSecs(60)));
        QVERIFY(writeCollidingMedia(p("Scans/p3.bmp"), "page three", t0.addSecs(120)));
        QVERIFY(scan(m_root));
        QCOMPARE(rowCount(), 3);
        QCOMPARE(sqlValue("SELECT COUNT(DISTINCT file_fingerprint || '/' || file_size) FROM media_items").toInt(), 1);
        const qint64 album = m_db->createAlbum("Best of");
        const qint64 id1 = decorate(p("Scans/p1.bmp"), album);
        const qint64 id2 = m_db->getMediaByPath(p("Scans/p2.bmp")).id;
        const qint64 id3 = m_db->getMediaByPath(p("Scans/p3.bmp")).id;
        QVERIFY(id1 > 0 && id2 > 0 && id3 > 0);

        QVERIFY(QFile::remove(p("Scans/p1.bmp")));
        QVERIFY(scan(m_root));
        QVERIFY(scan(m_root, true));
        QCOMPARE(rowCount(), 3);
        const Row gone1 = rowAt(p("Scans/p1.bmp"));
        QCOMPARE(gone1.id, id1);
        QVERIFY(gone1.missing && gone1.starred && inAlbum(album, id1));
        for (const QString& name : {QStringLiteral("p2.bmp"), QStringLiteral("p3.bmp")}) {
            const Row other = rowAt(p("Scans/" + name));
            QVERIFY(other.id == id2 || other.id == id3);
            QVERIFY(!other.missing && !other.starred && other.rotation == 0 && !inAlbum(album, other.id));
        }
        QCOMPARE(albumPaths(album), QStringList());

        QVERIFY(m_db->setMediaRotation(id2, 180));
        QVERIFY(m_db->setMediaEditStack(id3, "{\"sepia\":true}"));
        QVERIFY(QFile::rename(p("Scans/p2.bmp"), p("Scans/zz.bmp")));
        QVERIFY(QFile::rename(p("Scans/p3.bmp"), p("Scans/aa.bmp")));
        QVERIFY(scan(m_root));
        QCOMPARE(rowCount(), 3);
        const Row zz = rowAt(p("Scans/zz.bmp"));
        const Row aa = rowAt(p("Scans/aa.bmp"));
        QCOMPARE(zz.id, id2);
        QVERIFY(!zz.missing && zz.rotation == 180 && !zz.starred && zz.editStack != "{\"sepia\":true}");
        QCOMPARE(aa.id, id3);
        QVERIFY(!aa.missing && aa.rotation == 0 && !aa.starred);
        QCOMPARE(aa.editStack, QString("{\"sepia\":true}"));
        QVERIFY(rowAt(p("Scans/p1.bmp")).missing);
        QCOMPARE(albumPaths(album), QStringList());
    }

    void unreadableFolderIsNotRaided() {
#ifdef Q_OS_UNIX
        if (::geteuid() == 0) QSKIP("permission checks do not apply to root");
        QVERIFY(writeMedia(p("Trip/a.jpg"), "trip-a"));
        QVERIFY(writeMedia(p("Trip/sub/b.jpg"), "trip-b"));
        QVERIFY(writeMedia(p("Other/o.jpg"), "other-o"));
        QVERIFY(scan(m_root));
        const qint64 album = m_db->createAlbum("Best of");
        const qint64 idA = decorate(p("Trip/a.jpg"), album);
        const qint64 idB = decorate(p("Trip/sub/b.jpg"), album, "{\"bw\":true}");
        QVERIFY(idA > 0 && idB > 0);

        QVERIFY(copyFile(p("Trip/a.jpg"), p("Other/a.jpg")));
        QVERIFY(copyFile(p("Trip/sub/b.jpg"), p("Other/b.jpg")));
        const QString locked = p("Trip");
        QVERIFY(QFile::setPermissions(locked, QFileDevice::Permissions()));
        const auto unlock = qScopeGuard([locked] {
            QFile::setPermissions(locked, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        });
        QVERIFY(!QFileInfo::exists(p("Trip/a.jpg"))); // permission denied looks like "absent" to exists()

        QVERIFY(scan(m_root));
        QVERIFY(scan(m_root, true));
        restartScanner();
        QVERIFY(scan(m_root));

        QCOMPARE(rowCount(), 5);
        for (const QString& name : {QStringLiteral("a.jpg"), QStringLiteral("b.jpg")}) {
            const Row copy = rowAt(p("Other/" + name));
            QVERIFY(copy.id > 0 && copy.id != idA && copy.id != idB);
            QVERIFY(!copy.starred && copy.rotation == 0 && !inAlbum(album, copy.id));
        }
        QCOMPARE(rowAt(p("Trip/a.jpg")).id, idA);
        QCOMPARE(rowAt(p("Trip/sub/b.jpg")).id, idB);

        QVERIFY(QFile::setPermissions(locked, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
        QVERIFY(scan(m_root));
        QCOMPARE(rowCount(), 5);
        QCOMPARE(rowCount("is_missing = 1"), 0);
        QVERIFY(hasAllDecorations(rowAt(p("Trip/a.jpg")), album));
        QVERIFY(hasAllDecorations(rowAt(p("Trip/sub/b.jpg")), album, "{\"bw\":true}"));
#else
        QSKIP("POSIX permissions only");
#endif
    }

    void emptyMountPointIsNotRaided() {
        const QString nas = QDir::cleanPath(m_tmp->path() + "/nas");
        const QString away = QDir::cleanPath(m_tmp->path() + "/nas-unmounted");
        QVERIFY(m_db->upsertWatchedFolder(nas, 1) > 0);
        QVERIFY(writeMedia(nas + "/x.jpg", "nas-x"));
        QVERIFY(writeMedia(nas + "/sub/y.jpg", "nas-y"));
        QVERIFY(QDir().mkpath(p("Local")));
        QVERIFY(copyFile(nas + "/x.jpg", p("Local/x.jpg")));
        QVERIFY(scan(m_root));
        QVERIFY(scan(nas));
        QCOMPARE(rowCount(), 3);
        const qint64 album = m_db->createAlbum("Best of");
        const qint64 idX = decorate(nas + "/x.jpg", album);
        const qint64 idY = decorate(nas + "/sub/y.jpg", album, "{\"bw\":true}");
        QVERIFY(idX > 0 && idY > 0);
        const qint64 idCopyX = rowAt(p("Local/x.jpg")).id;
        QVERIFY(idCopyX > 0 && idCopyX != idX);

        QVERIFY(QDir().rename(nas, away));
        QVERIFY(QDir().mkpath(nas));
        QVERIFY(scan(nas));
        QVERIFY(copyFile(away + "/sub/y.jpg", p("Local/y.jpg")));
        QVERIFY(scan(m_root));
        QVERIFY(scan(m_root, true));
        restartScanner();
        QVERIFY(scan(nas));
        QVERIFY(scan(m_root));

        QCOMPARE(rowCount(), 4);
        QCOMPARE(rowAt(p("Local/x.jpg")).id, idCopyX);
        for (const QString& name : {QStringLiteral("x.jpg"), QStringLiteral("y.jpg")}) {
            const Row copy = rowAt(p("Local/" + name));
            QVERIFY(copy.id > 0 && copy.id != idX && copy.id != idY);
            QVERIFY(!copy.missing && !copy.starred && copy.rotation == 0 && !inAlbum(album, copy.id));
        }
        QCOMPARE(rowAt(nas + "/x.jpg").id, idX);
        QCOMPARE(rowAt(nas + "/sub/y.jpg").id, idY);
        QVERIFY(inAlbum(album, idX) && inAlbum(album, idY));

        QVERIFY(QDir().rmdir(nas));
        QVERIFY(QDir().rename(away, nas));
        QVERIFY(scan(nas));
        QCOMPARE(rowCount(), 4);
        QCOMPARE(rowCount("is_missing = 1"), 0);
        QVERIFY(hasAllDecorations(rowAt(nas + "/x.jpg"), album));
        QVERIFY(hasAllDecorations(rowAt(nas + "/sub/y.jpg"), album, "{\"bw\":true}"));
    }

    void emptyMountPointInsideWatchedRootIsNotRaided() {
        const QString nas = p("nas");
        const QString away = QDir::cleanPath(m_tmp->path() + "/nas-unmounted");
        QVERIFY(m_db->upsertWatchedFolder(nas, 1) > 0);
        QVERIFY(writeMedia(nas + "/x.jpg", "nas-x"));
        QVERIFY(writeMedia(p("Local/l.jpg"), "local-l"));
        QVERIFY(scan(m_root));
        const qint64 album = m_db->createAlbum("Best of");
        const qint64 idX = decorate(nas + "/x.jpg", album);
        QVERIFY(idX > 0);

        QVERIFY(QDir().rename(nas, away));
        QVERIFY(QDir().mkpath(nas));
        QVERIFY(copyFile(away + "/x.jpg", p("Local/x.jpg")));
        QVERIFY(scan(m_root));
        QVERIFY(scan(m_root, true));

        QCOMPARE(rowCount(), 3);
        const Row copy = rowAt(p("Local/x.jpg"));
        QVERIFY(copy.id > 0 && copy.id != idX);
        QVERIFY(!copy.starred && copy.rotation == 0 && !inAlbum(album, copy.id));
        QCOMPARE(rowAt(nas + "/x.jpg").id, idX);

        QVERIFY(QDir().rmdir(nas));
        QVERIFY(QDir().rename(away, nas));
        QVERIFY(scan(m_root));
        QCOMPARE(rowCount(), 3);
        QCOMPARE(rowCount("is_missing = 1"), 0);
        QVERIFY(hasAllDecorations(rowAt(nas + "/x.jpg"), album));
    }

    void unwatchedFolderIsNotRaided() {
        const QString ext = QDir::cleanPath(m_tmp->path() + "/ext");
        const qint64 watchId = m_db->upsertWatchedFolder(ext, 1);
        QVERIFY(watchId > 0);
        QVERIFY(writeMedia(ext + "/x.jpg", "ext-x"));
        QVERIFY(writeMedia(p("Local/l.jpg"), "local-l"));
        QVERIFY(scan(m_root));
        QVERIFY(scan(ext));
        const qint64 album = m_db->createAlbum("Best of");
        const qint64 idX = decorate(ext + "/x.jpg", album);
        QVERIFY(idX > 0);
        QVERIFY(m_db->removeWatchedFolder(watchId));

        QVERIFY(QDir().rename(ext, ext + "-unplugged"));
        QVERIFY(copyFile(ext + "-unplugged/x.jpg", p("Local/x.jpg")));
        QVERIFY(scan(m_root));
        QVERIFY(scan(m_root, true));

        QCOMPARE(rowCount(), 3);
        const Row copy = rowAt(p("Local/x.jpg"));
        QVERIFY(copy.id > 0 && copy.id != idX);
        QVERIFY(!copy.starred && copy.rotation == 0 && !inAlbum(album, copy.id));
        const Row x = rowAt(ext + "/x.jpg");
        QCOMPARE(x.id, idX);
        QVERIFY(x.starred && x.rotation == 90 && inAlbum(album, idX));
    }

#ifndef Q_OS_WIN
    void emptyRootWithDifferentCaseDoesNotBlockReattach() {
        // On case-sensitive filesystems (Linux), an empty watched root whose name differs only in
        // case from an active watched root must not be treated as an offline ancestor of that root.
        const QString upper = QDir::cleanPath(m_tmp->path() + "/Photos");
        const QString lower = QDir::cleanPath(m_tmp->path() + "/photos");
        QVERIFY(QDir().mkpath(upper));
        QVERIFY(QDir().mkpath(lower));
        if (QFileInfo(upper).canonicalFilePath() == QFileInfo(lower).canonicalFilePath()) {
            QSKIP("filesystem is case-insensitive");
        }
        QVERIFY(m_db->upsertWatchedFolder(upper, 1) > 0); // stays empty (looks offline)
        QVERIFY(m_db->upsertWatchedFolder(lower, 1) > 0);
        QVERIFY(writeMedia(lower + "/Trip/a.jpg", "case-a"));
        QVERIFY(writeMedia(lower + "/Trip/b.jpg", "case-b"));
        QVERIFY(scan(lower));
        const qint64 album = m_db->createAlbum("Best of");
        const qint64 idA = decorate(lower + "/Trip/a.jpg", album);
        QVERIFY(idA > 0);

        QVERIFY(QFile::rename(lower + "/Trip/a.jpg", lower + "/Trip/renamed.jpg"));
        QVERIFY(scan(lower));

        const Row renamed = rowAt(lower + "/Trip/renamed.jpg");
        QCOMPARE(renamed.id, idA);
        QVERIFY(hasAllDecorations(renamed, album));
    }
#endif
};

QTEST_GUILESS_MAIN(TestReattachExternalRename)
#include "tst_reattach_external_rename.moc"
