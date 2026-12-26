#include "system/CrashReport.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#ifdef Q_OS_WIN
// windows.h first: dbghelp.h needs its types.
#include <windows.h>

#include <dbghelp.h>

#include <cwchar>
#endif

namespace aquatrack::system {
namespace {

constexpr int kReportsKept = 10;

#ifdef Q_OS_WIN
// Made ready beforehand: a crashing program cannot be trusted to allocate.
wchar_t g_folder[MAX_PATH] = L"";
wchar_t g_version[64] = L"";

LONG WINAPI writeReport(EXCEPTION_POINTERS* exception)
{
    static LONG writing = 0;
    if (InterlockedExchange(&writing, 1) != 0)
        return EXCEPTION_CONTINUE_SEARCH;  // crashed again while reporting
    SYSTEMTIME now;
    GetLocalTime(&now);
    wchar_t base[MAX_PATH + 64];
    swprintf_s(base, L"%ls\\crash-%04u%02u%02u-%02u%02u%02u", g_folder, now.wYear, now.wMonth, now.wDay,
               now.wHour, now.wMinute, now.wSecond);
    wchar_t path[MAX_PATH + 80];
    swprintf_s(path, L"%ls.dmp", base);
    const HANDLE dump = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (dump != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION info{GetCurrentThreadId(), exception, FALSE};
        // Stacks and module names only: no project data or pictures.
        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), dump, MiniDumpNormal, &info, nullptr, nullptr);
        CloseHandle(dump);
    }
    swprintf_s(path, L"%ls.txt", base);
    const HANDLE text = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (text != INVALID_HANDLE_VALUE) {
        char line[256];
        const int length = sprintf_s(line, "AquaTrack %ls stopped: exception 0x%08lX at %p\r\n", g_version,
                                     exception->ExceptionRecord->ExceptionCode,
                                     exception->ExceptionRecord->ExceptionAddress);
        DWORD written = 0;
        if (length > 0)
            WriteFile(text, line, DWORD(length), &written, nullptr);
        CloseHandle(text);
    }
    return EXCEPTION_CONTINUE_SEARCH;  // Windows closes the program as usual
}
#endif

QFileInfoList reports(const QDir& folder)
{
    // Newest first: the names hold the time.
    return folder.entryInfoList({QStringLiteral("crash-*.txt")}, QDir::Files, QDir::Name | QDir::Reversed);
}

}  // namespace

void installCrashReports(const QString& folder)
{
    if (!QDir().mkpath(folder))
        return;
    const QDir where(folder);
    const auto old = reports(where);
    for (qsizetype index = kReportsKept; index < old.size(); ++index) {
        QFile::remove(old[index].absoluteFilePath());
        QFile::remove(where.filePath(old[index].completeBaseName() + QStringLiteral(".dmp")));
    }
#ifdef Q_OS_WIN
    const QString native = QDir::toNativeSeparators(where.absolutePath());
    if (native.size() >= MAX_PATH)
        return;
    wcscpy_s(g_folder, reinterpret_cast<const wchar_t*>(native.utf16()));
    wcsncpy_s(g_version, reinterpret_cast<const wchar_t*>(QCoreApplication::applicationVersion().utf16()), _TRUNCATE);
    SetUnhandledExceptionFilter(writeReport);
#endif
}

QString takeNewCrashReport(const QString& folder)
{
    const QDir where(folder);
    const auto found = reports(where);
    if (found.isEmpty())
        return {};
    const QString newest = found.first().fileName();
    QFile seen(where.filePath(QStringLiteral("seen.txt")));
    if (seen.open(QIODevice::ReadOnly) && QString::fromUtf8(seen.readAll()).trimmed() >= newest)
        return {};
    seen.close();
    if (seen.open(QIODevice::WriteOnly | QIODevice::Truncate))
        seen.write(newest.toUtf8());
    return found.first().absoluteFilePath();
}

}  // namespace aquatrack::system
