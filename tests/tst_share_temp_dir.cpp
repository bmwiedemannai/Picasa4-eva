#include <QtTest>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <chrono>
#include <filesystem>
#include <system_error>

#include "core/AppController.h"

#ifdef Q_OS_UNIX
#include <sys/stat.h>
#endif

namespace {

const QFileDevice::Permissions kOwnerOnly =
    QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner;
const QFileDevice::Permissions kGroupOtherMask =
    QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ExeGroup
    | QFileDevice::ReadOther | QFileDevice::WriteOther | QFileDevice::ExeOther;

std::filesystem::path fsPath(const QString& path) {
    return std::filesystem::path(path.toStdU16String());
}

bool writeFile(const QString& path, const QByteArray& content = "data") {
    QFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(content) == content.size();
}

bool makeOld(const QString& path, int hours = 48) {
    std::error_code ec;
    std::filesystem::last_write_time(
        fsPath(path), std::filesystem::file_time_type::clock::now() - std::chrono::hours(hours), ec);
    return !ec;
}

bool makeDirSymlink(const QString& target, const QString& linkPath) {
    std::error_code ec;
    std::filesystem::create_directory_symlink(fsPath(target), fsPath(linkPath), ec);
    return !ec && QFileInfo(linkPath).isSymLink();
}

} // namespace

class TestShareTempDir : public QObject {
    Q_OBJECT

private slots:
    void init() {
        m_sandbox.reset(new QTemporaryDir);
        QVERIFY(m_sandbox->isValid());
        m_root = m_sandbox->filePath(QStringLiteral("cache/Share"));
        m_outside = m_sandbox->filePath(QStringLiteral("victim_Documents"));
        QVERIFY(QDir().mkpath(m_outside + QStringLiteral("/sub")));
        QVERIFY(writeFile(m_outside + QStringLiteral("/keep.txt")));
        QVERIFY(writeFile(m_outside + QStringLiteral("/sub/keep2.txt")));
    }

    void cleanup() {
        m_sandbox.reset();
    }

    void ensurePrivateDirCreatesOwnerOnlyDirectory() {
        QVERIFY(!QFileInfo::exists(m_root));
        QVERIFY(AppController::ensurePrivateDir(m_root));
        QVERIFY(QFileInfo(m_root).isDir());
#ifdef Q_OS_UNIX
        QCOMPARE(QFileInfo(m_root).permissions() & (kOwnerOnly | kGroupOtherMask), kOwnerOnly);
        const QString open = m_sandbox->filePath(QStringLiteral("open"));
        QVERIFY(QDir().mkpath(open));
        QVERIFY(QFile::setPermissions(open, kOwnerOnly | kGroupOtherMask));
        QVERIFY(AppController::ensurePrivateDir(open));
        QCOMPARE(QFileInfo(open).permissions() & (kOwnerOnly | kGroupOtherMask), kOwnerOnly);
#endif
        QVERIFY(!AppController::ensurePrivateDir(QString()));
    }

    void ensurePrivateDirRejectsSymlinkAndLeavesTargetAlone() {
        QVERIFY(QDir().mkpath(QFileInfo(m_root).absolutePath()));
        const QFileDevice::Permissions before = QFileInfo(m_outside).permissions();
        if (!makeDirSymlink(m_outside, m_root)) QSKIP("cannot create directory symlinks here");
        QVERIFY(!AppController::ensurePrivateDir(m_root));
        QCOMPARE(QFileInfo(m_outside).permissions(), before);
        assertOutsideIntact();

        const QString file = m_sandbox->filePath(QStringLiteral("file"));
        QVERIFY(writeFile(file));
        QVERIFY(!AppController::ensurePrivateDir(file));
    }

    void cleanupRemovesOldSessionAndKeepsFreshOne() {
        QVERIFY(AppController::ensurePrivateDir(m_root));
        const QString oldDir = m_root + QStringLiteral("/0123456789ab");
        const QString freshDir = m_root + QStringLiteral("/ba9876543210");
        QVERIFY(AppController::ensurePrivateDir(oldDir));
        QVERIFY(AppController::ensurePrivateDir(freshDir));
        QVERIFY(writeFile(oldDir + QStringLiteral("/photo.jpg")));
        QVERIFY(writeFile(oldDir + QStringLiteral("/.hidden.jpg")));
        QVERIFY(QDir().mkpath(oldDir + QStringLiteral("/nested/deeper")));
        QVERIFY(writeFile(oldDir + QStringLiteral("/nested/deeper/photo.jpg")));
        QVERIFY(writeFile(freshDir + QStringLiteral("/photo.jpg")));
        QVERIFY(makeOld(oldDir));
        QVERIFY(makeOld(freshDir, 23)); // just inside the 24 h retention

        AppController::cleanupOldShareTempDirs(m_root);

        QVERIFY(!QFileInfo::exists(oldDir));
        QVERIFY(QFileInfo::exists(freshDir + QStringLiteral("/photo.jpg")));
        QVERIFY(QFileInfo(m_root).isDir());

        AppController::cleanupOldShareTempDirs(m_root, 3600);
        QVERIFY(!QFileInfo::exists(freshDir));
    }

