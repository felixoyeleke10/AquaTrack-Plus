#include "TestSupport.h"

#include "application/AnalysisRunner.h"
#include "application/AnnotationImporter.h"
#include "application/ModelImporter.h"
#include "application/controllers/ReviewController.h"
#include "data/media/FrameDecoder.h"
#include "data/media/MediaSource.h"
#include "data/media/MediaTools.h"
#include "data/media/PictureArea.h"
#include "data/media/VideoProbe.h"
#include "data/media/VideoSequenceManifest.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QPainter>
#include <QProcess>
#include <QTemporaryDir>
#include <QTextStream>

#include <cmath>
#include <iostream>
#include <map>

namespace media = aquatrack::media;
using aquatrack::application::AnalysisResult;
using aquatrack::application::AnalysisRunner;
using aquatrack::application::AnnotationImport;
using aquatrack::application::AnnotationImporter;
using aquatrack::application::ModelImporter;
using aquatrack::application::ReviewController;

namespace {

void writeFile(const QString& path, const QByteArray& content)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    requireTest(file.open(QIODevice::WriteOnly), "write fixture");
    file.write(content);
}

// testsrc draws a moving pattern and a frame counter, so every frame differs.
bool makeVideo(const QString& path, const QString& rate, int frames)
{
    QProcess ffmpeg;
    ffmpeg.start(media::ffmpegTool(QStringLiteral("ffmpeg")),
                 {QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-y"),
                  QStringLiteral("-f"), QStringLiteral("lavfi"), QStringLiteral("-i"),
                  QStringLiteral("testsrc=size=160x120:rate=%1").arg(rate), QStringLiteral("-frames:v"),
                  QString::number(frames), QStringLiteral("-g"), QStringLiteral("12"),
                  QStringLiteral("-pix_fmt"), QStringLiteral("yuv420p"), path});
    return ffmpeg.waitForFinished(60000) && ffmpeg.exitCode() == 0;
}

// Runs the event loop until `done` or the timeout.
template <typename Predicate>
bool waitFor(Predicate done, int milliseconds = 20000)
{
    QElapsedTimer clock;
    clock.start();
    while (!done() && clock.elapsed() < milliseconds)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return done();
}

std::map<int, QImage> decodeAll(media::FrameDecoder& decoder, const QList<int>& frames)
{
    std::map<int, QImage> decoded;
    QObject context;
    QObject::connect(&decoder, &media::FrameDecoder::frameDecoded, &context,
                     [&decoded](quint64, int frame, const QImage& image) { decoded[frame] = image; });
    for (const int frame : frames) {
        decoder.request(frame);
        requireTest(waitFor([&] { return decoded.count(frame) > 0; }), "frame decoded in time");
    }
    return decoded;
}

}  // namespace

