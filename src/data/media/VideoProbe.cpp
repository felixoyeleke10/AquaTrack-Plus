#include "data/media/VideoProbe.h"

#include "data/media/MediaTools.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>
#include <vector>

namespace aquatrack::media {
namespace {

void setError(QString* error, const QString& message)
{
    if (error)
        *error = message;
}

double rational(const QString& value)
{
    const auto parts = value.split(QLatin1Char('/'));
    if (parts.size() != 2)
        return value.toDouble();
    const double denominator = parts.at(1).toDouble();
    return denominator == 0.0 ? 0.0 : parts.at(0).toDouble() / denominator;
}

bool runProbe(const QStringList& arguments, QJsonObject& result, QString* error)
{
    const QString ffprobe = ffmpegTool(QStringLiteral("ffprobe"));
    if (ffprobe.isEmpty()) {
        setError(error, ffmpegMissingMessage());
        return false;
    }
    QProcess process;
    process.start(ffprobe, arguments);
    if (!process.waitForStarted(5000)) {
        setError(error, QStringLiteral("Could not start ffprobe: %1").arg(process.errorString()));
        return false;
    }
    // Counting packets reads the whole container; allow for large files.
    if (!process.waitForFinished(120000)) {
        process.kill();
        process.waitForFinished(2000);
        setError(error, QStringLiteral("ffprobe timed out"));
        return false;
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        const QString detail = QString::fromUtf8(process.readAllStandardError()).trimmed();
        setError(error, detail.isEmpty() ? QStringLiteral("ffprobe could not read the file")
                                         : detail.section(QLatin1Char('\n'), -1));
        return false;
    }
    QJsonParseError parse;
    const auto document = QJsonDocument::fromJson(process.readAllStandardOutput(), &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject()) {
        setError(error, QStringLiteral("ffprobe returned unreadable output"));
        return false;
    }
    result = document.object();
    return true;
}

// Phones record sideways and store "turn by 90"; FFmpeg and OpenCV both apply
// it, so the picture's width and height are swapped from the stored ones.
bool isTurnedSideways(const QJsonObject& stream)
{
    for (const auto value : stream.value(QStringLiteral("side_data_list")).toArray()) {
        const auto data = value.toObject();
        if (data.contains(QStringLiteral("rotation")))
            return std::abs(std::lround(data.value(QStringLiteral("rotation")).toDouble())) % 180 == 90;
    }
    return false;
}

struct FrameTiming {
    double offset = 0.0;        // first frame, relative to where -ss counts from
    std::vector<double> times;  // every frame, same origin; empty at a constant rate
};

FrameTiming readFrameTiming(const QString& path)
{
    FrameTiming timing;
    QJsonObject result;
    if (!runProbe({QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-select_streams"),
                   QStringLiteral("v:0"), QStringLiteral("-show_entries"),
                   QStringLiteral("stream=r_frame_rate,avg_frame_rate,start_time:format=start_time"),
                   QStringLiteral("-of"), QStringLiteral("json"), path},
                  result, nullptr))
        return timing;
    const auto stream = result.value(QStringLiteral("streams")).toArray().first().toObject();
    const double origin = result.value(QStringLiteral("format")).toObject()
                              .value(QStringLiteral("start_time")).toString().toDouble();
    timing.offset = stream.value(QStringLiteral("start_time")).toString().toDouble() - origin;
    const double nominal = rational(stream.value(QStringLiteral("r_frame_rate")).toString());
    const double average = rational(stream.value(QStringLiteral("avg_frame_rate")).toString());
    if (std::abs(nominal - average) <= 1e-9 * std::max(nominal, average))
        return timing;

    // The rates disagree: frames are not evenly spaced. List their times.
    QJsonObject listed;
    if (!runProbe({QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-select_streams"),
                   QStringLiteral("v:0"), QStringLiteral("-show_entries"),
                   QStringLiteral("packet=pts_time,flags"), QStringLiteral("-of"),
                   QStringLiteral("json"), path},
                  listed, nullptr))
        return timing;
    for (const auto value : listed.value(QStringLiteral("packets")).toArray()) {
        const auto packet = value.toObject();
        bool known = false;
        const double time = packet.value(QStringLiteral("pts_time")).toString().toDouble(&known);
        // "D": outside the edit list, decoded but never shown.
        if (known && !packet.value(QStringLiteral("flags")).toString().contains(QLatin1Char('D')))
            timing.times.push_back(time - origin);
    }
    std::sort(timing.times.begin(), timing.times.end());  // packets come in decoding order
    return timing;
}

// What a file was found to hold, kept between runs: starting ffprobe for every
// video of a project takes seconds. A changed file has another key.
QString probeCacheFile(const QFileInfo& file)
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (base.isEmpty())
        return {};
    const QString key = QStringLiteral("v1|%1|%2|%3")
                            .arg(QDir::cleanPath(file.absoluteFilePath()).toLower())
                            .arg(file.size())
                            .arg(file.lastModified().toMSecsSinceEpoch());
    return base + QStringLiteral("/probes/") +
           QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha1).toHex()) +
           QStringLiteral(".json");
}

