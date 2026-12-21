#include "CrashDiagnostics.h"

#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QThread>
#include <QtGlobal>

#include <cstdio>
#include <cstring>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>
#else
#include <csignal>
#include <execinfo.h>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace {

constexpr qint64 kMaxLogSizeBytes = 5 * 1024 * 1024; // 5 MB

QMutex g_logMutex;
QString g_logFilePath;
QString g_crashDirPath;

#ifdef Q_OS_WIN
wchar_t g_crashDirW[MAX_PATH] = {};
LPTOP_LEVEL_EXCEPTION_FILTER g_prevFilter = nullptr;

LONG WINAPI writeMiniDumpFilter(EXCEPTION_POINTERS* exInfo) {
    SYSTEMTIME st{};
    GetLocalTime(&st);

    wchar_t dumpPath[MAX_PATH] = {};
    wchar_t notePath[MAX_PATH] = {};
    swprintf_s(dumpPath, MAX_PATH, L"%ls\\crash_%04u%02u%02u_%02u%02u%02u.dmp",
               g_crashDirW, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    swprintf_s(notePath, MAX_PATH, L"%ls\\crash_%04u%02u%02u_%02u%02u%02u.txt",
               g_crashDirW, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

    bool dumpOk = false;
    DWORD dumpErr = 0;

    HANDLE hFile = CreateFileW(dumpPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION mei{};
        mei.ThreadId = GetCurrentThreadId();
        mei.ExceptionPointers = exInfo;
        mei.ClientPointers = FALSE;

        const MINIDUMP_TYPE dumpType = static_cast<MINIDUMP_TYPE>(
            MiniDumpWithIndirectlyReferencedMemory |
            MiniDumpScanMemory |
            MiniDumpWithThreadInfo);

        dumpOk = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(),
                                   hFile, dumpType, exInfo ? &mei : nullptr,
                                   nullptr, nullptr) != FALSE;
        if (!dumpOk) {
            dumpErr = GetLastError();
        }
        CloseHandle(hFile);
    } else {
        dumpErr = GetLastError();
    }

    // Write a tiny plain-text companion summary without touching Qt or the heap.
    HANDLE hNote = CreateFileW(notePath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hNote != INVALID_HANDLE_VALUE) {
        char buf[1024] = {};
        DWORD code = 0;
        void* addr = nullptr;
        if (exInfo && exInfo->ExceptionRecord) {
            code = exInfo->ExceptionRecord->ExceptionCode;
            addr = exInfo->ExceptionRecord->ExceptionAddress;
        }
        char modPath[MAX_PATH] = "unknown";
        HMODULE hMod = nullptr;
        if (addr && GetModuleHandleExA(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCSTR>(addr), &hMod) && hMod) {
            GetModuleFileNameA(hMod, modPath, MAX_PATH);
        }
        const int len = std::snprintf(
            buf, sizeof(buf),
            "Timestamp: %04u-%02u-%02u %02u:%02u:%02u\r\n"
            "PID: %lu  TID: %lu\r\n"
            "Exception code: 0x%08lX\r\n"
            "Fault address: %p\r\n"
            "Faulting module: %s (base %p)\r\n"
            "Minidump written: %s (err=%lu)\r\n",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
            static_cast<unsigned long>(GetCurrentProcessId()),
            static_cast<unsigned long>(GetCurrentThreadId()),
            static_cast<unsigned long>(code),
            addr,
            modPath,
            static_cast<void*>(hMod),
            dumpOk ? "yes" : "no",
            static_cast<unsigned long>(dumpErr));
        if (len > 0) {
            DWORD written = 0;
            WriteFile(hNote, buf, static_cast<DWORD>(len), &written, nullptr);
        }
        CloseHandle(hNote);
    }

    if (g_prevFilter) {
        return g_prevFilter(exInfo);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

#else

char g_crashFilePath[1024] = {};

void posixSignalHandler(int sig) {
    const int fd = ::open(g_crashFilePath, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        const char* header = "\n=== Crash signal caught ===\n";
        (void)::write(fd, header, std::strlen(header));
        void* frames[64];
        const int count = ::backtrace(frames, 64);
        ::backtrace_symbols_fd(frames, count, fd);
        ::close(fd);
    }
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}

#endif

const char* msgTypeLabel(QtMsgType type) {
    switch (type) {
    case QtDebugMsg:    return "DEBUG";
    case QtInfoMsg:     return "INFO ";
    case QtWarningMsg:  return "WARN ";
    case QtCriticalMsg: return "CRIT ";
    case QtFatalMsg:    return "FATAL";
    }
    return "LOG  ";
}

void fileMessageHandler(QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
    const QString ts = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
    const quintptr tid = reinterpret_cast<quintptr>(QThread::currentThreadId());

    QString line = QStringLiteral("[%1] [%2] [T:%3] %4")
                       .arg(ts, QLatin1String(msgTypeLabel(type)))
                       .arg(tid, 0, 16)
                       .arg(msg);
    if (ctx.file && ctx.line > 0) {
        line += QStringLiteral(" (%1:%2)").arg(QLatin1String(ctx.file)).arg(ctx.line);
    }
    line += QLatin1Char('\n');

    const QByteArray utf8 = line.toUtf8();

    {
        QMutexLocker lock(&g_logMutex);
        if (!g_logFilePath.isEmpty()) {
            QFileInfo fi(g_logFilePath);
            if (fi.exists() && fi.size() >= kMaxLogSizeBytes) {
                const QString backup = g_logFilePath + QStringLiteral(".prev");
                QFile::remove(backup);
                QFile::rename(g_logFilePath, backup);
            }
            QFile f(g_logFilePath);
            if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
                f.write(utf8);
                f.flush();
            }
        }
    }

    std::fwrite(utf8.constData(), 1, static_cast<size_t>(utf8.size()), stderr);
    std::fflush(stderr);
}

} // namespace

namespace CrashDiagnostics {

void install(const QString& dataDir) {
    const QString logDir = dataDir + QStringLiteral("/logs");
    g_crashDirPath = dataDir + QStringLiteral("/crashes");
    QDir().mkpath(logDir);
    QDir().mkpath(g_crashDirPath);

    g_logFilePath = logDir + QStringLiteral("/picasa4eva.log");
    qInstallMessageHandler(fileMessageHandler);

#ifdef Q_OS_WIN
    const QString nativeCrashDir = QDir::toNativeSeparators(g_crashDirPath);
    const std::wstring wdir = nativeCrashDir.toStdWString();
    wcsncpy_s(g_crashDirW, MAX_PATH, wdir.c_str(), _TRUNCATE);
    g_prevFilter = SetUnhandledExceptionFilter(writeMiniDumpFilter);
#else
    const QByteArray nativeCrashFile =
        QDir::toNativeSeparators(g_crashDirPath + QStringLiteral("/crash_%1.txt").arg(getpid())).toLocal8Bit();
    std::strncpy(g_crashFilePath, nativeCrashFile.constData(), sizeof(g_crashFilePath) - 1);
    std::signal(SIGSEGV, posixSignalHandler);
    std::signal(SIGABRT, posixSignalHandler);
    std::signal(SIGBUS, posixSignalHandler);
    std::signal(SIGFPE, posixSignalHandler);
    std::signal(SIGILL, posixSignalHandler);
#endif

    qInfo() << "CrashDiagnostics enabled. Logs:" << g_logFilePath
            << "Crashes:" << g_crashDirPath;
}

} // namespace CrashDiagnostics
