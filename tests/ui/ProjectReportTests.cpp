// The report: what it says, that Word and PDF files are sound, that tables
// keep what was typed, and the window that makes it.
#include "TestSupport.h"

#include "application/ClipNotes.h"
#include "application/ProjectReport.h"
#include "application/WatchedFrames.h"
#include "data/ProjectFileStore.h"
#include "data/media/MediaTools.h"
#include "data/media/VideoProbe.h"
#include "data/media/VideoSequenceManifest.h"
#include "data/observations/JsonObservationRepository.h"
#include "ui/export/ProjectReportWriter.h"
#include "data/media/MediaSource.h"
#include "ui/AppStyle.h"
#include "ui/AppTheme.h"
#include "ui/export/ReportDialog.h"
#include "ui/export/ReportPages.h"
#include "ui/export/ReportPreview.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QHash>
#include <QDateEdit>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPrinter>
#include <QProcess>
#include <QPushButton>
#include <QStandardPaths>
#include <QStyleFactory>
#include <QScrollBar>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QXmlStreamReader>

#include <functional>
#include <iostream>

using namespace aquatrack;
using application::ReportRequest;

namespace {

bool waitFor(const std::function<bool()>& done)
{
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < 30000)
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    return done();
}

QByteArray read(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// Everything the report says, one block or cell per line.
QString wordsOf(const ui::ReportDocument& document)
{
    QStringList words;
    for (const auto& block : document.blocks) {
        words << block.text;
        for (const auto& [name, value] : block.figures)
            words << name + QStringLiteral(" = ") + value;
        for (const auto& row : block.rows) {
            QStringList cells;
            for (const auto& cell : row)
                cells << cell.text;
            words << cells.join(QStringLiteral(" | "));
        }
    }
    return words.join(QLatin1Char('\n'));
}

// Unpacks a Word document and reads each part of it as XML.
void requireSoundWord(const QString& path, const QString& into)
{
    requireTest(QDir().mkpath(into), "a place to unpack");
    QProcess tar;
    tar.start(QStringLiteral("C:/Windows/System32/tar.exe"), {"-xf", path, "-C", into});
    requireTest(tar.waitForFinished(30000) && tar.exitCode() == 0, "it unpacks, checksums and all");
    for (const char* part : {"[Content_Types].xml", "_rels/.rels", "docProps/core.xml", "word/document.xml",
                             "word/styles.xml", "word/numbering.xml", "word/footer1.xml", "word/_rels/document.xml.rels"}) {
        QXmlStreamReader xml(read(into + QLatin1Char('/') + QLatin1String(part)));
        while (!xml.atEnd())
            xml.readNext();
        if (xml.hasError())
            std::cerr << part << ": " << xml.errorString().toStdString() << '\n';
        requireTest(!xml.hasError(), "every part is well-formed");
    }
}

domain::Observation box(const char* video, int frame, int track, const char* species, bool checked)
{
    domain::Observation value;
    value.videoId = video;
    value.id = value.videoId + ":" + std::to_string(frame) + ":" + std::to_string(track);
    value.frameIndex = frame;
    value.timestampMs = (frame - 1) * 100;
    value.localTrackId = track;
    value.box = {10, 10, 40, 30};
    value.className = species;
    value.confidence = 0.5F;
    value.humanVerified = checked;
    if (checked) {
        value.verifiedBy = "Ana";
        value.verifiedAtMs = 1'700'000'000'000;
    }
    return value;
}

// A copy of a real project, given on the command line of a person's own run:
// writes its report where they can look at it.
int reportOn(const QString& projectFile, const QString& folder)
{
    const QDir root = QFileInfo(projectFile).dir();
    data::ProjectFileStore store;
    domain::ProjectManifest manifest;
    requireTest(store.load(projectFile, manifest), "the project opens");
    ReportRequest request;
    request.project = QString::fromStdString(manifest.name);
    request.preparedBy = QStringLiteral("Test");
    for (const auto& path : manifest.mediaPaths)
        request.media << QString::fromStdString(path);
    request.root = root.path();
    request.store = root.filePath("annotations/observations.json");
    request.history = root.filePath("history.jsonl");
    request.snapshots = root.filePath("snapshots");
    // Pictures of the window, in the theme asked for.
    if (const QString shots = qEnvironmentVariable("AQUATRACK_REPORT_SHOTS"); !shots.isEmpty()) {
        ui::applyTheme(qEnvironmentVariable("AQUATRACK_REPORT_THEME", "dark"));
        QDir().mkpath(shots);
        ui::ReportDialog::Setup setup;
        setup.project = request.project;
        setup.preparedBy = QStringLiteral("Test");
        setup.folder = folder;
        for (const auto& path : request.media)
            setup.media.push_back({media::MediaSource::reviewIdFor(path), path});
        setup.prepare = [&](const QStringList& media) {
            auto asked = request;
            asked.wholeProject = media.isEmpty();
            if (!media.isEmpty())
                asked.media = media;
            return std::optional(asked);
        };
        QApplication::setStyle(new ui::AppStyle(QStyleFactory::create("Fusion")));
        ui::ReportDialog dialog(setup);
        dialog.setStyleSheet(ui::applicationStyleSheet());
        dialog.show();
        auto* preview = dialog.findChild<ui::ReportPreview*>();
        auto* print = dialog.findChild<QPushButton*>("reportPrint");
        QElapsedTimer timer;
        timer.start();
        const auto shot = [&](const char* name) {
            requireTest(waitFor([&] { return print->isEnabled(); }), "a preview");
            QApplication::processEvents();
            std::cout << timer.restart() << " ms  " << name << '\n';
            dialog.grab().save(QDir(shots).filePath(QStringLiteral("%1.png").arg(QLatin1String(name))));
            timer.restart();
        };
        shot("open");
        preview->goToPart(int(ui::ReportPart::Videos));
        shot("videos");
        dialog.findChild<QLineEdit*>("reportTitle")->setText("Spring reef survey");
        dialog.findChild<QPlainTextEdit*>("reportIntroduction")->setPlainText("Filmed at Palma Bay to try the new cameras.");
        dialog.findChild<QComboBox*>("reportOrientation")->setCurrentIndex(1);
        for (auto* bar : dialog.findChildren<QScrollBar*>())
            if (bar->orientation() == Qt::Vertical && !preview->isAncestorOf(bar))
                bar->setValue(bar->maximum());
        shot("words");
        dialog.findChild<QPushButton*>("reportTablesTab")->click();
        shot("tables");
        dialog.findChild<QPushButton*>("reportPagesTab")->click();
        auto* scope = dialog.findChild<QComboBox*>("reportScope");
        scope->setCurrentIndex(scope->count() - 1);
        dialog.findChild<QComboBox*>("reportPeriod")->setCurrentIndex(4);
        for (auto* bar : dialog.findChildren<QScrollBar*>())
            if (bar->orientation() == Qt::Vertical && !preview->isAncestorOf(bar))
                bar->setValue(0);
        auto* several = dialog.findChild<QListWidget*>("reportSeveral");
        several->item(0)->setCheckState(Qt::Checked);
        several->item(1)->setCheckState(Qt::Checked);
        shot("several");
        dialog.resize(900, 560);
        shot("small");
        return 0;
    }
    QElapsedTimer timer;
    timer.start();
    const auto outcome = ui::generateReport(request, {}, {}, folder, QStringLiteral("report"), [&](const QString& step) {
        std::cout << timer.elapsed() << " ms  " << step.toStdString() << '\n';
    });
    std::cout << timer.elapsed() << " ms  done\n";
    // The pages as the window shows them.
    const ui::ReportPages pages(ui::composeReport(application::buildProjectReport(request), {}));
    for (int page = 0; page < std::min(pages.count(), 30); ++page) {
        QImage image((pages.sheet() * 1.5).toSize(), QImage::Format_RGB32);
        image.fill(Qt::white);
        QPainter painter(&image);
        painter.scale(1.5, 1.5);
        pages.paint(painter, page);
        painter.end();
        requireTest(QDir().mkpath(folder + "/pages") &&
                        image.save(folder + QStringLiteral("/pages/p%1.png").arg(page + 1, 2, 10, QLatin1Char('0'))),
                    "a picture of the page");
    }
    for (const auto& line : outcome.written + outcome.errors)
        std::cout << line.toStdString() << '\n';
    return outcome.errors.isEmpty() ? 0 : 1;
}

}  // namespace

