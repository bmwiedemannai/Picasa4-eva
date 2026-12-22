#pragma once

#include <QObject>
#include <QString>
#include <QThreadPool>
#include <QVariantList>
#include <atomic>
#include <functional>

class DatabaseManager;

class AndroidMtpImporter : public QObject {
    Q_OBJECT
public:
    explicit AndroidMtpImporter(QObject* parent = nullptr);
    ~AndroidMtpImporter() override;

    static QVariantList detectDevices();
    static bool isDirectoryWritable(const QString& dirPath);

    // Returns the number of bytes read into data, 0 at end of stream, < 0 on error.
    using ReadChunkFn = std::function<qint64(char* data, qint64 maxLen)>;
    // expectedSize <= 0 means unknown (not verified). On failure nothing is left at destPath.
    static bool copyStreamToFile(const ReadChunkFn& readChunk, const QString& destPath,
                                 qint64 expectedSize, qint64 bufferSize = 65536);
    static bool isCompleteCopy(qint64 deviceSize, qint64 localSize);

    void startImportAsync(const QString& deviceId,
                          const QString& targetRootDir,
                          const QString& albumFolderName,
                          bool excludeDuplicates,
                          bool deleteAfterImport,
                          DatabaseManager* db);
    void cancelImport();
    void waitForFinished();

    static QString sanitizeDeviceFileName(const QString& deviceFileName);
    static bool isDirectChildPath(const QString& dirPath, const QString& filePath);
    static QString safeDestinationPath(const QString& destDirPath, const QString& deviceFileName);

signals:
    void importProgress(int current, int total, int imported, int skipped, const QString& currentFile);
    void importFinished(int imported, int skipped, const QString& destFolder, const QString& errorMessage,
                        int failed = 0);

private:
    std::atomic<bool> m_cancel{false};
    // Not the global pool, so that the destructor can join the worker.
    QThreadPool m_pool;
};
