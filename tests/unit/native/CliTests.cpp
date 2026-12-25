// The command line must not let one media item overwrite another's work.
#include "TestSupport.h"

#include "data/media/MediaTools.h"
#include "data/observations/JsonObservationRepository.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>

#include <iostream>

namespace {

int run(const QString& program, const QStringList& arguments)
{
    QProcess process;
    process.setProcessChannelMode(QProcess::ForwardedChannels);
    process.start(program, arguments);
    return process.waitForFinished(60000) ? process.exitCode() : -1;
}

bool makeVideo(const QString& path, int frames)
{
    return run(aquatrack::media::ffmpegTool(QStringLiteral("ffmpeg")),
               {"-v", "error", "-y", "-f", "lavfi", "-i", "testsrc=size=160x120:rate=10", "-frames:v",
                QString::number(frames), "-pix_fmt", "yuv420p", path}) == 0;
}

}  // namespace

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    requireTest(argc == 2, "path of aquatrack-cli");
    const QString cli = QString::fromLocal8Bit(argv[1]);
    if (aquatrack::media::ffmpegTool(QStringLiteral("ffmpeg")).isEmpty()) {
        std::cout << "SKIPPED: ffmpeg not found\n";
        return 0;
    }
    QTemporaryDir temporary;
    const QDir root(temporary.path());
    root.mkpath(QStringLiteral("camA"));
    root.mkpath(QStringLiteral("camB"));
    const QString first = root.filePath(QStringLiteral("camA/GH01.mp4"));
    const QString second = root.filePath(QStringLiteral("camB/GH01.mp4"));
    requireTest(makeVideo(first, 5) && makeVideo(second, 8), "two cameras, one file name");
    requireTest(run(cli, {"project", "create", root.path(), "P"}) == 0, "create");
    const QString project = root.filePath(QStringLiteral("P/P.aqp"));

    requireTest(run(cli, {"project", "add", project, "--link", first, second}) == 2, "both at once: refused");
    requireTest(run(cli, {"project", "add", project, "--link", first}) == 0, "one is fine");
    requireTest(run(cli, {"project", "add", project, "--link", first}) == 0, "and may be repeated");
    requireTest(run(cli, {"project", "add", project, "--link", second}) == 2, "the other: refused");
    requireTest(run(cli, {"project", "add", project, "--copy", second}) == 2, "copying it: refused");
    requireTest(run(cli, {"project", "sequence", project, "GH01", second}) == 2, "a sequence of that name: refused");

    QFile truth(root.filePath(QStringLiteral("gt.txt")));
    requireTest(truth.open(QIODevice::WriteOnly) && truth.write("2,1,10,10,50,40,1,1,1\n") > 0, "ground truth");
    truth.close();
    const QString storePath = root.filePath(QStringLiteral("P/annotations/observations.json"));
    std::string error;
    requireTest(run(cli, {"project", "annotations", project, first, truth.fileName()}) == 0, "import");
    requireTest(run(cli, {"project", "annotations", project, second, truth.fileName()}) == 2,
                "importing for the namesake would replace them: refused");
    {
        aquatrack::data::JsonObservationRepository store(storePath);
        requireTest(store.open(error) && store.setFrameComplete("GH01", 2, true, error), "mark a frame complete");
    }
    requireTest(run(cli, {"project", "annotations", project, first, truth.fileName()}) == 0, "import again");
    aquatrack::data::JsonObservationRepository store(storePath);
    requireTest(store.open(error) && store.observationsForVideo("GH01").size() == 1 &&
                    store.completeFrames("GH01").empty(),
                "new boxes: the old complete marks are gone");

    // Copying the same file twice reuses the copy, as before.
    const QString other = root.filePath(QStringLiteral("camB/other.mp4"));
    requireTest(makeVideo(other, 4) && run(cli, {"project", "add", project, "--copy", other}) == 0 &&
                    run(cli, {"project", "add", project, "--copy", other}) == 0,
                "copying again is harmless");
    return 0;
}
