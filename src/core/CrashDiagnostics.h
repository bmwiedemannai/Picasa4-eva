#pragma once

#include <QString>

namespace CrashDiagnostics {

// Installs crash dump / backtrace handling and rotating file logging under `dataDir`.
// Compiled and enabled only when CMake option ENABLE_CRASH_DIAGNOSTICS is ON.
void install(const QString& dataDir);

} // namespace CrashDiagnostics
