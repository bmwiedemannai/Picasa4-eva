#include <QtTest>
#include <QBuffer>
#include <QColor>
#include <QImage>
#include <QQuickImageResponse>
#include <QQuickTextureFactory>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QUrl>

#include <memory>
#include <vector>

#include "cache/ThumbnailProvider.h"

class TstThumbnailScrollMode : public QObject {
    Q_OBJECT

private:
    std::unique_ptr<QTemporaryDir> m_dir;

    QString cacheDir() const { return m_dir->filePath(QStringLiteral("thumbcache")); }
    QString blobDbPath() const { return cacheDir() + QStringLiteral("/thumbcache.db"); }

    static QByteArray makeJpegBytes(const QColor& color, int size = 160) {
        QImage img(size, size, QImage::Format_RGB32);
        img.fill(color);
        QByteArray bytes;
        QBuffer buf(&bytes);
        if (!buf.open(QIODevice::WriteOnly) || !img.save(&buf, "JPEG", 85)) {
            return {};
        }
        return bytes;
    }

    static bool writeSourceJpeg(const QString& path, const QColor& color, int size = 256) {
        QImage img(size, size, QImage::Format_RGB32);
        img.fill(color);
        return img.save(path, "JPEG", 85);
    }

    void seedL2Blob(const QString& key, const QByteArray& jpegBytes) {
        const QString conn = QStringLiteral("tst_seed_l2");
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
            db.setDatabaseName(blobDbPath());
            QVERIFY(db.open());
            QSqlQuery q(db);
            q.prepare(QStringLiteral("INSERT OR REPLACE INTO thumbnails (cache_key, jpeg_data) VALUES (:k, :d)"));
            q.bindValue(QStringLiteral(":k"), key);
            q.bindValue(QStringLiteral(":d"), jpegBytes);
            QVERIFY(q.exec());
        }
        QSqlDatabase::removeDatabase(conn);
    }

    bool hasL2Blob(const QString& key) {
        bool exists = false;
        const QString conn = QStringLiteral("tst_check_l2");
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
            db.setDatabaseName(blobDbPath());
            if (db.open()) {
                QSqlQuery q(db);
                q.prepare(QStringLiteral("SELECT 1 FROM thumbnails WHERE cache_key = :k LIMIT 1"));
                q.bindValue(QStringLiteral(":k"), key);
                exists = q.exec() && q.next();
            }
        }
        QSqlDatabase::removeDatabase(conn);
        return exists;
    }

    static QString requestId(const QString& fullPath, const QString& fp = {}) {
        QString id = QString::fromUtf8(QUrl::toPercentEncoding(fullPath));
        if (!fp.isEmpty()) {
            id += QStringLiteral("?fp=") + fp;
        }
        return id;
    }

    static bool hasValidImage(QQuickImageResponse* resp) {
        std::unique_ptr<QQuickTextureFactory> tf(resp->textureFactory());
        return tf && !tf->image().isNull();
    }

