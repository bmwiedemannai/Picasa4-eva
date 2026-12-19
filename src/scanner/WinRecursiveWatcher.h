#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <map>
#include <memory>

class WinRecursiveWatcher : public QObject {
    Q_OBJECT
public:
    explicit WinRecursiveWatcher(QObject* parent = nullptr);
    ~WinRecursiveWatcher() override;

    void setWatchedRoots(const QStringList& roots);
    void unwatchTree(const QString& rootPath);
    void stopAll();

signals:
    void directoryChanged(const QString& dirPath);

private:
    struct RootWatch;
    void startRootWatch(const QString& cleanRoot);
    void stopRootWatch(const QString& key);

    // Keyed by lowercased clean path (Windows paths are case-insensitive).
    std::map<QString, std::unique_ptr<RootWatch>> m_watches;
};
