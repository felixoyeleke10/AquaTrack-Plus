// Retraining from start to registered model, with a stand-in for the Python
// training (which tests/test_retrain.py covers), and the window that shows it.
#include "TestSupport.h"

#include "application/Retraining.h"
#include "data/ModelRegistry.h"
#include "data/media/MediaTools.h"
#include "data/observations/JsonObservationRepository.h"
#include "ui/AppStyle.h"
#include "ui/AppTheme.h"
#include "data/media/VideoProbe.h"
#include "data/media/VideoSequenceManifest.h"
#include "ui/models/RetrainDialog.h"
#include "ui/review/ReviewPage.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QStyleFactory>
#include <QTemporaryDir>

#include <functional>
#include <iostream>

using aquatrack::application::Retraining;
using aquatrack::application::RetrainRequest;
using aquatrack::application::RetrainResult;

namespace {

bool waitFor(const std::function<bool()>& done)
{
    QElapsedTimer clock;
    clock.start();
    while (!done() && clock.elapsed() < 30000)
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    return done();
}

void write(const QString& path, const QByteArray& text)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    requireTest(file.open(QIODevice::WriteOnly) && file.write(text) == text.size(), "write a file");
}

QJsonObject json(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// Behaves as told by the name of the model it is given.
const char* const Trainer = R"(
import argparse, json, pathlib, sys, time
p = argparse.ArgumentParser()
for name in ("data", "weights", "model-name", "imgsz", "confidence", "work", "output"):
    p.add_argument("--" + name, required=True)
a = p.parse_args()
def emit(**event): print(json.dumps(event), flush=True)
root = pathlib.Path(a.data).parent
emit(event="progress", done=1, total=2, text="Training: round 1 of 2")
if a.model_name == "stuck": time.sleep(60)
if a.model_name == "broken":
    emit(event="error", message="The graphics card has only 1.0 GB free")
    sys.exit(1)
work = pathlib.Path(a.work); work.mkdir(parents=True)
(work / "last.pt").write_bytes(b"trained")
count = lambda split: len(list((root / "images" / split).glob("*.jpg")))
pathlib.Path(a.output).write_text(json.dumps({
    "format": "aquatrack-retrain", "weights": (work / "last.pt").as_posix(),
    "verdict": "worse" if a.model_name == "good" else "better",
    "current": {"precision": .8, "recall": .5, "f1": .615}, "new": {"precision": .9, "recall": .6, "f1": .72},
    "confidence": 0.21, "trainFrames": count("train"), "testFrames": count("val"), "testVideos": 1,
    "testFish": 40, "seconds": 1.0}))
)";

// Finds one fish on every frame of the video it is asked for.
const char* const Detector = R"(
import argparse, json, pathlib
p = argparse.ArgumentParser()
p.add_argument("--source"); p.add_argument("--output"); p.add_argument("--clip", type=int, default=0)
a, _ = p.parse_known_args()
clips = json.loads((pathlib.Path(a.source) / "sequence.json").read_text(encoding="utf-8"))["clips"]
first = 1; rows = []
for number, clip in enumerate(clips, 1):
    if a.clip in (0, number):
        rows += [[frame, 1, 0, 0.5, 100, 60, 140, 90] for frame in range(first, first + clip["frames"])]
    first += clip["frames"]
