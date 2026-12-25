// Crashes a copy of itself and looks for the report it leaves.
#include "TestSupport.h"

#include "system/CrashReport.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    app.setApplicationVersion(QStringLiteral("9.8.7"));
#ifdef Q_OS_WIN
    if (argc == 3 && QByteArray(argv[1]) == "--crash") {
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);  // no dialog
        aquatrack::system::installCrashReports(QString::fromLocal8Bit(argv[2]));
        RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr);
        return 0;
    }
#endif
    QTemporaryDir temporary;
    const QString folder = QDir(temporary.path()).filePath(QStringLiteral("crashes"));
    for (int day = 10; day < 25; ++day) {  // reports of long ago
        QDir().mkpath(folder);
        for (const char* suffix : {"txt", "dmp"}) {
            QFile old(QStringLiteral("%1/crash-200001%2-000000.%3").arg(folder).arg(day).arg(QLatin1String(suffix)));
            requireTest(old.open(QIODevice::WriteOnly), "old report");
        }
    }
    requireTest(!aquatrack::system::takeNewCrashReport(folder).isEmpty(), "a report is offered");
    requireTest(aquatrack::system::takeNewCrashReport(folder).isEmpty(), "but only once");
    aquatrack::system::installCrashReports(folder);
    requireTest(QDir(folder).entryList({QStringLiteral("crash-*")}).size() == 20, "only the ten newest are kept");
#ifdef Q_OS_WIN
    QProcess crashing;
    crashing.start(app.applicationFilePath(), {QStringLiteral("--crash"), folder});
    requireTest(crashing.waitForFinished(30000) && crashing.exitStatus() == QProcess::CrashExit, "it still crashes");
    const QString report = aquatrack::system::takeNewCrashReport(folder);
    QFile text(report);
    requireTest(!report.isEmpty() && text.open(QIODevice::ReadOnly), "and leaves a new report");
    const QByteArray line = text.readAll();
    requireTest(line.contains("9.8.7") && line.contains("0xC0000005"), "saying which version, and what happened");
    QString dump = report;
    dump.replace(QStringLiteral(".txt"), QStringLiteral(".dmp"));
    requireTest(QFileInfo(dump).size() > 1000, "with a dump");
#endif
    return 0;
}
