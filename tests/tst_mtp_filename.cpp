#include "core/AndroidMtpImporter.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QtTest>

namespace {

const QString kIllegalChars = QStringLiteral("<>:\"|?*/\\");

bool touch(const QString& path, const QByteArray& data = "x") {
    QFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(data) == data.size();
}

QStringList listTree(const QString& dir) {
    QStringList entries;
    QDirIterator it(dir, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) entries << QDir(dir).relativeFilePath(it.next());
    entries.sort();
    return entries;
}

bool isReservedDosName(const QString& name) {
    QString stem = name.left(name.indexOf('.') < 0 ? name.size() : name.indexOf('.')).trimmed().toUpper();
    static const QStringList fixed = {"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"};
    if (fixed.contains(stem)) return true;
    for (const QString& prefix : {QStringLiteral("COM"), QStringLiteral("LPT")}) {
        for (const QString& digit : QStringLiteral("0 1 2 3 4 5 6 7 8 9 \u00B9 \u00B2 \u00B3").split(' ')) {
            if (stem == prefix + digit) return true;
        }
    }
    return false;
}

QStringList hostileNames() {
    QStringList names = {
        "", ".", "..", "...", " ", " . ", "/", "\\", "//", "a/", "a\\", "a/..", "a\\..", "../", "..\\",
        "../x.jpg", "..\\x.jpg", "../../../../x.jpg", "..\\..\\..\\..\\x.jpg", "..\\../..\\../x.jpg",
        "sub/dir/x.jpg", "sub\\dir\\x.jpg", "./x.jpg", ".\\x.jpg",
        "/x.jpg", "/etc/cron.d/x.jpg", "/tmp/../x.jpg", "\\x.jpg", "\\\\server\\share\\x.jpg",
        "C:\\Windows\\System32\\x.jpg", "C:/Users/Public/x.jpg", "C:x.jpg", "c:\\x.jpg", "\\\\?\\C:\\x.jpg",
        "x.jpg:hidden", "x.jpg::$DATA", "x.jpg.", "x.jpg..", "x.jpg ", "x.jpg . .", "..x.jpg", "....jpg",
        "CON", "con", "CON.jpg", "con.JPG", "PRN.png", "AUX", "aux.mp4", "NUL", "NUL.", "NUL .jpg", "nul.tar.gz",
        "COM1", "COM1.jpg", "com9.jpg", "COM0.jpg", "LPT1", "lpt9.png", "CONIN$", "conout$.jpg",
        QStringLiteral("COM\u00B9.jpg"), QStringLiteral("LPT\u00B3"), "sub/NUL.jpg", "..\\CON",
        "a<b>c.jpg", "a:b.jpg", "a\"b.jpg", "a|b.jpg", "a?b.jpg", "a*b.jpg", "<>:\"|?*.jpg", "???", "*",
        "a\nb.jpg", "a\rb.jpg", "a\tb.jpg", QStringLiteral("a\u007Fb.jpg"), QStringLiteral("a\u0085b.jpg"),
        QString("a") + QChar(0) + QString("b.jpg"), QString(QChar(0)), QString("x.jpg") + QChar(0) + QString("/../../y"),
        QString(300, 'a'), QString(300, 'a') + ".jpg", QString(5000, 'a') + ".jpg", "x." + QString(300, 'b'),
        QString(300, '.') + "jpg", QString(300, ' ') + ".jpg", QString(300, QChar(0x00E4)) + ".jpg",
        QString(300, QChar(0x5199)) + ".heic", QStringLiteral("\U0001F600").repeated(150) + ".mp4",
        "CON" + QString(250, ' ') + "x.jpg", "CON" + QString(250, ' ') + "x", "NUL." + QString(196, 'a'),
        "NUL." + QString(190, 'a') + ".jpg", "COM1" + QString(193, ' ') + ".jpg", "x" + QString(250, '.') + "y",
        // Unpaired UTF-16 surrogates.
        QString("a") + QChar(0xD83D) + "b.jpg", QString("a") + QChar(0xDE00) + "b.jpg",
        QString(QChar(0xDE00)) + QChar(0xD83D) + ".jpg", QString("x.jp") + QChar(0xD83D),
        QString(300, QChar(0xD83D)) + ".jpg", QString(300, QChar(0xDE00)) + ".jpg",
    };
    const QStringList prefixes = {"../", "..\\", "/abs/", "C:\\dir\\", "a/../../", "..\\../"};
    const QStringList base = names;
    for (const QString& p : prefixes) {
        for (const QString& n : base) names << p + n;
    }
    return names;
}

} // namespace

