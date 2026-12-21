#include <QtTest>
#include <QSqlDatabase>
#include <QTemporaryDir>

#include <memory>

#include "db/DatabaseManager.h"

class TstLikeEscape : public QObject {
    Q_OBJECT

private:
    struct Tree {
        QString path;
        QVector<qint64> colIds;
        QVector<qint64> mediaIds;
    };

    static QStringList levelDirs(const QString& path) {
        return {path, path + "/sub", path + "/sub/deep"};
    }

    static QString editStackFor(const QString& dir) {
        return QStringLiteral("{\"crop\":\"%1\"}").arg(QString::number(qHash(dir)));
    }

    Tree addTree(const QString& path) {
        Tree t;
        t.path = path;
        for (const QString& dir : levelDirs(path)) {
            const qint64 colId = m_db->upsertFolderCollection(dir, QDir(dir).dirName(), 1000);
            t.colIds.push_back(colId);

            MediaRecord rec;
            rec.folderCollectionId = colId;
            rec.filename = QStringLiteral("img.jpg");
            rec.fullPath = dir + "/img.jpg";
            rec.fileSize = 1234;
            rec.fileMtime = 1000;
            rec.dateTaken = 1000;
            const qint64 mediaId = m_db->upsertMediaItem(rec);
            t.mediaIds.push_back(mediaId);
            m_db->setMediaStarred(mediaId, true);
            m_db->setMediaRotation(mediaId, 90);
            m_db->setMediaEditStack(mediaId, editStackFor(dir));
        }
        return t;
    }

    QStringList snapshot(const Tree& t) {
        QStringList out;
        const QVector<CollectionRecord> cols = m_db->getCollections(true);
        for (qint64 colId : t.colIds) {
            QString line = QStringLiteral("collection %1: GONE").arg(colId);
            for (const CollectionRecord& c : cols) {
                if (c.id == colId) {
                    line = QStringLiteral("collection %1: type=%2 name=%3 path=%4 activeItems=%5")
                               .arg(colId).arg(c.type, c.name, c.sourcePath).arg(c.itemCount);
                    break;
                }
            }
            out << line;
        }
        for (qint64 mediaId : t.mediaIds) {
            const MediaRecord m = m_db->getMediaById(mediaId);
            if (m.id <= 0) {
                out << QStringLiteral("media %1: GONE").arg(mediaId);
                continue;
            }
            out << QStringLiteral("media %1: path=%2 folder=%3 starred=%4 rotation=%5 edits=%6")
                       .arg(mediaId).arg(m.fullPath).arg(m.folderCollectionId)
                       .arg(m.isStarred).arg(m.rotation).arg(m.editStackJson);
        }
        return out;
    }

    QStringList movedSnapshot(const Tree& t, const QString& newPath, const QString& newRootName) {
        QStringList out;
        const QStringList oldDirs = levelDirs(t.path);
        const QStringList newDirs = levelDirs(newPath);
        for (int i = 0; i < newDirs.size(); ++i) {
            out << QStringLiteral("collection %1: type=folder name=%2 path=%3 activeItems=1")
                       .arg(t.colIds[i])
                       .arg(i == 0 ? newRootName : QDir(newDirs[i]).dirName(), newDirs[i]);
        }
        for (int i = 0; i < newDirs.size(); ++i) {
            out << QStringLiteral("media %1: path=%2 folder=%3 starred=%4 rotation=%5 edits=%6")
                       .arg(t.mediaIds[i]).arg(newDirs[i] + "/img.jpg").arg(t.colIds[i])
                       .arg(true).arg(90).arg(editStackFor(oldDirs[i]));
        }
        return out;
    }

    QStringList watchedPaths() {
        QStringList out;
        for (const WatchedFolderRecord& w : m_db->getWatchedFolders()) out << w.path;
        out.sort();
        return out;
    }

    void buildLibrary(const QString& targetName) {
        QStringList names = {
            "2019_05",
            "2019-05",
            "2019X05",
            "2019%05",
            "2019 summer 05",
            "2019_052",
            "2019%05b",
        };
#ifndef Q_OS_WIN
        names << "Trip" << "trip" << "TRIP";
        names << "back\\slash_1" << "back\\slash-1";
#endif
        QVERIFY(names.contains(targetName));
        m_siblings.clear();
        for (const QString& name : names) {
            const Tree t = addTree(m_root + "/" + name);
            QVERIFY(m_db->upsertWatchedFolder(t.path, 1) > 0);
            if (name == targetName) {
                m_target = t;
            } else {
                m_siblings.push_back(t);
            }
        }
        m_siblingsBefore.clear();
        for (const Tree& t : m_siblings) m_siblingsBefore.push_back(snapshot(t));
    }

    void verifySiblingsUntouched() {
        for (int i = 0; i < m_siblings.size(); ++i) {
            const QStringList now = snapshot(m_siblings[i]);
            if (now != m_siblingsBefore[i]) {
                QFAIL(qPrintable(QStringLiteral("sibling folder \"%1\" was modified:\n  before: %2\n  after:  %3")
                                     .arg(m_siblings[i].path, m_siblingsBefore[i].join("\n          "),
                                          now.join("\n          "))));
            }
        }
    }