pathlib.Path(a.output).write_text(json.dumps({
    "format": "aquatrack-analysis", "frames": first - 1, "model": {"name": "Stub"}, "elapsedSeconds": 1,
    "classes": ["Fish"], "observations": rows}))
)";

}  // namespace

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    if (const QString shots = qEnvironmentVariable("AQUATRACK_UI_SHOT"); !shots.isEmpty()) {
        // Each step of the window, to look at.
        app.setStyle(new aquatrack::ui::AppStyle(QStyleFactory::create(QStringLiteral("Fusion"))));
        app.setStyleSheet(aquatrack::ui::applicationStyleSheet());
        aquatrack::ui::RetrainDialog dialog(nullptr);
        dialog.show();
        const auto shoot = [&](const char* name) {
            QApplication::processEvents();
            dialog.grab().save(shots + QLatin1Char('/') + QLatin1String(name) + QStringLiteral(".png"));
        };
        dialog.showSetup({QStringLiteral("YOLO11S (sfishtrack_v2_yolo11s_1280)"), 142, 38, 9, {}, {}});
        shoot("ready");
        dialog.showProgress(QStringLiteral("Training: round 12 of 60  ·  about 14 min left"), 20);
        shoot("running");
        RetrainResult better{RetrainResult::Verdict::Better, {.81, .62, .702}, {.86, .74, .795}, .21, 142, 38, 2, 0, 312,
                             900, {}, QStringLiteral("x"), QStringLiteral("YOLO11S (retrained 25 Dec 2026, 16:40)")};
        dialog.showResult(better);
        shoot("better");
        better.verdict = RetrainResult::Verdict::Unclear;
        dialog.showResult(better);
        shoot("unclear");
        dialog.showSetup({QStringLiteral("YOLO11S"), 142, 38, 9, {}, {}});
        dialog.showFailure(QStringLiteral("The graphics card has only 1.0 GB of its 16 GB free, and retraining needs at "
                                          "least 4 GB. Close other programs that use it, such as local AI servers or "
                                          "games, then try again."));
        shoot("failed");
        return 0;
    }
    const QString ffmpeg = aquatrack::media::ffmpegTool(QStringLiteral("ffmpeg"));
    QTemporaryDir temporary;
    const QDir root(temporary.path());
    RetrainRequest request;
    QString ignored;
    if (ffmpeg.isEmpty() ||
        !aquatrack::application::AnalysisRunner::locatePython({}, &request.python, &ignored, nullptr)) {
        std::cout << "SKIPPED: ffmpeg or Python not found\n";
        return 0;
    }
    aquatrack::data::JsonObservationRepository store(root.filePath(QStringLiteral("observations.json")));
    std::string error;
    requireTest(store.open(error), "store");
    for (const auto& [name, frames] : {std::pair{"north", 6}, std::pair{"south", 8}, std::pair{"west", 10}}) {
        const QString video = root.filePath(QLatin1String(name) + QStringLiteral(".mp4"));
        QProcess process;
        process.start(ffmpeg, {"-v", "error", "-y", "-f", "lavfi", "-i", "testsrc=size=160x120:rate=10", "-frames:v",
                               QString::number(frames), "-pix_fmt", "yuv420p", video});
        requireTest(process.waitForFinished(60000) && process.exitCode() == 0, "generate a clip");
        if (QLatin1String(name) != QLatin1String("west"))
            request.media << video;
        for (const int frame : {2, 4}) {
            aquatrack::domain::Observation fish;
            fish.id = std::string(name) + ":" + std::to_string(frame);
            fish.videoId = name;
            fish.frameIndex = frame;
            fish.localTrackId = 1;
            fish.box = {10, 10, 40, 40};
            fish.className = "Fish";
            fish.confidence = 1.0F;
            requireTest(store.saveObservations(std::vector{fish}, error) &&
                            store.setFrameComplete(name, frame, true, error),
                        "a complete frame");
        }
    }
    request.packageRoot = root.filePath(QStringLiteral("code/src"));
    write(request.packageRoot + QStringLiteral("/aquatrack/__init__.py"), "");
    write(request.packageRoot + QStringLiteral("/aquatrack/retrain.py"), Trainer);
    request.store = root.filePath(QStringLiteral("observations.json"));
    request.trainingFolder = root.filePath(QStringLiteral("training"));
    request.modelsFolder = root.filePath(QStringLiteral("models"));
    request.weights = root.filePath(QStringLiteral("old.pt"));
    request.modelId = QStringLiteral("reef");
    request.modelName = QStringLiteral("Reef");
    request.imageSize = 1280;
    request.confidence = 0.16;

    Retraining retraining;
    RetrainResult result;
    QString failure;
    QStringList said;
    bool ended = false;
    QObject::connect(&retraining, &Retraining::progress, [&](const QString& text, int) { said << text; });
    QObject::connect(&retraining, &Retraining::finished, [&](const RetrainResult& r) { result = r; ended = true; });
    QObject::connect(&retraining, &Retraining::failed, [&](const QString& e) { failure = e; ended = true; });
    const auto run = [&] {
        ended = false;
        failure.clear();
        result = {};
        retraining.start(request);
        requireTest(retraining.isRunning() && waitFor([&] { return ended; }) && !retraining.isRunning(), "it ends");
    };
    const auto leftovers = [&] {
        return QDir(request.trainingFolder + QStringLiteral("/runs")).entryList(QDir::Dirs | QDir::NoDotAndDotDot).size();
    };

    // ---- A better model is registered, ready to use -------------------------
    run();
    requireTest(failure.isEmpty() && result.verdict == RetrainResult::Verdict::Better, "it finishes");
    requireTest(result.trainFrames == 2 && result.testFrames == 2 && result.seenScenes == 1, "one video trains, the other tests");
    requireTest(said.contains(QStringLiteral("Training: round 1 of 2")), "progress in the training's words");
    requireTest(leftovers() == 0, "copies and checkpoints are cleared away");
    aquatrack::data::ModelRegistry registry;
    const auto entries = registry.scan(request.modelsFolder).entries;
    requireTest(entries.size() == 1 && entries.front().isUsable() &&
                    entries.front().manifest.id == result.modelId.toStdString() &&
                    entries.front().manifest.inputWidth == 1280 && entries.front().manifest.confidence == 0.21 &&
                    entries.front().manifest.metrics.count("project_f1") == 1,
                "the registry can use it");
    requireTest(json(request.modelsFolder + QLatin1Char('/') + result.modelId + QStringLiteral("/model.json"))
                        .value(QStringLiteral("basedOn")) == QStringLiteral("reef"),
                "and says where it came from");

    // ---- A video keeps its side for good --------------------------------------
    const QString splitFile = request.trainingFolder + QStringLiteral("/split.json");
    const auto first = json(splitFile).value(QStringLiteral("videos")).toObject();
    requireTest(first.size() == 2, "both videos have a side");
    request.media << root.filePath(QStringLiteral("west.mp4"));
    // Retrained again from the retrained one: its name does not pile up.
    request.modelId = result.modelId;
    request.modelName = result.modelName;
    run();
    requireTest(result.modelName.count(QStringLiteral("retrained")) == 1 &&
                    result.modelId.count(QStringLiteral("retrained")) == 1,
                "one retrained mark");
    const auto second = json(splitFile).value(QStringLiteral("videos")).toObject();
    requireTest(second.size() == 3, "the new video joins");
    for (auto side = first.begin(); side != first.end(); ++side)
        requireTest(second.value(side.key()) == side.value(), "without moving the others");
    write(splitFile, "not json");
    run();
    requireTest(failure.contains(QStringLiteral("split.json")), "a damaged record stops it rather than guessing");
    requireTest(QFile::remove(splitFile), "clear it");

    // ---- Worse, failed, stopped: nothing is added --------------------------------
    const int models = int(registry.scan(request.modelsFolder).entries.size());
    const auto added = [&] { return int(registry.scan(request.modelsFolder).entries.size()) - models; };
    request.modelName = QStringLiteral("good");
    run();
    requireTest(result.verdict == RetrainResult::Verdict::Worse && result.modelId.isEmpty() && added() == 0,
                "a worse model is not kept");
    request.modelName = QStringLiteral("broken");
    run();
    requireTest(failure == QStringLiteral("The graphics card has only 1.0 GB free") && added() == 0,
                "the reason is passed on");
    request.modelName = QStringLiteral("stuck");
    ended = false;
    said.clear();
    retraining.start(request);
    requireTest(waitFor([&] { return said.contains(QStringLiteral("Training: round 1 of 2")); }), "training runs");
    retraining.cancel();
    requireTest(waitFor([&] { return ended; }) && failure == QStringLiteral("Cancelled"), "and can be stopped");
    requireTest(added() == 0 && leftovers() == 0, "leaving nothing behind");
    request.media = {root.filePath(QStringLiteral("north.mp4"))};
    run();
    requireTest(failure.contains(QStringLiteral("two videos")), "one video cannot test itself");

    // ---- Detecting in one video of a sequence -----------------------------------------
    {
        write(request.packageRoot + QStringLiteral("/aquatrack/analyze.py"), Detector);
        aquatrack::media::VideoSequenceManifest manifest;
        manifest.name = QStringLiteral("Dive");
        for (const char* name : {"north", "south"}) {  // frames 1-6, 7-14
            aquatrack::media::VideoInfo info;
            requireTest(aquatrack::media::probeVideo(root.filePath(QLatin1String(name) + QStringLiteral(".mp4")), info),
                        "probe");
            manifest.clips.push_back(info);
        }
        const QString folder = root.filePath(QStringLiteral("Dive"));
        requireTest(manifest.save(folder), "sequence");
        const auto fish = [](int frame, int track, bool checked) {
            aquatrack::domain::Observation box;
            box.id = "Dive:" + std::to_string(frame) + ":" + std::to_string(track);
            box.videoId = "Dive";
            box.frameIndex = frame;
            box.localTrackId = track;
            box.box = {10, 10, 40, 40};
            box.className = "Fish";
            box.confidence = 0.5F;
            box.humanVerified = checked;
            return box;
        };
        const QString path = root.filePath(QStringLiteral("dive.json"));
        {
            aquatrack::data::JsonObservationRepository dive(path);
            requireTest(dive.open(error) &&
                            dive.moveVideo("Dive", "Dive", std::vector{fish(2, 1, false), fish(9, 2, true), fish(11, 3, false)},
                                           {9}, error) &&
                            dive.setDetector("Dive", aquatrack::data::DetectorRun{"first", "First", 1}, error),
                        "earlier analysis");
        }
        ReviewPage page;
        page.show();
        requireTest(page.setObservationStore(path) && page.loadSequence(folder), "open");
        aquatrack::application::AnalysisRequest analysis;
        analysis.python = request.python;
        analysis.packageRoot = request.packageRoot;
        analysis.modelId = QStringLiteral("second");
        analysis.output = root.filePath(QStringLiteral("dive.results.json"));
        analysis.clip = 2;
        page.startAnalysis(analysis);
        requireTest(waitFor([&] { return !page.isAnalysisRunning(); }), "it runs");
        requireTest(page.storedCompleteFrames(QStringLiteral("Dive")) == std::set<std::int64_t>{9},
                    "the complete frame stays complete");
        std::set<std::int64_t> added;
        bool first = false;
        bool stale = false;
        for (const auto& box : page.observations()) {
            if (box.box.x1 > 50)
                added.insert(box.frameIndex);
            first = first || box.frameIndex == 2;
            stale = stale || (box.frameIndex == 11 && box.box.x1 < 50);
        }
        requireTest(added == std::set<std::int64_t>{7, 8, 10, 11, 12, 13, 14}, "only that video, but its complete frame");
        requireTest(first && !stale, "the other video is untouched");
        requireTest(page.detectionRun().modelId == "first", "which still comes from the earlier run");
    }

    // ---- The window ------------------------------------------------------------------
    aquatrack::ui::RetrainDialog dialog(nullptr);
    auto* start = dialog.findChild<QPushButton*>(QStringLiteral("retrainStart"));
    auto* use = dialog.findChild<QPushButton*>(QStringLiteral("retrainUse"));
    auto* verdict = dialog.findChild<QLabel*>(QStringLiteral("retrainVerdict"));
    requireTest(start && use && verdict, "widgets");
    aquatrack::ui::RetrainDialog::Setup setup;
    setup.problem = QStringLiteral("Not enough");
    dialog.showSetup(setup);
    dialog.show();
    requireTest(!start->isEnabled(), "it cannot start with a problem");
    setup = {QStringLiteral("Reef"), 80, 20, 5, {}, {}};
    dialog.showSetup(setup);
    requireTest(start->isEnabled(), "it can without one");
    dialog.showProgress(QStringLiteral("Training"), 40);
    requireTest(!start->isVisible(), "running");
    dialog.showFailure(QStringLiteral("Out of memory"));
    requireTest(start->isVisible() && start->isEnabled(), "after a failure it can be tried again");
    QString used;
    QObject::connect(&dialog, &aquatrack::ui::RetrainDialog::useRequested, [&](const QString& id) { used = id; });
    result = {};
    result.verdict = RetrainResult::Verdict::Worse;
    dialog.showResult(result);
    requireTest(!use->isVisible(), "a model that was not kept cannot be chosen");
    result.verdict = RetrainResult::Verdict::Better;
    result.modelId = QStringLiteral("reef_retrained");
    dialog.showResult(result);
    requireTest(use->isVisible() && verdict->text().contains(QStringLiteral("better")), "a better one can");
    use->click();
    requireTest(used == QStringLiteral("reef_retrained") && !dialog.isVisible(), "with one click");
    return 0;
}
