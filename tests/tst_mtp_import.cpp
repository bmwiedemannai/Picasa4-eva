#include "core/AndroidMtpImporter.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QtTest>

#include <cstring>
#include <memory>

#ifdef Q_OS_UNIX
#include <csignal>
#include <sys/resource.h>
#endif

namespace {

QByteArray patternBytes(qsizetype size, char seed = 0) {
    QByteArray data(size, Qt::Uninitialized);
    for (qsizetype i = 0; i < size; ++i) data[i] = static_cast<char>((i * 31 + seed) & 0xff);
    return data;
}

bool writeFile(const QString& path, const QByteArray& data) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(data) == data.size();
}

QByteArray readFile(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return QByteArray("<unreadable>");
    return f.readAll();
}

QStringList listTree(const QString& dir) {
    QStringList entries;
    QDirIterator it(dir, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) entries << QDir(dir).relativeFilePath(it.next());
    entries.sort();
    return entries;
}

// Hands out data in chunks of at most chunk bytes; failAt >= 0: read error once failAt bytes were delivered.
AndroidMtpImporter::ReadChunkFn fakeStream(const QByteArray& data, qint64 chunk, qint64 failAt = -1) {
    auto pos = std::make_shared<qint64>(0);
    return [data, chunk, failAt, pos](char* out, qint64 maxLen) -> qint64 {
        if (failAt >= 0 && *pos >= failAt) return -1;
        qint64 n = qMin<qint64>(qMin(chunk, maxLen), data.size() - *pos);
        if (failAt >= 0) n = qMin(n, failAt - *pos);
        memcpy(out, data.constData() + *pos, static_cast<size_t>(n));
        *pos += n;
        return n;
    };
}

#ifdef Q_OS_UNIX
class ScopedFileSizeLimit {
public:
    explicit ScopedFileSizeLimit(rlim_t limit) {
        m_oldHandler = std::signal(SIGXFSZ, SIG_IGN);
        m_ok = getrlimit(RLIMIT_FSIZE, &m_old) == 0;
        if (m_ok) {
            rlimit lim = m_old;
            lim.rlim_cur = limit;
            m_ok = setrlimit(RLIMIT_FSIZE, &lim) == 0;
        }
    }
    ~ScopedFileSizeLimit() {
        if (m_ok) setrlimit(RLIMIT_FSIZE, &m_old);
        std::signal(SIGXFSZ, m_oldHandler);
    }
    bool isActive() const { return m_ok; }

private:
    rlimit m_old{};
    void (*m_oldHandler)(int) = SIG_DFL;
    bool m_ok = false;
};
#endif

struct ImportResult {
    bool finished = false;
    int imported = -1;
    int skipped = -1;
    int failed = -1;
    QString destFolder;
    QString error;
};

} // namespace

class TestMtpImport : public QObject {
    Q_OBJECT

private:
    ImportResult runImport(const QString& deviceDir, const QString& targetRoot, bool deleteAfterImport) {
        ImportResult result;
        AndroidMtpImporter importer;
        connect(&importer, &AndroidMtpImporter::importFinished, this,
                [&result](int imported, int skipped, const QString& destFolder, const QString& error, int failed) {
                    result.imported = imported;
                    result.skipped = skipped;
                    result.failed = failed;
                    result.destFolder = destFolder;
                    result.error = error;
                    result.finished = true;
                });
        importer.startImportAsync(deviceDir, targetRoot, QStringLiteral("Album"), false, deleteAfterImport, nullptr);
        [&] { QTRY_VERIFY_WITH_TIMEOUT(result.finished, 30000); }();
        QThreadPool::globalInstance()->waitForDone();
        return result;
    }

private slots:
    void isCompleteCopy_data() {
        QTest::addColumn<qint64>("deviceSize");
        QTest::addColumn<qint64>("localSize");
        QTest::addColumn<bool>("complete");

        QTest::newRow("same size") << qint64(4096) << qint64(4096) << true;
        QTest::newRow("large same size") << (qint64(5) << 32) << (qint64(5) << 32) << true;
        QTest::newRow("truncated") << qint64(4096) << qint64(1024) << false;
        QTest::newRow("empty local file") << qint64(4096) << qint64(0) << false;
        QTest::newRow("local larger") << qint64(4096) << qint64(8192) << false;
        QTest::newRow("device size unknown") << qint64(0) << qint64(4096) << false;
        QTest::newRow("both zero") << qint64(0) << qint64(0) << false;
        QTest::newRow("negative device size") << qint64(-1) << qint64(-1) << false;
    }

    void isCompleteCopy() {
        QFETCH(qint64, deviceSize);
        QFETCH(qint64, localSize);
        QFETCH(bool, complete);
        QCOMPARE(AndroidMtpImporter::isCompleteCopy(deviceSize, localSize), complete);
    }

