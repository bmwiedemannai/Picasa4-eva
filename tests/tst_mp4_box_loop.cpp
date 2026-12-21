// Hostile and well-formed ISO-BMFF (MP4 / MOV / HEIC) input for MediaMetadataReader.

#include <QtTest>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QLoggingCategory>
#include <QPair>
#include <QProcess>
#include <QTemporaryDir>
#include <QTimeZone>

#include "core/MediaMetadataReader.h"

namespace {

constexpr qint64 kFallbackDate = 1234567890;
constexpr qint64 kBudgetMs = 5000;
constexpr quint64 kQtEpochOffset = 2082844800ULL; // seconds from 1904-01-01 to 1970-01-01

QByteArray beN(quint64 v, int numBytes) {
    QByteArray b;
    for (int i = numBytes - 1; i >= 0; --i) b += static_cast<char>((v >> (8 * i)) & 0xFF);
    return b;
}
QByteArray be16(quint16 v) { return beN(v, 2); }
QByteArray be32(quint32 v) { return beN(v, 4); }
QByteArray be64(quint64 v) { return beN(v, 8); }

QByteArray leN(quint64 v, int numBytes) {
    QByteArray b;
    for (int i = 0; i < numBytes; ++i) b += static_cast<char>((v >> (8 * i)) & 0xFF);
    return b;
}
QByteArray le16(quint16 v) { return leN(v, 2); }
QByteArray le32(quint32 v) { return leN(v, 4); }

QByteArray fourcc(const char* type) { return QByteArray(type, 4); }

QByteArray box(const char* type, const QByteArray& payload = {}) {
    return be32(static_cast<quint32>(8 + payload.size())) + fourcc(type) + payload;
}
QByteArray rawBox(quint32 claimedSize, const char* type, const QByteArray& payload = {}) {
    return be32(claimedSize) + fourcc(type) + payload;
}
// 64-bit `largesize` form (size field == 1).
QByteArray largeBox(quint64 claimedSize, const char* type, const QByteArray& payload = {}) {
    return be32(1) + fourcc(type) + be64(claimedSize) + payload;
}
QByteArray fullBox(const char* type, int version, const QByteArray& payload) {
    return box(type, QByteArray(1, static_cast<char>(version)) + QByteArray(3, '\0') + payload);
}
QByteArray ftyp(const char* brand) { return box("ftyp", fourcc(brand) + be32(0)); } // 16 bytes
QByteArray metaBox(const QByteArray& children) { return fullBox("meta", 0, children); }

QByteArray infeV2(quint16 id, const char* itemType) {
    return fullBox("infe", 2, be16(id) + be16(0) + fourcc(itemType) + QByteArray(1, '\0'));
}
QByteArray infeV3(quint32 id, const char* itemType) {
    return fullBox("infe", 3, be32(id) + be16(0) + fourcc(itemType) + QByteArray(1, '\0'));
}
// iinf with a single Exif item (id 1).
QByteArray exifIinf() { return fullBox("iinf", 0, be16(1) + infeV2(1, "Exif")); }

struct IlocLayout {
    int version = 0;
    int offsetSize = 4;
    int lengthSize = 4;
    int baseOffsetSize = 0;
    int indexSize = 0;
};
using Extents = QList<QPair<quint64, quint64>>; // (extent_offset, extent_length)

QByteArray ilocHeader(const IlocLayout& l, quint32 itemCount) {
    QByteArray b;
    b += static_cast<char>((l.offsetSize << 4) | l.lengthSize);
    b += static_cast<char>((l.baseOffsetSize << 4) | l.indexSize);
    b += (l.version < 2) ? be16(static_cast<quint16>(itemCount)) : be32(itemCount);
    return b;
}
// `claimedExtents` < 0: the real number of extents.
QByteArray ilocItem(const IlocLayout& l, quint32 id, quint64 baseOffset, const Extents& extents, int claimedExtents = -1) {
    QByteArray b = (l.version < 2) ? be16(static_cast<quint16>(id)) : be32(id);
    if (l.version == 1 || l.version == 2) b += be16(0); // construction_method
    b += be16(0);                                       // data_reference_index
    b += beN(baseOffset, l.baseOffsetSize);
    b += be16(static_cast<quint16>(claimedExtents < 0 ? extents.size() : claimedExtents));
    for (const auto& e : extents) {
        if (l.version == 1 || l.version == 2) b += beN(0, l.indexSize);
        b += beN(e.first, l.offsetSize);
        b += beN(e.second, l.lengthSize);
    }
    return b;
}
QByteArray ilocBox(const IlocLayout& l, quint32 itemCount, const QByteArray& items) {
    return fullBox("iloc", l.version, ilocHeader(l, itemCount) + items);
}

QByteArray mvhd(int version, quint64 creationQtSecs) {
    QByteArray p;
    if (version == 1) {
        p = be64(creationQtSecs) + be64(creationQtSecs) + be32(1000) + be64(0);
    } else {
        p = be32(static_cast<quint32>(creationQtSecs)) + be32(static_cast<quint32>(creationQtSecs)) + be32(1000) + be32(0);
    }
    return fullBox("mvhd", version, p + QByteArray(80, '\0'));
}
// QuickTime string atom: 16-bit length, 16-bit language, text.
QByteArray qtStringAtom(const char* type, const QByteArray& text) {
    return box(type, be16(static_cast<quint16>(text.size())) + be16(0x15C7) + text);
}

struct TiffEntry {
    quint16 tag;
    quint16 type;
    quint32 count;
    QByteArray value; // <= 4 bytes: stored inline, otherwise appended to the data area
};
QByteArray rational(quint32 num, quint32 den) { return le32(num) + le32(den); }
QByteArray ascii(const char* s) { return QByteArray(s) + '\0'; }

// Layout: header, IFD0 (plus Exif/GPS IFD pointers), Exif IFD, GPS IFD, data area.
QByteArray buildTiff(QList<TiffEntry> ifd0, const QList<TiffEntry>& exifIfd, const QList<TiffEntry>& gpsIfd) {
    auto ifdSize = [](qsizetype n) { return static_cast<quint32>(2 + 12 * n + 4); };
    const quint32 ifd0Off = 8;
    const quint32 exifOff = ifd0Off + ifdSize(ifd0.size() + 2);
    const quint32 gpsOff = exifOff + ifdSize(exifIfd.size());
    const quint32 dataOff = gpsOff + ifdSize(gpsIfd.size());
    ifd0.append({0x8769, 4, 1, le32(exifOff)});
    ifd0.append({0x8825, 4, 1, le32(gpsOff)});

    QByteArray data;
    auto writeIfd = [&](const QList<TiffEntry>& entries) {
        QByteArray b = le16(static_cast<quint16>(entries.size()));
        for (const TiffEntry& e : entries) {
            b += le16(e.tag) + le16(e.type) + le32(e.count);
            if (e.value.size() <= 4) {
                b += e.value + QByteArray(4 - e.value.size(), '\0');
            } else {
                b += le32(dataOff + static_cast<quint32>(data.size()));
                data += e.value;
                if (data.size() % 2) data += '\0';
            }
        }
        return b + le32(0); // no next IFD
    };
    QByteArray out = QByteArray("II") + le16(42) + le32(ifd0Off);
    out += writeIfd(ifd0);
    out += writeIfd(exifIfd);
    out += writeIfd(gpsIfd);
    return out + data;
}

QByteArray sampleTiff() {
    return buildTiff(
        {{0x010F, 2, 8, ascii("TestCam")}, {0x0110, 2, 5, ascii("X100")}, {0x0112, 3, 1, le16(6)}},
        {{0x9003, 2, 20, ascii("2021:06:15 12:34:56")}},
        {{0x0001, 2, 2, ascii("N")},
         {0x0002, 5, 3, rational(48, 1) + rational(8, 1) + rational(1464, 100)},
         {0x0003, 2, 2, ascii("E")},
         {0x0004, 5, 3, rational(11, 1) + rational(34, 1) + rational(318, 10)}});
}

QByteArray validHeic(int variant) {
    const bool withMarker = (variant != 0);
    const QByteArray exifItem = withMarker ? be32(6) + QByteArray("Exif\0\0", 6) + sampleTiff()
                                           : be32(0) + sampleTiff();
    const QByteArray other(100, '\x55');
    const QByteArray mdat = box("mdat", other + exifItem);

    // The item offsets depend on the size of `meta`, which does not depend on the offset values.
    auto build = [&](quint64 otherOff, quint64 exifOff) {
        const quint64 exifLen = static_cast<quint64>(exifItem.size());
        QByteArray meta;
        if (variant == 0) {
            IlocLayout l{0, 4, 4, 0, 0};
            meta = metaBox(exifIinf() + ilocBox(l, 1, ilocItem(l, 1, 0, {{exifOff, exifLen}})));
        } else if (variant == 1) {
            IlocLayout l{1, 0, 4, 4, 0};
            meta = metaBox(box("hdlr", QByteArray(24, '\0'))
                           + fullBox("iinf", 0, be16(3) + infeV2(3, "hvc1") + infeV2(2, "mime") + infeV2(1, "Exif"))
                           + ilocBox(l, 3, ilocItem(l, 3, otherOff, {{0, 100}})
                                            + ilocItem(l, 2, 0, {})
                                            + ilocItem(l, 1, exifOff, {{0, exifLen}})));
        } else {
            IlocLayout l{2, 8, 8, 0, 4};
            meta = metaBox(fullBox("iinf", 1, be32(2) + infeV3(7, "hvc1") + infeV3(0x10001, "Exif"))
                           + ilocBox(l, 2, ilocItem(l, 7, 0, {{otherOff, 60}, {otherOff + 60, 40}})
                                            + ilocItem(l, 0x10001, 0, {{exifOff, exifLen}})));
        }
        return meta;
    };
    const quint64 metaSize = static_cast<quint64>(build(0, 0).size());
    const QByteArray head = ftyp("heic");
    if (variant == 1) {
        const quint64 otherOff = static_cast<quint64>(head.size()) + 8;
        return head + mdat + build(otherOff, otherOff + 100);
    }
    const quint64 otherOff = static_cast<quint64>(head.size()) + metaSize + 8;
    return head + build(otherOff, otherOff + 100) + mdat;
}

QByteArray heicWithIloc(const QByteArray& mdatPayload, const QByteArray& iloc) {
    return ftyp("heic") + box("mdat", mdatPayload) + metaBox(exifIinf() + iloc);
}
constexpr quint64 kMdatPayloadOffset = 24;

} // namespace

