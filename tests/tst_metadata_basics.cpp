#include <QtTest>
#include <QBuffer>
#include <QCryptographicHash>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtEndian>

#include "core/MediaMetadataReader.h"

namespace {

QByteArray le16(quint16 v) {
    QByteArray b(2, '\0');
    qToLittleEndian(v, b.data());
    return b;
}

QByteArray le32(quint32 v) {
    QByteArray b(4, '\0');
    qToLittleEndian(v, b.data());
    return b;
}

QByteArray ifdEntry(quint16 tag, quint16 type, quint32 count, const QByteArray& value) {
    Q_ASSERT(value.size() == 4);
    return le16(tag) + le16(type) + le32(count) + value;
}

QByteArray rational(quint32 num, quint32 den) {
    return le32(num) + le32(den);
}

QByteArray dms(quint32 deg, quint32 min, quint32 sec) {
    return rational(deg, 1) + rational(min, 1) + rational(sec, 1);
}

struct ExifSpec {
    QByteArray make = "TestCam";
    QByteArray model = "Model X";
    QByteArray dateTimeOriginal = "2021:03:04 05:06:07";
    quint16 iso = 200;
    QByteArray latRef = "N";
    QByteArray lat = dms(48, 30, 0);
    QByteArray lonRef = "W";
    QByteArray lon = dms(2, 15, 0);
};

// TIFF layout: IFD0 (Make, Model, Orientation, Exif/GPS pointers), Exif IFD (FNumber, ISO, date), GPS IFD.
QByteArray buildExifTiff(const ExifSpec& spec) {
    enum : quint16 { Ascii = 2, Short = 3, Long = 4, Rational = 5 };
    const quint32 ifd0Offset = 8;
    const quint32 exifOffset = ifd0Offset + 2 + 5 * 12 + 4;
    const quint32 gpsOffset = exifOffset + 2 + 3 * 12 + 4;
    const quint32 dataOffset = gpsOffset + 2 + 4 * 12 + 4;

    QByteArray data;
    auto addData = [&](const QByteArray& bytes) {
        const quint32 offset = dataOffset + static_cast<quint32>(data.size());
        data += bytes;
        if (data.size() % 2) data += '\0';
        return le32(offset);
    };
    auto asciiZ = [](QByteArray s) {
        s += '\0';
        return s;
    };
    auto inlineShort = [](quint16 v) { return le16(v) + le16(0); };
    auto inlineRef = [](const QByteArray& ref) { return (ref + QByteArray(4, '\0')).left(4); };

    const QByteArray make = asciiZ(spec.make);
    const QByteArray model = asciiZ(spec.model);
    const QByteArray dto = asciiZ(spec.dateTimeOriginal);

    QByteArray ifd0 = le16(5);
    ifd0 += ifdEntry(0x010F, Ascii, make.size(), addData(make));
    ifd0 += ifdEntry(0x0110, Ascii, model.size(), addData(model));
    ifd0 += ifdEntry(0x0112, Short, 1, inlineShort(1));
    ifd0 += ifdEntry(0x8769, Long, 1, le32(exifOffset));
    ifd0 += ifdEntry(0x8825, Long, 1, le32(gpsOffset));
    ifd0 += le32(0);

    QByteArray exif = le16(3);
    exif += ifdEntry(0x829D, Rational, 1, addData(rational(28, 10)));
    exif += ifdEntry(0x8827, Short, 1, inlineShort(spec.iso));
    exif += ifdEntry(0x9003, Ascii, dto.size(), addData(dto));
    exif += le32(0);

    QByteArray gps = le16(4);
    gps += ifdEntry(0x0001, Ascii, 2, inlineRef(spec.latRef));
    gps += ifdEntry(0x0002, Rational, 3, addData(spec.lat));
    gps += ifdEntry(0x0003, Ascii, 2, inlineRef(spec.lonRef));
    gps += ifdEntry(0x0004, Rational, 3, addData(spec.lon));
    gps += le32(0);

    QByteArray tiff = QByteArray("II") + le16(42) + le32(ifd0Offset) + ifd0 + exif + gps;
    Q_ASSERT(static_cast<quint32>(tiff.size()) == dataOffset);
    return tiff + data;
}

QImage testImage(int width, int height) {
    QImage img(width, height, QImage::Format_RGB32);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            img.setPixel(x, y, qRgb((x * 7) % 256, (y * 11) % 256, (x + y) % 256));
        }
    }
    return img;
}