class TestMtpFileName : public QObject {
    Q_OBJECT

private slots:
    void sanitize_data() {
        QTest::addColumn<QString>("input");
        QTest::addColumn<QString>("expected");
        auto row = [](const char* tag, const QString& in, const QString& out) { QTest::newRow(tag) << in << out; };
        auto same = [](const char* tag, const QString& name) { QTest::newRow(tag) << name << name; };

        same("plain", "IMG_20240102_030405.jpg");
        same("upper-case extension", "DSC00042.JPG");
        same("spaces and dots", "my holiday. day 1.final.jpeg");
        same("punctuation", "a'b & c (1) [x] {y} #1 +2 =3,;~!@$%^.png");
        same("hidden file", ".trashed-1700000000-IMG_1.jpg");
        same("no extension", "README");
        same("only extension", ".jpg");
        same("leading dots", "..x.jpg");
        same("german", QStringLiteral("Urlaub \u00C4gypten \u2013 Tag 1.jpg"));
        same("japanese", QStringLiteral("\u5199\u771F 001.heic"));
        same("emoji", QStringLiteral("\U0001F600 party \U0001F389.mp4"));
        same("combining", QStringLiteral("Cafe\u0301.png"));
        same("200 bytes", QString(196, 'a') + ".jpg");
        same("not reserved: CONSOLE", "CONSOLE.jpg");
        same("not reserved: COM10", "COM10.jpg");
        same("not reserved: COM", "COM.jpg");
        same("not reserved: Con brio", "Con brio.jpg");
        same("not reserved: nul_1", "nul_1.jpg");

        row("posix traversal", "../../x.jpg", "x.jpg");
        row("windows traversal", "..\\..\\x.jpg", "x.jpg");
        row("mixed traversal", "..\\../..\\x.jpg", "x.jpg");
        row("posix subdir", "sub/dir/x.jpg", "x.jpg");
        row("windows subdir", "sub\\dir\\x.jpg", "x.jpg");
        row("posix absolute", "/etc/cron.d/x.jpg", "x.jpg");
        row("windows absolute", "C:\\Windows\\System32\\x.jpg", "x.jpg");
        row("windows absolute, forward slashes", "C:/Users/Public/x.jpg", "x.jpg");
        row("unc", "\\\\server\\share\\x.jpg", "x.jpg");
        row("drive-relative", "C:x.jpg", "C_x.jpg");
        row("alternate data stream", "x.jpg:hidden", "x.jpg_hidden");

        row("empty", "", "unnamed");
        row("dot", ".", "unnamed");
        row("dotdot", "..", "unnamed");
        row("dots only", "....", "unnamed");
        row("spaces only", "   ", "unnamed");
        row("dots and spaces", ". . .", "unnamed");
        row("trailing slash", "dir/", "unnamed");
        row("trailing backslash", "dir\\", "unnamed");
        row("dotdot component", "a/..", "unnamed");
        row("dotdot component, backslash", "a\\..", "unnamed");

        row("trailing dot", "x.jpg.", "x.jpg");
        row("trailing dots and spaces", "x.jpg . .", "x.jpg");
        row("control characters", "a\nb\tc\rd.jpg", "a_b_c_d.jpg");
        row("nul character", QString("a") + QChar(0) + QString("b.jpg"), "a_b.jpg");
        row("del and c1", QStringLiteral("a\u007Fb\u0085c.jpg"), "a_b_c.jpg");
        row("illegal characters", "a<b>c:d\"e|f?g*h.jpg", "a_b_c_d_e_f_g_h.jpg");
        row("unpaired high surrogate", QString("a") + QChar(0xD83D) + "b.jpg", "a_b.jpg");
        row("unpaired low surrogate", QString("a") + QChar(0xDE00) + "b.jpg", "a_b.jpg");
        row("surrogates in wrong order", QString(QChar(0xDE00)) + QChar(0xD83D) + ".jpg", "__.jpg");
        row("unpaired surrogate next to a pair", QChar(0xD83D) + QStringLiteral("\U0001F600") + QChar(0xDE00) + ".jpg",
            QStringLiteral("_\U0001F600_.jpg"));

        row("CON", "CON", "_CON");
        row("con.jpg", "con.jpg", "_con.jpg");
        row("NUL.tar.gz", "NUL.tar.gz", "_NUL.tar.gz");
        row("COM1.png", "COM1.png", "_COM1.png");
        row("lpt9", "lpt9", "_lpt9");
        row("AUX with space", "AUX .jpg", "_AUX .jpg");
        row("NUL with trailing dot", "NUL.", "_NUL");
        row("CONIN$", "CONIN$", "_CONIN$");
        row("COM superscript", QStringLiteral("COM\u00B9.jpg"), QStringLiteral("_COM\u00B9.jpg"));
        row("reserved behind a path", "..\\dir/PRN.jpg", "_PRN.jpg");
        row("NUL colon", "NUL:", "NUL_");

        row("long ascii", QString(300, 'a') + ".jpg", QString(196, 'a') + ".jpg");
        row("long ascii, no extension", QString(300, 'a'), QString(200, 'a'));
        row("long two-byte", QString(300, QChar(0x00E4)) + ".jpg", QString(98, QChar(0x00E4)) + ".jpg");
        row("long emoji", QStringLiteral("\U0001F600").repeated(150) + ".mp4",
            QStringLiteral("\U0001F600").repeated(49) + ".mp4");
        row("long, cut falls inside a surrogate pair", QString(195, 'a') + QStringLiteral("\U0001F600") + QString(50, 'b') + ".jpg",
            QString(195, 'a') + ".jpg");
        row("long, reserved after shortening", "CON" + QString(250, ' ') + "x.jpg", "_CON.jpg");
        row("long run of unpaired surrogates", QString(300, QChar(0xD83D)) + ".jpg", QString(196, '_') + ".jpg");
    }