class TestMp4BoxLoop : public QObject {
    Q_OBJECT

public:
    TestMp4BoxLoop() {
        // Fail fast if a parser loop regresses; the stack dump can itself take minutes.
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

    void verifySampleExif(const MediaMetadataReader::ScanMetadata& m) {
        const QJsonObject json = metadataOf(m);
        QCOMPARE(json.value("cameraMake").toString(), QString("TestCam"));
        QCOMPARE(json.value("cameraModel").toString(), QString("X100"));
        QCOMPARE(json.value("orientation").toInt(), 6);
        QCOMPARE(m.dateTaken, QDateTime(QDate(2021, 6, 15), QTime(12, 34, 56)).toSecsSinceEpoch());
        QVERIFY(m.hasGps);
        QVERIFY(qAbs(m.gpsLat - 48.1374) < 1e-6);
        QVERIFY(qAbs(m.gpsLon - 11.5755) < 1e-6);
    }

private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());
        QLoggingCategory::setFilterRules(QStringLiteral("qt.gui.imageio*=false\nqt.imageformats*=false"));
    }

    void hostileFile_data() {
        QTest::addColumn<QString>("fileName");
        QTest::addColumn<int>("mediaType"); // 0 = image, 1 = video
        QTest::addColumn<QByteArray>("bytes");

        for (const quint64 largesize : {0xFFFFFFFFFFFFFFF0ULL, 0xFFFFFFFFFFFFFFFFULL, 0x8000000000000000ULL,
                                        0x7FFFFFFFFFFFFFFFULL, 0ULL, 15ULL}) {
            const QByteArray bytes = ftyp("isom") + largeBox(largesize, "free");
            const QByteArray tag = "largesize-" + QByteArray::number(largesize, 16);
            QTest::newRow((tag + "-mp4").constData()) << "a.mp4" << 1 << bytes;
            QTest::newRow((tag + "-mov").constData()) << "a.mov" << 1 << bytes;
            QTest::newRow((tag + "-heic").constData()) << "a.heic" << 0 << bytes;
            // The image path sniffs "ftyp" whatever the extension is.
            QTest::newRow((tag + "-jpg").constData()) << "a.jpg" << 0 << bytes;
        }

        QTest::newRow("meta-child-size-wrap")
            << "meta.heic" << 0 << ftyp("heic") + metaBox(box("free") + rawBox(0xFFFFFFF8u, "free"));
        QTest::newRow("meta-child-size-int-max")
            << "meta2.heic" << 0 << ftyp("heic") + metaBox(box("free") + rawBox(0x7FFFFFFFu, "free") + box("free"));

        QTest::newRow("iinf-entry-size-wrap")
            << "iinf.heic" << 0
            << ftyp("heic") + metaBox(fullBox("iinf", 1, be32(0xFFFFFFFFu) + box("infe") + rawBox(0xFFFFFFF8u, "infe")));

        // All field widths zero: extent entries occupy no bytes.
        {
            IlocLayout l{2, 0, 0, 0, 0};
            const quint32 items = 100000;
            const QByteArray item = ilocItem(l, 2, 0, {}, 0xFFFF);
            QTest::newRow("iloc-zero-width-bomb")
                << "ilocbomb.heic" << 0 << heicWithIloc(QByteArray(16, '\0'), ilocBox(l, items, item.repeated(items)));
        }
        {
            IlocLayout l{1, 4, 4, 4, 4};
            QTest::newRow("iloc-truncated-extents")
                << "iloctrunc.heic" << 0
                << heicWithIloc(QByteArray(16, '\0'), ilocBox(l, 0xFFFF, ilocItem(l, 1, 0, {{0, 0}}, 0xFFFF).repeated(3)));
        }

        // 131070 extents of the Exif item, 1 MB each.
        {
            IlocLayout l{0, 0, 4, 4, 0};
            const quint32 len = 1024 * 1024;
            const QByteArray item = be16(1) + be16(0) + be32(static_cast<quint32>(kMdatPayloadOffset)) + be16(0xFFFF)
                                    + be32(len).repeated(0xFFFF);
            QTest::newRow("iloc-exif-read-amplification")
                << "ilocamp.heic" << 0 << heicWithIloc(QByteArray(len, '\xFF'), ilocBox(l, 2, item + item));
        }

        {
            IlocLayout l{0, 4, 4, 0, 0};
            QTest::newRow("heif-exif-tiff-offset-int-max")
                << "tiffoff.heic" << 0
                << heicWithIloc(be32(0x7FFFFFFFu) + QByteArray(12, '\0'),
                                ilocBox(l, 1, ilocItem(l, 1, 0, {{kMdatPayloadOffset, 16}})));
            IlocLayout l8{0, 4, 4, 8, 0};
            QTest::newRow("iloc-base-offset-int64-max")
                << "absoff.heic" << 0
                << heicWithIloc(QByteArray(16, '\0'), ilocBox(l8, 1, ilocItem(l8, 1, 0x7FFFFFFFFFFFFFFFULL, {{0, 16}})));
            QTest::newRow("iloc-base-plus-offset-wraps")
                << "abswrap.heic" << 0
                << heicWithIloc(be32(0) + sampleTiff(),
                                ilocBox(l8, 1, ilocItem(l8, 1, 0xFFFFFFFFFFFFFFF0ULL,
                                                        {{kMdatPayloadOffset + 16, 4 + static_cast<quint64>(sampleTiff().size())}})));
        }

        QTest::newRow("moov-child-size-wrap")
            << "moov.mp4" << 1 << ftyp("isom") + box("moov", box("free") + rawBox(0xFFFFFFF8u, "free"));
        QTest::newRow("moov-child-size-int-max")
            << "moov2.mov" << 1 << ftyp("qt  ") + box("moov", box("free") + rawBox(0x7FFFFFFFu, "free") + box("free"));

        const QByteArray dayText = be16(20) + be16(0) + QByteArray("2021-06-15T12:34:56Z");
        QTest::newRow("day-atom-size-int-max")
            << "day.mp4" << 1 << ftyp("isom") + box("moov", box("free") + rawBox(0x7FFFFFFFu, "\xA9""day", dayText));
        QTest::newRow("day-atom-size-wrap")
            << "day2.mp4" << 1 << ftyp("isom") + box("moov", box("free") + rawBox(0xFFFFFFF8u, "\xA9""day", dayText));
    }

    void hostileFile() {
        QFETCH(QString, fileName);
        QFETCH(int, mediaType);
        QFETCH(QByteArray, bytes);
        const QString path = writeFile(fileName, bytes);
        QVERIFY(!path.isEmpty());

        QElapsedTimer timer;
        timer.start();
        const auto scan = MediaMetadataReader::readScanMetadata(path, mediaType, kFallbackDate);
        if (mediaType == 0) {
            QVERIFY(!MediaMetadataReader::hasEmbeddedGps(path, 0));
            const QVariantMap full = MediaMetadataReader::readMetadata(path, 0);
            QVERIFY(!full.value("hasGps").toBool());
            QVERIFY(!full.contains("cameraMake"));
        }
        const qint64 elapsed = timer.elapsed();
        QVERIFY2(elapsed < kBudgetMs, qPrintable(QString("parsing took %1 ms").arg(elapsed)));

        QCOMPARE(scan.dateTaken, kFallbackDate);
        QVERIFY(!scan.hasGps);
        QVERIFY(!scan.fileFingerprint.isEmpty());
        QVERIFY(!metadataOf(scan).contains("cameraMake"));
    }

    void validMp4MovieHeaderDate_data() {
        QTest::addColumn<QByteArray>("bytes");
        const qint64 unixSecs = QDateTime(QDate(2019, 3, 4), QTime(5, 6, 7), QTimeZone::UTC).toSecsSinceEpoch();
        const quint64 qtSecs = static_cast<quint64>(unixSecs) + kQtEpochOffset;
        const QByteArray media(64, '\x11');

        QTest::newRow("moov-first") << ftyp("isom") + box("moov", mvhd(0, qtSecs)) + box("mdat", media);
        QTest::newRow("mvhd-not-first-child")
            << ftyp("isom") + box("mdat", media) + box("moov", box("free", QByteArray(8, '\0')) + mvhd(0, qtSecs));
        QTest::newRow("largesize-mdat-then-moov-v1")
            << ftyp("isom") + box("free") + largeBox(16 + 64, "mdat", media) + box("moov", mvhd(1, qtSecs));
        QTest::newRow("largesize-moov")
            << ftyp("isom") + largeBox(16 + static_cast<quint64>(mvhd(0, qtSecs).size()), "moov", mvhd(0, qtSecs));
        QTest::newRow("moov-size-zero-to-eof") << ftyp("isom") + box("mdat", media) + rawBox(0, "moov", mvhd(0, qtSecs));
        QTest::newRow("many-top-level-boxes") << ftyp("isom") + box("free").repeated(5000) + box("moov", mvhd(0, qtSecs));
        QTest::newRow("moov-after-40000-fragment-boxes")
            << ftyp("iso5") + (box("moof", QByteArray(8, '\0')) + box("mdat", QByteArray(8, '\x11'))).repeated(20000)
                   + box("moov", mvhd(0, qtSecs));
    }

    void validMp4MovieHeaderDate() {
        QFETCH(QByteArray, bytes);
        const QString path = writeFile("clip.mp4", bytes);
        QVERIFY(!path.isEmpty());
        const auto scan = MediaMetadataReader::readScanMetadata(path, 1, kFallbackDate);
        QCOMPARE(scan.dateTaken, QDateTime(QDate(2019, 3, 4), QTime(5, 6, 7), QTimeZone::UTC).toSecsSinceEpoch());
        QVERIFY(!scan.hasGps);
    }

    void validMovCreationDateAndGps_data() {
        QTest::addColumn<QByteArray>("dayAtom");
        const QByteArray text("2021-06-15T12:34:56Z");
        QTest::newRow("quicktime-string-atom") << qtStringAtom("\xA9""day", text);
        QTest::newRow("itunes-data-atom") << box("\xA9""day", box("data", be32(1) + be32(0) + text));
    }

    void validMovCreationDateAndGps() {
        QFETCH(QByteArray, dayAtom);
        const quint64 otherQtSecs = static_cast<quint64>(1000000000) + kQtEpochOffset; // must lose against ©day
        const QByteArray udta = box("udta", dayAtom + qtStringAtom("\xA9xyz", "+48.1374+011.5755/"));
        const QString path = writeFile("clip.mov", ftyp("qt  ") + box("mdat", QByteArray(32, '\x22'))
                                                       + box("moov", mvhd(0, otherQtSecs) + udta));
        QVERIFY(!path.isEmpty());
        const auto scan = MediaMetadataReader::readScanMetadata(path, 1, kFallbackDate);
        QCOMPARE(scan.dateTaken, QDateTime(QDate(2021, 6, 15), QTime(12, 34, 56), QTimeZone::UTC).toSecsSinceEpoch());
        QVERIFY(scan.hasGps);
        QVERIFY(qAbs(scan.gpsLat - 48.1374) < 1e-6);
        QVERIFY(qAbs(scan.gpsLon - 11.5755) < 1e-6);
    }

    void validHeicExif_data() {
        QTest::addColumn<int>("variant");
        QTest::newRow("iloc-v0-offset4-length4") << 0;
        QTest::newRow("iloc-v1-base4-offset0-mdat-first") << 1;
        QTest::newRow("iloc-v2-offset8-length8-index4") << 2;
    }

    void validHeicExif() {
        QFETCH(int, variant);
        const QString path = writeFile("photo.heic", validHeic(variant));
        QVERIFY(!path.isEmpty());

        verifySampleExif(MediaMetadataReader::readScanMetadata(path, 0, kFallbackDate));
        if (QTest::currentTestFailed()) return;

        QVERIFY(MediaMetadataReader::hasEmbeddedGps(path, 0));
        const QVariantMap full = MediaMetadataReader::readMetadata(path, 0);
        QCOMPARE(full.value("cameraMake").toString(), QString("TestCam"));
        QCOMPARE(full.value("camera").toString(), QString("TestCam X100"));
        QCOMPARE(full.value("displayDate").toString(), QString("15/06/2021 12:34:56"));
        QVERIFY(full.value("hasGps").toBool());
    }

    // A stand-in `ffprobe` script, first on PATH, replays the reported duration.
    void ffprobeDuration_data() {
        QTest::addColumn<QByteArray>("reported");
        QTest::addColumn<QString>("expected"); // empty: no duration may be reported
        QTest::newRow("ordinary") << QByteArray("125.4") << QString("2:05");
        QTest::newRow("beyond-int") << QByteArray("4026531840.000000") << QString("67108864:00");
        QTest::newRow("int64-microseconds-max") << QByteArray("9223372036854.775391") << QString("153722867280:55");
        QTest::newRow("beyond-int64") << QByteArray("1e300") << QString();
        QTest::newRow("infinite") << QByteArray("inf") << QString();
        QTest::newRow("not-a-number") << QByteArray("nan") << QString();
        QTest::newRow("negative") << QByteArray("-5.0") << QString();
    }

    void ffprobeDuration() {
#ifndef Q_OS_UNIX
        QSKIP("needs a shell script standing in for ffprobe");
#else
        QFETCH(QByteArray, reported);
        QFETCH(QString, expected);

        const QString binDir = m_dir.filePath("fake-bin");
        QVERIFY(QDir().mkpath(binDir));
        const QString script = binDir + "/ffprobe";
        {
            QFile f(script);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write("#!/bin/sh\nprintf '%s' '{\"format\":{\"duration\":\"" + reported + "\"},\"streams\":[]}'\n");
        }
        QVERIFY(QFile::setPermissions(script, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
        QProcess trial;
        trial.start(script, QStringList());
        if (!trial.waitForFinished(10000) || trial.exitStatus() != QProcess::NormalExit || trial.exitCode() != 0) {
            QSKIP("cannot run a script from the temporary directory (mounted noexec?)");
        }
        const QString path = writeFile("probe.mov", ftyp("qt  ") + box("moov", mvhd(0, kQtEpochOffset + 1000000000)));
        QVERIFY(!path.isEmpty());

        const QByteArray oldPath = qgetenv("PATH");
        qputenv("PATH", QFile::encodeName(binDir) + ':' + oldPath);
        const QVariantMap full = MediaMetadataReader::readMetadata(path, 1);
        qputenv("PATH", oldPath);

        QCOMPARE(full.value("duration").toString(), expected);
#endif
    }
};

QTEST_GUILESS_MAIN(TestMp4BoxLoop)
#include "tst_mp4_box_loop.moc"
