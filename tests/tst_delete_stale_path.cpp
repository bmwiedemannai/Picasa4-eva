#include <QtTest>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include "cache/MediaImageProvider.h"
#include "cache/ThumbnailProvider.h"
#include "core/AppController.h"
#include "db/DatabaseManager.h"
#include "scanner/FolderScanner.h"

class TestDeleteStalePath : public QObject {
    Q_OBJECT
private slots:
    // QML passes the path from its selection snapshot, which a folder rename leaves outdated.
    void deleteAfterFolderRenameTrashesTheFile() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString oldDir = QDir::cleanPath(tmp.filePath("Old"));
        const QString newDir = QDir::cleanPath(tmp.filePath("New"));
        QVERIFY(QDir().mkpath(oldDir));
        QFile file(oldDir + "/a.jpg");
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write("x") == 1);
        file.close();

        DatabaseManager db;
        QVERIFY(db.initialize(tmp.filePath("lib.db")));
        MediaRecord rec;
        rec.folderCollectionId = db.upsertFolderCollection(oldDir, "Old", 1000);
        rec.filename = "a.jpg";
        rec.fullPath = oldDir + "/a.jpg";
        const qint64 id = db.upsertMediaItem(rec);
        QVERIFY(id > 0);

        FolderScanner scanner(&db);
        ThumbnailProvider thumbs(tmp.filePath("thumbs"));
        MediaImageProvider mediaProvider;
        AppController controller(&db, &scanner, &thumbs, &mediaProvider);
        controller.renameCollection(rec.folderCollectionId, "folder", oldDir, "New");
        QVERIFY(QFileInfo::exists(newDir + "/a.jpg"));

        qputenv("XDG_DATA_HOME", tmp.path().toUtf8());
        controller.deleteFromDisk(id, oldDir + "/a.jpg");
        controller.shutdownBackgroundJobs();

        QVERIFY(!QFileInfo::exists(newDir + "/a.jpg"));
        QCOMPARE(db.getMediaById(id).id, qint64(0));
    }
};

QTEST_GUILESS_MAIN(TestDeleteStalePath)
#include "tst_delete_stale_path.moc"