private slots:
    void init() {
        m_dir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_dir->isValid());
    }

    void cleanup() {
        const QStringList names = QSqlDatabase::connectionNames();
        for (const QString& name : names) {
            QSqlDatabase::removeDatabase(name);
        }
        m_dir.reset();
    }

    void fastModeBlocksL2UntilCacheOnly() {
        ThumbnailProvider provider(cacheDir());
        const QString fp = QStringLiteral("fp_l2_only_1");
        const QString missingSource = m_dir->filePath(QStringLiteral("does_not_exist.jpg"));
        const QByteArray bytes = makeJpegBytes(Qt::blue);
        QVERIFY(!bytes.isEmpty());
        seedL2Blob(fp + QStringLiteral("@320"), bytes);

        provider.setScrollMode(ThumbnailProvider::ScrollMode::Fast);
        QQuickImageResponse* resp = provider.requestImageResponse(requestId(missingSource, fp), QSize(320, 320));
        QSignalSpy spy(resp, &QQuickImageResponse::finished);

        // Must stay blocked while in Fast (L1-only) mode.
        QVERIFY(!spy.wait(120));

        // Allowing L2 reads in CacheOnly should let it complete immediately without touching source.
        provider.setScrollMode(ThumbnailProvider::ScrollMode::CacheOnly);
        QVERIFY(spy.count() == 1 || spy.wait(2000));
        QCOMPARE(spy.count(), 1);
        QVERIFY(hasValidImage(resp));
        delete resp;
    }

    void cacheOnlyServesL2AndDefersL3WithoutStarvingPool() {
        ThumbnailProvider provider(cacheDir());

        // Seed more L2 misses than worker threads to verify parking prevents pool starvation.
        constexpr int kMissCount = 20;
        constexpr int kHitCount = 5;

        QStringList missPaths;
        QStringList missFps;
        for (int i = 0; i < kMissCount; ++i) {
            const QString path = m_dir->filePath(QStringLiteral("miss_%1.jpg").arg(i));
            QVERIFY(writeSourceJpeg(path, QColor(40 + i * 5, 80, 120)));
            missPaths.push_back(path);
            missFps.push_back(QStringLiteral("fp_miss_%1").arg(i));
        }

        const QByteArray hitBytes = makeJpegBytes(Qt::green);
        QVERIFY(!hitBytes.isEmpty());
        QStringList hitPaths;
        QStringList hitFps;
        for (int i = 0; i < kHitCount; ++i) {
            const QString path = m_dir->filePath(QStringLiteral("missing_hit_src_%1.jpg").arg(i));
            const QString fp = QStringLiteral("fp_hit_%1").arg(i);
            seedL2Blob(fp + QStringLiteral("@320"), hitBytes);
            hitPaths.push_back(path);
            hitFps.push_back(fp);
        }

        provider.setScrollMode(ThumbnailProvider::ScrollMode::CacheOnly);

        QVector<QQuickImageResponse*> missResps;
        std::vector<std::unique_ptr<QSignalSpy>> missSpies;
        for (int i = 0; i < kMissCount; ++i) {
            auto* r = provider.requestImageResponse(requestId(missPaths[i], missFps[i]), QSize(320, 320));
            missResps.push_back(r);
            missSpies.push_back(std::make_unique<QSignalSpy>(r, &QQuickImageResponse::finished));
        }

        QVector<QQuickImageResponse*> hitResps;
        std::vector<std::unique_ptr<QSignalSpy>> hitSpies;
        for (int i = 0; i < kHitCount; ++i) {
            auto* r = provider.requestImageResponse(requestId(hitPaths[i], hitFps[i]), QSize(320, 320));
            hitResps.push_back(r);
            hitSpies.push_back(std::make_unique<QSignalSpy>(r, &QQuickImageResponse::finished));
        }

        // All L2 hits must finish promptly even though 20 L2 misses were queued ahead of them.
        for (int i = 0; i < kHitCount; ++i) {
            QVERIFY2(hitSpies[i]->count() == 1 || hitSpies[i]->wait(2000), "L2 hit starved behind L2 misses");
            QCOMPARE(hitSpies[i]->count(), 1);
            QVERIFY(hasValidImage(hitResps[i]));
        }

        // Give the event loop a brief moment and confirm NO L2 misses finished or decoded L3.
        QTest::qWait(120);
        for (int i = 0; i < kMissCount; ++i) {
            QCOMPARE(missSpies[i]->count(), 0);
            QVERIFY(!hasL2Blob(missFps[i] + QStringLiteral("@320")));
        }

        // Cancel the first half of parked responses; they must emit finished() promptly without L3 decode.
        const int half = kMissCount / 2;
        for (int i = 0; i < half; ++i) {
            missResps[i]->cancel();
        }
        for (int i = 0; i < half; ++i) {
            QVERIFY(missSpies[i]->count() == 1 || missSpies[i]->wait(2000));
            QCOMPARE(missSpies[i]->count(), 1);
            QVERIFY(!hasValidImage(missResps[i]));
            QVERIFY(!hasL2Blob(missFps[i] + QStringLiteral("@320")));
        }

        // Returning to Normal mode must resume and L3-decode the remaining parked responses.
        provider.setScrollMode(ThumbnailProvider::ScrollMode::Normal);
        for (int i = half; i < kMissCount; ++i) {
            QVERIFY2(missSpies[i]->count() == 1 || missSpies[i]->wait(5000), "Parked L3 response did not resume");
            QCOMPARE(missSpies[i]->count(), 1);
            QVERIFY(hasValidImage(missResps[i]));
            QVERIFY(hasL2Blob(missFps[i] + QStringLiteral("@320")));
        }

        for (auto* r : hitResps) delete r;
        for (auto* r : missResps) delete r;
    }

    void l1HitRemainsImmediateInFastMode() {
        ThumbnailProvider provider(cacheDir());
        const QString src = m_dir->filePath(QStringLiteral("l1_item.jpg"));
        const QString fp = QStringLiteral("fp_l1_1");
        QVERIFY(writeSourceJpeg(src, Qt::red));

        // Warm into L1 via Normal mode.
        {
            QQuickImageResponse* warm = provider.requestImageResponse(requestId(src, fp), QSize(320, 320));
            QSignalSpy spy(warm, &QQuickImageResponse::finished);
            QVERIFY(spy.count() == 1 || spy.wait(3000));
            QVERIFY(hasValidImage(warm));
            delete warm;
        }

        provider.setScrollMode(ThumbnailProvider::ScrollMode::Fast);
        QQuickImageResponse* resp = provider.requestImageResponse(requestId(src, fp), QSize(320, 320));
        QSignalSpy spy(resp, &QQuickImageResponse::finished);
        QVERIFY(spy.count() == 1 || spy.wait(500));
        QCOMPARE(spy.count(), 1);
        QVERIFY(hasValidImage(resp));
        delete resp;
    }

    void fastScrollCompatWrapperMapsModes() {
        ThumbnailProvider provider(cacheDir());
        QCOMPARE(provider.scrollMode(), ThumbnailProvider::ScrollMode::Normal);
        provider.setFastScrolling(true);
        QCOMPARE(provider.scrollMode(), ThumbnailProvider::ScrollMode::Fast);
        provider.setFastScrolling(false);
        QCOMPARE(provider.scrollMode(), ThumbnailProvider::ScrollMode::Normal);
    }
};

QTEST_MAIN(TstThumbnailScrollMode)
#include "tst_thumbnail_scroll_mode.moc"
