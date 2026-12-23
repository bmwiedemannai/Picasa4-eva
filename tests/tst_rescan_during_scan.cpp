#include <QtTest>
#include <QDir>
#include <QImage>
#include <QSemaphore>
#include <QTemporaryDir>
#include <atomic>

#include "db/DatabaseManager.h"
#include "scanner/FolderScanner.h"

class TestRescanDuringScan : public QObject {
    Q_OBJECT
private slots:
    void requestDuringRunningScanIsNotDropped() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        DatabaseManager db;
        QVERIFY(db.initialize(tmp.filePath(QStringLiteral("lib.db"))));
        const QString root = tmp.filePath(QStringLiteral("pics"));
        QVERIFY(QDir().mkpath(root));
        QImage img(64, 48, QImage::Format_RGB32);
        img.fill(Qt::darkCyan);
        QVERIFY(img.save(root + QStringLiteral("/first.jpg")));

        // Hold the first scan after it has read the folder, but before it returns.
        QSemaphore scanned;
        QSemaphore resume;
        std::atomic<bool> first{true};
        FolderScanner scanner(&db);
        connect(&scanner, &FolderScanner::scanFinished, this, [&]() {
            if (first.exchange(false)) {
                scanned.release();
                resume.acquire();
            }
        }, Qt::DirectConnection);

        scanner.scanFolderAsync(root, false);
        const bool held = scanned.tryAcquire(1, 10000);
        img.save(root + QStringLiteral("/late.jpg"));
        scanner.scanFolderAsync(root, false);
        resume.release();
        QVERIFY(held);

        QTRY_VERIFY_WITH_TIMEOUT(db.getMediaByPath(root + QStringLiteral("/late.jpg")).id > 0, 5000);
    }
};

QTEST_GUILESS_MAIN(TestRescanDuringScan)
#include "tst_rescan_during_scan.moc"
