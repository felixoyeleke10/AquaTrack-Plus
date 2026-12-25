// The shared pieces: notices and their Undo, tables, search, the project's
// history, who verified what, and the PDF report.
#include "TestSupport.h"

#include "application/ProjectHistory.h"
#include "application/controllers/AnnotationController.h"
#include "data/observations/JsonObservationRepository.h"
#include "ui/common/CommandPalette.h"
#include "ui/common/Notices.h"
#include "ui/common/TableKit.h"
#include "ui/export/SurveyReport.h"

#include <QApplication>
#include <QFile>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QKeyEvent>

using namespace aquatrack;
using namespace aquatrack::ui;

namespace {

domain::Observation box(int frame, int track, const char* species, bool verified)
{
    domain::Observation value;
    value.id = "dive:" + std::to_string(frame) + ":" + std::to_string(track);
    value.videoId = "dive";
    value.frameIndex = frame;
    value.timestampMs = frame * 100;
    value.localTrackId = track;
    value.box = {10, 10, 40, 30};
    value.className = species;
    value.confidence = 0.5F;
    value.humanVerified = verified;
    return value;
}

void press(QWidget* target, int key)
{
    QKeyEvent down(QEvent::KeyPress, key, Qt::NoModifier);
    QApplication::sendEvent(target, &down);
}

void pump()
{
    for (int i = 0; i < 5; ++i)
        QApplication::processEvents(QEventLoop::AllEvents, 10);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

}  // namespace

int main(int argc, char* argv[])
{
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc, argv);
    QTemporaryDir folder;

