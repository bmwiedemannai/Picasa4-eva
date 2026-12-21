// Hostile and well-formed EXIF/TIFF offsets, counts and IFD pointers for MediaMetadataReader.

#include <QtTest>

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QLoggingCategory>
#include <QTemporaryDir>

#include "core/MediaMetadataReader.h"

namespace {

constexpr qint64 kFallbackDate = 1234567890;
constexpr qsizetype kSaneStringLen = 4096;

enum Container { Jpeg, RawTiff };

QByteArray uintN(quint64 v, int numBytes, bool littleEndian) {
    QByteArray b;
    for (int i = 0; i < numBytes; ++i) {
        const int shift = 8 * (littleEndian ? i : numBytes - 1 - i);
        b += static_cast<char>((v >> shift) & 0xFF);
    }
    return b;
}
QByteArray be16(quint16 v) { return uintN(v, 2, false); }
QByteArray be32(quint32 v) { return uintN(v, 4, false); }

constexpr quint16 kAscii = 2, kShort = 3, kLong = 4, kRational = 5;

struct TiffEntry {
    quint16 tag;
    quint16 type;
    quint32 count;
    // <= 4 bytes: copied verbatim into the value field, otherwise appended to the data area.
    QByteArray value;
};

struct TiffSpec {
    bool littleEndian = true;
    QList<TiffEntry> ifd0;
    QList<TiffEntry> exifIfd;
    QList<TiffEntry> gpsIfd;
    QByteArray trailer;             // appended after the data area
    qint64 firstIfdOverride = -1;   // >= 0: value for the header's IFD0 offset field
    qint64 exifPtrOverride = -1;    // >= 0: value for the ExifIFDPointer tag (0x8769)
    qint64 gpsPtrOverride = -1;     // >= 0: value for the GPSInfoIFDPointer tag (0x8825)
    qint64 nextIfdOverride = -1;    // >= 0: "next IFD" link written after every IFD
    qint64 ifd0CountOverride = -1;  // >= 0: entry count claimed by IFD0
};

constexpr quint32 kIfd0Offset = 8;

// Layout: TIFF header | IFD0 (+ the two sub-IFD pointer tags) | Exif IFD | GPS IFD | data area | trailer.
QByteArray buildTiff(const TiffSpec& spec) {
    const bool le = spec.littleEndian;
    auto u16 = [le](quint16 v) { return uintN(v, 2, le); };
    auto u32 = [le](quint32 v) { return uintN(v, 4, le); };
    auto ifdSize = [](qsizetype n) { return static_cast<quint32>(2 + 12 * n + 4); };

    QList<TiffEntry> ifd0 = spec.ifd0;
    const quint32 exifOff = kIfd0Offset + ifdSize(ifd0.size() + 2);
    const quint32 gpsOff = exifOff + ifdSize(spec.exifIfd.size());
    const quint32 dataOff = gpsOff + ifdSize(spec.gpsIfd.size());
    ifd0.append({0x8769, kLong, 1, u32(spec.exifPtrOverride >= 0 ? static_cast<quint32>(spec.exifPtrOverride) : exifOff)});
    ifd0.append({0x8825, kLong, 1, u32(spec.gpsPtrOverride >= 0 ? static_cast<quint32>(spec.gpsPtrOverride) : gpsOff)});

    QByteArray data;
    auto writeIfd = [&](const QList<TiffEntry>& entries, qint64 countOverride) {
        QByteArray b = u16(static_cast<quint16>(countOverride >= 0 ? countOverride : entries.size()));
        for (const TiffEntry& e : entries) {
            b += u16(e.tag) + u16(e.type) + u32(e.count);
            if (e.value.size() <= 4) {
                b += e.value + QByteArray(4 - e.value.size(), '\0');
            } else {
                b += u32(dataOff + static_cast<quint32>(data.size()));
                data += e.value;
                if (data.size() % 2) data += '\0';
            }
        }
        return b + u32(spec.nextIfdOverride >= 0 ? static_cast<quint32>(spec.nextIfdOverride) : 0);
    };

    QByteArray out = QByteArray(le ? "II" : "MM") + u16(42)
                     + u32(spec.firstIfdOverride >= 0 ? static_cast<quint32>(spec.firstIfdOverride) : kIfd0Offset);
    out += writeIfd(ifd0, spec.ifd0CountOverride);
    out += writeIfd(spec.exifIfd, -1);
    out += writeIfd(spec.gpsIfd, -1);
    return out + data + spec.trailer;
}

QByteArray ascii(const char* s) { return QByteArray(s) + '\0'; }

TiffSpec sampleSpec(bool littleEndian, bool southWest = false) {
    auto u16 = [=](quint16 v) { return uintN(v, 2, littleEndian); };
    auto u32 = [=](quint32 v) { return uintN(v, 4, littleEndian); };
    auto rational = [=](quint32 num, quint32 den) { return u32(num) + u32(den); };
    TiffSpec s;
    s.littleEndian = littleEndian;
    s.ifd0 = {{0x010F, kAscii, 8, ascii("TestCam")},
              {0x0110, kAscii, 5, ascii("X100")},
              {0x0112, kShort, 1, u16(6)},
              {0x0132, kAscii, 20, ascii("2022:01:02 03:04:05")}};
    s.exifIfd = {{0x829A, kRational, 1, rational(1, 250)},
                 {0x829D, kRational, 1, rational(28, 10)},
                 {0x8827, kShort, 1, u16(200)},
                 {0x9003, kAscii, 20, ascii("2021:06:15 12:34:56")},
                 {0x9004, kAscii, 20, ascii("2021:06:15 12:34:57")},
                 {0x920A, kRational, 1, rational(35, 1)},
                 {0xA002, kLong, 1, u32(4000)},
                 {0xA003, kShort, 1, u16(3000)},
                 {0xA405, kShort, 1, u16(52)}};
    // 48 deg 8' 14.64" = 48.1374, 11 deg 34' 31.8" = 11.5755
    s.gpsIfd = {{0x0001, kAscii, 2, ascii(southWest ? "S" : "N")},
                {0x0002, kRational, 3, rational(48, 1) + rational(8, 1) + rational(1464, 100)},
                {0x0003, kAscii, 2, ascii(southWest ? "W" : "E")},
                {0x0004, kRational, 3, rational(11, 1) + rational(34, 1) + rational(318, 10)}};
    return s;
}

// SOI + APP1 "Exif\0\0" + TIFF + EOI; the reader finds the marker without walking segments.
const QByteArray kJpegPrefix = QByteArray("\xFF\xD8\xFF\xE1", 4);
constexpr quint32 kJpegTiffStart = 12; // SOI(2) + APP1 marker(2) + length(2) + "Exif\0\0"(6)

QByteArray wrap(Container c, const QByteArray& tiff) {
    if (c == RawTiff) return tiff;
    return kJpegPrefix + be16(static_cast<quint16>(qMin<qsizetype>(tiff.size() + 8, 0xFFFF)))
           + QByteArray("Exif\0\0", 6) + tiff + QByteArray("\xFF\xD9", 2);
}
quint32 tiffStartOf(Container c) { return c == Jpeg ? kJpegTiffStart : 0; }
const char* nameOf(Container c) { return c == Jpeg ? "jpg" : "tif"; }

// TIFF-relative offsets far out of range, negative as int, or just below INT_MAX.
QList<quint32> hostileOffsets(Container c) {
    QList<quint32> v = {0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFCu, 0xFFFFFFFFu, 0x7FFFFFF0u};
    for (const quint32 below : {0u, 1u, 3u, 4u, 7u, 8u, 15u, 16u, 23u}) {
        const quint32 off = 0x7FFFFFFFu - tiffStartOf(c) - below;
        if (!v.contains(off)) v.append(off);
    }
    return v;
}

QByteArray heicWithExifItem(const QByteArray& exifItem) {
    auto box = [](const char* type, const QByteArray& payload) {
        return be32(static_cast<quint32>(8 + payload.size())) + QByteArray(type, 4) + payload;
    };
    auto fullBox = [&](const char* type, int version, const QByteArray& payload) {
        return box(type, QByteArray(1, static_cast<char>(version)) + QByteArray(3, '\0') + payload);
    };
    const QByteArray ftyp = box("ftyp", QByteArray("heic") + be32(0));                                    // 16 bytes
    const quint32 itemOffset = static_cast<quint32>(ftyp.size()) + 8;                                    // mdat payload
    const QByteArray infe = fullBox("infe", 2, be16(1) + be16(0) + QByteArray("Exif") + QByteArray(1, '\0'));
    const QByteArray iinf = fullBox("iinf", 0, be16(1) + infe);
    // iloc v0: offset_size 4, length_size 4, base_offset_size 0; one item (id 1) with one extent.
    const QByteArray iloc = fullBox("iloc", 0, QByteArray("\x44\x00", 2) + be16(1) + be16(1) + be16(0) + be16(1)
                                                   + be32(itemOffset) + be32(static_cast<quint32>(exifItem.size())));
    return ftyp + box("mdat", exifItem) + fullBox("meta", 0, iinf + iloc);
}

} // namespace

