#include "WinRecursiveWatcher.h"

#ifdef Q_OS_WIN

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <QDir>
#include <QMetaObject>
#include <QSet>
#include <algorithm>
#include <atomic>
#include <thread>
#include <vector>

struct WinRecursiveWatcher::RootWatch {
    QString cleanRoot;
    HANDLE stopEvent = nullptr;
    std::atomic<bool> stopRequested{false};
    std::thread worker;

    ~RootWatch() {
        stop();
    }

    void stop() {
        stopRequested.store(true, std::memory_order_release);
        if (stopEvent != nullptr) {
            SetEvent(stopEvent);
        }
        if (worker.joinable()) {
            worker.join();
        }
        if (stopEvent != nullptr) {
            CloseHandle(stopEvent);
            stopEvent = nullptr;
        }
    }
};

namespace {

bool isPathSameOrUnder(const QString& candidateClean, const QString& baseClean) {
    if (candidateClean.compare(baseClean, Qt::CaseInsensitive) == 0) {
        return true;
    }
    const QString prefix = baseClean.endsWith(QLatin1Char('/'))
        ? baseClean
        : (baseClean + QLatin1Char('/'));
    return candidateClean.startsWith(prefix, Qt::CaseInsensitive);
}

QStringList pruneNestedRoots(const QStringList& rawRoots) {
    QStringList cleaned;
    cleaned.reserve(rawRoots.size());
    for (const QString& r : rawRoots) {
        const QString c = QDir::cleanPath(r);
        if (!c.isEmpty() && QDir(c).exists()) {
            cleaned.push_back(c);
        }
    }
    // Sort shortest paths first so parent roots always precede nested child roots.
    std::sort(cleaned.begin(), cleaned.end(), [](const QString& a, const QString& b) {
        if (a.size() != b.size()) return a.size() < b.size();
        return a.compare(b, Qt::CaseInsensitive) < 0;
    });

    QStringList minimal;
    minimal.reserve(cleaned.size());
    for (const QString& candidate : cleaned) {
        bool covered = false;
        for (const QString& existing : minimal) {
            if (isPathSameOrUnder(candidate, existing)) {
                covered = true;
                break;
            }
        }
        if (!covered) {
            minimal.push_back(candidate);
        }
    }
    return minimal;
}

} // namespace

WinRecursiveWatcher::WinRecursiveWatcher(QObject* parent)
    : QObject(parent) {}

WinRecursiveWatcher::~WinRecursiveWatcher() {
    stopAll();
}

void WinRecursiveWatcher::setWatchedRoots(const QStringList& roots) {
    const QStringList desiredList = pruneNestedRoots(roots);

    QHash<QString, QString> desiredByKey;
    desiredByKey.reserve(desiredList.size());
    for (const QString& r : desiredList) {
        desiredByKey.insert(r.toLower(), r);
    }

    // Stop watchers for roots that are no longer desired.
    QStringList keysToRemove;
    for (auto it = m_watches.constBegin(); it != m_watches.constEnd(); ++it) {
        if (!desiredByKey.contains(it.key())) {
            keysToRemove.push_back(it.key());
        }
    }
    for (const QString& key : keysToRemove) {
        stopRootWatch(key);
    }

    // Start watchers for newly added roots.
    for (auto it = desiredByKey.constBegin(); it != desiredByKey.constEnd(); ++it) {
        if (!m_watches.contains(it.key())) {
            startRootWatch(it.value());
        }
    }
}

void WinRecursiveWatcher::unwatchTree(const QString& rootPath) {
    const QString clean = QDir::cleanPath(rootPath);
    if (clean.isEmpty()) return;

    // On Windows, an open handle to a parent directory does not lock subdirectories
    // from being renamed or deleted, but an open handle to the directory itself (or
    // a descendant watched root) does. Close any watched root equal to or under `clean`.
    QStringList keysToRemove;
    for (auto it = m_watches.constBegin(); it != m_watches.constEnd(); ++it) {
        if (isPathSameOrUnder(it.value()->cleanRoot, clean)) {
            keysToRemove.push_back(it.key());
        }
    }
    for (const QString& key : keysToRemove) {
        stopRootWatch(key);
    }
}

void WinRecursiveWatcher::stopAll() {
    for (auto it = m_watches.begin(); it != m_watches.end(); ++it) {
        if (it.value()) {
            it.value()->stop();
        }
    }
    m_watches.clear();
}

void WinRecursiveWatcher::stopRootWatch(const QString& key) {
    auto it = m_watches.find(key);
    if (it == m_watches.end()) return;
    std::unique_ptr<RootWatch> watch = std::move(it.value());
    m_watches.erase(it);
    if (watch) {
        watch->stop();
    }
}