int main(int argc, char* argv[])
{
    QGuiApplication application(argc, argv);
    QTemporaryDir temporary;
    requireTest(temporary.isValid(), "temporary directory");
    const QDir root(temporary.path());

    // ---- Classification needs no decoding --------------------------------
    writeFile(root.filePath(QStringLiteral("images/seqinfo.ini")), "[Sequence]\nseqLength=3\n");
    writeFile(root.filePath(QStringLiteral("clips/sequence.json")), "{}");
    writeFile(root.filePath(QStringLiteral("notes.txt")), "text");
    writeFile(root.filePath(QStringLiteral("fake.MP4")), "not a video");
    QDir().mkpath(root.filePath(QStringLiteral("plain")));
    requireTest(media::classifyMedia(root.filePath(QStringLiteral("images"))) ==
                    media::MediaKind::ImageSequence, "seqinfo.ini marks an image sequence");
    requireTest(media::classifyMedia(root.filePath(QStringLiteral("clips"))) ==
                    media::MediaKind::VideoSequence, "sequence.json marks a video sequence");
    requireTest(media::classifyMedia(root.filePath(QStringLiteral("fake.MP4"))) ==
                    media::MediaKind::VideoFile, "video extension, any case");
    requireTest(media::classifyMedia(root.filePath(QStringLiteral("notes.txt"))) ==
                    media::MediaKind::Unsupported, "a text file is not a video");
    requireTest(media::classifyMedia(root.filePath(QStringLiteral("plain"))) == media::MediaKind::Folder,
                "a plain folder is not a sequence");
    requireTest(media::classifyMedia(root.filePath(QStringLiteral("gone.mp4"))) ==
                    media::MediaKind::Missing, "missing paths are flagged");

    // ---- Model importer: a plain "weights" folder is not a training run ----
    writeFile(root.filePath(QStringLiteral("repo/weights/yolo26n.pt")), "w");
    const auto loose = ModelImporter::describe(root.filePath(QStringLiteral("repo/weights/yolo26n.pt")));
    requireTest(loose.runName == QStringLiteral("yolo26n") && loose.name == QStringLiteral("YOLO26n"),
                "loose weights are named after the file, not the folder above weights/");
    writeFile(root.filePath(QStringLiteral("runs/fish/weights/best.pt")), "w");
    writeFile(root.filePath(QStringLiteral("runs/fish/args.yaml")), "model: yolo11n.pt\nimgsz: 640\n");
    const auto run = ModelImporter::describe(root.filePath(QStringLiteral("runs/fish/weights/best.pt")));
    requireTest(run.runName == QStringLiteral("fish") && run.name == QStringLiteral("YOLO11n (fish)") &&
                    run.inputSize == 640,
                "a training run is still named after the run");

    if (media::ffmpegTool(QStringLiteral("ffmpeg")).isEmpty() ||
        media::ffmpegTool(QStringLiteral("ffprobe")).isEmpty()) {
        std::cout << "SKIP: FFmpeg not available; video decoding tests not run\n";
        return 0;
    }

    // ---- Probing: exact rates, not rounded ---------------------------------
    const QString clipA = root.filePath(QStringLiteral("a.mp4"));
    const QString clipB = root.filePath(QStringLiteral("b.mp4"));
    requireTest(makeVideo(clipA, QStringLiteral("25"), 30), "generate clip A");
    requireTest(makeVideo(clipB, QStringLiteral("30000/1001"), 20), "generate clip B");
    media::VideoInfo infoB;
    requireTest(media::probeVideo(clipB, infoB) && infoB.frameCount == 20 &&
                    std::abs(infoB.frameRate - 29.97) < 0.01 && infoB.width == 160,
                "29.97 fps is kept exact (it used to be rounded to 30)");
    media::VideoInfo notVideo;
    QString probeError;
    requireTest(!media::probeVideo(root.filePath(QStringLiteral("fake.MP4")), notVideo, &probeError) &&
                    !probeError.isEmpty(),
                "a file that is not really a video is rejected with a reason");

    // ---- A video sequence is one continuous timeline -----------------------
    media::VideoSequenceManifest manifest;
    manifest.name = QStringLiteral("Transect");
    media::VideoInfo infoA;
    requireTest(media::probeVideo(clipA, infoA), "probe clip A");
    manifest.clips = {infoA, infoB};
    const QString sequenceFolder = root.filePath(QStringLiteral("media/Transect"));
    requireTest(manifest.save(sequenceFolder), "save sequence.json");
    QFile stored(media::VideoSequenceManifest::manifestPath(sequenceFolder));
    requireTest(stored.open(QIODevice::ReadOnly) && stored.readAll().contains("\"../../a.mp4\""),
                "clips near the sequence are stored relative, so the project can move");

    media::MediaSource sequence;
    QString error;
    requireTest(sequence.open(sequenceFolder, &error), "open the video sequence");
    requireTest(sequence.kind() == media::MediaKind::VideoSequence && sequence.name() == QStringLiteral("Transect") &&
                    sequence.frameCount() == 50 && sequence.clips().size() == 2,
                "frames continue across clips");
    requireTest(sequence.clipIndexForFrame(30) == 0 && sequence.clipIndexForFrame(31) == 1,
                "frame 31 is the first frame of the second clip");
    requireTest(sequence.timestampMs(26) == 1000, "clip A runs at 25 fps");
    requireTest(sequence.timestampMs(31) == sequence.clips().at(1).startMs &&
                    std::abs(sequence.clips().at(1).startMs - 1200) <= 40,
                "clip B starts when clip A ends");
    requireTest(std::abs(sequence.timestampMs(32) - sequence.timestampMs(31) - 33) <= 1,
                "clip B keeps its own 29.97 fps clock");
    for (int frame = 1; frame <= sequence.frameCount(); ++frame)
        requireTest(sequence.frameAtTimestamp(sequence.timestampMs(frame)) == frame,
                    "time and frame convert both ways");

    // ---- Decoding: seeks land on exactly the frame sequential reading gives
    {
        media::FrameDecoder decoder;
        decoder.setSource(sequence);
        QList<int> inOrder;
        for (int frame = 1; frame <= sequence.frameCount(); ++frame)
            inOrder << frame;
        const auto sequential = decodeAll(decoder, inOrder);
        requireTest(sequential.at(1) != sequential.at(2), "frames differ, so the comparison means something");
        requireTest(sequential.at(30).size() == QSize(160, 120), "decoded at source size");

        media::FrameDecoder seeking;
        seeking.setSource(sequence);
        const auto jumped = decodeAll(seeking, {37, 5, 29, 31, 50, 2, 18, 44, 1});
        for (const auto& [frame, image] : jumped)
            requireTest(image == sequential.at(frame), "a seek decodes the same pixels as reading in order");
    }

    // ---- Uneven frame spacing: frame numbers still count stored frames -----
    {
        const auto encode = [](const QStringList& arguments) {
            QProcess ffmpeg;
            ffmpeg.start(media::ffmpegTool(QStringLiteral("ffmpeg")),
                         QStringList{QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-y")} + arguments);
            return ffmpeg.waitForFinished(60000) && ffmpeg.exitCode() == 0;
        };
        // Brightness is the frame number. 50 frames at 30 fps, then 50 at 10,
        // with sound that starts before the picture.
        const QString uneven = root.filePath(QStringLiteral("uneven.mp4"));
        requireTest(encode({QStringLiteral("-f"), QStringLiteral("lavfi"), QStringLiteral("-i"),
                            QStringLiteral("color=black:s=160x120:r=30:d=4,format=yuv420p,"
                                           "geq=lum='16+2*N':cb=128:cr=128,trim=end_frame=100,"
                                           "setpts='(0.2+if(lt(N,50),N/30,50/30+(N-50)/10))/TB'"),
                            QStringLiteral("-f"), QStringLiteral("lavfi"), QStringLiteral("-i"),
                            QStringLiteral("anullsrc=d=7"), QStringLiteral("-fps_mode"),
                            QStringLiteral("passthrough"), QStringLiteral("-enc_time_base:v"),
                            QStringLiteral("1/90000"), QStringLiteral("-c:v"), QStringLiteral("libx264"),
                            QStringLiteral("-crf"), QStringLiteral("5"), uneven}),
                    "generate a variable-rate clip");
        media::MediaSource source;
        requireTest(source.open(uneven, &error) && source.frameCount() == 100, "open it");
        const auto number = [](const QImage& image) {
            return int(std::lround(qGray(image.pixel(80, 60)) * 219.0 / 255.0 / 2.0)) + 1;
        };
        media::FrameDecoder playing;
        playing.setSource(source);
        QList<int> inOrder;
        for (int frame = 1; frame <= 100; ++frame)
            inOrder << frame;
        for (const auto& [frame, image] : decodeAll(playing, inOrder))
            requireTest(number(image) == frame, "playback shows every stored frame once, in order");
        for (const int frame : {2, 37, 50, 51, 52, 75, 100}) {
            media::FrameDecoder jumping;
            jumping.setSource(source);
            requireTest(number(decodeAll(jumping, {frame}).at(frame)) == frame, "a jump lands on the frame");
            requireTest(number(media::grabClipFrame(source.clips().first(), frame, 160)) == frame,
                        "and so does a single grab");
        }

        // A phone's sideways recording: shown upright, at the upright size.
        const QString turned = root.filePath(QStringLiteral("turned.mp4"));
        requireTest(encode({QStringLiteral("-display_rotation"), QStringLiteral("90"), QStringLiteral("-i"), clipA,
                            QStringLiteral("-c"), QStringLiteral("copy"), turned}),
                    "generate a rotated clip");
        media::MediaSource upright;
        requireTest(upright.open(turned, &error) && upright.frameSize() == QSize(120, 160),
                    "a rotated video has its displayed size");
        media::FrameDecoder decoder;
        decoder.setSource(upright);
        const QImage whole = decodeAll(decoder, {1}).at(1).convertToFormat(QImage::Format_RGB32);
        const QImage grabbed =
            media::grabClipFrame(upright.clips().first(), 1, 120).convertToFormat(QImage::Format_RGB32);
        requireTest(whole.size() == QSize(120, 160) && grabbed.size() == whole.size(), "decoded upright");
        qint64 difference = 0;
        for (int y = 0; y < whole.height(); ++y)
            for (int x = 0; x < whole.width(); ++x)
                difference += std::abs(qGray(whole.pixel(x, y)) - qGray(grabbed.pixel(x, y)));
        requireTest(difference / (120 * 160) < 4, "and not scrambled");
    }

    // ---- Review: frames arrive asynchronously, playback ends cleanly -------
    {
        ReviewController controller;
        int shown = 0;
        int last = 0;
        bool stopped = false;
        int errors = 0;
        QObject::connect(&controller, &ReviewController::frameReady,
                         [&](const QImage&, const QVector<aquatrack::GroundTruth>&, int frame, int) {
                             ++shown;
                             last = frame;
                         });
        QObject::connect(&controller, &ReviewController::playbackChanged,
                         [&](bool playing) { stopped = stopped || !playing; });
        QObject::connect(&controller, &ReviewController::errorOccurred, [&] { ++errors; });

        QElapsedTimer clock;
        clock.start();
        requireTest(controller.loadSequence(clipA), "open a video for review");
        requireTest(clock.elapsed() < 3000, "opening reads metadata only");
        requireTest(waitFor([&] { return last == 1; }), "first frame shown");
        controller.togglePlayback();
        requireTest(waitFor([&] { return stopped; }), "playback runs to the end and stops");
        requireTest(last == 30 && controller.currentFrame() == 30 && errors == 0,
                    "every frame up to the last is shown, without errors");

        // A failed load keeps the media on screen.
        requireTest(!controller.loadSequence(root.filePath(QStringLiteral("fake.MP4"))) && errors == 1,
                    "an unreadable video is reported");
        requireTest(controller.isLoaded() && controller.source().name() == QStringLiteral("a"),
                    "and the video already open stays open");
    }

    // ---- Annotation import -------------------------------------------------
    media::MediaSource clip;
    requireTest(clip.open(clipA), "open clip A");
    {
        const QString mot = root.filePath(QStringLiteral("gt/gt.txt"));
        writeFile(mot, "1,7,10,10,20,20,1,1,1\n"
                       "2,7,12,10,20,20,1,1,1\n"
                       "2,8,40,40,10,10,0,1,1\n"     // ignore region in gt.txt
                       "31,7,10,10,20,20,1,1,1\n"    // past the 30 frames
                       "3,9,50,50,0,10,1,1,1\n");    // zero width
        AnnotationImport imported;
        requireTest(AnnotationImporter::read(mot, clip, imported, &error), "read MOTChallenge");
        requireTest(imported.observations.size() == 2 && imported.tracks == 1 &&
                        imported.outOfRange == 1 && imported.skipped == 2,
                    "MOT rows: ignore regions, bad boxes and out-of-range frames are left out");
        requireTest(imported.observations.front().videoId == "a" &&
                        imported.observations.back().timestampMs == 40 &&
                        imported.observations.front().humanVerified,
                    "imported ground truth uses the media's name and clock");
    }
    {
        const QString coco = root.filePath(QStringLiteral("video019.json"));
        writeFile(coco, R"json({"videos":[{"id":1}],
            "images":[{"id":11,"file_name":"000000.png","frame_id":0,"video_id":1},
                      {"id":12,"file_name":"000001.png","frame_id":1,"video_id":1}],
            "annotations":[{"id":1,"image_id":11,"category_id":1,"bbox":[5,6,30,20],"track_id":14},
                           {"id":2,"image_id":12,"category_id":1,"bbox":[7,6,30,20],"track_id":14},
                           {"id":3,"image_id":12,"category_id":1,"bbox":[70,60,10,12],"track_id":19}],
            "categories":[{"id":1,"name":"object"}]})json");
        AnnotationImport imported;
        requireTest(AnnotationImporter::read(coco, clip, imported, &error), "read COCO tracking JSON");
        requireTest(imported.observations.size() == 3 && imported.tracks == 2 && imported.frames == 2,
                    "COCO annotations keep their tracks");
        requireTest(imported.observations.front().frameIndex == 1 &&
                        imported.observations.front().className == "Fish",
                    "0-based frame ids shift to 1-based; a generic category is named Fish");
        writeFile(coco, R"json({"images":[{"id":1,"frame_id":0}],
            "annotations":[{"id":1,"image_id":1,"category_id":1,"bbox":[1,1,5,5]}]})json");
        requireTest(!AnnotationImporter::read(coco, clip, imported, &error) &&
                        error.contains(QStringLiteral("track_id")),
                    "a detection-only dataset is refused with a reason");
    }

    // ---- Detector results ---------------------------------------------------
    {
        const QString results = root.filePath(QStringLiteral("a.detections.json"));
        writeFile(results, R"json({"format":"aquatrack-analysis","version":1,"frames":30,
            "model":{"name":"YOLO11n (fish)"},"classes":["Fish"],
            "observations":[[1,3,0,0.81,10,10,40,30],[26,3,0,0.77,12,10,42,30],
                            [26,3,0,0.5,0,0,5,5],[40,4,0,0.9,1,1,9,9]]})json");
        AnalysisResult result;
        requireTest(AnalysisRunner::readResults(results, clip, result, &error), "read detector results");
        requireTest(result.observations.size() == 2 && result.tracks == 1 &&
                        result.modelName == QStringLiteral("YOLO11n (fish)"),
                    "one box per track per frame, frames past the end dropped");
        requireTest(result.observations.back().timestampMs == 1000 &&
                        !result.observations.back().humanVerified,
                    "detections are timed by the media clock and marked unverified");
        writeFile(results, R"json({"format":"aquatrack-analysis","frames":30,"observations":[],
            "warnings":["a.mp4: only the first 12 of 30 frames could be read"]})json");
        requireTest(AnalysisRunner::readResults(results, clip, result, &error) && result.warnings.size() == 1,
                    "a partly read video is passed on to the reviewer");
        writeFile(results, R"json({"format":"aquatrack-analysis","frames":29,"observations":[]})json");
        requireTest(!AnalysisRunner::readResults(results, clip, result, &error),
                    "results for a different frame count are refused");
    }

    // ---- Black bars recorded into a video ---------------------------------
    {
        const QSize full(1920, 1080);
        const auto framed = [&](const QRect& picture, const QColor& colour, const QSize& size) {
            QImage image(full, QImage::Format_RGB888);
            image.fill(QColor(2, 1, 3));  // compressed black
            QPainter painter(&image);
            painter.fillRect(picture, colour);
            painter.end();
            return image.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        };
        const QRect whole(QPoint(0, 0), full);
        const QColor water(20, 60, 70);
        const QRect sides(240, 0, 1440, 1080);
        for (const QSize size : {full, QSize(960, 540), QSize(480, 270)}) {
            requireTest(media::pictureArea(framed(whole, water, size), full) == whole, "a full picture is left alone");
            const QRect found = media::pictureArea(framed(sides, water, size), full);
            const int slack = full.width() / size.width() * 2;
            requireTest(found.contains(sides) && found.width() <= sides.width() + 2 * slack && found.height() == 1080,
                        "bars at the sides, at any decoded size");
        }
        requireTest(media::pictureArea(framed({0, 138, 1920, 804}, water, full), full) == QRect(0, 138, 1920, 804),
                    "bars above and below");
        requireTest(media::pictureArea(framed({}, water, full), full).isEmpty(), "a black frame tells nothing");
        requireTest(media::pictureArea(framed({800, 400, 200, 200}, Qt::white, full), full).isEmpty(),
                    "a torch in the dark is not a small picture");
        // A dim picture right up to its edge, and something small and bright
        // where the bar would be.
        requireTest(media::pictureArea(framed(whole, QColor(4, 16, 18), full), full) == whole, "dark water is picture");
        QImage lit = framed(sides, water, full);
        QPainter(&lit).fillRect(QRect(40, 500, 60, 40), Qt::white);
        requireTest(media::pictureArea(lit, full).left() <= 40, "a fish beside the picture is kept");
        requireTest(media::pictureArea({}, full).isEmpty(), "no picture");
    }
    return 0;
}