class TestExifOverflow : public QObject {
    Q_OBJECT

public:
    TestExifOverflow() {
        // Fail fast should a parser ever hang, without waiting for a debugger backtrace.
        if (!qEnvironmentVariableIsSet("QTEST_FUNCTION_TIMEOUT")) qputenv("QTEST_FUNCTION_TIMEOUT", "30000");
        if (!qEnvironmentVariableIsSet("QTEST_DISABLE_STACK_DUMP")) qputenv("QTEST_DISABLE_STACK_DUMP", "1");
    }

private:
    QTemporaryDir m_dir;

    QString writeFile(const QString& name, const QByteArray& data) {
        const QString path = m_dir.filePath(name);
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size()) return {};
        f.close();
        return path;
    }

    static QJsonObject metadataOf(const MediaMetadataReader::ScanMetadata& m) {
        return QJsonDocument::fromJson(m.metadataJson.toUtf8()).object();
    }

    struct Parsed {
        MediaMetadataReader::ScanMetadata scan;
        QJsonObject json;   // scan.metadataJson
        QVariantMap full;   // readMetadata()
        bool embeddedGps = false;
    };
    Parsed parse(const QString& fileName, const QByteArray& bytes) {
        Parsed p;
        const QString path = writeFile(fileName, bytes);
        if (path.isEmpty()) {
            QTest::qFail("could not write test file", __FILE__, __LINE__);
            return p;
        }
        p.scan = MediaMetadataReader::readScanMetadata(path, 0, kFallbackDate);
        p.json = metadataOf(p.scan);
        p.full = MediaMetadataReader::readMetadata(path, 0);
        p.embeddedGps = MediaMetadataReader::hasEmbeddedGps(path, 0);
        return p;
    }

    void verifySample(const Parsed& p, double lat, double lon) {
        QCOMPARE(p.full.value("cameraMake").toString(), QString("TestCam"));
        QCOMPARE(p.full.value("cameraModel").toString(), QString("X100"));
        QCOMPARE(p.full.value("camera").toString(), QString("TestCam X100"));
        QCOMPARE(p.full.value("orientation").toInt(), 6);
        QCOMPARE(p.full.value("shutterSpeed").toString(), QString("1/250s"));
        QCOMPARE(p.full.value("aperture").toString(), QString("f/2.8"));
        QCOMPARE(p.full.value("iso").toString(), QString("ISO 200"));
        QCOMPARE(p.full.value("focalLength").toString(), QString("35.0mm"));
        QCOMPARE(p.full.value("focalLength35mm").toString(), QString("52mm"));
        QCOMPARE(p.full.value("width").toInt(), 4000);
        QCOMPARE(p.full.value("height").toInt(), 3000);
        QCOMPARE(p.full.value("exifDateTime").toString(), QString("2022:01:02 03:04:05"));
        QCOMPARE(p.full.value("exifDateTimeOriginal").toString(), QString("2021:06:15 12:34:56"));
        QCOMPARE(p.full.value("exifDateTimeDigitized").toString(), QString("2021:06:15 12:34:57"));
        QCOMPARE(p.full.value("dateTaken").toString(), QString("2021:06:15 12:34:56"));
        QCOMPARE(p.full.value("displayDate").toString(), QString("15/06/2021 12:34:56"));
        QVERIFY(p.full.value("hasGps").toBool());
        QVERIFY(qAbs(p.full.value("gpsLat").toDouble() - lat) < 1e-6);
        QVERIFY(qAbs(p.full.value("gpsLon").toDouble() - lon) < 1e-6);
        QVERIFY(p.embeddedGps);

        QCOMPARE(p.json.value("cameraMake").toString(), QString("TestCam"));
        QCOMPARE(p.json.value("cameraModel").toString(), QString("X100"));
        QCOMPARE(p.json.value("orientation").toInt(), 6);
        QCOMPARE(p.json.value("shutterSpeed").toString(), QString("1/250s"));
        QCOMPARE(p.scan.dateTaken, QDateTime(QDate(2021, 6, 15), QTime(12, 34, 56)).toSecsSinceEpoch());
        QVERIFY(p.scan.hasGps);
        QVERIFY(qAbs(p.scan.gpsLat - lat) < 1e-6);
        QVERIFY(qAbs(p.scan.gpsLon - lon) < 1e-6);
    }

    void verifyNothingExtracted(const Parsed& p) {
        for (const char* key : {"cameraMake", "cameraModel", "shutterSpeed", "aperture", "focalLength",
                                "exifDateTime", "exifDateTimeOriginal", "exifDateTimeDigitized", "dateTaken"}) {
            QVERIFY2(p.full.value(key).toString().isEmpty(), key);
            QVERIFY2(!p.json.contains(key), key);
        }
        QVERIFY(!p.full.value("hasGps").toBool());
        QVERIFY(!p.embeddedGps);
        QVERIFY(!p.scan.hasGps);
        QCOMPARE(p.scan.dateTaken, kFallbackDate);
    }