QByteArray jpegWithExif(const QImage& img, const QByteArray& tiff) {
    QByteArray jpeg;
    QBuffer buf(&jpeg);
    buf.open(QIODevice::WriteOnly);
    if (!img.save(&buf, "JPEG", 90) || !jpeg.startsWith("\xFF\xD8")) return {};

    const QByteArray payload = QByteArray("Exif\0\0", 6) + tiff;
    const quint16 segmentLength = static_cast<quint16>(payload.size() + 2);
    QByteArray app1("\xFF\xE1", 2);
    app1 += static_cast<char>(segmentLength >> 8);
    app1 += static_cast<char>(segmentLength & 0xFF);
    app1 += payload;
    jpeg.insert(2, app1);
    return jpeg;
}

bool writeFile(const QString& path, const QByteArray& bytes) {
    QFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size();
}

QJsonObject parseJson(const QString& json) {
    return QJsonDocument::fromJson(json.toUtf8()).object();
}

} // namespace

class TstMetadataBasics : public QObject {
    Q_OBJECT

private:
    QTemporaryDir m_dir;

private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());
    }

    void pngDimensionsFingerprintAndMtimeFallback() {
        const QString path = m_dir.filePath("plain.png");
        QVERIFY(testImage(37, 23).save(path, "PNG"));

        const qint64 fallbackMtime = 1234567890;
        const auto meta = MediaMetadataReader::readScanMetadata(path, 0, fallbackMtime);
        QCOMPARE(meta.width, 37);
        QCOMPARE(meta.height, 23);
        QVERIFY(!meta.hasGps);
        QCOMPARE(meta.dateTaken, fallbackMtime);

        // Fingerprints are stored in the library database, so the format must stay stable.
        QFile f(path);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray content = f.readAll();
        QVERIFY(content.size() > 0 && content.size() <= 65536);
        const QByteArray expected =
            QCryptographicHash::hash(QByteArray::number(content.size()) + content, QCryptographicHash::Sha256).toHex();
        QCOMPARE(meta.fileFingerprint, QString::fromLatin1(expected));
    }

    void fingerprintFollowsContentNotName() {
        const QString a = m_dir.filePath("fp_a.png");
        const QString copy = m_dir.filePath("fp_a_copy.png");
        const QString other = m_dir.filePath("fp_other.png");
        QVERIFY(testImage(64, 48).save(a, "PNG"));
        QVERIFY(QFile::copy(a, copy));
        QImage changed = testImage(64, 48);
        changed.setPixel(10, 10, qRgb(255, 255, 255));
        QVERIFY(changed.save(other, "PNG"));

        const QString fpA = MediaMetadataReader::readScanMetadata(a, 0).fileFingerprint;
        QCOMPARE(fpA.size(), 64);
        QCOMPARE(MediaMetadataReader::readScanMetadata(a, 0).fileFingerprint, fpA);
        QCOMPARE(MediaMetadataReader::readScanMetadata(copy, 0).fileFingerprint, fpA);
        QVERIFY(MediaMetadataReader::readScanMetadata(other, 0).fileFingerprint != fpA);

        const auto missing = MediaMetadataReader::readScanMetadata(m_dir.filePath("does_not_exist.png"), 0, 42);
        QVERIFY(missing.fileFingerprint.isEmpty());
        QCOMPARE(missing.width, 0);
        QCOMPARE(missing.dateTaken, 42);
    }

    void largeFileFingerprintUsesHeadAndTail() {
        // > 256 KB so the head buffer and the lazily read tail are both involved.
        QByteArray content(300000, '\0');
        for (int i = 0; i < content.size(); ++i) content[i] = static_cast<char>((i * 31 + (i >> 8)) & 0xFF);
        const QString path = m_dir.filePath("big.bin");
        QVERIFY(writeFile(path, content));

        const QByteArray expected = QCryptographicHash::hash(
            QByteArray::number(content.size()) + content.left(65536) + content.right(65536),
            QCryptographicHash::Sha256).toHex();
        QCOMPARE(MediaMetadataReader::readScanMetadata(path, 0).fileFingerprint, QString::fromLatin1(expected));

        QByteArray tailChanged = content;
        tailChanged[tailChanged.size() - 10] = static_cast<char>(tailChanged[tailChanged.size() - 10] ^ 0x55);
        const QString tailPath = m_dir.filePath("big_tail.bin");
        QVERIFY(writeFile(tailPath, tailChanged));
        QVERIFY(MediaMetadataReader::readScanMetadata(tailPath, 0).fileFingerprint != QString::fromLatin1(expected));
    }

    void filenameDateIsUsedWithoutExif() {
        const QString path = m_dir.filePath("IMG_20251225_123151.png");
        QVERIFY(testImage(8, 8).save(path, "PNG"));
        const auto meta = MediaMetadataReader::readScanMetadata(path, 0, 1234567890);
        QCOMPARE(meta.dateTaken, QDateTime(QDate(2025, 12, 25), QTime(12, 31, 51)).toSecsSinceEpoch());
    }

    void extractDateFromFilename_data() {
        QTest::addColumn<QString>("filename");
        QTest::addColumn<QDateTime>("expected");

        QTest::newRow("plain") << "20260205_065042.jpg" << QDateTime(QDate(2026, 2, 5), QTime(6, 50, 42));
        QTest::newRow("prefix-and-suffix") << "IMG_20251225_123151225_HDR.jpg"
                                           << QDateTime(QDate(2025, 12, 25), QTime(12, 31, 51));
        QTest::newRow("pixel") << "PXL_20260205_065042123456.jpg" << QDateTime(QDate(2026, 2, 5), QTime(6, 50, 42));
        QTest::newRow("video") << "VID_20200229_235959.mp4" << QDateTime(QDate(2020, 2, 29), QTime(23, 59, 59));
        QTest::newRow("no-date") << "holiday.jpg" << QDateTime();
        QTest::newRow("date-only") << "20260205.jpg" << QDateTime();
        QTest::newRow("month-13") << "IMG_20251325_123151.jpg" << QDateTime();
        QTest::newRow("feb-30") << "IMG_20250230_123151.jpg" << QDateTime();
        QTest::newRow("hour-25") << "IMG_20251225_253151.jpg" << QDateTime();
        QTest::newRow("year-too-old") << "IMG_19691225_123151.jpg" << QDateTime();
        QTest::newRow("empty") << "" << QDateTime();
    }

    void extractDateFromFilename() {
        QFETCH(QString, filename);
        QFETCH(QDateTime, expected);
        const QDateTime actual = MediaMetadataReader::extractDateFromFilename(filename);
        QCOMPARE(actual.isValid(), expected.isValid());
        if (expected.isValid()) QCOMPARE(actual, expected);
    }

    void jpegExifFields() {
        // The file name carries a different date on purpose.
        const QString path = m_dir.filePath("IMG_20200101_000000.jpg");
        const QByteArray jpeg = jpegWithExif(testImage(40, 30), buildExifTiff(ExifSpec{}));
        QVERIFY(!jpeg.isEmpty());
        QVERIFY(writeFile(path, jpeg));

        const auto meta = MediaMetadataReader::readScanMetadata(path, 0, 1234567890);
        QCOMPARE(meta.width, 40);
        QCOMPARE(meta.height, 30);
        QCOMPARE(meta.dateTaken, QDateTime(QDate(2021, 3, 4), QTime(5, 6, 7)).toSecsSinceEpoch());
        QVERIFY(meta.hasGps);
        QCOMPARE(meta.gpsLat, 48.5);
        QCOMPARE(meta.gpsLon, -2.25);

        const QJsonObject json = parseJson(meta.metadataJson);
        QCOMPARE(json.value("_v").toInt(), 1);
        QCOMPARE(json.value("cameraMake").toString(), QString("TestCam"));
        QCOMPARE(json.value("cameraModel").toString(), QString("Model X"));
        QCOMPARE(json.value("camera").toString(), QString("TestCam Model X"));
        QCOMPARE(json.value("aperture").toString(), QString("f/2.8"));
        QCOMPARE(json.value("iso").toString(), QString("ISO 200"));
        QCOMPARE(json.value("orientation").toInt(), 1);
        QCOMPARE(json.value("hasGps").toBool(), true);
        QCOMPARE(json.value("gpsLat").toDouble(), 48.5);
        QCOMPARE(json.value("gpsLon").toDouble(), -2.25);

        QVERIFY(MediaMetadataReader::hasEmbeddedGps(path, 0));

        const QVariantMap full = MediaMetadataReader::readMetadata(path, 0);
        QCOMPARE(full.value("filename").toString(), QString("IMG_20200101_000000.jpg"));
        QCOMPARE(full.value("fileExtension").toString(), QString("JPG"));
        QCOMPARE(full.value("fileType").toString(), QString("Image"));
        QCOMPARE(full.value("width").toInt(), 40);
        QCOMPARE(full.value("height").toInt(), 30);
        QCOMPARE(full.value("dimensions").toString(), QString("40x30 pixels"));
        QCOMPARE(full.value("camera").toString(), QString("TestCam Model X"));
        QCOMPARE(full.value("displayDate").toString(), QString("04/03/2021 05:06:07"));
        QCOMPARE(full.value("hasGps").toBool(), true);
        QCOMPARE(full.value("gpsText").toString(), QString("48.50000, -2.25000"));
    }

    void jpegExifSouthEastAndCameraDedup() {
        ExifSpec spec;
        spec.make = "Canon";
        spec.model = "Canon EOS 5D";
        spec.latRef = "S";
        spec.lat = dms(33, 51, 36);
        spec.lonRef = "E";
        spec.lon = dms(151, 12, 36);
        const QString path = m_dir.filePath("sydney.jpg");
        QVERIFY(writeFile(path, jpegWithExif(testImage(16, 16), buildExifTiff(spec))));

        const auto meta = MediaMetadataReader::readScanMetadata(path, 0);
        QVERIFY(meta.hasGps);
        QVERIFY(qAbs(meta.gpsLat - (-33.86)) < 1e-9);
        QVERIFY(qAbs(meta.gpsLon - 151.21) < 1e-9);
        QCOMPARE(parseJson(meta.metadataJson).value("camera").toString(), QString("Canon EOS 5D"));
    }

    void nullIslandGpsIsIgnored() {
        ExifSpec spec;
        spec.lat = dms(0, 0, 0);
        spec.lon = dms(0, 0, 0);
        const QString path = m_dir.filePath("null_island.jpg");
        QVERIFY(writeFile(path, jpegWithExif(testImage(16, 16), buildExifTiff(spec))));

        const auto meta = MediaMetadataReader::readScanMetadata(path, 0);
        QVERIFY(!meta.hasGps);
        QCOMPARE(meta.gpsLat, 0.0);
        QCOMPARE(meta.gpsLon, 0.0);
        QVERIFY(!MediaMetadataReader::hasEmbeddedGps(path, 0));
        QCOMPARE(meta.dateTaken, QDateTime(QDate(2021, 3, 4), QTime(5, 6, 7)).toSecsSinceEpoch());
    }

    void formatFileSize_data() {
        QTest::addColumn<qint64>("bytes");
        QTest::addColumn<QString>("expected");
        QTest::newRow("zero") << qint64(0) << "0 B";
        QTest::newRow("bytes") << qint64(1023) << "1023 B";
        QTest::newRow("1k") << qint64(1024) << "1.0 KB";
        QTest::newRow("1.5k") << qint64(1536) << "1.5 KB";
        QTest::newRow("1m") << qint64(1024) * 1024 << "1.0 MB";
        QTest::newRow("1g") << qint64(1024) * 1024 * 1024 << "1.00 GB";
        QTest::newRow("6t") << qint64(6) * 1024 * 1024 * 1024 * 1024 << "6144.00 GB";
    }

    void formatFileSize() {
        QFETCH(qint64, bytes);
        QFETCH(QString, expected);
        QCOMPARE(MediaMetadataReader::formatFileSize(bytes), expected);
    }

    void metadataJsonRoundTrip() {
        QVariantMap in;
        in["camera"] = "TestCam Model X";
        in["iso"] = "ISO 200";
        in["width"] = 4000;
        in["height"] = 3000;
        in["aperture"] = QString();
        in["fullPath"] = "/secret/place.jpg";
        const QString json = MediaMetadataReader::serializeMetadataJson(in);

        const QJsonObject obj = parseJson(json);
        QCOMPARE(obj.value("_v").toInt(), 1);
        QCOMPARE(obj.value("camera").toString(), QString("TestCam Model X"));
        QCOMPARE(obj.value("width").toInt(), 4000);
        QVERIFY(!obj.contains("aperture"));
        QVERIFY(!obj.contains("fullPath"));

        bool complete = false;
        const QVariantMap out = MediaMetadataReader::buildMetadataFromCache(
            "C:/photos/2024/beach.jpeg", 0, 2048, 0, 4000, 3000, 0, false, json, &complete);
        QVERIFY(complete);
        QCOMPARE(out.value("filename").toString(), QString("beach.jpeg"));
        QCOMPARE(out.value("folderName").toString(), QString("2024"));
        QCOMPARE(out.value("fileExtension").toString(), QString("JPEG"));
        QCOMPARE(out.value("fileSizeText").toString(), QString("2.0 KB"));
        QCOMPARE(out.value("dimensions").toString(), QString("4000x3000 pixels"));
        QCOMPARE(out.value("camera").toString(), QString("TestCam Model X"));
        QCOMPARE(out.value("iso").toString(), QString("ISO 200"));
        QCOMPARE(out.value("hasGps").toBool(), false);

        complete = true;
        MediaMetadataReader::buildMetadataFromCache("C:/photos/a.jpg", 0, 1, 0, 0, 0, 0, false, QString(), &complete);
        QVERIFY(!complete);
    }
};

QTEST_GUILESS_MAIN(TstMetadataBasics)
#include "tst_metadata_basics.moc"