    static void addTargetRows() {
        QTest::addColumn<QString>("targetName");
        QTest::newRow("underscore") << "2019_05";
        QTest::newRow("percent") << "2019%05";
#ifndef Q_OS_WIN
        QTest::newRow("case") << "Trip";
        QTest::newRow("backslash") << "back\\slash_1";
#endif
    }

    std::unique_ptr<QTemporaryDir> m_tmp;
    std::unique_ptr<DatabaseManager> m_db;
    QString m_root;
    Tree m_target;
    QVector<Tree> m_siblings;
    QVector<QStringList> m_siblingsBefore;

private slots:
    void init() {
        m_tmp = std::make_unique<QTemporaryDir>();
        QVERIFY(m_tmp->isValid());
        m_root = QDir::cleanPath(m_tmp->path()) + "/pics";
        m_db = std::make_unique<DatabaseManager>();
        QVERIFY(m_db->initialize(m_tmp->path() + "/library.sqlite"));
    }

    void cleanup() {
        m_db.reset();
        const QStringList names = QSqlDatabase::connectionNames();
        for (const QString& name : names) QSqlDatabase::removeDatabase(name);
        m_tmp.reset();
    }

    void relocate_data() { addTargetRows(); }
    void relocate() {
        QFETCH(QString, targetName);
        buildLibrary(targetName);
        if (QTest::currentTestFailed()) return;

        QStringList expectedWatched = watchedPaths();
        const QString newPath = m_root + "/moved here";
        expectedWatched.replace(expectedWatched.indexOf(m_target.path), newPath);
        expectedWatched.sort();

        QCOMPARE(m_db->relocateWatchedFolder(m_target.path, newPath), 3);

        QCOMPARE(snapshot(m_target), movedSnapshot(m_target, newPath, "moved here"));
        QCOMPARE(watchedPaths(), expectedWatched);
        verifySiblingsUntouched();
    }

    void rename_data() { addTargetRows(); }
    void rename() {
        QFETCH(QString, targetName);
        buildLibrary(targetName);
        if (QTest::currentTestFailed()) return;

        QStringList expectedWatched = watchedPaths();
        const QString newPath = m_root + "/renamed";
        expectedWatched.replace(expectedWatched.indexOf(m_target.path), newPath);
        expectedWatched.sort();

        QVERIFY(m_db->renameCollection(m_target.colIds[0], "renamed", newPath));

        QCOMPARE(snapshot(m_target), movedSnapshot(m_target, newPath, "renamed"));
        QCOMPARE(watchedPaths(), expectedWatched);
        verifySiblingsUntouched();
    }

    void deleteFolder_data() { addTargetRows(); }
    void deleteFolder() {
        QFETCH(QString, targetName);
        buildLibrary(targetName);
        if (QTest::currentTestFailed()) return;

        QVERIFY(m_db->deleteFolderCollection(m_target.colIds[0]));

        for (const QString& line : snapshot(m_target)) {
            QVERIFY2(line.endsWith(": GONE"), qPrintable(line));
        }
        verifySiblingsUntouched();
    }

    void markMissingUnderRoot_data() { addTargetRows(); }
    void markMissingUnderRoot() {
        QFETCH(QString, targetName);
        buildLibrary(targetName);
        if (QTest::currentTestFailed()) return;

        QCOMPARE(m_db->markMissingFoldersUnderRoot(m_target.path, {}), 3);

        for (qint64 colId : m_target.colIds) {
            QVERIFY(m_db->getMediaForCollection(colId, "folder").isEmpty());
        }
        verifySiblingsUntouched();
    }

    void nonBmpCharacterInPrefix_data() {
        QTest::addColumn<bool>("viaRelocate");
        QTest::newRow("relocate") << true;
        QTest::newRow("rename") << false;
    }
    void nonBmpCharacterInPrefix() {
        QFETCH(bool, viaRelocate);
        const QString camera = QString::fromUtf8("\xF0\x9F\x93\xB7"); // U+1F4F7
        const Tree tree = addTree(m_root + "/" + camera + " holiday");
        const Tree sibling = addTree(m_root + "/" + camera + " holidaY2");
        const QStringList siblingBefore = snapshot(sibling);
        const QString newPath = m_root + "/plain";

        if (viaRelocate) {
            QVERIFY(m_db->upsertWatchedFolder(tree.path, 1) > 0);
            QCOMPARE(m_db->relocateWatchedFolder(tree.path, newPath), 3);
        } else {
            QVERIFY(m_db->renameCollection(tree.colIds[0], "plain", newPath));
        }

        QCOMPARE(snapshot(tree), movedSnapshot(tree, newPath, "plain"));
        QCOMPARE(snapshot(sibling), siblingBefore);
    }
};

QTEST_GUILESS_MAIN(TstLikeEscape)
#include "tst_like_escape.moc"