    void copyStream_data() {
        QTest::addColumn<qint64>("streamSize");
        QTest::addColumn<qint64>("chunk");
        QTest::addColumn<qint64>("failAt");
        QTest::addColumn<qint64>("expectedSize");
        QTest::addColumn<bool>("ok");

        const qint64 size = 300000;
        QTest::newRow("complete, known size") << size << qint64(65536) << qint64(-1) << size << true;
        QTest::newRow("complete, short reads") << size << qint64(1000) << qint64(-1) << size << true;
        QTest::newRow("complete, unknown size") << size << qint64(65536) << qint64(-1) << qint64(0) << true;
        QTest::newRow("empty stream, unknown size") << qint64(0) << qint64(65536) << qint64(-1) << qint64(0) << true;
        QTest::newRow("read error mid-file") << size << qint64(65536) << qint64(100000) << size << false;
        QTest::newRow("read error on first read") << size << qint64(65536) << qint64(0) << size << false;
        QTest::newRow("read error mid-file, unknown size") << size << qint64(65536) << qint64(100000) << qint64(0) << false;
        QTest::newRow("read error after last byte, unknown size") << size << qint64(65536) << size << qint64(0) << false;
        QTest::newRow("error instead of EOF, all bytes arrived") << size << qint64(65536) << size << size << true;
        QTest::newRow("stream ends early") << qint64(100000) << qint64(65536) << qint64(-1) << size << false;
        QTest::newRow("stream ends immediately") << qint64(0) << qint64(65536) << qint64(-1) << size << false;
        QTest::newRow("stream longer than announced") << size << qint64(65536) << qint64(-1) << qint64(100000) << false;
    }

    void copyStream() {
        QFETCH(qint64, streamSize);
        QFETCH(qint64, chunk);
        QFETCH(qint64, failAt);
        QFETCH(qint64, expectedSize);
        QFETCH(bool, ok);

        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString dest = tmp.filePath("out.bin");
        const QByteArray data = patternBytes(streamSize);

        QCOMPARE(AndroidMtpImporter::copyStreamToFile(fakeStream(data, chunk, failAt), dest, expectedSize), ok);
        if (ok) {
            QCOMPARE(listTree(tmp.path()), QStringList{"out.bin"});
            QCOMPARE(readFile(dest), data);
        } else {
            QCOMPARE(listTree(tmp.path()), QStringList());
        }
    }