    void cleanupDoesNotFollowSymlinkInRoot() {
        QVERIFY(AppController::ensurePrivateDir(m_root));
        const QString link = m_root + QStringLiteral("/0123456789ab");
        if (!makeDirSymlink(m_outside, link)) QSKIP("cannot create directory symlinks here");
        QVERIFY(makeOld(m_outside));
        QVERIFY(QFileInfo(link).isDir());
        QVERIFY(QFileInfo(link).lastModified() < QDateTime::currentDateTime().addDays(-1));

        AppController::cleanupOldShareTempDirs(m_root);

        assertOutsideIntact();
        QVERIFY(QFileInfo(link).isSymLink());
    }

    void cleanupDoesNotFollowSymlinkInsideOldSession() {
        QVERIFY(AppController::ensurePrivateDir(m_root));
        const QString oldDir = m_root + QStringLiteral("/0123456789ab");
        QVERIFY(AppController::ensurePrivateDir(oldDir));
        QVERIFY(writeFile(oldDir + QStringLiteral("/photo.jpg")));
        if (!makeDirSymlink(m_outside, oldDir + QStringLiteral("/link"))) {
            QSKIP("cannot create directory symlinks here");
        }
        QVERIFY(QFile::link(m_outside + QStringLiteral("/keep.txt"), oldDir + QStringLiteral("/filelink.lnk")));
        QVERIFY(QFile::link(m_sandbox->filePath(QStringLiteral("missing")), oldDir + QStringLiteral("/dangling.lnk")));
        QVERIFY(makeOld(m_outside));
        QVERIFY(makeOld(oldDir));

        AppController::cleanupOldShareTempDirs(m_root);

        QVERIFY(!QFileInfo::exists(oldDir));
        QVERIFY(!QFileInfo(oldDir).isSymLink());
        assertOutsideIntact();
    }

    void cleanupLeavesForeignEntriesAlone() {
        QVERIFY(AppController::ensurePrivateDir(m_root));
        const QString strayFile = m_root + QStringLiteral("/0123456789ac");
        const QString strayDir = m_root + QStringLiteral("/not-a-session");
        QVERIFY(writeFile(strayFile));
        QVERIFY(AppController::ensurePrivateDir(strayDir));
        QVERIFY(writeFile(strayDir + QStringLiteral("/photo.jpg")));
        QVERIFY(makeOld(strayFile));
        QVERIFY(makeOld(strayDir));

        AppController::cleanupOldShareTempDirs(m_root);

        QVERIFY(QFileInfo::exists(strayFile));
        QVERIFY(QFileInfo::exists(strayDir + QStringLiteral("/photo.jpg")));
    }