    // ---- Notices -----------------------------------------------------------
    {
        QWidget window;
        window.resize(1000, 700);
        ToastHost host(&window, 56);
        window.show();
        int undone = 0;
        QObject owner;
        notify::offer(&owner, NoticeKind::Success, QStringLiteral("Rejected track 4"),
                      QStringLiteral("12 boxes deleted."), QStringLiteral("Undo"), [&] { ++undone; },
                      QStringLiteral("edit"));
        pump();
        auto* undo = host.findChild<QPushButton*>(QStringLiteral("toastAction"));
        requireTest(undo && host.isVisible(), "a notice shows with its Undo");
        requireTest(window.rect().contains(host.geometry()), "the notice is inside the window");
        undo->click();
        pump();
        requireTest(undone == 1, "Undo runs once");
        requireTest(!host.findChild<QFrame*>(QStringLiteral("toast")), "and the notice leaves");

        notify::offer(&owner, NoticeKind::Success, QStringLiteral("Box deleted"), {},
                      QStringLiteral("Undo"), [&] { ++undone; }, QStringLiteral("edit"));
        pump();
        NoticeCenter::instance().retire(QStringLiteral("edit"));
        pump();
        requireTest(!host.findChild<QPushButton*>(QStringLiteral("toastAction")),
                    "a newer edit takes the offer back");

        notify::warning(&owner, QStringLiteral("Could not save project"), QStringLiteral("Access denied"));
        pump();
        const auto& latest = NoticeCenter::instance().notices().first();
        requireTest(latest.kind == NoticeKind::Error, "failures are errors");
        requireTest(!latest.next.isEmpty(), "an error says what to do next");
        for (int i = 0; i < 6; ++i)
            notify::information(&owner, QStringLiteral("Note %1").arg(i), {});
        pump();
        requireTest(host.findChildren<QFrame*>(QStringLiteral("toast")).size() <= 3, "notices do not pile up");
    }
    // ---- Jobs --------------------------------------------------------------
    {
        auto& center = NoticeCenter::instance();
        center.setJob(QStringLiteral("Saving"), -1);
        requireTest(center.jobs().size() == 1 && center.jobs().first().ended.isNull(), "a job is running");
        center.setJob(QString(), -1);
        requireTest(center.jobs().isEmpty(), "a job over in a moment is not kept");
    }
    // ---- Tables ------------------------------------------------------------
    {
        const auto make = [](QTableWidget& table) {
            table.setColumnCount(3);
            table.setHorizontalHeaderLabels({"Name", "Frames", "Size"});
            table.setRowCount(1);
            setUpTable(&table, QStringLiteral("test"), {1, 2});
            requireTest(!table.tabKeyNavigation(), "Tab leaves a table");
        };
        viewPreferences()->clear();
        QTableWidget table;
        make(table);
        requireTest(table.horizontalHeaderItem(1)->textAlignment() & Qt::AlignRight, "number headings align right");
        requireTest(!table.isColumnHidden(2), "every column shows at first");
        viewPreferences()->setValue(QStringLiteral("hidden/test"), QStringList{"Size", "Name"});
        QTableWidget again;
        make(again);
        requireTest(again.isColumnHidden(2), "a hidden column is remembered");
        requireTest(!again.isColumnHidden(0), "the first column cannot be hidden");
        viewPreferences()->clear();
    }
    // ---- Search --------------------------------------------------------------
    {
        QWidget window;
        window.show();
        int ran = -1;
        QVector<CommandPalette::Item> items;
        const char* titles[] = {"Undo", "Export CSV", "Track 12", "Track 1", "Next doubtful track"};
        for (int i = 0; i < 5; ++i)
            items.push_back({QString::fromLatin1(titles[i]), QStringLiteral("Command"), {}, Glyph::Search,
                             [&ran, i] { ran = i; }});
        requireTest(CommandPalette::matches(items, "track 1").first() == 3, "an exact title comes first");
        requireTest(CommandPalette::matches(items, "csv exp") == QVector<int>{1}, "words match in any order");
        requireTest(CommandPalette::matches(items, "zzz").isEmpty(), "nothing matches nonsense");
        auto* palette = new CommandPalette(items, &window);
        palette->show();
        auto* field = palette->findChild<QLineEdit*>(QStringLiteral("paletteField"));
        field->setText(QStringLiteral("track"));
        press(field, Qt::Key_Down);
        press(field, Qt::Key_Return);
        pump();
        requireTest(ran == 3, "Down then Enter runs the second match");
    }
    // ---- History -------------------------------------------------------------
    {
        application::ProjectHistory history;
        requireTest(!history.record("x", {}, {}), "nothing is recorded without a project");
        const QString path = folder.filePath(QStringLiteral("history.jsonl"));
        history.setFile(path);
        history.setReviewer(QStringLiteral("Ana Pérez"));
        requireTest(history.record("Accepted", "dive", "track 1") && history.record("Undo", "dive", {}), "recorded");
        QFile file(path);
        requireTest(file.open(QIODevice::Append) && file.write("{broken\n") > 0, "damage a line");
        file.close();
        requireTest(history.record("Export", {}, "a \"quoted\"\nline"), "recorded after damage");
        const auto entries = history.entries();
        requireTest(entries.size() == 3 && entries.first().action == "Export", "newest first, damage skipped");
        requireTest(entries.first().detail == "a \"quoted\"\nline" && entries.last().who == "Ana Pérez", "text survives");
    }
    // ---- Who verified what ------------------------------------------------------
    {
        const QString path = folder.filePath(QStringLiteral("observations.json"));
        std::string error;
        data::JsonObservationRepository store(path);
        requireTest(store.open(error), "store opens");
        application::AnnotationController controller(store);
        controller.setReviewer("Ana Pérez");
        controller.begin("dive", {box(1, 1, "Fish", false), box(2, 1, "Fish", false), box(1, 2, "Crab", true)});
        requireTest(controller.verifyTrack(1) && controller.save(), "verify and save");
        data::JsonObservationRepository reread(path);
        requireTest(reread.open(error), "store reopens");
        for (const auto& item : reread.observationsForVideo("dive")) {
            const bool mine = item.localTrackId == 1;
            requireTest(item.verifiedBy == (mine ? "Ana Pérez" : ""), "the reviewer's name is kept");
            requireTest((item.verifiedAtMs > 0) == mine, "and when");
        }
        requireTest(controller.undo() && controller.observations().front().verifiedBy.empty(),
                    "undo takes the name off too");
    }
    // ---- Report ------------------------------------------------------------------
    {
        ReportData report;
        report.organisation = QStringLiteral("Bay <Trust>");
        report.preparedBy = QStringLiteral("Ana");
        report.project = QStringLiteral("Palma");
        report.media = QStringLiteral("dive");
        report.frames = 200;
        report.durationMs = 20000;
        report.run.modelName = "Fish model";
        report.run.modelId = "fish-3";
        report.run.tracker = "botsort";
        report.run.confidence = 0.25;
        for (int frame = 1; frame <= 200; ++frame)
            report.observations.push_back(box(frame, 1 + frame / 50, frame % 2 ? "Fish" : "Crab", frame != 7));
        for (int i = 0; i < 40; ++i)
            report.history.push_back({QDateTime::currentDateTime(), "Ana", "Accepted", "dive", "track"});
        const QString html = surveyReportHtml(report);
        requireTest(html.contains("Bay &lt;Trust&gt;") && !html.contains("<Trust>"), "names are escaped");
        requireTest(html.contains("99%") && !html.contains("100%</span>"), "one unchecked box is not 100%");
        requireTest(html.contains("partly unchecked"), "and the report says so");
        requireTest(html.contains("4 of 5"), "a track with two species is counted once");
        requireTest(html.contains("Fish model") && html.contains("fish-3") && html.contains("0.25"), "the method is stated");
        requireTest(methodLine(report.run).contains("BoT-SORT") && methodLine({}).isEmpty(), "method line");
        const QString path = qEnvironmentVariable("AQUATRACK_REPORT_OUT", folder.filePath("report.pdf"));
        QString problem;
        requireTest(writeSurveyReport(path, report, &problem), "report is written");
        QFile file(path);
        requireTest(file.open(QIODevice::ReadOnly) && file.read(5) == "%PDF-" && file.size() > 10000, "it is a PDF");
        requireTest(!writeSurveyReport(folder.filePath("no/such/folder/r.pdf"), report, &problem) && !problem.isEmpty(),
                    "a bad path is reported");
    }
    return 0;
}