    void sanitize() {
        QFETCH(QString, input);
        QFETCH(QString, expected);
        QCOMPARE(AndroidMtpImporter::sanitizeDeviceFileName(input), expected);
    }

    void sanitize_invariants() {
        const QStringList names = hostileNames();
        QVERIFY(names.size() > 400);
        for (const QString& input : names) {
            const QString out = AndroidMtpImporter::sanitizeDeviceFileName(input);
            const QByteArray ctx = "input: " + input.left(60).toUtf8().toPercentEncoding() +
                                   " -> " + out.left(60).toUtf8().toPercentEncoding();
            QVERIFY2(!out.isEmpty(), ctx);
            QVERIFY2(out != "." && out != "..", ctx);
            for (const QChar c : out) {
                QVERIFY2(!kIllegalChars.contains(c), ctx);
                QVERIFY2(c.category() != QChar::Other_Control, ctx);
            }
            QVERIFY2(!out.endsWith('.') && !out.endsWith(' '), ctx);
            QVERIFY2(!isReservedDosName(out), ctx);
            QVERIFY2(out.toUtf8().size() <= 200, ctx);
            QVERIFY2(QString::fromUtf8(out.toUtf8()) == out, ctx); // no unpaired surrogate
            QVERIFY2(QFileInfo(out).fileName() == out, ctx);
            QVERIFY2(AndroidMtpImporter::sanitizeDeviceFileName(out) == out, ctx);
        }
    }

    void sanitize_keepsExtension() {
        const QStringList stems = {"x", "..\\..\\x", "/abs/x", "C:\\d\\x", "CON", "a<b>", QString(400, 'y'),
                                   QString(400, QChar(0x5199)), "sub/NUL", "a\nb"};
        const QStringList exts = {"jpg", "JPG", "jpeg", "heic", "mp4", "MOV", "3gp", "m2ts", "tar.gz"};
        for (const QString& stem : stems) {
            for (const QString& ext : exts) {
                const QString out = AndroidMtpImporter::sanitizeDeviceFileName(stem + "." + ext);
                QCOMPARE(QFileInfo(out).suffix(), ext.section('.', -1));
                if (stem.size() < 100) QVERIFY2(out.endsWith("." + ext), out.toUtf8());
            }
        }
        QCOMPARE(QFileInfo(AndroidMtpImporter::sanitizeDeviceFileName("../../noext")).suffix(), QString());
    }

    void isDirectChildPath() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString dir = tmp.filePath("album");
        QVERIFY(QDir().mkpath(dir));