void WinRecursiveWatcher::startRootWatch(const QString& cleanRoot) {
    auto watch = std::make_unique<RootWatch>();
    watch->cleanRoot = cleanRoot;
    watch->stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (watch->stopEvent == nullptr) {
        return;
    }

    RootWatch* watchPtr = watch.get();
    watch->worker = std::thread([this, watchPtr]() {
        const std::wstring nativePath = QDir::toNativeSeparators(watchPtr->cleanRoot).toStdWString();
        HANDLE dirHandle = CreateFileW(
            nativePath.c_str(),
            FILE_LIST_DIRECTORY,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED,
            nullptr);

        if (dirHandle == INVALID_HANDLE_VALUE) {
            return;
        }

        HANDLE ioEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (ioEvent == nullptr) {
            CloseHandle(dirHandle);
            return;
        }

        // 64 KB DWORD-aligned buffer (safe for local volumes and SMB/UNC shares).
        std::vector<DWORD> buffer(16384);
        constexpr DWORD kNotifyFilter =
            FILE_NOTIFY_CHANGE_FILE_NAME |
            FILE_NOTIFY_CHANGE_DIR_NAME |
            FILE_NOTIFY_CHANGE_SIZE |
            FILE_NOTIFY_CHANGE_LAST_WRITE |
            FILE_NOTIFY_CHANGE_CREATION;

        HANDLE waitHandles[2] = { watchPtr->stopEvent, ioEvent };

        while (!watchPtr->stopRequested.load(std::memory_order_acquire)) {
            ResetEvent(ioEvent);
            OVERLAPPED ov{};
            ov.hEvent = ioEvent;

            const BOOL issued = ReadDirectoryChangesW(
                dirHandle,
                buffer.data(),
                static_cast<DWORD>(buffer.size() * sizeof(DWORD)),
                TRUE, // bWatchSubtree: 1 handle covers the entire subtree
                kNotifyFilter,
                nullptr,
                &ov,
                nullptr);

            if (!issued && GetLastError() != ERROR_IO_PENDING) {
                break;
            }

            const DWORD waitResult = WaitForMultipleObjects(2, waitHandles, FALSE, INFINITE);
            if (waitResult == WAIT_OBJECT_0) {
                // Stop requested: cancel pending I/O and wait for completion before freeing buffer/ov.
                CancelIoEx(dirHandle, &ov);
                DWORD dummyBytes = 0;
                GetOverlappedResult(dirHandle, &ov, &dummyBytes, TRUE);
                break;
            }
            if (waitResult != WAIT_OBJECT_0 + 1) {
                CancelIoEx(dirHandle, &ov);
                DWORD dummyBytes = 0;
                GetOverlappedResult(dirHandle, &ov, &dummyBytes, TRUE);
                break;
            }

            DWORD bytesReturned = 0;
            if (!GetOverlappedResult(dirHandle, &ov, &bytesReturned, FALSE)) {
                const DWORD err = GetLastError();
                if (err == ERROR_NOTIFY_ENUM_DIR) {
                    // Kernel notification buffer overflowed: rescan the entire root.
                    const QString rootCopy = watchPtr->cleanRoot;
                    QMetaObject::invokeMethod(this, [this, rootCopy]() {
                        emit directoryChanged(rootCopy);
                    }, Qt::QueuedConnection);
                    continue;
                }
                break;
            }

            if (watchPtr->stopRequested.load(std::memory_order_acquire)) {
                break;
            }

            QSet<QString> changedDirs;
            if (bytesReturned == 0) {
                // Buffer overflow: rescan the root.
                changedDirs.insert(watchPtr->cleanRoot);
            } else {
                const auto* basePtr = reinterpret_cast<const BYTE*>(buffer.data());
                DWORD offset = 0;
                while (offset + sizeof(FILE_NOTIFY_INFORMATION) <= bytesReturned) {
                    const auto* fni = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(basePtr + offset);
                    const int charCount = static_cast<int>(fni->FileNameLength / sizeof(WCHAR));
                    QString relPath = QString::fromWCharArray(fni->FileName, charCount);
                    relPath.replace(QLatin1Char('\\'), QLatin1Char('/'));

                    const int lastSlash = relPath.lastIndexOf(QLatin1Char('/'));
                    const QString changedDir = (lastSlash > 0)
                        ? QDir::cleanPath(watchPtr->cleanRoot + QLatin1Char('/') + relPath.left(lastSlash))
                        : watchPtr->cleanRoot;
                    changedDirs.insert(changedDir);

                    if (fni->NextEntryOffset == 0) {
                        break;
                    }
                    offset += fni->NextEntryOffset;
                }
            }

            for (const QString& dir : changedDirs) {
                QMetaObject::invokeMethod(this, [this, dir]() {
                    emit directoryChanged(dir);
                }, Qt::QueuedConnection);
            }
        }

        CloseHandle(ioEvent);
        CloseHandle(dirHandle);
    });

    m_watches.insert(cleanRoot.toLower(), std::move(watch));
}

#endif // Q_OS_WIN
