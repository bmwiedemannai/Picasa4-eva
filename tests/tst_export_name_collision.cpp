#include <QtTest>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QUrl>

#include "cache/MediaImageProvider.h"
#include "cache/ThumbnailProvider.h"
#include "core/AppController.h"
#include "db/DatabaseManager.h"
#include "scanner/FolderScanner.h"

class TestExportNameCollision : public QObject {
    Q_OBJECT
private slots:
    void sameNamedFilesAreBothExported() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        QVariantList items;
        for (const QString& folder : {QStringLiteral("2023"), QStringLiteral("2024")}) {
            QVERIFY(QDir().mkpath(tmp.filePath(folder)));
            QFile file(tmp.filePath(folder + "/IMG_0001.JPG"));
            QVERIFY(file.open(QIODevice::WriteOnly) && file.write(folder.toUtf8()) == folder.size());
            items.push_back(QVariantMap{{"fullPath", file.fileName()}});
        }
        QVERIFY(QDir().mkpath(tmp.filePath("out")));

        DatabaseManager db;
        QVERIFY(db.initialize(tmp.filePath("lib.db")));
        FolderScanner scanner(&db);
        ThumbnailProvider thumbs(tmp.filePath("thumbs"));
        MediaImageProvider mediaProvider;
        AppController controller(&db, &scanner, &thumbs, &mediaProvider);
        controller.exportItemsToFolder(items, QUrl::fromLocalFile(tmp.filePath("out")));

        QStringList contents;
        for (const QFileInfo& fi : QDir(tmp.filePath("out")).entryInfoList(QDir::Files, QDir::Name)) {
            QFile file(fi.filePath());
            QVERIFY(file.open(QIODevice::ReadOnly));
            contents << fi.fileName() + "=" + file.readAll();
        }
        QCOMPARE(contents, (QStringList{"IMG_0001 (2).JPG=2024", "IMG_0001.JPG=2023"}));

        controller.exportItemsToFolder({items.first()}, QUrl::fromLocalFile(tmp.filePath("2023")));
        QCOMPARE(QDir(tmp.filePath("2023")).entryList(QDir::Files), QStringList{"IMG_0001.JPG"});
    }
};

QTEST_GUILESS_MAIN(TestExportNameCollision)
#include "tst_export_name_collision.moc"