    void cleanupIgnoresRootThatIsNotPrivate() {
        const QString realRoot = m_sandbox->filePath(QStringLiteral("real-root"));
        const QString oldDir = realRoot + QStringLiteral("/0123456789ab");
        QVERIFY(AppController::ensurePrivateDir(realRoot));
        QVERIFY(AppController::ensurePrivateDir(oldDir));
        QVERIFY(writeFile(oldDir + QStringLiteral("/photo.jpg")));
        QVERIFY(makeOld(oldDir));
        const QString linkedRoot = m_sandbox->filePath(QStringLiteral("linked-root"));
        if (makeDirSymlink(realRoot, linkedRoot)) {
            AppController::cleanupOldShareTempDirs(linkedRoot);
            QVERIFY(QFileInfo::exists(oldDir + QStringLiteral("/photo.jpg")));
        }

#ifdef Q_OS_UNIX
        QVERIFY(QFile::setPermissions(realRoot, kOwnerOnly | QFileDevice::WriteGroup | QFileDevice::ReadGroup));
        AppController::cleanupOldShareTempDirs(realRoot);
        QVERIFY(QFileInfo::exists(oldDir + QStringLiteral("/photo.jpg")));
        QVERIFY(QFile::setPermissions(realRoot, kOwnerOnly | QFileDevice::WriteOther | QFileDevice::ExeOther));
        AppController::cleanupOldShareTempDirs(realRoot);
        QVERIFY(QFileInfo::exists(oldDir + QStringLiteral("/photo.jpg")));

        QVERIFY(QFile::setPermissions(realRoot, kOwnerOnly));
        QVERIFY(QFile::setPermissions(oldDir, kOwnerOnly | QFileDevice::WriteOther | QFileDevice::ExeOther));
        QVERIFY(makeOld(oldDir));
        AppController::cleanupOldShareTempDirs(realRoot);
        QVERIFY(QFileInfo::exists(oldDir + QStringLiteral("/photo.jpg")));
#endif

        QVERIFY(QFile::setPermissions(realRoot, kOwnerOnly));
        QVERIFY(QFile::setPermissions(oldDir, kOwnerOnly));
        QVERIFY(makeOld(oldDir));
        AppController::cleanupOldShareTempDirs(realRoot);
        QVERIFY(!QFileInfo::exists(oldDir));

        AppController::cleanupOldShareTempDirs(m_sandbox->filePath(QStringLiteral("does-not-exist")));
    }

    void legacyCleanupRequiresParentSafeFromOtherUsers() {
        const QString tmp = m_sandbox->filePath(QStringLiteral("tmp"));
        const QString legacyRoot = tmp + QStringLiteral("/Picasa4EvaShare");
        const QString oldDir = legacyRoot + QStringLiteral("/0123456789ab");
        QVERIFY(QDir().mkpath(oldDir));
        QVERIFY(QFile::setPermissions(legacyRoot, kOwnerOnly | QFileDevice::ReadGroup | QFileDevice::ExeGroup
                                                      | QFileDevice::ReadOther | QFileDevice::ExeOther));
        QVERIFY(QFile::setPermissions(oldDir, kOwnerOnly));
        QVERIFY(writeFile(oldDir + QStringLiteral("/photo.jpg")));
        QVERIFY(makeOld(oldDir));

#ifdef Q_OS_UNIX
        const QByteArray tmpNative = QFile::encodeName(tmp);
        struct stat st;
        for (const mode_t mode : {mode_t(0777), mode_t(0770)}) {
            QCOMPARE(::chmod(tmpNative.constData(), mode), 0);
            QVERIFY(::stat(tmpNative.constData(), &st) == 0);
            if ((st.st_mode & 07777) != mode) QSKIP("file system does not keep Unix permissions");
            AppController::cleanupLegacyShareTempDir(legacyRoot);
            QVERIFY(QFileInfo::exists(oldDir + QStringLiteral("/photo.jpg")));
        }
        QCOMPARE(::chmod(tmpNative.constData(), mode_t(01777)), 0);
        QVERIFY(::stat(tmpNative.constData(), &st) == 0);
        if (!(st.st_mode & S_ISVTX)) QSKIP("cannot set the sticky bit here");
#endif
        const QString freshDir = legacyRoot + QStringLiteral("/ba9876543210");
        QVERIFY(AppController::ensurePrivateDir(freshDir));
        AppController::cleanupLegacyShareTempDir(legacyRoot);
        QVERIFY(!QFileInfo::exists(oldDir));
        QVERIFY(QFileInfo(freshDir).isDir());

        QVERIFY(QFile::setPermissions(tmp, kOwnerOnly));
        QVERIFY(makeOld(freshDir));
        AppController::cleanupLegacyShareTempDir(legacyRoot);
        QVERIFY(!QFileInfo::exists(legacyRoot));
        QVERIFY(QFileInfo(tmp).isDir());

        AppController::cleanupLegacyShareTempDir(legacyRoot);
        AppController::cleanupLegacyShareTempDir(m_sandbox->filePath(QStringLiteral("missing/Picasa4EvaShare")));
    }

private:
    void assertOutsideIntact() {
        QVERIFY(QFileInfo(m_outside).isDir());
        QVERIFY(QFileInfo::exists(m_outside + QStringLiteral("/keep.txt")));
        QVERIFY(QFileInfo::exists(m_outside + QStringLiteral("/sub/keep2.txt")));
    }

    QScopedPointer<QTemporaryDir> m_sandbox;
    QString m_root;
    QString m_outside;
};

QTEST_GUILESS_MAIN(TestShareTempDir)
#include "tst_share_temp_dir.moc"
