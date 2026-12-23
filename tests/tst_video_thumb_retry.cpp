#include <QtTest>
#include <QFile>
#include <QImage>
#include <QSqlDatabase>
#include <QTemporaryDir>

#include "cache/ThumbnailProvider.h"

class TstVideoThumbRetry : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;

private slots:
    void cleanup() {
        const QStringList names = QSqlDatabase::connectionNames();
        for (const QString& name : names) {
            QSqlDatabase::removeDatabase(name);
        }
    }

    // A still image stands in for the video once it is readable, so the test does not need ffmpeg.
    void placeholderIsNotKeptForTheNextRun() {
        const QString video = m_dir.filePath("clip.mp4");
        const QString cacheDir = m_dir.filePath("thumbs");
        {
            QFile partial(video);
            QVERIFY(partial.open(QIODevice::WriteOnly));
            partial.write("still being copied");
        }
        {
            ThumbnailProvider firstRun(cacheDir);
            QCOMPARE(firstRun.loadOrGenerateThumbnail(video, 320).size(), QSize(320, 180));
        }

        QImage frame(320, 240, QImage::Format_RGB32);
        frame.fill(Qt::red);
        QVERIFY(frame.save(video, "PNG"));

        ThumbnailProvider secondRun(cacheDir);
        QCOMPARE(secondRun.loadOrGenerateThumbnail(video, 320).size(), QSize(320, 240));
    }
};

QTEST_GUILESS_MAIN(TstVideoThumbRetry)
#include "tst_video_thumb_retry.moc"