int main(int argc, char* argv[])
{
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc, argv);
    if (const QString project = qEnvironmentVariable("AQUATRACK_REPORT_PROJECT"); !project.isEmpty())
        return reportOn(project, qEnvironmentVariable("AQUATRACK_REPORT_OUT"));

    const QString tool = media::ffmpegTool("ffmpeg");
    if (tool.isEmpty()) {
        std::cout << "SKIPPED: ffmpeg not found\n";
        return 0;
    }

    // ---- A project: reef.mp4 and bay.mp4 in a sequence, bay.mp4 also alone --
    QTemporaryDir temporary;
    // The window opens with the choices made last; here, with none.
    QFile::remove(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + "/table-views.ini");
    const QDir root(temporary.filePath("Survey"));
    requireTest(root.mkpath("annotations") && root.mkpath("snapshots") && root.mkpath("media/Transect"), "folders");
    const QStringList clips{root.filePath("media/reef.mp4"), root.filePath("media/bay.mp4")};
    media::VideoSequenceManifest sequence;
    sequence.name = QStringLiteral("Transect");
    for (const auto& clip : clips) {
        QProcess ffmpeg;
        ffmpeg.start(tool, {"-v", "error", "-y", "-f", "lavfi", "-i", "testsrc=size=320x180:rate=10", "-frames:v", "20",
                            "-pix_fmt", "yuv420p", clip});
        requireTest(ffmpeg.waitForFinished(60000) && ffmpeg.exitCode() == 0, "generate a clip");
        media::VideoInfo info;
        info.path = clip;
        sequence.clips.push_back(info);
    }
    const QString transect = root.filePath("media/Transect");
    requireTest(sequence.refresh() && sequence.save(transect), "a sequence");
    ReportRequest request;
    request.project = QStringLiteral("Bay <Survey>");
    request.organisation = QStringLiteral("Trust & Co");
    request.preparedBy = QStringLiteral("Ana");
    request.media = {transect, clips.at(1)};
    request.root = root.path();
    request.store = root.filePath("annotations/observations.json");
    request.history = root.filePath("history.jsonl");
    request.snapshots = root.filePath("snapshots");
    {
        // Track 1 (Fish) in the first clip, checked but for one box; track 2
        // (Crab) in the second, unchecked. The second alone has track 9.
        std::vector<domain::Observation> boxes;
        for (int frame = 1; frame <= 10; ++frame)
            boxes.push_back(box("Transect", frame, 1, "Fish", frame != 7));
        for (int frame = 25; frame <= 30; ++frame)
            boxes.push_back(box("Transect", frame, 2, "Crab", false));
        data::JsonObservationRepository repository(request.store);
        std::string error;
        requireTest(repository.open(error) && repository.replaceObservationsForVideo("Transect", boxes, error), "boxes");
        std::vector<domain::Observation> alone;
        for (int frame = 1; frame <= 8; ++frame)
            alone.push_back(box("bay", frame, 9, "Crab", false));
        requireTest(repository.replaceObservationsForVideo("bay", alone, error) &&
                        repository.setFrameComplete("Transect", 3, true, error) &&
                        repository.setFrameComplete("Transect", 22, true, error) &&
                        repository.setFrameComplete("bay", 2, true, error),
                    "marks: frame 22 of the sequence is frame 2 of bay");
        data::DetectorRun run;
        run.modelName = "Fish model";
        run.modelId = "fish-3";
        run.tracker = "botsort";
        run.confidence = 0.25;
        requireTest(repository.setDetector("Transect", run, error), "a run");
        requireTest(application::methodLine(run).contains("BoT-SORT") && application::methodLine({}).isEmpty(), "in words");

        application::ClipNotes notes;
        requireTest(notes.open(root.filePath("annotations/clip_notes.json"), root.path()) &&
                        notes.set(clips.at(0), {QStringLiteral("=1+1 <b>big</b>\nsecond \"line\" \x01 \U0001F41F"), {"Look again"}}) &&
                        notes.set(clips.at(1), {{}, {"Dark, cold"}}),
                    "notes");
        application::WatchedFrames watched;
        watched.open(root.filePath("annotations/watched.json"));
        for (int frame = 1; frame <= 10; ++frame)
            watched.mark("Transect", frame);
        requireTest(watched.save(), "half of the first clip was watched");
        QImage picture(320, 180, QImage::Format_RGB32);
        picture.fill(Qt::darkCyan);
        requireTest(picture.save(root.filePath("snapshots/reef frame 5.png")), "a snapshot");
        // Two days; the older one is by someone who checked nothing.
        QFile history(request.history);
        requireTest(history.open(QIODevice::WriteOnly), "history");
        const auto line = [&history](const QDateTime& at, const char* who, const char* action, const char* media,
                                     const QString& detail) {
            history.write(QStringLiteral("{\"at\":\"%1\",\"who\":\"%2\",\"action\":\"%3\",\"media\":\"%4\",\"detail\":\"%5\"}\n")
                              .arg(at.toUTC().toString(Qt::ISODateWithMs), QLatin1String(who), QLatin1String(action),
                                   QLatin1String(media), detail)
                              .toUtf8());
        };
        const QDateTime noon(QDate::currentDate(), QTime(12, 0));
        line(noon.addDays(-10), "Ben", "Project created", "", "Bay");
        for (int at = 0; at < 5; ++at)
            line(noon.addSecs(60 * at), "Ana", "Box drawn", "Transect", QStringLiteral("track %1").arg(at));
        line(noon.addSecs(600), "Ana", "Tracks accepted together", "bay", "3 tracks");
    }

    // ---- What it holds ------------------------------------------------------
    const auto report = application::buildProjectReport(request);
    requireTest(report.problems.isEmpty(), "everything could be read");
    requireTest(report.totals.footage == 2 && report.media.size() == 2 && report.media[0].videos.size() == 2, "two videos");
    requireTest(report.complete == 2, "the same frame marked in two places is one frame");
    const auto& reef = report.media[0].videos[0];
    const auto& bay = report.media[0].videos[1];
    requireTest(reef.tracks == 1 && reef.confirmed == 1 && reef.boxes == 10 && reef.checked == 9 && reef.watched == 10 &&
                    reef.complete == 1 && reef.note.tags == QStringList{"Look again"},
                "the first clip");
    requireTest(bay.tracks == 1 && bay.confirmed == 0 && bay.boxes == 6 && bay.watched == 0 && bay.complete == 1, "the second");
    requireTest(report.media[0].peak == 1 && report.media[0].overTime.size() == 60, "over time");
    requireTest(report.fish.size() == 3 && report.fish[1].video == "bay" && report.fish[1].firstFrame == 25 &&
                    report.fish[1].species == "Crab",
                "each track");
    requireTest(report.people.size() == 2 && report.people[0].name == "Ana" && report.people[0].boxes == 9 &&
                    report.people[0].actions == 6 && report.people[1].name == "Ben" && report.people[1].actions == 1,
                "people");
    requireTest(report.history.size() == 7 && report.history.first().who == "Ben" && report.activity.size() == 3 &&
                    report.activity[1].times == 5 && report.activity[1].details.size() == 5,
                "the same action on one day goes together");
    requireTest(report.pictures.size() == 1, "the snapshot");
    {
        auto today = request;
        today.from = QDate::currentDate();
        const auto recent = application::buildProjectReport(today);
        requireTest(recent.history.size() == 6 && recent.totals.observations == report.totals.observations,
                    "a period limits the activity, not the results");
        auto one = request;
        one.media = {clips.at(1)};
        one.wholeProject = false;
        const auto single = application::buildProjectReport(one);
        requireTest(single.history.size() == 1 && single.fish.size() == 1 && single.pictures.isEmpty(), "one video on its own");
        requireTest(wordsOf(ui::composeReport(single, {})).contains("Part of Bay <Survey>"), "says what it is part of");
        // Some items of several, and a last day.
        auto some = request;
        some.wholeProject = false;
        some.itemsInProject = 5;
        auto both = application::buildProjectReport(some);
        requireTest(wordsOf(ui::composeReport(both, {})).contains("2 of the 5 items in Bay <Survey>"), "says how much of it");
        auto old = report;
        application::limitActivity(old, {}, QDate::currentDate().addDays(-1));
        requireTest(old.history.size() == 1 && old.pictures.isEmpty() && old.people.size() == 2 &&
                        wordsOf(ui::composeReport(old, {})).contains("recorded up to "),
                    "up to a day");
        application::limitActivity(old, {}, {});
        requireTest(old.history.size() == 7 && old.pictures.size() == 1, "and all of it again");
    }

    // ---- What it says ---------------------------------------------------------
    const auto document = ui::composeReport(report, {});
    const QString words = wordsOf(document);
    for (const char* said : {"Bay <Survey>", "Trust & Co", "Fish tracks = 2", "Confirmed tracks = 1", "only partly checked",
                             "Look again at reef", "2 of the 20 needed", "Fish model (fish-3)", "BoT-SORT", "Dark, cold",
                             "<b>big</b>", "Box drawn, 5 times", "and 2 more", "accepted many at a time on 1 occasion",
                             "more than once", "7 actions recorded since the project began by 2 people"})
        if (!words.contains(QString::fromUtf8(said))) {
            std::cerr << "missing: " << said << '\n';
            requireTest(false, "the report says it");
        }
    requireTest(!words.contains("100%"), "one box unchecked is not 100%");
    ui::ReportContents few;
    for (const auto part : {ui::ReportPart::Comments, ui::ReportPart::Activity, ui::ReportPart::FullLog, ui::ReportPart::Pictures})
        few.parts.removeAll(part);
    const QString shorter = wordsOf(ui::composeReport(report, few));
    requireTest(!shorter.contains("<b>big</b>") && !shorter.contains("Box drawn") && shorter.contains("Fish model"),
                "parts can be left out");
    {
        ui::ReportContents own;
        own.parts = {ui::ReportPart::Method, ui::ReportPart::Fish};
        own.charts = false;
        own.title = "Spring <2026>";
        own.introduction = "First words.\n\nSecond words.";
        own.landscape = true;
        own.paper = QPageSize::Letter;
        own.logo = QImage(400, 100, QImage::Format_RGB32);
        own.logo.fill(Qt::darkBlue);
        const auto mine = ui::composeReport(report, own);
        const QString says = wordsOf(mine);
        requireTest(says.indexOf("How the fish were counted") < says.indexOf("Fish found") && !says.contains("Still to do") &&
                        says.contains("Spring <2026>\nBay <Survey>  ") && says.contains("First words.\nSecond words."),
                    "in the order asked for, with the reviewer's words");
        requireTest(says.contains("only partly checked"), "a warning cannot be left out");
        requireTest(std::count_if(mine.blocks.cbegin(), mine.blocks.cend(), [](const auto& block) {
                        return block.kind == ui::ReportBlock::Kind::Picture;
                    }) == 1, "no charts, only the logo");
        const ui::ReportPages pages(mine);
        requireTest(pages.sheet().toSize() == QSize(1056, 816) && pages.count() >= 1 && pages.headings().size() == 2 &&
                        pages.headings()[0].part == int(ui::ReportPart::Method) &&
                        (pages.headings()[1].page > pages.headings()[0].page || pages.headings()[1].y > pages.headings()[0].y),
                    "letter paper on its side, and where each part starts");
        requireTest(ui::writeWord(temporary.filePath("mine.docx"), mine), "in Word too");
        requireSoundWord(temporary.filePath("mine.docx"), temporary.filePath("mine"));
        requireTest(QString::fromUtf8(read(temporary.filePath("mine") + "/word/document.xml"))
                        .contains("w:w=\"15840\" w:h=\"12240\" w:orient=\"landscape\""), "the same paper");
        // A printer that writes a file: smaller paper than the pages were made for.
        const ui::ReportPages whole{ui::composeReport(report, {})};
        requireTest(whole.count() > 2, "several pages");
        QPrinter printer;
        printer.setOutputFormat(QPrinter::PdfFormat);
        printer.setOutputFileName(temporary.filePath("printed.pdf"));
        printer.setPageSize(QPageSize(QPageSize::A5));
        printer.setPrintRange(QPrinter::PageRange);
        printer.setFromTo(2, 3);
        requireTest(ui::printPages(whole, printer), "printed");
        const auto printed = read(temporary.filePath("printed.pdf"));
        requireTest(printed.startsWith("%PDF-") && printed.contains("/Count 2"), "only the pages asked for");
    }

    // Tables of every length, so that they end and headings fall everywhere on
    // the page: each heading and the line after its table is really drawn, and
    // none is left alone at the foot of a page.
    {
        ui::ReportDocument long_;
        const auto add = [&](ui::ReportBlock::Kind kind, const QString& text) -> ui::ReportBlock& {
            ui::ReportBlock block;
            block.kind = kind;
            block.text = text;
            long_.blocks.push_back(block);
            return long_.blocks.back();
        };
        for (int at = 0; at < 24; ++at) {
            auto& heading = add(ui::ReportBlock::Kind::Heading, QStringLiteral("Heading %1").arg(at));
            heading.part = at;
            auto& table = add(ui::ReportBlock::Kind::Table, {});
            table.columns = {{"One"}, {"Two", 1, true}};
            table.rows = QVector<ui::ReportRow>(5 + at * 7 % 60, {{"left"}, {"right"}});
            add(ui::ReportBlock::Kind::Paragraph, "A line after the table");
        }
        const ui::ReportPages pages(long_);
        requireTest(pages.headings().size() == 24 && pages.count() > 12, "many pages");
        QHash<int, QImage> drawn;
        for (const auto& heading : pages.headings()) {
            if (!drawn.contains(heading.page)) {
                QImage image(pages.sheet().toSize(), QImage::Format_RGB32);
                image.fill(Qt::white);
                QPainter painter(&image);
                pages.paint(painter, heading.page);
                painter.end();
                drawn.insert(heading.page, image);
            }
            const auto& image = drawn[heading.page];
            requireTest(heading.y < image.height() - 170, "room for the start of its table");
            int blue = 0;  // the colour of headings alone
            for (int y = int(heading.y); y < int(heading.y) + 34; ++y)
                for (int x = 0; x < image.width() / 2; ++x)
                    blue += qBlue(image.pixel(x, y)) > qRed(image.pixel(x, y)) + 80 ? 1 : 0;
            if (blue < 40)
                std::cerr << "heading " << heading.part << " on page " << heading.page + 1 << " is not drawn\n";
            requireTest(blue >= 40, "every heading is drawn");
        }
    }

    // ---- The files --------------------------------------------------------------
    const QString out = temporary.filePath("out");
    auto outcome = ui::generateReport(request, {}, {}, out, "Bay report");
    requireTest(outcome.errors.isEmpty() && outcome.written.size() == 3, "three written");
    requireTest(read(out + "/Bay report.pdf").startsWith("%PDF-") && QFile(out + "/Bay report.pdf").size() > 20000, "a PDF");
    requireSoundWord(out + "/Bay report.docx", temporary.filePath("word"));
    const QString text = QString::fromUtf8(read(temporary.filePath("word") + "/word/document.xml"));
    requireTest(text.contains("&lt;b&gt;big&lt;/b&gt;") && text.contains(QStringLiteral("\U0001F41F")) &&
                    !text.contains(QChar(1)) && text.contains("w:tblHeader") && text.contains("Heading1"),
                "typed text is text, and the headings are headings");
    requireTest(QFile::exists(temporary.filePath("word") + "/word/media/picture1.png"), "with its pictures");
    const QByteArray raw = read(out + "/Bay report tables/videos.csv");
    requireTest(raw.startsWith("\xEF\xBB\xBF"), "Excel reads it as UTF-8");
    const QString videos = QString::fromUtf8(raw);
    requireTest(videos.contains("\"'=1+1 <b>big</b>\nsecond \"\"line\"\"") &&
                    videos.contains("\"Dark, cold\""),
                "a comment is never run as a formula, and commas stay inside their cell");
    for (const char* name : {"summary", "species", "fish", "videos", "people", "activity"})
        requireTest(read(out + QStringLiteral("/Bay report tables/%1.csv").arg(name)).count("\r\n") >= 2, "every table");
    outcome = ui::generateReport(request, {}, {true, false, false}, out, "Bay report");
    requireTest(outcome.written == QStringList{QDir(out).filePath("Bay report (2).pdf")}, "never over an earlier one");
    QFile blocked(temporary.filePath("file"));
    requireTest(blocked.open(QIODevice::WriteOnly), "a file where the folder should be");
    outcome = ui::generateReport(request, {}, {}, temporary.filePath("file/reports"), "r");
    requireTest(outcome.written.isEmpty() && !outcome.errors.isEmpty(), "a bad folder is reported");

    // A damaged store: the report says so instead of claiming there are no fish.
    {
        QFile bad(temporary.filePath("bad.json"));
        requireTest(bad.open(QIODevice::WriteOnly) && bad.write("{ not json") > 0, "damaged");
        bad.close();
        auto broken = request;
        broken.store = bad.fileName();
        const auto told = application::buildProjectReport(broken);
        requireTest(told.problems.size() == 1 && wordsOf(ui::composeReport(told, {})).contains("could not be read"), "said so");
    }
    // Nothing in the project yet.
    {
        ReportRequest empty;
        empty.project = "New";
        empty.store = temporary.filePath("none/observations.json");
        const auto nothing = application::buildProjectReport(empty);
        requireTest(ui::writePdf(temporary.filePath("empty.pdf"), ui::composeReport(nothing, {})) &&
                        ui::writeWord(temporary.filePath("empty.docx"), ui::composeReport(nothing, {})),
                    "an empty project has a short report");
        requireSoundWord(temporary.filePath("empty.docx"), temporary.filePath("empty"));
    }

    // ---- The window ---------------------------------------------------------------
    int told = 0;
    bool seen = false;
    ui::ReportDialog::Setup setup;
    setup.project = request.project;
    setup.preparedBy = "Ana";
    setup.media = {{"Transect", transect}, {"bay", clips.at(1)}};
    setup.folder = temporary.filePath("reports");
    int readings = 0;
    setup.prepare = [&](const QStringList& media) {
        ++readings;
        auto asked = request;
        asked.wholeProject = media.isEmpty();
        if (!media.isEmpty())
            asked.media = media;
        return std::optional(asked);
    };
    setup.done = [&](const ui::ReportOutcome& result, const QString& covers, bool onScreen) {
        requireTest(result.errors.isEmpty() && covers == "bay", "what was asked for");
        ++told;
        seen = onScreen;
    };
    QPointer<ui::ReportDialog> dialog = new ui::ReportDialog(setup);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->cover(clips.at(1));
    dialog->show();
    auto* go = dialog->findChild<QPushButton*>("reportGenerate");
    auto* preview = dialog->findChild<ui::ReportPreview*>();
    auto* print = dialog->findChild<QPushButton*>("reportPrint");
    auto* parts = dialog->findChild<QListWidget*>("reportParts");
    auto* start = dialog->findChild<QComboBox*>("reportTemplate");
    const auto ready = [&] { return waitFor([&] { return print->isEnabled() && preview->pages(); }); };
    requireTest(!print->isEnabled(), "nothing to print before it was read");
    requireTest(ready() && readings == 1, "a preview of what is covered, read once");
    requireTest(preview->pages()->headings().size() == 9, "each part of it; there are no snapshots of one video");
    requireTest(parts->count() == 10 && start->currentText() == "Full report", "everything, to begin with");
    // A part taken out leaves the page; the choice is the reviewer's own now.
    const auto has = [&](ui::ReportPart part) {
        for (const auto& heading : preview->pages()->headings())
            if (heading.part == int(part))
                return true;
        return false;
    };
    requireTest(has(ui::ReportPart::Comments), "comments");
    parts->item(3)->setCheckState(Qt::Unchecked);
    requireTest(start->currentText() == "My own choice" && ready() && !has(ui::ReportPart::Comments) && readings == 1,
                "taken out without reading the project again");
    // Moved up by keyboard: first in the report.
    parts->setCurrentRow(5);
    QKeyEvent up(QEvent::KeyPress, Qt::Key_Up, Qt::AltModifier);
    for (int step = 0; step < 5; ++step)
        QApplication::sendEvent(parts, &up);
    requireTest(parts->currentRow() == 0 && dialog->contents().parts.first() == ui::ReportPart::Method && ready() &&
                    preview->pages()->headings().first().part == int(ui::ReportPart::Method),
                "in the order chosen");
    start->setCurrentIndex(1);
    emit start->activated(1);
    requireTest(ready() && dialog->contents().parts.size() == 4 && has(ui::ReportPart::Fish) && !has(ui::ReportPart::Videos),
                "a short one");
    dialog->findChild<QComboBox*>("reportOrientation")->setCurrentIndex(1);
    requireTest(!print->isEnabled() && ready() && preview->pages()->sheet().width() > preview->pages()->sheet().height(),
                "on its side");
    preview->setZoom(1.0);
    preview->zoomBy(1);
    requireTest(preview->zoom() == 1.25 && !preview->fitsWidth(), "larger");
    preview->setZoom(0);
    requireTest(preview->fitsWidth(), "as wide as the window");
    // Two days the wrong way round never happen.
    auto* first = dialog->findChild<QDateEdit*>("reportFrom");
    auto* last = dialog->findChild<QDateEdit*>("reportTo");
    dialog->findChild<QComboBox*>("reportPeriod")->setCurrentIndex(4);
    last->setDate(QDate::currentDate().addDays(-12));
    requireTest(first->isVisible() && first->date() == last->date(), "the first day follows");
    // Several items: none ticked is nothing to report on.
    auto* scope = dialog->findChild<QComboBox*>("reportScope");
    auto* several = dialog->findChild<QListWidget*>("reportSeveral");
    requireTest(!several->isVisible(), "only when asked for");
    scope->setCurrentIndex(scope->count() - 1);
    requireTest(several->isVisible() && !go->isEnabled() && !print->isEnabled() && !preview->pages(), "nothing ticked");
    several->item(0)->setCheckState(Qt::Checked);
    several->item(1)->setCheckState(Qt::Checked);
    requireTest(ready() && go->isEnabled(), "two ticked");
    dialog->findChild<QPushButton*>("reportTablesTab")->click();
    requireTest(dialog->findChild<QTableWidget*>("reportCells")->rowCount() > 10 &&
                    dialog->findChild<QComboBox*>("reportTable")->count() == 3, "the tables, as they will be saved");
    dialog->cover(clips.at(1));
    requireTest(ready(), "one again");
    dialog->findChild<QLineEdit*>("reportName")->setText("My: report");

    for (const char* format : {"pdf", "word", "csv"})
        dialog->findChild<QCheckBox*>(QStringLiteral("reportFormat_%1").arg(format))->setChecked(false);
    requireTest(!go->isEnabled(), "a format is needed");
    dialog->findChild<QCheckBox*>("reportFormat_word")->setChecked(true);
    requireTest(go->isEnabled(), "one is enough");
    go->click();
    requireTest(!go->isEnabled() && waitFor([&] { return told == 1; }) && seen && go->isEnabled(), "written");
    requireTest(dialog->findChild<QLabel*>("reportStatus")->text().contains("My"), "and said so");
    requireTest(QDir(setup.folder).entryList(QDir::Files).size() == 1, "one file");
    go->click();
    dialog->close();
    requireTest(waitFor([&] { return dialog.isNull() && told == 2; }) && !seen, "written though the window was closed");
    return 0;
}