bool readProbe(const QString& cache, VideoInfo& probed)
{
    QFile file(cache);
    if (cache.isEmpty() || !file.open(QIODevice::ReadOnly))
        return false;
    const auto saved = QJsonDocument::fromJson(file.readAll()).object();
    probed.codec = saved.value(QStringLiteral("codec")).toString();
    probed.width = saved.value(QStringLiteral("width")).toInt();
    probed.height = saved.value(QStringLiteral("height")).toInt();
    probed.frameRate = saved.value(QStringLiteral("frameRate")).toDouble();
    probed.frameCount = saved.value(QStringLiteral("frameCount")).toInt();
    probed.durationMs = saved.value(QStringLiteral("durationMs")).toInteger();
    return probed.isValid();
}

void writeProbe(const QString& cache, const VideoInfo& probed)
{
    if (cache.isEmpty() || !QDir().mkpath(QFileInfo(cache).absolutePath()))
        return;
    QSaveFile file(cache);
    if (!file.open(QIODevice::WriteOnly))
        return;  // only a convenience
    file.write(QJsonDocument(QJsonObject{{QStringLiteral("codec"), probed.codec},
                                         {QStringLiteral("width"), probed.width},
                                         {QStringLiteral("height"), probed.height},
                                         {QStringLiteral("frameRate"), probed.frameRate},
                                         {QStringLiteral("frameCount"), probed.frameCount},
                                         {QStringLiteral("durationMs"), probed.durationMs}})
                   .toJson(QJsonDocument::Compact));
    file.commit();
}

}  // namespace

