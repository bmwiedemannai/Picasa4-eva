#include <QtTest>
#include <QDir>
#include <QImage>
#include <QTemporaryDir>
#include <memory>

#include "cache/MediaImageProvider.h"
#include "cache/ThumbnailProvider.h"
#include "core/AndroidMtpImporter.h"
#include "core/AppController.h"
#include "core/HtmlGalleryExporter.h"
#include "db/DatabaseManager.h"
#include "scanner/FolderScanner.h"

namespace {
QString makeImage(const QString& path, int w = 640, int h = 480) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QImage img(w, h, QImage::Format_RGB32);
    img.fill(Qt::darkCyan);
    img.save(path, "JPEG", 85);
    return path;
}
} // namespace

class TestQuitBackground : public QObject {
    Q_OBJECT
private slots:
    void htmlExporterJoinsOnDestroy() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        QVector<MediaRecord> media;
        for (int i = 0; i < 12; ++i) {
            MediaRecord r;
            r.id = i + 1;
            r.filename = QStringLiteral("img_%1.jpg").arg(i);
            r.fullPath = makeImage(tmp.filePath(QStringLiteral("src/") + r.filename));
            r.mediaType = 0;
            media.push_back(r);
        }

        auto provider = std::make_unique<MediaImageProvider>();
        auto exporter = std::make_unique<HtmlGalleryExporter>();
        exporter->exportCollectionAsync(QStringLiteral("Trip"), media, tmp.filePath(QStringLiteral("out.html")),
                                        800, 80, provider.get());
        exporter.reset(); // cancels and joins worker before provider is destroyed
        provider.reset();
        QVERIFY(true);
    }

#ifndef Q_OS_WIN
    void androidImporterJoinsOnDestroy() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString deviceDir = tmp.filePath(QStringLiteral("mtp/DCIM/Camera"));
        for (int i = 0; i < 12; ++i) {
            makeImage(deviceDir + QStringLiteral("/IMG_%1.jpg").arg(i));
        }

        auto db = std::make_unique<DatabaseManager>();
        QVERIFY(db->initialize(tmp.filePath(QStringLiteral("lib.db"))));
        auto importer = std::make_unique<AndroidMtpImporter>();
        importer->startImportAsync(tmp.filePath(QStringLiteral("mtp")), tmp.filePath(QStringLiteral("dest")),
                                   QStringLiteral("Album"), true, false, db.get());
        importer.reset(); // cancels and joins worker before db is destroyed
        db.reset();
        QVERIFY(true);
    }
#endif

    void controllerShutdownJoinsDeleteAndShareJobs() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        auto db = std::make_unique<DatabaseManager>();
        QVERIFY(db->initialize(tmp.filePath(QStringLiteral("lib.db"))));
        const QString folder = tmp.filePath(QStringLiteral("pics"));
        const qint64 colId = db->upsertFolderCollection(folder, QStringLiteral("pics"), 1000);
        QVERIFY(colId > 0);

        QVariantList deleteList;
        QVariantList shareList;
        for (int i = 0; i < 6; ++i) {
            const QString p = makeImage(folder + QStringLiteral("/p_%1.jpg").arg(i));
            MediaRecord rec;
            rec.folderCollectionId = colId;
            rec.filename = QStringLiteral("p_%1.jpg").arg(i);
            rec.fullPath = p;
            rec.fileSize = QFileInfo(p).size();
            rec.fileMtime = 1000;
            rec.dateTaken = 1000;
            const qint64 id = db->upsertMediaItem(rec);
            QVERIFY(id > 0);
            QVariantMap m{{"id", id}, {"fullPath", p}, {"filename", rec.filename}, {"mediaType", 0}};
            if (i < 2) deleteList.push_back(m);
            else shareList.push_back(m);
        }

        auto scanner = std::make_unique<FolderScanner>(db.get());
        auto thumbs = std::make_unique<ThumbnailProvider>(tmp.filePath(QStringLiteral("thumbs")));
        auto mediaProv = std::make_unique<MediaImageProvider>();
        auto controller = std::make_unique<AppController>(db.get(), scanner.get(), thumbs.get(), mediaProv.get());

        controller->shareItems(shareList);
        controller->deleteItemsFromDisk(deleteList);

        // Mirrors main.cpp: join background jobs before destroying providers, controller, and db.
        controller->shutdownBackgroundJobs();
        for (const QVariant& v : deleteList) {
            QCOMPARE(db->getMediaById(v.toMap().value(QStringLiteral("id")).toLongLong()).id, qint64(0));
        }

        mediaProv.reset();
        thumbs.reset();
        controller.reset();
        scanner.reset();
        db.reset();
    }
};

QTEST_GUILESS_MAIN(TestQuitBackground)
#include "tst_quit_background.moc"