        QVERIFY(AndroidMtpImporter::isDirectChildPath(dir, dir + "/x.jpg"));
        QVERIFY(AndroidMtpImporter::isDirectChildPath(dir + "/", dir + "/x.jpg"));
        QVERIFY(AndroidMtpImporter::isDirectChildPath(dir, dir + "/./x.jpg"));
        QVERIFY(AndroidMtpImporter::isDirectChildPath(dir, dir + "/sub/../x.jpg"));
        QVERIFY(AndroidMtpImporter::isDirectChildPath(dir, dir + "/..x.jpg"));

        QVERIFY(!AndroidMtpImporter::isDirectChildPath(dir, dir));
        QVERIFY(!AndroidMtpImporter::isDirectChildPath(dir, dir + "/"));
        QVERIFY(!AndroidMtpImporter::isDirectChildPath(dir, dir + "/."));
        QVERIFY(!AndroidMtpImporter::isDirectChildPath(dir, dir + "/.."));
        QVERIFY(!AndroidMtpImporter::isDirectChildPath(dir, dir + "/../x.jpg"));
        QVERIFY(!AndroidMtpImporter::isDirectChildPath(dir, dir + "/../../x.jpg"));
        QVERIFY(!AndroidMtpImporter::isDirectChildPath(dir, dir + "/sub/x.jpg"));
        QVERIFY(!AndroidMtpImporter::isDirectChildPath(dir, dir + "/sub\\x.jpg"));
        QVERIFY(!AndroidMtpImporter::isDirectChildPath(dir, dir + "/..\\x.jpg"));
        QVERIFY(!AndroidMtpImporter::isDirectChildPath(dir, dir + "2/x.jpg")); // sibling sharing the prefix
        QVERIFY(!AndroidMtpImporter::isDirectChildPath(dir, tmp.filePath("x.jpg")));
        QVERIFY(!AndroidMtpImporter::isDirectChildPath(dir, "/x.jpg"));
        QVERIFY(!AndroidMtpImporter::isDirectChildPath(dir, QString()));
        QVERIFY(!AndroidMtpImporter::isDirectChildPath(QString(), dir + "/x.jpg"));
    }

    void destination_normalName() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString dest = tmp.filePath("album");
        QVERIFY(QDir().mkpath(dest));
        QCOMPARE(AndroidMtpImporter::safeDestinationPath(dest, "IMG_0001.jpg"), dest + "/IMG_0001.jpg");
        QCOMPARE(AndroidMtpImporter::safeDestinationPath(dest + "/", QStringLiteral("\u5199\u771F.heic")),
                 dest + QStringLiteral("/\u5199\u771F.heic"));
    }

    void destination_uniqueSuffix() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString dest = tmp.filePath("album");
        QVERIFY(QDir().mkpath(dest));

        QVERIFY(touch(dest + "/IMG.jpg"));
        QCOMPARE(AndroidMtpImporter::safeDestinationPath(dest, "IMG.jpg"), dest + "/IMG_1.jpg");
        QVERIFY(touch(dest + "/IMG_1.jpg"));
        QCOMPARE(AndroidMtpImporter::safeDestinationPath(dest, "IMG.jpg"), dest + "/IMG_2.jpg");
        QCOMPARE(AndroidMtpImporter::safeDestinationPath(dest, "..\\..\\IMG.jpg"), dest + "/IMG_2.jpg");
        QCOMPARE(AndroidMtpImporter::safeDestinationPath(dest, "../IMG.jpg"), dest + "/IMG_2.jpg");

        QVERIFY(touch(dest + "/README"));
        QCOMPARE(AndroidMtpImporter::safeDestinationPath(dest, "README"), dest + "/README_1");
        QVERIFY(touch(dest + "/a.b.jpg"));
        QCOMPARE(AndroidMtpImporter::safeDestinationPath(dest, "a.b.jpg"), dest + "/a.b_1.jpg");
        QVERIFY(touch(dest + "/unnamed"));
        QCOMPARE(AndroidMtpImporter::safeDestinationPath(dest, ".."), dest + "/unnamed_1");

        // A shortened name leaves room for the suffix within the file name length limit.
        const QString longName = QString(300, QChar(0x00E4)) + ".jpg";
        const QString first = AndroidMtpImporter::safeDestinationPath(dest, longName);
        QVERIFY(touch(first));
        const QString second = AndroidMtpImporter::safeDestinationPath(dest, longName);
        QVERIFY(second != first);
        QVERIFY(second.endsWith("_1.jpg"));
        QVERIFY(touch(second));
    }

    void destination_absoluteNameStaysInside() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString dest = tmp.filePath("album");
        QVERIFY(QDir().mkpath(dest));
        const QString outside = tmp.filePath("outside.jpg");
        QVERIFY(touch(outside, "precious"));

        QCOMPARE(AndroidMtpImporter::safeDestinationPath(dest, outside), dest + "/outside.jpg");
        QCOMPARE(AndroidMtpImporter::safeDestinationPath(dest, "../outside.jpg"), dest + "/outside.jpg");
        QCOMPARE(AndroidMtpImporter::safeDestinationPath(dest, "..\\outside.jpg"), dest + "/outside.jpg");
        QCOMPARE(AndroidMtpImporter::safeDestinationPath(dest, "C:\\Users\\me\\outside.jpg"), dest + "/outside.jpg");
    }

    void destination_neverEscapes() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString root = tmp.filePath("root");
        const QString dest = root + "/library/album";
        QVERIFY(QDir().mkpath(dest));
        QVERIFY(touch(root + "/x.jpg", "sentinel"));
        QVERIFY(touch(root + "/library/x.jpg", "sentinel"));

        int written = 0;
        for (const QString& name : hostileNames()) {
            const QString path = AndroidMtpImporter::safeDestinationPath(dest, name);
            const QByteArray ctx = "input: " + name.left(60).toUtf8().toPercentEncoding() + " -> " + path.toUtf8();
            QVERIFY2(!path.isEmpty(), ctx);
            QVERIFY2(AndroidMtpImporter::isDirectChildPath(dest, path), ctx);
            QVERIFY2(QFileInfo(path).absolutePath() == dest, ctx);
            QVERIFY2(!QFileInfo::exists(path), ctx);
            QVERIFY2(touch(path, "imported"), ctx);
            ++written;
        }

        QCOMPARE(listTree(root).filter(QRegularExpression("^(?!library/album/)")),
                 (QStringList{"library", "library/album", "library/x.jpg", "x.jpg"}));
        QFile sentinel(root + "/x.jpg");
        QVERIFY(sentinel.open(QIODevice::ReadOnly));
        QCOMPARE(sentinel.readAll(), QByteArray("sentinel"));
        const QStringList album = QDir(dest).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
        QCOMPARE(album.size(), written);
        QCOMPARE(QDir(dest).entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot), QStringList());
    }

    void import_sanitizesDeviceNames() {
#ifdef Q_OS_WIN
        QSKIP("directory-based import path is not used on Windows");
#else
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString camera = tmp.filePath("device/Internal storage/DCIM/Camera");
        const QString target = tmp.filePath("target");
        QVERIFY(QDir().mkpath(camera));
        QVERIFY(QDir().mkpath(target));
        QVERIFY(touch(camera + "/normal.jpg", "1"));
        QVERIFY(touch(camera + "/sub\\..\\..\\..\\evil.jpg", "2"));
        QVERIFY(touch(camera + "/C:\\Users\\Public\\abs.png", "3"));
        QVERIFY(touch(camera + "/CON.jpg", "4"));
        QVERIFY(touch(camera + "/what?.mp4", "5"));

        bool finished = false;
        int imported = -1;
        QString error;
        {
            AndroidMtpImporter importer;
            connect(&importer, &AndroidMtpImporter::importFinished, this,
                    [&](int count, int, const QString&, const QString& message) {
                        imported = count;
                        error = message;
                        finished = true;
                    });
            importer.startImportAsync(tmp.filePath("device"), target, QStringLiteral("Album"), false, false, nullptr);
            QTRY_VERIFY_WITH_TIMEOUT(finished, 30000);
            QThreadPool::globalInstance()->waitForDone();
        }
        QCOMPARE(error, QString());
        QCOMPARE(listTree(target), (QStringList{"Album", "Album/_CON.jpg", "Album/abs.png", "Album/evil.jpg",
                                                "Album/normal.jpg", "Album/what_.mp4"}));
        QCOMPARE(imported, 5);
#endif
    }
};

QTEST_GUILESS_MAIN(TestMtpFileName)
#include "tst_mtp_filename.moc"
