#include "application/AnnotatedFrames.h"

#include "data/media/MediaSource.h"
#include "data/observations/JsonObservationRepository.h"

#include <QFileInfo>
#include <QSet>

#include <algorithm>
#include <map>
#include <set>
#include <tuple>

namespace aquatrack::application {

AnnotatedFrames annotatedFrames(const QStringList& mediaPaths, const QString& observationStore)
{
    AnnotatedFrames result;
    data::JsonObservationRepository store(observationStore);
    std::string error;
    if (observationStore.isEmpty() || !store.open(error))
        return result;

    QSet<QString> seen;  // a media item listed twice is one item
    for (const QString& path : mediaPaths) {
        const std::string id = media::MediaSource::reviewIdFor(path).toStdString();
        if (seen.contains(QString::fromStdString(id)) || !store.containsVideo(id))
            continue;
        media::MediaSource source;
        if (!source.open(path))
            continue;
        seen.insert(QString::fromStdString(id));

        std::map<std::int64_t, AnnotatedFrame> frames;
        std::map<std::int64_t, std::int64_t> times;
        for (const auto& item : store.observationsForVideo(id)) {
            auto& frame = frames[item.frameIndex];
            frame.boxes.push_back({item.box, item.humanVerified});
            frame.checked += item.humanVerified;
            times[item.frameIndex] = item.timestampMs;
        }
        const auto complete = store.completeFrames(id);
        for (const auto number : complete)
            frames[number];  // complete and empty: a frame with no fish

        // One second of one clip.
        using Moment = std::pair<int, std::int64_t>;
        const auto momentOf = [&](std::int64_t number) {
            const auto time = times.find(number);
            return Moment{source.clipIndexForFrame(int(number)),
                          time == times.end() ? -number : time->second / 1000};
        };
        std::set<Moment> covered;
        for (const auto number : complete)
            covered.insert(momentOf(number));

        std::map<Moment, std::int64_t> best;
        // Least left to do first, then the most fish.
        const auto rank = [&frames](std::int64_t number) {
            const auto& frame = frames.at(number);
            return std::tuple(int(frame.boxes.size()) - frame.checked, -int(frame.boxes.size()), number);
        };
        for (auto& [number, frame] : frames) {
            if (number < 1 || number > source.frameCount())
                continue;
            frame.mediaPath = path;
            frame.media = source.name();
            frame.frame = frame.localFrame = int(number);
            const int clip = source.clipIndexForFrame(int(number));
            if (clip >= 0 && source.clips().size() > 1) {
                frame.clip = QFileInfo(source.clips().at(clip).path).completeBaseName();
                frame.localFrame = int(number) - source.clips().at(clip).firstFrame + 1;
            }
            if (complete.contains(number)) {
                frame.state = FrameState::Ready;
                ++result.ready;
                continue;
            }
            if (!frame.checked)
                continue;  // only the detector's: nobody has looked at it
            const bool all = frame.checked == int(frame.boxes.size());
            frame.state = all ? FrameState::NeedsConfirm : FrameState::PartlyChecked;
            ++(all ? result.needsConfirm : result.partlyChecked);
            const Moment moment = momentOf(number);
            if (covered.contains(moment))
                continue;
            const auto [found, added] = best.try_emplace(moment, number);
            if (!added && rank(number) < rank(found->second))
                found->second = number;
        }
        for (const auto number : complete)
            if (auto found = frames.find(number); found != frames.end() && !found->second.media.isEmpty())
                result.frames.push_back(std::move(found->second));
        for (const auto& [moment, number] : best)
            result.frames.push_back(std::move(frames.at(number)));
    }
    // Ready ones first. Of the rest, a frame from every video before a second
    // one from any: frames of different places teach a detector the most.
    std::map<std::pair<QString, FrameState>, int> turns;
    std::vector<std::pair<int, AnnotatedFrame>> ordered;
    ordered.reserve(result.frames.size());
    for (auto& frame : result.frames) {
        const int turn = frame.state == FrameState::Ready
                             ? 0
                             : turns[{frame.mediaPath + QLatin1Char('#') + frame.clip, frame.state}]++;
        ordered.emplace_back(turn, std::move(frame));
    }
    std::ranges::stable_sort(ordered, {}, [](const auto& one) { return std::pair(one.second.state, one.first); });
    result.frames.clear();
    for (auto& [turn, frame] : ordered)
        result.frames.push_back(std::move(frame));
    return result;
}

}  // namespace aquatrack::application
