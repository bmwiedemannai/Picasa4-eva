#include <QtTest>
#include <QDir>
#include <QImage>
#include <QTemporaryDir>

#include "db/DatabaseManager.h"
#include "scanner/FolderScanner.h"

class TestWatchNewSubfolder : public QObject {
    Q_OBJECT
private slots:
#ifndef Q_OS_WIN
    void filesInFolderCreatedWhileWatchingAreIndexed() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        DatabaseManager db;
        QVERIFY(db.initialize(tmp.filePath(QStringLiteral("lib.db"))));
        const QString root = tmp.filePath(QStringLiteral("pics"));
        const QString sub = root + QStringLiteral("/new");
        QVERIFY(QDir().mkpath(root));
        QVERIFY(db.upsertWatchedFolder(root, 2) > 0);

        FolderScanner scanner(&db);
        int finished = 0;
        connect(&scanner, &FolderScanner::scanFinished, this, [&]() { ++finished; });
        scanner.watchDirectory(root);

        QVERIFY(QDir().mkdir(sub));
        QTRY_VERIFY_WITH_TIMEOUT(finished > 0, 10000);

        // The new folder is watched asynchronously, so retry with another file until it is.
        QImage img(64, 48, QImage::Format_RGB32);
        img.fill(Qt::darkCyan);
        bool indexed = false;
        for (int i = 0; i < 5 && !indexed; ++i) {
            QVERIFY(img.save(sub + QStringLiteral("/%1.jpg").arg(i)));
            indexed = QTest::qWaitFor([&]() {
                return db.getMediaByPath(sub + QStringLiteral("/0.jpg")).id > 0;
            }, 2000);
        }
        QVERIFY(indexed);
    }
#endif
};

QTEST_GUILESS_MAIN(TestWatchNewSubfolder)
#include "tst_watch_new_subfolder.moc"