bool probeVideo(const QString& path, VideoInfo& info, QString* error)
{
    const QFileInfo file(path);
    if (!file.isFile()) {
        setError(error, QStringLiteral("%1 does not exist").arg(path));
        return false;
    }

    const QString cache = probeCacheFile(file);
    if (VideoInfo saved; readProbe(cache, saved)) {
        saved.path = file.absoluteFilePath();
        saved.bytes = file.size();
        saved.modified = file.lastModified();
        info = std::move(saved);
        return true;
    }

    QJsonObject result;
    if (!runProbe({QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-select_streams"),
                   QStringLiteral("v:0"), QStringLiteral("-show_entries"),
                   QStringLiteral("stream=codec_name,width,height,r_frame_rate,avg_frame_rate,"
                                  "nb_frames,duration:stream_side_data=rotation:format=duration"),
                   QStringLiteral("-of"), QStringLiteral("json"), file.absoluteFilePath()},
                  result, error))
        return false;

    const auto streams = result.value(QStringLiteral("streams")).toArray();
    if (streams.isEmpty()) {
        setError(error, QStringLiteral("%1 has no video stream").arg(file.fileName()));
        return false;
    }
    const auto stream = streams.first().toObject();

    VideoInfo probed;
    probed.path = file.absoluteFilePath();
    probed.bytes = file.size();
    probed.modified = file.lastModified();
    probed.codec = stream.value(QStringLiteral("codec_name")).toString();
    probed.width = stream.value(QStringLiteral("width")).toInt();
    probed.height = stream.value(QStringLiteral("height")).toInt();
    if (isTurnedSideways(stream))
        std::swap(probed.width, probed.height);

    // The average rate is the one frame timestamps follow; r_frame_rate is
    // the container's guess and can be a multiple of it.
    double fps = rational(stream.value(QStringLiteral("avg_frame_rate")).toString());
    if (!(fps > 0.0) || !std::isfinite(fps))
        fps = rational(stream.value(QStringLiteral("r_frame_rate")).toString());
    probed.frameRate = (fps > 0.0 && std::isfinite(fps)) ? fps : 0.0;

    double seconds = stream.value(QStringLiteral("duration")).toString().toDouble();
    if (!(seconds > 0.0))
        seconds = result.value(QStringLiteral("format"))
                      .toObject()
                      .value(QStringLiteral("duration"))
                      .toString()
                      .toDouble();
    probed.durationMs = qint64(std::llround(std::max(0.0, seconds) * 1000.0));

    probed.frameCount = stream.value(QStringLiteral("nb_frames")).toString().toInt();
    if (probed.frameCount <= 0) {
        // MKV/WebM do not record a frame count; counting packets is exact.
        QJsonObject counted;
        if (runProbe({QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-select_streams"),
                      QStringLiteral("v:0"), QStringLiteral("-count_packets"),
                      QStringLiteral("-show_entries"), QStringLiteral("stream=nb_read_packets"),
                      QStringLiteral("-of"), QStringLiteral("json"), file.absoluteFilePath()},
                     counted, nullptr)) {
            const auto countedStreams = counted.value(QStringLiteral("streams")).toArray();
            if (!countedStreams.isEmpty())
                probed.frameCount = countedStreams.first()
                                        .toObject()
                                        .value(QStringLiteral("nb_read_packets"))
                                        .toString()
                                        .toInt();
        }
        if (probed.frameCount <= 0 && probed.frameRate > 0.0)
            probed.frameCount = int(std::llround(seconds * probed.frameRate));
    }
    if (probed.frameRate <= 0.0 && probed.frameCount > 0 && seconds > 0.0)
        probed.frameRate = probed.frameCount / seconds;
    if (probed.durationMs <= 0 && probed.frameRate > 0.0)
        probed.durationMs = qint64(std::llround(probed.frameCount * 1000.0 / probed.frameRate));

    if (!probed.isValid()) {
        setError(error, QStringLiteral("%1 has no usable frame size, rate or count")
                            .arg(file.fileName()));
        return false;
    }
    writeProbe(cache, probed);
    info = std::move(probed);
    return true;
}

double frameSeekSeconds(const QString& path, double frameRate, int localFrame)
{
    static QMutex mutex;
    static QHash<QString, FrameTiming> known;
    const QFileInfo file(path);
    const QString key = QStringLiteral("%1|%2|%3").arg(file.absoluteFilePath()).arg(file.size())
                            .arg(file.lastModified().toMSecsSinceEpoch());
    FrameTiming timing;
    bool found = false;
    {
        QMutexLocker lock(&mutex);
        if (const auto entry = known.constFind(key); entry != known.cend()) {
            timing = *entry;
            found = true;
        }
    }
    if (!found) {
        timing = readFrameTiming(file.absoluteFilePath());
        QMutexLocker lock(&mutex);
        known.insert(key, timing);
    }
    // A quarter frame early, so rounding cannot skip the wanted frame.
    const std::size_t index = std::size_t(std::max(0, localFrame - 1));
    if (index == 0)
        return 0.0;
    if (index < timing.times.size())
        return std::max(0.0, timing.times[index] - (timing.times[index] - timing.times[index - 1]) / 4.0);
    return frameRate > 0.0 ? std::max(0.0, timing.offset + (double(index) - 0.25) / frameRate) : 0.0;
}

QString formatDuration(qint64 milliseconds)
{
    const qint64 seconds = std::max<qint64>(0, milliseconds) / 1000;
    if (seconds >= 3600)
        return QStringLiteral("%1:%2:%3")
            .arg(seconds / 3600)
            .arg((seconds / 60) % 60, 2, 10, QLatin1Char('0'))
            .arg(seconds % 60, 2, 10, QLatin1Char('0'));
    return QStringLiteral("%1:%2")
        .arg(seconds / 60, 2, 10, QLatin1Char('0'))
        .arg(seconds % 60, 2, 10, QLatin1Char('0'));
}

}  // namespace aquatrack::media
