#include <QtTest>
#include <QSqlDatabase>
#include <QTemporaryDir>

#include "db/DatabaseManager.h"
#include "models/UnifiedGalleryModel.h"

class TstAdjacentItem : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;

private slots:
    void cleanup() {
        const QStringList names = QSqlDatabase::connectionNames();
        for (const QString& name : names) {
            QSqlDatabase::removeDatabase(name);
        }
    }

    // The model caches the media of 16 collections. Stepping left or up from the first photo loads every
    // empty album before it, which evicts the photo's own collection from that cache.
    void steppingPastManyEmptyAlbumsKeepsCurrentItem() {
        DatabaseManager db;
        QVERIFY(db.initialize(m_dir.filePath("library.db")));
        for (int i = 0; i < 20; ++i) {
            QVERIFY(db.createAlbum(QString("Empty album %1").arg(i)) > 0);
        }
        MediaRecord rec;
        rec.folderCollectionId = db.upsertFolderCollection("/lib/trip", "trip", 1700000000);
        rec.fullPath = "/lib/trip/a.jpg";
        rec.filename = "a.jpg";
        rec.fileSize = 10;
        rec.fileMtime = 1700000000;
        rec.dateTaken = 1700000000;
        const qint64 id = db.upsertMediaItem(rec);
        QVERIFY(id > 0);

        UnifiedGalleryModel model;
        model.rebuild(&db, db.getCollections(), QString(), false, false);

        QCOMPARE(model.adjacentMediaItem(id, -1, 0).value("filename").toString(), QStringLiteral("a.jpg"));
        QCOMPARE(model.adjacentMediaItem(id, 0, -1).value("filename").toString(), QStringLiteral("a.jpg"));
    }
};

QTEST_GUILESS_MAIN(TstAdjacentItem)
#include "tst_adjacent_item.moc"