private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());
        QLoggingCategory::setFilterRules(QStringLiteral("qt.gui.imageio*=false\nqt.imageformats*=false"));
    }

    void validExif_data() {
        QTest::addColumn<int>("container");
        QTest::addColumn<bool>("littleEndian");
        QTest::addColumn<bool>("southWest");
        QTest::newRow("jpeg-little-endian") << int(Jpeg) << true << false;
        QTest::newRow("jpeg-big-endian") << int(Jpeg) << false << false;
        QTest::newRow("jpeg-south-west") << int(Jpeg) << true << true;
        QTest::newRow("tiff-little-endian") << int(RawTiff) << true << false;
        QTest::newRow("tiff-big-endian") << int(RawTiff) << false << true;
    }

    void validExif() {
        QFETCH(int, container);
        QFETCH(bool, littleEndian);
        QFETCH(bool, southWest);
        const Container c = static_cast<Container>(container);
        const Parsed p = parse(QString("valid.%1").arg(nameOf(c)), wrap(c, buildTiff(sampleSpec(littleEndian, southWest))));
        verifySample(p, southWest ? -48.1374 : 48.1374, southWest ? -11.5755 : 11.5755);
    }

    void validExifInHeic() {
        const QByteArray tiff = buildTiff(sampleSpec(true));
        verifySample(parse("valid0.heic", heicWithExifItem(be32(0) + tiff)), 48.1374, 11.5755);
        if (QTest::currentTestFailed()) return;
        verifySample(parse("valid6.heic", heicWithExifItem(be32(6) + QByteArray("Exif\0\0", 6) + tiff)), 48.1374, 11.5755);
    }

    void asciiCountBeyondTerminator() {
        TiffSpec s = sampleSpec(true);
        s.ifd0[0] = {0x010F, kAscii, 5000, ascii("TestCam") + QByteArray(40, '\0')};
        s.trailer = QByteArray(6000, '\0');
        const Parsed p = parse("overcount.jpg", wrap(Jpeg, buildTiff(s)));
        verifySample(p, 48.1374, 11.5755);
    }

    void hugeValueOffset_data() {
        QTest::addColumn<int>("container");
        QTest::addColumn<quint32>("offset");
        for (const Container c : {Jpeg, RawTiff}) {
            for (const quint32 off : hostileOffsets(c)) {
                QTest::newRow(qPrintable(QString("%1-0x%2").arg(nameOf(c)).arg(off, 8, 16, QChar('0')))) << int(c) << off;
            }
        }
    }

    void hugeValueOffset() {
        QFETCH(int, container);
        QFETCH(quint32, offset);
        const Container c = static_cast<Container>(container);
        const QByteArray off = uintN(offset, 4, true);
        TiffSpec s;
        s.ifd0 = {{0x010F, kAscii, 8, off}, {0x0110, kAscii, 0xFFFFFFFFu, off}, {0x0112, kShort, 1, uintN(3, 2, true)},
                  {0x0132, kAscii, 20, off}};
        s.exifIfd = {{0x829A, kRational, 1, off}, {0x829D, kRational, 1, off}, {0x9003, kAscii, 20, off},
                     {0x9004, kAscii, 0x80000000u, off}, {0x920A, kRational, 1, off}};
        s.gpsIfd = {{0x0001, kAscii, 8, off}, {0x0002, kRational, 3, off}, {0x0003, kAscii, 8, off}, {0x0004, kRational, 3, off}};
        const Parsed p = parse(QString("offset.%1").arg(nameOf(c)), wrap(c, buildTiff(s)));
        verifyNothingExtracted(p);
        QCOMPARE(p.full.value("orientation").toInt(), 3);
        QCOMPARE(p.json.value("orientation").toInt(), 3);
    }

    void hugeAsciiCount_data() {
        QTest::addColumn<quint32>("count");
        QTest::newRow("0x7fffffff") << 0x7FFFFFFFu;
        QTest::newRow("0x80000000") << 0x80000000u;
        QTest::newRow("0xffffffff") << 0xFFFFFFFFu;
        QTest::newRow("200000") << 200000u;
    }

    void hugeAsciiCount() {
        QFETCH(quint32, count);
        TiffSpec s;
        // Value offset 0x200 lies inside the trailer: 200 KB of 'A' without any NUL.
        s.ifd0 = {{0x010F, kAscii, count, uintN(0x200, 4, true)}, {0x0110, kAscii, count, uintN(0x200, 4, true)}};
        s.gpsIfd = {{0x0001, kAscii, count, uintN(0x200, 4, true)}};
        s.trailer = QByteArray(200000, 'A');
        const Parsed p = parse("count.jpg", wrap(Jpeg, buildTiff(s)));

        const QString make = p.full.value("cameraMake").toString();
        QVERIFY(!make.isEmpty());
        QVERIFY2(make.size() <= kSaneStringLen, qPrintable(QString("cameraMake has %1 chars").arg(make.size())));
        QCOMPARE(make.count(QLatin1Char('A')), make.size());
        QVERIFY(p.full.value("cameraModel").toString().size() <= kSaneStringLen);
        QVERIFY2(p.scan.metadataJson.size() < 4 * kSaneStringLen, qPrintable(QString("metadataJson has %1 chars").arg(p.scan.metadataJson.size())));
        QVERIFY(!p.scan.hasGps);
    }

    void hugeEntryCount() {
        TiffSpec s = sampleSpec(true);
        s.ifd0CountOverride = 0xFFFF;
        QByteArray tiff = buildTiff(s);
        // Entries beyond the real ones overlap the following IFDs / data, which is only garbage tags.
        Parsed p = parse("entries.jpg", wrap(Jpeg, tiff));
        QCOMPARE(p.full.value("cameraMake").toString(), QString("TestCam"));
        p = parse("entries-truncated.tif", tiff.left(kIfd0Offset + 2 + 12 + 7));
        QCOMPARE(p.full.value("cameraMake").toString(), QString());
        QVERIFY(!p.scan.hasGps);
    }

    void exposureTimeDenominatorBeyondInt() {
        TiffSpec s;
        s.exifIfd = {{0x829A, kRational, 1, uintN(1, 4, true) + uintN(0xFFFFFFFFu, 4, true)}};
        const Parsed p = parse("shutter.jpg", wrap(Jpeg, buildTiff(s)));
        QCOMPARE(p.full.value("shutterSpeed").toString(), QString("1/4294967295s"));
        QCOMPARE(p.json.value("shutterSpeed").toString(), QString("1/4294967295s"));
    }

    void hugeIfdPointer_data() {
        QTest::addColumn<int>("container");
        QTest::addColumn<int>("which"); // 0 = IFD0 offset in the header, 1 = Exif IFD pointer, 2 = GPS IFD pointer
        QTest::addColumn<quint32>("offset");
        static const char* const names[] = {"ifd0", "exif", "gps"};
        for (const Container c : {Jpeg, RawTiff}) {
            for (int which = 0; which < 3; ++which) {
                for (const quint32 off : hostileOffsets(c)) {
                    QTest::newRow(qPrintable(QString("%1-%2-0x%3").arg(nameOf(c), names[which]).arg(off, 8, 16, QChar('0'))))
                        << int(c) << which << off;
                }
            }
        }
    }

    void hugeIfdPointer() {
        QFETCH(int, container);
        QFETCH(int, which);
        QFETCH(quint32, offset);
        const Container c = static_cast<Container>(container);
        TiffSpec s = sampleSpec(true);
        if (which == 0) s.firstIfdOverride = offset;
        if (which == 1) s.exifPtrOverride = offset;
        if (which == 2) s.gpsPtrOverride = offset;
        const Parsed p = parse(QString("ifdptr.%1").arg(nameOf(c)), wrap(c, buildTiff(s)));

        if (which == 0) {
            verifyNothingExtracted(p);
            return;
        }
        QCOMPARE(p.full.value("cameraMake").toString(), QString("TestCam"));
        QCOMPARE(p.full.value("exifDateTime").toString(), QString("2022:01:02 03:04:05"));
        QCOMPARE(p.full.contains("exifDateTimeOriginal"), which != 1);
        QCOMPARE(p.full.contains("shutterSpeed"), which != 1);
        QCOMPARE(p.full.value("hasGps").toBool(), which != 2);
        QCOMPARE(p.scan.hasGps, which != 2);
    }

    void ifdPointerLoops_data() {
        QTest::addColumn<qint64>("exifPtr");
        QTest::addColumn<qint64>("gpsPtr");
        QTest::addColumn<qint64>("nextIfd");
        const TiffSpec s = sampleSpec(true);
        const qint64 exifOff = kIfd0Offset + 2 + 12 * (s.ifd0.size() + 2) + 4;
        const qint64 gpsOff = exifOff + 2 + 12 * s.exifIfd.size() + 4;
        QTest::newRow("exif-points-to-ifd0") << qint64(kIfd0Offset) << qint64(-1) << qint64(-1);
        QTest::newRow("gps-points-to-ifd0") << qint64(-1) << qint64(kIfd0Offset) << qint64(-1);
        QTest::newRow("both-point-to-ifd0") << qint64(kIfd0Offset) << qint64(kIfd0Offset) << qint64(-1);
        QTest::newRow("exif-and-gps-swapped") << gpsOff << exifOff << qint64(-1);
        QTest::newRow("exif-points-to-tiff-header") << qint64(0) << qint64(-1) << qint64(-1);
        QTest::newRow("next-ifd-points-to-ifd0") << qint64(-1) << qint64(-1) << qint64(kIfd0Offset);
        QTest::newRow("next-ifd-huge") << qint64(-1) << qint64(-1) << qint64(0x7FFFFFFF);
    }

    void ifdPointerLoops() {
        QFETCH(qint64, exifPtr);
        QFETCH(qint64, gpsPtr);
        QFETCH(qint64, nextIfd);
        TiffSpec s = sampleSpec(true);
        s.exifPtrOverride = exifPtr;
        s.gpsPtrOverride = gpsPtr;
        s.nextIfdOverride = nextIfd;
        const Parsed p = parse("loop.jpg", wrap(Jpeg, buildTiff(s)));
        QCOMPARE(p.full.value("cameraMake").toString(), QString("TestCam"));
        QCOMPARE(p.full.value("cameraModel").toString(), QString("X100"));
        QCOMPARE(p.full.value("orientation").toInt(), 6);
        QCOMPARE(p.full.value("exifDateTime").toString(), QString("2022:01:02 03:04:05"));
        if (p.scan.hasGps) {
            QVERIFY(qAbs(p.scan.gpsLat) <= 90.0);
            QVERIFY(qAbs(p.scan.gpsLon) <= 180.0);
        }
        if (exifPtr < 0 && gpsPtr < 0) verifySample(p, 48.1374, 11.5755); // "next IFD" links are not followed
    }

    void heicExifHeaderOffset_data() {
        QTest::addColumn<quint32>("offset");
        for (const quint32 off : {0x7FFFFFFFu, 0x7FFFFFFCu, 0x7FFFFFFBu, 0x80000000u, 0xFFFFFFFCu, 0xFFFFFFFFu}) {
            QTest::newRow(qPrintable(QString("0x%1").arg(off, 8, 16, QChar('0')))) << off;
        }
    }

    void heicExifHeaderOffset() {
        QFETCH(quint32, offset);
        const Parsed p = parse("hdroff.heic", heicWithExifItem(be32(offset) + buildTiff(sampleSpec(true))));
        verifyNothingExtracted(p);
    }
};

QTEST_GUILESS_MAIN(TestExifOverflow)
#include "tst_exif_overflow.moc"
