#include <QtTest>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QThreadPool>

#include "core/HtmlGalleryExporter.h"

namespace {

struct ExportResult {
    bool finished = false;
    bool success = false;
    QString outputPath;
    QString message;
};

ExportResult runExport(const QString& title, const QVector<MediaRecord>& media, const QString& outputPath) {
    ExportResult result;
    HtmlGalleryExporter exporter;
    QObject receiver;
    QObject::connect(&exporter, &HtmlGalleryExporter::exportFinished, &receiver,
                     [&result](bool success, const QString& path, const QString& message) {
                         result.finished = true;
                         result.success = success;
                         result.outputPath = path;
                         result.message = message;
                     },
                     Qt::QueuedConnection);
    exporter.exportCollectionAsync(title, media, outputPath);
    if (!QTest::qWaitFor([&result]() { return result.finished; }, 30000)) {
        exporter.cancel();
    }
    // The worker may still be inside `emit` on `exporter`: let it return before destruction.
    QThreadPool::globalInstance()->waitForDone();
    return result;
}

QString readAll(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    return QString::fromUtf8(f.readAll());
}

QString between(const QString& html, const QString& open, const QString& close) {
    const qsizetype start = html.indexOf(open);
    if (start < 0) return {};
    const qsizetype end = html.indexOf(close, start + open.size());
    if (end < 0) return {};
    return html.mid(start + open.size(), end - start - open.size());
}

QString htmlUnescaped(QString s) {
    static const QRegularExpression quot("&(quot|#34|#x22);", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression apos("&(apos|#39|#x27);", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression lt("&(lt|#60|#x3c);", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression gt("&(gt|#62|#x3e);", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression amp("&(amp|#38|#x26);", QRegularExpression::CaseInsensitiveOption);
    s.replace(quot, "\"");
    s.replace(apos, "'");
    s.replace(lt, "<");
    s.replace(gt, ">");
    s.replace(amp, "&"); // last, so that "&amp;lt;" becomes "&lt;" and not "<"
    return s;
}

QByteArray photosJson(const QString& html) {
    const QStringList lines = html.split('\n');
    for (const QString& line : lines) {
        if (!line.contains("data:image/jpeg;base64,")) continue;
        const qsizetype start = line.indexOf('[');
        const qsizetype end = line.lastIndexOf(']');
        if (start < 0 || end < start) return {};
        return line.mid(start, end - start + 1).toUtf8();
    }
    return {};
}

} // namespace

class TstHtmlExport : public QObject {
    Q_OBJECT

private:
    QTemporaryDir m_dir;
    QString m_photoPath;

    MediaRecord photoRecord(const QString& displayName) const {
        MediaRecord rec;
        rec.id = 1;
        rec.fullPath = m_photoPath;
        rec.filename = displayName;
        rec.mediaType = 0;
        rec.dateTaken = 1600000000;
        return rec;
    }

private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());
        m_photoPath = m_dir.filePath("photo.png");
        QImage img(64, 48, QImage::Format_RGB32);
        img.fill(qRgb(40, 120, 200));
        QVERIFY(img.save(m_photoPath, "PNG"));
    }

    void exportsPhotoAsSelfContainedHtml() {
        MediaRecord video = photoRecord("clip.mp4");
        video.mediaType = 1;
        const QString out = m_dir.filePath("gallery.html");
        const ExportResult res = runExport("Summer 2024", {photoRecord("photo.png"), video}, out);

        QVERIFY(res.finished);
        QVERIFY2(res.success, qPrintable(res.message));
        QCOMPARE(res.outputPath, out);
        QVERIFY2(res.message.contains("Exported 1 photo(s)"), qPrintable(res.message));
        QVERIFY2(res.message.contains("Skipped 1 video(s)"), qPrintable(res.message));

        const QString html = readAll(out);
        QVERIFY(html.startsWith("<!DOCTYPE html>"));
        QVERIFY(html.contains("<title>Summer 2024"));
        QVERIFY(html.contains("<h1>Summer 2024</h1>"));
        QVERIFY(html.contains("\"name\":\"photo.png\""));
        QVERIFY(html.contains("data:image/jpeg;base64,"));
        QVERIFY(!html.contains("{{")); // no unreplaced template placeholders
        QVERIFY(!html.contains("clip.mp4"));
        QVERIFY(!html.contains(m_dir.path()));
    }

    void hostileTitleAndFilenameAreNeutralised() {
        const QString hostileTitle = QStringLiteral("</title><script>alert('title')</script><h1 a=\"b\">&amp;");
        const QString hostileName = QStringLiteral("</script><script>alert(\"name\")</script>.png");

        const QString benignOut = m_dir.filePath("benign.html");
        const QString hostileOut = m_dir.filePath("hostile.html");
        QVERIFY(runExport("Benign", {photoRecord("photo.png")}, benignOut).success);
        const ExportResult res = runExport(hostileTitle, {photoRecord(hostileName)}, hostileOut);
        QVERIFY2(res.success, qPrintable(res.message));

        const QString benign = readAll(benignOut);
        const QString hostile = readAll(hostileOut);
        QVERIFY(!hostile.isEmpty());

        QVERIFY(!hostile.contains("alert('title')"));
        const QString titleText = between(hostile, "<title>", "</title>");
        const QString headingText = between(hostile, "<h1>", "</h1>");
        for (const QString& text : {titleText, headingText}) {
            QVERIFY(!text.isEmpty());
            QVERIFY2(!text.contains('<'), qPrintable(text));
        }
        QVERIFY2(htmlUnescaped(titleText).startsWith(hostileTitle), qPrintable(titleText));
        QCOMPARE(htmlUnescaped(headingText), hostileTitle);

        QVERIFY(!hostile.contains("</script><script>alert"));
        const QByteArray json = photosJson(hostile);
        QVERIFY(!json.isEmpty());
        QVERIFY(!json.contains("</"));
        QJsonParseError parseError;
        const QJsonArray photos = QJsonDocument::fromJson(json, &parseError).array();
        QVERIFY2(parseError.error == QJsonParseError::NoError, qPrintable(parseError.errorString()));
        QCOMPARE(photos.size(), 1);
        QCOMPARE(photos.first().toObject().value("name").toString(), hostileName);

        for (const char* tag : {"</script", "<title", "</title", "<h1", "</h1"}) {
            QCOMPARE(hostile.count(QLatin1String(tag), Qt::CaseInsensitive),
                     benign.count(QLatin1String(tag), Qt::CaseInsensitive));
        }
    }

    void nothingToExportFailsWithoutWritingAFile() {
        MediaRecord video = photoRecord("clip.mp4");
        video.mediaType = 1;
        const QString out = m_dir.filePath("empty.html");

        ExportResult res = runExport("Videos", {video}, out);
        QVERIFY(res.finished);
        QVERIFY(!res.success);
        QVERIFY(!QFileInfo::exists(out));

        MediaRecord unreadable = photoRecord("gone.png");
        unreadable.fullPath = m_dir.filePath("gone.png");
        res = runExport("Unreadable", {unreadable}, out);
        QVERIFY(res.finished);
        QVERIFY(!res.success);
        QVERIFY(!QFileInfo::exists(out));
    }
};

QTEST_GUILESS_MAIN(TstHtmlExport)
#include "tst_html_export.moc"
