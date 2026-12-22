#include <QtTest>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <algorithm>

#include "core/EmailDraftBuilder.h"

namespace {
QByteArray readAll(const QString& p) { QFile f(p); return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray(); }
bool setAgeHours(const QString& p, qint64 h) {
    QFile f(p);
    return f.open(QIODevice::ReadWrite) && f.setFileTime(QDateTime::currentDateTimeUtc().addSecs(-h * 3600), QFileDevice::FileModificationTime);
}
QString decodeSubject(const QByteArray& eml) {
    const qsizetype s = eml.indexOf("\r\nSubject: ");
    if (s < 0) return {};
    qsizetype e = s + 2;
    while ((e = eml.indexOf("\r\n", e)) >= 0 && e + 2 < eml.size() && eml.at(e + 2) == ' ') e += 2;
    const QByteArray raw = eml.mid(s + 11, e - (s + 11));
    static const QRegularExpression re(QStringLiteral("=\\?UTF-8\\?B\\?([A-Za-z0-9+/=]*)\\?="));
    auto it = re.globalMatch(QString::fromLatin1(raw));
    if (!it.hasNext()) return QString::fromLatin1(raw);
    QByteArray out;
    while (it.hasNext()) out += QByteArray::fromBase64(it.next().captured(1).toLatin1());
    return QString::fromUtf8(out);
}
} // namespace

class TestEmailDraft : public QObject {
    Q_OBJECT
private slots:
    void init() {
        m_tmp.reset(new QTemporaryDir);
        QVERIFY(m_tmp->isValid());
        m_draftDir = m_tmp->filePath("EmailDrafts");
        m_imgDir = m_tmp->filePath("Album");
        QVERIFY(QDir().mkpath(m_imgDir));
    }

    void draftDirPermissionsAndExpiry() {
        QVERIFY(EmailDraftBuilder::defaultDraftDir().startsWith(QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + '/'));
        const auto r1 = build({item("a.png")}), r2 = build({item("a.png")});
        QVERIFY(r1.success && r2.success && r1.emlPath != r2.emlPath);
#ifdef Q_OS_UNIX
        constexpr auto other = QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ReadOther | QFileDevice::WriteOther;
        QVERIFY(!(QFileInfo(m_draftDir).permissions() & other));
        QVERIFY(!(QFileInfo(r1.emlPath).permissions() & other));
#endif
        const QString unrelated = m_draftDir + "/notes.eml";
        QFile f(unrelated); QVERIFY(f.open(QIODevice::WriteOnly) && f.write("x") == 1); f.close();
        QVERIFY(setAgeHours(r1.emlPath, 25) && setAgeHours(unrelated, 25) && setAgeHours(r2.emlPath, 23));
        QVERIFY(build({item("a.png")}).success);
        QVERIFY(!QFileInfo::exists(r1.emlPath) && QFileInfo::exists(r2.emlPath) && QFileInfo::exists(unrelated));

        QVERIFY(!build({item("a.png")}, unrelated).success); // file instead of dir
        const QString target = m_tmp->filePath("tgt"), link = m_tmp->filePath("lnk");
        QVERIFY(QDir().mkpath(target));
        if (QFile::link(target, link) && QFileInfo(link).isSymLink()) QVERIFY(!build({item("a.png")}, link).success);
    }

    void headersAreSafeAndEncoded() {
        const auto r1 = build({item("a.png", {}, "Trip\r\nBcc: evil@x.com\nX-Bad: 1")});
        QVERIFY(r1.success);
        const QByteArray e1 = readAll(r1.emlPath);
        QVERIFY(!e1.contains("\r\nBcc:") && !e1.contains("\nBcc:"));
        QCOMPARE(decodeSubject(e1), QStringLiteral("Photos from Trip Bcc: evil@x.com X-Bad: 1"));

        const QString uni = QString::fromUtf8("\xd0\x9e\xd1\x82\xd0\xbf\xd1\x83\xd1\x81\xd0\xba 2024 \xf0\x9f\x93\xb7 \xe6\x9d\xb1\xe4\xba\xac");
        const auto r2 = build({item("a.png", {}, uni)});
        QVERIFY(r2.success);
        QCOMPARE(decodeSubject(readAll(r2.emlPath)), QStringLiteral("Photos from ") + uni);

        const auto r3 = build({
            item("a.png", QString::fromUtf8("\xd0\xa4\xd0\xbe\xd1\x82\xd0\xbe.png")),
            item("b.png", QString::fromUtf8("\xd0\xa1\xd0\xbd\xd0\xb8\xd0\xbc\xd0\xbe\xd0\xba.png")),
            item("c.png", "bad\"\r\nBcc: evil@x.com;name.png"),
            item("d.png", "Summer (1).png"),
            item("e.png", "summer (1).PNG"),
        });
        QVERIFY(r3.success);
        const QByteArray e3 = readAll(r3.emlPath);
        QVERIFY(std::none_of(e3.cbegin(), e3.cend(), [](char c) { return static_cast<unsigned char>(c) > 0x7e; }));
        QVERIFY(!e3.contains("\r\nBcc:"));
        QVERIFY(e3.contains("filename=\"attachment.png\"\r\n"));
        QVERIFY(e3.contains("filename=\"attachment_2.png\"\r\n"));
        QVERIFY(e3.contains("filename=\"bad_Bcc_evil_x.com_name.png\"\r\n"));
        QVERIFY(e3.contains("filename=\"Summer_1.png\"\r\n"));
        QVERIFY(e3.contains("filename=\"summer_1_2.PNG\"\r\n"));
    }

private:
    QVariantMap item(const QString& disk, const QString& name = {}, const QString& col = {}) {
        const QString p = m_imgDir + '/' + disk;
        if (!QFileInfo::exists(p)) { QImage img(16, 16, QImage::Format_RGB32); img.fill(Qt::red); img.save(p); }
        QVariantMap m{{"fullPath", p}, {"filename", name.isEmpty() ? disk : name}, {"mediaType", 0}};
        if (!col.isNull()) m["collectionName"] = col;
        return m;
    }
    EmailDraftResult build(const QVariantList& tray, const QString& dir = {}) {
        return EmailDraftBuilder::buildDraftEml(tray, 19LL * 1024 * 1024, {}, nullptr, dir.isEmpty() ? m_draftDir : dir);
    }
    QScopedPointer<QTemporaryDir> m_tmp;
    QString m_draftDir, m_imgDir;
};

QTEST_GUILESS_MAIN(TestEmailDraft)
#include "tst_email_draft.moc"