    void copyStream_rejectsInvalidArguments() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QByteArray data = patternBytes(1000);
        QVERIFY(!AndroidMtpImporter::copyStreamToFile({}, tmp.filePath("a.bin"), 0));
        QVERIFY(!AndroidMtpImporter::copyStreamToFile(fakeStream(data, 100), tmp.filePath("b.bin"), 1000, 0));
        QVERIFY(!AndroidMtpImporter::copyStreamToFile([](char*, qint64 maxLen) { return maxLen + 1; },
                                                      tmp.filePath("c.bin"), 0));
        QVERIFY(!AndroidMtpImporter::copyStreamToFile(fakeStream(data, 100), tmp.filePath("missing/d.bin"), 1000));
        QCOMPARE(listTree(tmp.path()), QStringList());
    }

    void copyStream_failureKeepsExistingFile() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString dest = tmp.filePath("out.bin");
        QVERIFY(writeFile(dest, "previous content"));
        const QByteArray data = patternBytes(200000);
        QVERIFY(!AndroidMtpImporter::copyStreamToFile(fakeStream(data, 65536, 70000), dest, data.size()));
        QCOMPARE(listTree(tmp.path()), QStringList{"out.bin"});
        QCOMPARE(readFile(dest), QByteArray("previous content"));
    }

    void copyStream_writeErrorFails() {
#ifdef Q_OS_UNIX
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QByteArray data = patternBytes(600000);
        bool ok = true;
        {
            ScopedFileSizeLimit limit(256 * 1024);
            if (!limit.isActive()) QSKIP("cannot lower RLIMIT_FSIZE");
            ok = AndroidMtpImporter::copyStreamToFile(fakeStream(data, 65536), tmp.filePath("out.bin"), data.size());
        }
        QVERIFY(!ok);
        QCOMPARE(listTree(tmp.path()), QStringList());
#else
        QSKIP("write-error injection uses RLIMIT_FSIZE");
#endif
    }

    void import_copiesDcimMediaAndKeepsOriginals() {
#ifdef Q_OS_WIN
        QSKIP("directory-based import path is not used on Windows");
#else
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString device = tmp.filePath("device");
        const QString target = tmp.filePath("target");
        QVERIFY(QDir().mkpath(target));
        const QByteArray photo = patternBytes(150000, 1);
        const QByteArray video = patternBytes(400000, 2);
        QVERIFY(writeFile(device + "/Internal storage/DCIM/Camera/IMG_0001.jpg", photo));
        QVERIFY(writeFile(device + "/Internal storage/DCIM/Camera/VID_0001.mp4", video));
        QVERIFY(writeFile(device + "/Internal storage/DCIM/Camera/notes.txt", "not media"));
        QVERIFY(writeFile(device + "/Internal storage/Download/other.jpg", photo));
        const QStringList deviceBefore = listTree(device);

        const ImportResult r = runImport(device, target, false);
        QVERIFY(r.finished);
        QCOMPARE(r.error, QString());
        QCOMPARE(r.imported, 2);
        QCOMPARE(r.skipped, 0);
        QCOMPARE(r.failed, 0);
        QCOMPARE(listTree(target), (QStringList{"Album", "Album/IMG_0001.jpg", "Album/VID_0001.mp4"}));
        QCOMPARE(readFile(target + "/Album/IMG_0001.jpg"), photo);
        QCOMPARE(readFile(target + "/Album/VID_0001.mp4"), video);
        QCOMPARE(listTree(device), deviceBefore);
#endif
    }

    void import_deletesOnlyVerifiedOriginals() {
#ifdef Q_OS_WIN
        QSKIP("directory-based import path is not used on Windows");
#else
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString device = tmp.filePath("device");
        const QString target = tmp.filePath("target");
        QVERIFY(QDir().mkpath(target));
        const QString camera = device + "/Internal storage/DCIM/Camera";
        const QByteArray photo = patternBytes(150000, 3);
        const QByteArray video = patternBytes(400000, 4);
        QVERIFY(writeFile(camera + "/IMG_0001.jpg", photo));
        QVERIFY(writeFile(camera + "/VID_0001.mp4", video));
        QVERIFY(writeFile(camera + "/EMPTY.jpg", QByteArray())); // size 0 cannot be verified
        QVERIFY(writeFile(camera + "/notes.txt", "not media"));
        QVERIFY(writeFile(device + "/Internal storage/Download/other.jpg", photo));

        const ImportResult r = runImport(device, target, true);
        QVERIFY(r.finished);
        QCOMPARE(r.error, QString());
        QCOMPARE(r.imported, 3);
        QCOMPARE(r.failed, 0);
        QCOMPARE(readFile(target + "/Album/IMG_0001.jpg"), photo);
        QCOMPARE(readFile(target + "/Album/VID_0001.mp4"), video);
        QCOMPARE(QFileInfo(target + "/Album/EMPTY.jpg").size(), qint64(0));

        QVERIFY(!QFileInfo::exists(camera + "/IMG_0001.jpg"));
        QVERIFY(!QFileInfo::exists(camera + "/VID_0001.mp4"));
        QVERIFY(QFileInfo::exists(camera + "/EMPTY.jpg"));
        QCOMPARE(readFile(camera + "/notes.txt"), QByteArray("not media"));
        QCOMPARE(readFile(device + "/Internal storage/Download/other.jpg"), photo);
#endif
    }

    void import_failedCopyKeepsOriginalAndLeavesNoPartialFile() {
#ifdef Q_OS_UNIX
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString device = tmp.filePath("device");
        const QString target = tmp.filePath("target");
        QVERIFY(QDir().mkpath(target));
        const QString camera = device + "/Internal storage/DCIM/Camera";
        const QByteArray smallPhoto = patternBytes(50000, 5);
        const QByteArray bigVideo = patternBytes(900000, 6);
        QVERIFY(writeFile(camera + "/IMG_small.jpg", smallPhoto));
        QVERIFY(writeFile(camera + "/VID_big.mp4", bigVideo));

        ImportResult r;
        {
            ScopedFileSizeLimit limit(256 * 1024);
            if (!limit.isActive()) QSKIP("cannot lower RLIMIT_FSIZE");
            r = runImport(device, target, true);
        }
        QVERIFY(r.finished);
        QCOMPARE(r.imported, 1);
        QCOMPARE(r.failed, 1);
        QCOMPARE(listTree(target), (QStringList{"Album", "Album/IMG_small.jpg"}));
        QCOMPARE(readFile(target + "/Album/IMG_small.jpg"), smallPhoto);
        QVERIFY(!QFileInfo::exists(camera + "/IMG_small.jpg"));
        QCOMPARE(readFile(camera + "/VID_big.mp4"), bigVideo);
#else
        QSKIP("write-error injection uses RLIMIT_FSIZE");
#endif
    }
};

QTEST_GUILESS_MAIN(TestMtpImport)
#include "tst_mtp_import.moc"
