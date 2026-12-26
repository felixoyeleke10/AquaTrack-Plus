#pragma once

#include <QString>

namespace aquatrack::system {

// From now on, a crash of this program leaves a report (a Windows minidump
// and a line of text) in `folder`. Reports stay on this computer.
void installCrashReports(const QString& folder);

// The newest report not asked about before, or empty. Asking marks it as
// seen, so it is offered once.
[[nodiscard]] QString takeNewCrashReport(const QString& folder);

}  // namespace aquatrack::system
